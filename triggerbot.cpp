// ============================================================================
//  Valorant External - Triggerbot F8 (2 shots / 1000ms, 20ms) + Auto F3 (30ms)
//  File name: triggerbot.cpp
//  Keys: F8 = Triggerbot, F3 = Auto (30ms react), F10 = Quit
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

#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "winmm.lib")
#endif

// -------------------- CONFIG --------------------
// Enemy Highlight Color = PURPLE  RGB(250,100,250)
#define PIX_TOL         70
#define SCAN_SIZE       17     // 17x17 حول الكروسهير (يطلق حتى لو الكروسهير مو على الجسم)
#define TRIG_MIN        2      // أقل بكسلات بنفسجية داخل المربع

#define TRIG_RMIN       20     // استجابة F8 = 20ms
#define TRIG_RMAX       20
#define TRIG_HOLD       25     // مدة الضغط

#define TRIG_SHOTS      2      // طلقتين لكل دورة
#define TRIG_GAP        120    // فاصل بين الطلقتين (مللي ثانية)
#define TRIG_CYCLE      1000   // الدورة الجديدة كل ثانية

#define F3_REACT        30     // استجابة F3 = 30ms
#define AUTO_INTERVAL   500    // F3 يطلق كل 500ms

#define KEY_TRIG_TOGGLE VK_F8
#define KEY_AUTO_TOGGLE VK_F3
#define KEY_QUIT        VK_F10
// ------------------------------------------------

static const int RADIUS = SCAN_SIZE / 2;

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

// قراءة بكسل من البفر
static inline bool bufTarget(int ox, int oy) {
    if (ox < -RADIUS || ox > RADIUS || oy < -RADIUS || oy > RADIUS) return false;
    const unsigned char* p = (const unsigned char*)g_bits
        + ((oy + RADIUS) * SCAN_SIZE + (ox + RADIUS)) * 4;
    int r = p[2], g = p[1], b = p[0];
    return std::abs(r - 250) <= PIX_TOL &&
           std::abs(g - 100) <= PIX_TOL &&
           std::abs(b - 250) <= PIX_TOL;
}

// فحص واحد للشاشة
static bool grabScreen(int cx, int cy) {
    if (!BitBlt(g_memDC, 0, 0, SCAN_SIZE, SCAN_SIZE, g_screenDC,
                cx - RADIUS, cy - RADIUS, SRCCOPY))
        return false;
    GdiFlush();
    return true;
}

// عدد البكسلات البنفسجية داخل 17x17 حول الكروسهير
static int trigCount(void) {
    int hits = 0;
    for (int oy = -RADIUS; oy <= RADIUS; ++oy)
        for (int ox = -RADIUS; ox <= RADIUS; ++ox)
            if (bufTarget(ox, oy)) ++hits;
    return hits;
}

static void sendLeftClick(void) {
    InterceptionMouseStroke s;
    std::memset(&s, 0, sizeof(s));
    s.state = INTERCEPTION_MOUSE_LEFT_BUTTON_DOWN;
    ic_send(g_ctx, g_mouse, reinterpret_cast<const InterceptionStroke*>(&s), 1);
    Sleep(TRIG_HOLD);
    std::memset(&s, 0, sizeof(s));
    s.state = INTERCEPTION_MOUSE_LEFT_BUTTON_UP;
    ic_send(g_ctx, g_mouse, reinterpret_cast<const InterceptionStroke*>(&s), 1);
}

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
    printf("  Valorant External - Triggerbot (PURPLE)\n");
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
    printf("Scan         : %dx%d px, need %d px (fire even off-body)\n", SCAN_SIZE, SCAN_SIZE, TRIG_MIN);
    printf("F8 Triggerbot: 20ms react | %d shots | %dms gap | %dms cycle\n",
           TRIG_SHOTS, TRIG_GAP, TRIG_CYCLE);
    printf("F3 Auto      : %dms react | every %dms\n", F3_REACT, AUTO_INTERVAL);
    printf("Quit         : F10\n");
    printf("Status       : OFF\n\n");
    SetConsoleTitleA("Valorant TriggerBot [Purple] - OFF");

    bool trigOn = false, autoOn = false;
    bool trigArmed = false;
    bool autoArmed = false;
    int  trigShots = 0;
    ULONGLONG trigReady = 0, trigCycleStart = 0, trigCycleEnd = 0, trigNextShot = 0;
    ULONGLONG autoReady = 0, autoNext = 0;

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
        SetConsoleTitleA((trigOn || autoOn)
            ? "Valorant TriggerBot [Purple] - ON"
            : "Valorant TriggerBot [Purple] - OFF");

        if (!isValorantForeground()) { Sleep(1); continue; }

        int tx, ty;
        crosshairCenter(tx, ty);
        if (!grabScreen(tx, ty)) { Sleep(1); continue; }

        ULONGLONG now = GetTickCount64();

        // إذا أنت ضاغط زر الإطلاق بنفسك، لا يدخل التريكتر والأوتو
        if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0) { Sleep(1); continue; }

        bool hasTarget = (trigCount() >= TRIG_MIN);

        // ---------- F8 Triggerbot: 20ms react + 2 shots per 1000ms ----------
        if (trigOn) {
            if (trigShots == 0) {
                if (now >= trigCycleEnd) {
                    if (hasTarget) {
                        if (!trigArmed) {
                            trigArmed = true;
                            trigReady = now + (ULONGLONG)randRange(TRIG_RMIN, TRIG_RMAX);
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
                        trigShots = TRIG_SHOTS;   // انقطع الهدف: كنسل باقي الدفعة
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

        // ---------- F3 Auto: 30ms react, then every 500ms ----------
        if (autoOn && now >= autoNext) {
            if (hasTarget) {
                if (!autoArmed) {
                    autoArmed = true;
                    autoReady = now + F3_REACT;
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
