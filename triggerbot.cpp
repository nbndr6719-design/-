// ============================================================================
//  Valorant External - Triggerbot F8 + Auto F3 + STRONG Head Aimbot F9 (PURPLE)
//  File name: triggerbot.cpp
//  Keys: F8 = Triggerbot (2 shots / 1000 ms)
//        F3 = Auto trigger (every 500 ms)
//        F9 = Aimbot (strong head lock, no auto-fire)
//        F10 = Quit
//  Reaction + click hold delays: 7-18 ms
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include <windows.h>
#include <mmsystem.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cstdint>
#include <cmath>

#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "winmm.lib")
#endif

// -------------------- CONFIG --------------------
// Enemy Highlight Color = PURPLE  RGB(250,100,250)
#define PIX_TOL         70
#define FOV             150      // نطاق الفحص حول الكروسهير

// Triggerbot
#define TRIG_RADIUS     8        // 17x17 حول الكروسهير
#define TRIG_MIN        2        // أقل بكسلات بنفسجية

// كل الاستجابات وضغطة الكلك 7-18 ms
#define DELAY_MIN       7
#define DELAY_MAX       18

#define TRIG_SHOTS      2        // طلقتين لكل دورة
#define TRIG_GAP        120      // فاصل بين الطلقتين (ms)
#define TRIG_CYCLE      1000     // دورة جديدة كل ثانية

#define AUTO_INTERVAL   500      // F3 يطلق كل 500 ms

// Aimbot (F9) - STRONG HEAD LOCK
#define AIM_MIN_PIX     5        // أقل بكسلات لاعتبار الهدف موجود
#define AIM_HEAD        20       // أعلى 20% من الجسم = الراس
#define AIM_HEAD_DROP   0        // نزول بسيط داخل الراس (بكسل)
#define AIM_SMOOTH      0.60f    // قريب: سحب قوي
#define AIM_SMOOTH_FAR  0.90f    // بعيد: سحب أقوى بكثير
#define AIM_FAR_DIST    40       // مسافة "بعيد" (بكسل)
#define AIM_MAX_STEP    45       // أقصى حركة للفريم (كان 20)
#define AIM_SNAP_DIST   18       // قريب مرة: يقفل للراس مباشرة
#define AIM_DEADZONE    2        // يقف لما يوصل على الراس
#define AIM_JITTER      1        // اهتزاز يد ±1 بكسل
#define AIM_REACT_MIN   DELAY_MIN // استجابة 7-18ms
#define AIM_REACT_MAX   DELAY_MAX
#define AIM_BRIDGE      2        // جسر الفجوات في حدود الجسم (بكسل)
#define AIM_LOST_MS     120      // يتحمل انقطاع الكشف 120ms قبل فك القفل

#define KEY_TRIG_TOGGLE VK_F8
#define KEY_AUTO_TOGGLE VK_F3
#define KEY_AIM_TOGGLE  VK_F9
#define KEY_QUIT        VK_F10
// ------------------------------------------------

static const int SCAN_SIZE = FOV * 2 + 1;   // 301

// BFS buffers لتتبع جسم الهدف
static unsigned char g_seen[SCAN_SIZE * SCAN_SIZE];
static int           g_queue[SCAN_SIZE * SCAN_SIZE];

// -------------------- Interception API --------------------
#define INTERCEPTION_MAX_KEYBOARD 10
#define INTERCEPTION_MAX_MOUSE    10
#define INTERCEPTION_MOUSE(i)     (INTERCEPTION_MAX_KEYBOARD + (i) + 1)

typedef void* InterceptionContext;
typedef int   InterceptionDevice;

enum {
    INTERCEPTION_MOUSE_LEFT_BUTTON_DOWN = 0x001,
    INTERCEPTION_MOUSE_LEFT_BUTTON_UP   = 0x002
};

typedef struct {
    unsigned short state;
    unsigned short flags;
    short          rolling;
    int            x;
    int            y;
    unsigned int   information;
} InterceptionMouseStroke;

typedef char InterceptionStroke[sizeof(InterceptionMouseStroke)];

typedef InterceptionContext (*PFN_create_context)(void);
typedef void                (*PFN_destroy_context)(InterceptionContext);
typedef int                 (*PFN_send)(InterceptionContext, InterceptionDevice, const InterceptionStroke*, unsigned int);
typedef unsigned int        (*PFN_get_hardware_id)(InterceptionContext, InterceptionDevice, void*, unsigned int);

static PFN_create_context  ic_create_context  = nullptr;
static PFN_destroy_context ic_destroy_context = nullptr;
static PFN_send            ic_send            = nullptr;
static PFN_get_hardware_id ic_get_hardware_id = nullptr;

static bool loadInterception(void) {
    HMODULE dll = LoadLibraryA("interception.dll");
    if (!dll) {
        char exePath[MAX_PATH] = {0};
        DWORD n = GetModuleFileNameA(nullptr, exePath, MAX_PATH);
        if (n > 0) {
            char* slash = strrchr(exePath, '\\');
            if (slash) {
                strcpy(slash + 1, "interception.dll");
                dll = LoadLibraryA(exePath);
            }
        }
    }
    if (!dll) {
        printf("ERROR: cannot load interception.dll (x64).\n");
        return false;
    }
    ic_create_context  = reinterpret_cast<PFN_create_context>(GetProcAddress(dll, "interception_create_context"));
    ic_destroy_context = reinterpret_cast<PFN_destroy_context>(GetProcAddress(dll, "interception_destroy_context"));
    ic_send            = reinterpret_cast<PFN_send>(GetProcAddress(dll, "interception_send"));
    ic_get_hardware_id = reinterpret_cast<PFN_get_hardware_id>(GetProcAddress(dll, "interception_get_hardware_id"));
    if (!ic_create_context || !ic_destroy_context || !ic_send || !ic_get_hardware_id) {
        printf("ERROR: interception.dll missing expected functions (use x64 build).\n");
        return false;
    }
    return true;
}

// -------------------- Globals --------------------
static InterceptionContext g_ctx      = nullptr;
static InterceptionDevice  g_mouse    = 0;
static HDC                 g_screenDC = nullptr;
static HDC                 g_memDC    = nullptr;
static HBITMAP             g_dib      = nullptr;
static HGDIOBJ             g_oldBmp   = nullptr;
static void*               g_bits     = nullptr;
static uint32_t            g_rng      = 0x1234567u;
static HWND                g_fgHwnd   = nullptr;
static bool                g_fgIsVal  = false;

static uint32_t nextRand(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

static int randRange(int lo, int hi) {
    return lo + (int)(nextRand() % (uint32_t)(hi - lo + 1));
}

static void crosshairCenter(int& cx, int& cy) {
    cx = GetSystemMetrics(SM_CXSCREEN) / 2;
    cy = GetSystemMetrics(SM_CYSCREEN) / 2;
}

// قراءة بكسل من البفر (ox,oy إزاحة عن وسط الكروسهير)
static inline bool bufTarget(int ox, int oy) {
    if (ox < -FOV || ox > FOV || oy < -FOV || oy > FOV) return false;
    const unsigned char* p = (const unsigned char*)g_bits
        + ((oy + FOV) * SCAN_SIZE + (ox + FOV)) * 4;
    int r = p[2], g = p[1], b = p[0];
    return std::abs(r - 250) <= PIX_TOL &&
           std::abs(g - 100) <= PIX_TOL &&
           std::abs(b - 250) <= PIX_TOL;
}

// فحص واحد للشاشة 301x301
static bool grabScreen(int cx, int cy) {
    if (!BitBlt(g_memDC, 0, 0, SCAN_SIZE, SCAN_SIZE, g_screenDC,
                cx - FOV, cy - FOV, SRCCOPY))
        return false;
    GdiFlush();
    return true;
}

// عدد البكسلات البنفسجية داخل 17x17 حول الكروسهير
static int trigCount(void) {
    int hits = 0;
    for (int oy = -TRIG_RADIUS; oy <= TRIG_RADIUS; ++oy)
        for (int ox = -TRIG_RADIUS; ox <= TRIG_RADIUS; ++ox)
            if (bufTarget(ox, oy)) ++hits;
    return hits;
}

static void sendLeftClick(void) {
    InterceptionMouseStroke s;
    std::memset(&s, 0, sizeof(s));
    s.state = INTERCEPTION_MOUSE_LEFT_BUTTON_DOWN;
    ic_send(g_ctx, g_mouse, reinterpret_cast<const InterceptionStroke*>(&s), 1);
    Sleep(randRange(DELAY_MIN, DELAY_MAX));   // ضغطة الكلك 7-18ms
    std::memset(&s, 0, sizeof(s));
    s.state = INTERCEPTION_MOUSE_LEFT_BUTTON_UP;
    ic_send(g_ctx, g_mouse, reinterpret_cast<const InterceptionStroke*>(&s), 1);
}

static void moveMouseRelative(int x, int y) {
    INPUT in = {0};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;
    in.mi.dx = x;
    in.mi.dy = y;
    SendInput(1, &in, sizeof(INPUT));
}

// ==================== Aimbot (STRONG HEAD) ====================
struct AimPoint { int dx, dy; };

// 1) أقرب بكسل بنفسجي للكروسهير
// 2) BFS يجمع حدود جسم الهدف المتصلة به (مع جسر فجوات AIM_BRIDGE)
// 3) يأخذ متوسط أعلى AIM_HEAD% فقط = الراس
static bool aimFind(AimPoint& out) {
    const int F2 = FOV * FOV;
    int bestD2 = 0x7fffffff, bx = 0, by = 0;

    for (int oy = -FOV; oy <= FOV; ++oy) {
        int maxx = (int)std::sqrt((double)(F2 - oy * oy));
        for (int ox = -maxx; ox <= maxx; ++ox) {
            if (!bufTarget(ox, oy)) continue;
            int d2 = ox * ox + oy * oy;
            if (d2 < bestD2) { bestD2 = d2; bx = ox; by = oy; }
        }
    }
    if (bestD2 == 0x7fffffff) return false;

    std::memset(g_seen, 0, sizeof(g_seen));
    int qh = 0, qt = 0;
    int start = (by + FOV) * SCAN_SIZE + (bx + FOV);
    g_seen[start] = 1;
    g_queue[qt++] = start;

    int minY = by, maxY = by;
    while (qh < qt) {
        int idx = g_queue[qh++];
        int py = idx / SCAN_SIZE - FOV;
        int px = idx % SCAN_SIZE - FOV;
        if (py < minY) minY = py;
        if (py > maxY) maxY = py;

        for (int dy = -AIM_BRIDGE; dy <= AIM_BRIDGE; ++dy) {
            for (int dx = -AIM_BRIDGE; dx <= AIM_BRIDGE; ++dx) {
                if (!dx && !dy) continue;
                int nx = px + dx, ny = py + dy;
                if (nx < -FOV || nx > FOV || ny < -FOV || ny > FOV) continue;
                int nidx = (ny + FOV) * SCAN_SIZE + (nx + FOV);
                if (g_seen[nidx]) continue;
                if (!bufTarget(nx, ny)) continue;
                g_seen[nidx] = 1;
                g_queue[qt++] = nidx;
            }
        }
    }

    if (qt < AIM_MIN_PIX) return false;

    int height = maxY - minY + 1;
    int band = (height * AIM_HEAD) / 100;
    if (band < 3) band = 3;
    int topLimit = minY + band - 1;

    long hx = 0, hy = 0;
    int hn = 0;
    for (int i = 0; i < qt; ++i) {
        int idx = g_queue[i];
        int py = idx / SCAN_SIZE - FOV;
        if (py > topLimit) continue;
        int px = idx % SCAN_SIZE - FOV;
        hx += px;
        hy += py;
        ++hn;
    }

    if (hn <= 0) {
        long sx = 0, sy = 0;
        for (int i = 0; i < qt; ++i) {
            int idx = g_queue[i];
            sx += idx % SCAN_SIZE - FOV;
            sy += idx / SCAN_SIZE - FOV;
        }
        out.dx = (int)(sx / qt);
        out.dy = (int)(sy / qt);
        return true;
    }

    out.dx = (int)(hx / hn);
    out.dy = (int)(hy / hn) + AIM_HEAD_DROP;
    return true;
}

// ==================== Foreground check ====================
static bool isValorantForeground(void) {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    if (fg == g_fgHwnd) return g_fgIsVal;

    g_fgHwnd = fg;
    g_fgIsVal = false;

    char title[256] = {0};
    GetWindowTextA(fg, title, sizeof(title) - 1);
    if (strstr(title, "VALORANT") != nullptr) {
        g_fgIsVal = true;
        return true;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid != 0) {
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (h) {
            char path[MAX_PATH] = {0};
            DWORD len = MAX_PATH;
            if (QueryFullProcessImageNameA(h, 0, path, &len)) {
                const char* exe = strrchr(path, '\\');
                exe = exe ? exe + 1 : path;
                if (_stricmp(exe, "VALORANT-Win64-Shipping.exe") == 0)
                    g_fgIsVal = true;
            }
            CloseHandle(h);
        }
    }
    return g_fgIsVal;
}

static bool keyTapped(int vk) {
    static bool wasDown[256] = {false};
    bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    int idx = vk & 0xFF;
    bool tapped = down && !wasDown[idx];
    wasDown[idx] = down;
    return tapped;
}

// ==================== Main ====================
int main(void) {
    SetProcessDPIAware();
    timeBeginPeriod(1);

    g_rng = (uint32_t)GetTickCount64() ^ ((uint32_t)GetCurrentProcessId() << 16) ^ 0x9E3779B9u;
    if (g_rng == 0) g_rng = 0x1234567u;

    printf("=====================================================\n");
    printf("  Valorant External - Trigger + Auto + STRONG Head Aimbot\n");
    printf("=====================================================\n");

    if (!loadInterception()) { timeEndPeriod(1); return 1; }

    g_ctx = ic_create_context();
    if (!g_ctx) {
        printf("ERROR: interception_create_context() failed.\n");
        printf("  Run as admin: install-interception.exe /install, then reboot.\n");
        timeEndPeriod(1);
        return 1;
    }

    for (int i = 0; i < INTERCEPTION_MAX_MOUSE; ++i) {
        InterceptionDevice dev = INTERCEPTION_MOUSE(i);
        wchar_t hwid[512];
        std::memset(hwid, 0, sizeof(hwid));
        unsigned int n = ic_get_hardware_id(g_ctx, dev, hwid,
                                            (unsigned int)(sizeof(hwid) - 2));
        if (n > 0) { g_mouse = dev; break; }
    }
    if (g_mouse == 0) {
        printf("ERROR: no mouse found through Interception.\n");
        ic_destroy_context(g_ctx);
        timeEndPeriod(1);
        return 1;
    }

    g_screenDC = GetDC(nullptr);
    g_memDC = CreateCompatibleDC(g_screenDC);
    BITMAPINFO bmi;
    std::memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = SCAN_SIZE;
    bmi.bmiHeader.biHeight = -SCAN_SIZE;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    g_dib = CreateDIBSection(g_screenDC, &bmi, DIB_RGB_COLORS, &g_bits, nullptr, 0);
    if (!g_memDC || !g_dib || !g_bits) {
        printf("ERROR: GDI init failed.\n");
        timeEndPeriod(1);
        return 1;
    }
    g_oldBmp = SelectObject(g_memDC, g_dib);

    int cx, cy;
    crosshairCenter(cx, cy);
    printf("Screen       : %d x %d  (center %d,%d)\n",
           GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), cx, cy);
    printf("Color        : PURPLE (250,100,250) +/- %d\n", PIX_TOL);
    printf("Delays       : %d-%d ms\n", DELAY_MIN, DELAY_MAX);
    printf("F8 Triggerbot: %d shots | %dms gap | %dms cycle\n",
           TRIG_SHOTS, TRIG_GAP, TRIG_CYCLE);
    printf("F3 Auto      : every %dms\n", AUTO_INTERVAL);
    printf("F9 Aimbot    : FOV %d | smooth %.2f/%.2f | step %d | snap %d | dead %d | react %d-%dms | HEAD %d%% | keep %dms\n",
           FOV, AIM_SMOOTH, AIM_SMOOTH_FAR, AIM_MAX_STEP, AIM_SNAP_DIST, AIM_DEADZONE,
           AIM_REACT_MIN, AIM_REACT_MAX, AIM_HEAD, AIM_LOST_MS);
    printf("Quit         : F10\n");
    printf("Status       : OFF\n\n");
    SetConsoleTitleA("Valorant Trigger+AimSTRONG [Purple] - OFF");

    bool trigOn = false, autoOn = false, aimOn = false;
    bool trigArmed = false;
    bool autoArmed = false;
    bool aimHas = false;
    AimPoint aimLast = {0, 0};
    int  trigShots = 0;
    ULONGLONG trigReady = 0, trigCycleStart = 0, trigCycleEnd = 0, trigNextShot = 0;
    ULONGLONG autoReady = 0, autoNext = 0;
    ULONGLONG aimReactAt = 0, aimLostAt = 0, lastAimDbg = 0;

    for (;;) {
        if (keyTapped(KEY_QUIT)) break;

        if (keyTapped(KEY_TRIG_TOGGLE)) {
            trigOn = !trigOn;
            trigArmed = false;
            trigShots = 0;
            trigReady = trigCycleEnd = trigNextShot = 0;
            printf("Triggerbot F8: %s\n", trigOn ? "ON" : "OFF");
        }
        if (keyTapped(KEY_AUTO_TOGGLE)) {
            autoOn = !autoOn;
            autoArmed = false;
            autoReady = autoNext = 0;
            printf("Auto F3: %s\n", autoOn ? "ON" : "OFF");
        }
        if (keyTapped(KEY_AIM_TOGGLE)) {
            aimOn = !aimOn;
            aimHas = false;
            printf("Aimbot F9: %s\n", aimOn ? "ON" : "OFF");
        }
        SetConsoleTitleA((trigOn || autoOn || aimOn)
            ? "Valorant Trigger+AimSTRONG [Purple] - ON"
            : "Valorant Trigger+AimSTRONG [Purple] - OFF");

        if (!isValorantForeground()) { Sleep(1); continue; }

        int tx, ty;
        crosshairCenter(tx, ty);
        if (!grabScreen(tx, ty)) { Sleep(1); continue; }

        ULONGLONG now = GetTickCount64();

        bool userFiring = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        bool hasTarget = (trigCount() >= TRIG_MIN);

        // ---------- F8 Triggerbot ----------
        if (trigOn && !userFiring) {
            if (trigShots == 0) {
                if (now >= trigCycleEnd) {
                    if (hasTarget) {
                        if (!trigArmed) {
                            trigArmed = true;
                            trigReady = now + (ULONGLONG)randRange(DELAY_MIN, DELAY_MAX);
                        }
                        if (now >= trigReady) {
                            sendLeftClick();
                            trigCycleStart = GetTickCount64();
                            trigShots = 1;
                            trigArmed = false;
                            trigNextShot = trigCycleStart + TRIG_GAP;
                        }
                    } else {
                        trigArmed = false;
                        trigReady = 0;
                    }
                }
            } else {
                if (now >= trigNextShot) {
                    if (hasTarget) {
                        sendLeftClick();
                        ++trigShots;
                    } else {
                        trigShots = TRIG_SHOTS;
                    }
                    if (trigShots >= TRIG_SHOTS) {
                        trigShots = 0;
                        trigCycleEnd = trigCycleStart + TRIG_CYCLE;
                    } else {
                        trigNextShot = GetTickCount64() + TRIG_GAP;
                    }
                }
            }
        }

        // ---------- F3 Auto ----------
        if (autoOn && !userFiring && now >= autoNext) {
            if (hasTarget) {
                if (!autoArmed) {
                    autoArmed = true;
                    autoReady = now + (ULONGLONG)randRange(DELAY_MIN, DELAY_MAX);
                }
                if (now >= autoReady) {
                    sendLeftClick();
                    autoNext = GetTickCount64() + AUTO_INTERVAL;
                    autoArmed = false;
                    autoReady = 0;
                }
            } else {
                autoArmed = false;
                autoReady = 0;
            }
        }

        // ---------- F9 Aimbot (STRONG HEAD LOCK) ----------
        if (aimOn) {
            AimPoint t;
            bool found = aimFind(t);

            if (found) {
                if (!aimHas) {
                    aimReactAt = now + (ULONGLONG)randRange(AIM_REACT_MIN, AIM_REACT_MAX);
                }
                aimLast = t;
                aimHas = true;
                aimLostAt = now;
            } else if (aimHas && now - aimLostAt > AIM_LOST_MS) {
                aimHas = false;
            }

            if (aimHas && now >= aimReactAt) {
                int dx = aimLast.dx;
                int dy = aimLast.dy;
                int dist = (int)std::sqrt((double)(dx * dx + dy * dy));

                if (dist > AIM_DEADZONE) {
                    float fx, fy;
                    if (dist <= AIM_SNAP_DIST) {
                        // قريب من الراس: سحب كامل (snap)
                        fx = (float)dx;
                        fy = (float)dy;
                    } else {
                        float smooth = (dist > AIM_FAR_DIST) ? AIM_SMOOTH_FAR : AIM_SMOOTH;
                        fx = dx * smooth;
                        fy = dy * smooth;
                    }
                    float mag = (float)std::sqrt((double)(fx * fx + fy * fy));
                    if (mag > (float)AIM_MAX_STEP) {
                        fx *= (float)AIM_MAX_STEP / mag;
                        fy *= (float)AIM_MAX_STEP / mag;
                    }
                    int mx = (int)fx;
                    int my = (int)fy;
                    if (mx == 0 && fx != 0.0f) mx = (fx > 0) ? 1 : -1;
                    if (my == 0 && fy != 0.0f) my = (fy > 0) ? 1 : -1;
                    mx += randRange(-AIM_JITTER, AIM_JITTER);
                    my += randRange(-AIM_JITTER, AIM_JITTER);
                    moveMouseRelative(mx, my);
                }
            }

            if (now - lastAimDbg >= 500) {
                lastAimDbg = now;
                if (aimHas) printf("[AIM] lock dx=%d dy=%d\n", aimLast.dx, aimLast.dy);
                else        printf("[AIM] ON - no target in FOV %dpx\n", FOV);
            }
        } else {
            aimHas = false;
        }

        Sleep(1);
    }

    if (g_memDC) { SelectObject(g_memDC, g_oldBmp); DeleteDC(g_memDC); }
    if (g_dib) DeleteObject(g_dib);
    if (g_screenDC) ReleaseDC(nullptr, g_screenDC);
    if (g_ctx) ic_destroy_context(g_ctx);
    timeEndPeriod(1);
    printf("Exit.\n");
    return 0;
}
