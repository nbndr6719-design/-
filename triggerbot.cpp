// ============================================================================
//  Valorant HEAD Aimbot (calm) — NO TRIGGERBOT
//  File name: triggerbot.cpp
//  Keys: F7 = Aimbot | F9 = Sample | F10 = Quit
//  - Aims at the HEAD only (no neck)
//  - No clicks / no recoil / no triggerbot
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

// --------------------------------- CONFIG -----------------------------------
#define ENEMY_COLOR      1
#define COLOR_TOLERANCE  65

// ---- Aimbot (HEAD + calm, no shake) ----
#define AIM_FOV            200
#define AIM_MIN_PIX        6      // أقل بكسل للهدف
#define AIM_MAX_PIX        14000  // أكبر من كذا = شي بالخريطة مو عدو
#define AIM_MIN_HEIGHT     6      // أقل طول للجسم (بكسل)
#define AIM_MAX_HEIGHT     320
#define AIM_MAX_WIDTH      170
#define AIM_BRIDGE         3
#define AIM_LOST_MS        180
#define AIM_HEAD_BAND_PCT  26     // أعلى 26% من الجسم = منطقة الرأس
#define AIM_HEAD_Y_PCT     10     // مركز الرأس: 10% من أعلى الكتلة
#define AIM_SHAPE_PCT      15     // أعلى 15% يقارن مع أعرض صف (فلتر شكل الإنسان)
#define AIM_STICKY_BONUS   30.0f  // أفضلية لآخر رأس (يمنع التنقل)
#define AIM_TGT_ALPHA      0.22f  // تنعيم نقطة الهدف (أقل = أهدأ)
#define AIM_SMOOTH_NEAR    0.30f
#define AIM_SMOOTH_FAR     0.48f
#define AIM_SPEED_NEAR     700.0f
#define AIM_SPEED_FAR      1650.0f
#define AIM_SPEED_FINE     190.0f
#define AIM_FINE_DIST      12
#define AIM_FAR_DIST       70
#define AIM_MAX_STEP       22
#define AIM_RAMP_MS        140
#define AIM_DEADZONE       2.4f
#define AIM_REACT_MIN      6
#define AIM_REACT_MAX      14

#define OFFSET_X         0
#define OFFSET_Y         0

#define KEY_AIM_TOGGLE   VK_F7
#define KEY_SAMPLE       VK_F9
#define KEY_QUIT         VK_F10
// ----------------------------------------------------------------------------

#if ENEMY_COLOR == 1
static const int TARGET_R = 250, TARGET_G = 100, TARGET_B = 250;
#elif ENEMY_COLOR == 2
static const int TARGET_R = 255, TARGET_G = 255, TARGET_B = 0;
#else
#error "ENEMY_COLOR must be 1 (Purple) or 2 (Yellow)"
#endif

static const int AIM_SCAN_SIZE = AIM_FOV * 2 + 1;

// -------------------- Interception API --------------------
#define INTERCEPTION_MAX_KEYBOARD 10
#define INTERCEPTION_MAX_MOUSE    10
#define INTERCEPTION_MOUSE(i)     (INTERCEPTION_MAX_KEYBOARD + (i) + 1)

typedef void* InterceptionContext;
typedef int   InterceptionDevice;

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

// ------------------------------- Globals ------------------------------------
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

static float               g_aimSx    = 0.0f, g_aimSy = 0.0f;
static bool                g_aimSInit = false;
static float               g_accX     = 0.0f, g_accY  = 0.0f;

static unsigned char g_seen[AIM_SCAN_SIZE * AIM_SCAN_SIZE];
static int           g_queue[AIM_SCAN_SIZE * AIM_SCAN_SIZE];
static int           g_rowMin[AIM_SCAN_SIZE];
static int           g_rowMax[AIM_SCAN_SIZE];
static int           g_rowCnt[AIM_SCAN_SIZE];

static uint32_t nextRand(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

static int randRange(int lo, int hi) {
    return lo + (int)(nextRand() % (uint32_t)(hi - lo + 1));
}

static inline bool isTargetPixel(int r, int g, int b) {
    return abs(r - TARGET_R) <= COLOR_TOLERANCE &&
           abs(g - TARGET_G) <= COLOR_TOLERANCE &&
           abs(b - TARGET_B) <= COLOR_TOLERANCE;
}

static void crosshairCenter(int& cx, int& cy) {
    cx = GetSystemMetrics(SM_CXSCREEN) / 2 + OFFSET_X;
    cy = GetSystemMetrics(SM_CYSCREEN) / 2 + OFFSET_Y;
}

static bool grabScreen(int cx, int cy) {
    if (!BitBlt(g_memDC, 0, 0, AIM_SCAN_SIZE, AIM_SCAN_SIZE, g_screenDC,
                cx - AIM_FOV, cy - AIM_FOV, SRCCOPY))
        return false;
    GdiFlush();
    return true;
}

static void sendMouseMove(int dx, int dy) {
    if (!dx && !dy) return;
    InterceptionMouseStroke s;
    memset(&s, 0, sizeof(s));
    s.state = 0;
    s.flags = 0;
    s.x = dx;
    s.y = dy;
    if (ic_send(g_ctx, g_mouse, reinterpret_cast<const InterceptionStroke*>(&s), 1) <= 0) {
        INPUT in;
        memset(&in, 0, sizeof(in));
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_MOVE;
        in.mi.dx = dx;
        in.mi.dy = dy;
        SendInput(1, &in, sizeof(in));
    }
}

// ===================== Aimbot (HEAD, every blob checked) =====================
struct AimPoint { int dx, dy, pixels, height; };

static bool aimFind(AimPoint& out, bool hasLast, int lastDx, int lastDy) {
    const unsigned char* base = (const unsigned char*)g_bits;
    const int S = AIM_SCAN_SIZE;
    const int F = AIM_FOV;

    memset(g_seen, 0, sizeof(g_seen));

    bool  found = false;
    float bestScore = 1e30f;

    for (int oy = -F; oy <= F; ++oy) {
        const int rowBase = (oy + F) * S;
        for (int ox = -F; ox <= F; ++ox) {
            const int idx0 = rowBase + (ox + F);
            if (g_seen[idx0]) continue;
            const unsigned char* p0 = base + (size_t)idx0 * 4;
            if (!isTargetPixel(p0[2], p0[1], p0[0])) continue;

            for (int i = 0; i < S; ++i) {
                g_rowMin[i] =  0x7fffffff;
                g_rowMax[i] = -0x7fffffff;
                g_rowCnt[i] = 0;
            }

            int qh = 0, qt = 0;
            g_seen[idx0] = 1;
            g_queue[qt++] = idx0;

            int minY = oy, maxY = oy, minX = ox, maxX = ox;

            while (qh < qt) {
                int idx = g_queue[qh++];
                int py = idx / S - F;
                int px = idx % S - F;

                if (py < minY) minY = py;
                if (py > maxY) maxY = py;
                if (px < minX) minX = px;
                if (px > maxX) maxX = px;

                int rr = py + F;
                if (px < g_rowMin[rr]) g_rowMin[rr] = px;
                if (px > g_rowMax[rr]) g_rowMax[rr] = px;
                ++g_rowCnt[rr];

                for (int dy = -AIM_BRIDGE; dy <= AIM_BRIDGE; ++dy) {
                    int ny = py + dy;
                    if (ny < -F || ny > F) continue;
                    const int nrow = (ny + F) * S + F;
                    for (int dx = -AIM_BRIDGE; dx <= AIM_BRIDGE; ++dx) {
                        if (!dx && !dy) continue;
                        int nx = px + dx;
                        if (nx < -F || nx > F) continue;
                        int nidx = nrow + nx;
                        if (g_seen[nidx]) continue;
                        const unsigned char* p = base + (size_t)nidx * 4;
                        if (!isTargetPixel(p[2], p[1], p[0])) continue;
                        g_seen[nidx] = 1;
                        g_queue[qt++] = nidx;
                    }
                }
            }

            const int total  = qt;
            const int height = maxY - minY + 1;
            const int width  = maxX - minX + 1;

            // ---- فلترة أشياء الخريطة البنفسجية ----
            if (total < AIM_MIN_PIX) continue;
            if (total > AIM_MAX_PIX) continue;
            if (height < AIM_MIN_HEIGHT || height > AIM_MAX_HEIGHT) continue;
            if (width > AIM_MAX_WIDTH) continue;
            if (width > (height * 115) / 100 + 6) continue;   // عريض/مسطح = ديكال أرض
            if (minY <= -F + 1) continue;                     // الرأس مقصوص عند حافة الفحص

            int band = (height * AIM_HEAD_BAND_PCT) / 100;
            if (band < 3) band = 3;
            int topEnd = minY + band - 1;
            if (topEnd > maxY) topEnd = maxY;

            int shapeEnd = minY + (height * AIM_SHAPE_PCT) / 100;
            if (shapeEnd < minY + 1) shapeEnd = minY + 1;
            if (shapeEnd > maxY) shapeEnd = maxY;

            int bodyMaxW = 0, topMaxW = 0;
            for (int y = minY; y <= maxY; ++y) {
                int rr = y + F;
                if (rr < 0 || rr >= S || g_rowCnt[rr] <= 0) continue;
                int w = g_rowMax[rr] - g_rowMin[rr] + 1;
                if (w > bodyMaxW) bodyMaxW = w;
                if (y <= shapeEnd && w > topMaxW) topMaxW = w;
            }
            // رأس الإنسان أضيق من كتفه — الصندوق/الجدار البنفسجي ما ينطبق عليه
            if (bodyMaxW >= 8 && topMaxW * 100 > bodyMaxW * 85) continue;

            // ---- نقطة الرأس ----
            double sumX = 0.0;
            int rows = 0;
            for (int y = minY; y <= topEnd; ++y) {
                int rr = y + F;
                if (rr < 0 || rr >= S || g_rowCnt[rr] <= 0) continue;
                sumX += (double)(g_rowMin[rr] + g_rowMax[rr]) * 0.5;
                ++rows;
            }
            if (rows == 0) continue;

            double hx = sumX / (double)rows;
            double hy = (double)minY + (double)height * ((double)AIM_HEAD_Y_PCT / 100.0);
            if (hy < (double)minY + 1.0) hy = (double)minY + 1.0;
            if (hy > (double)topEnd)     hy = (double)topEnd;

            double dist = std::sqrt(hx * hx + hy * hy);
            if (dist > (double)F) continue;

            double score = dist;
            if (hasLast && std::fabs(hx - (double)lastDx) < 26.0 &&
                           std::fabs(hy - (double)lastDy) < 38.0)
                score -= (double)AIM_STICKY_BONUS;

            if (score < (double)bestScore) {
                bestScore = (float)score;
                out.dx = (int)std::lround(hx);
                out.dy = (int)std::lround(hy);
                out.pixels = total;
                out.height = height;
                found = true;
            }
        }
    }
    return found;
}

static void aimMove(float dx, float dy, float dtMs, float ramp) {
    float dist = (float)std::sqrt((double)(dx * dx + dy * dy));
    if (dist <= 0.001f) return;

    float strength = AIM_SMOOTH_NEAR + (AIM_SMOOTH_FAR - AIM_SMOOTH_NEAR) * ramp;
    float speed    = AIM_SPEED_NEAR  + (AIM_SPEED_FAR  - AIM_SPEED_NEAR)  * ramp;

    if (dist > (float)AIM_FAR_DIST) {
        strength = AIM_SMOOTH_FAR;
        speed = AIM_SPEED_FAR;
    }
    if (dist <= (float)AIM_FINE_DIST) {
        speed = AIM_SPEED_FINE;
        strength *= 0.85f;            // تهدئة قريبة من الرأس = بدون اهتزاز
    }

    float fx = dx * strength;
    float fy = dy * strength;
    float mag = (float)std::sqrt((double)(fx * fx + fy * fy));

    float maxStep = speed * (dtMs * 0.001f);
    if (maxStep < 1.0f) maxStep = 1.0f;
    if (maxStep > (float)AIM_MAX_STEP) maxStep = (float)AIM_MAX_STEP;
    if (mag > maxStep) {
        fx *= maxStep / mag;
        fy *= maxStep / mag;
    }

    g_accX += fx;
    g_accY += fy;
    int mx = (int)g_accX;
    int my = (int)g_accY;
    g_accX -= (float)mx;
    g_accY -= (float)my;

    if (mx == 0 && my == 0) return;
    sendMouseMove(mx, my);
}

// ----------------------------------------------------------------------------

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

static void sampleColors(void) {
    int cx, cy;
    crosshairCenter(cx, cy);

    enum { Q = 512 };
    static int cnt[Q], sr[Q], sg[Q], sb[Q];
    memset(cnt, 0, sizeof(cnt));
    memset(sr, 0, sizeof(sr));
    memset(sg, 0, sizeof(sg));
    memset(sb, 0, sizeof(sb));

    const int R = 16;
    for (int y = cy - R; y <= cy + R; ++y) {
        for (int x = cx - R; x <= cx + R; ++x) {
            COLORREF c = GetPixel(g_screenDC, x, y);
            if (c == CLR_INVALID) continue;
            int r = GetRValue(c), g = GetGValue(c), b = GetBValue(c);
            int mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
            int mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
            if (mx < 110 || (mx - mn) < 70) continue;
            int k = ((r >> 5) << 6) | ((g >> 5) << 3) | (b >> 5);
            ++cnt[k]; sr[k] += r; sg[k] += g; sb[k] += b;
        }
    }

    printf("[SAMPLE] vivid colors around the crosshair (top 4):\n");
    for (int n = 0; n < 4; ++n) {
        int best = -1;
        for (int i = 0; i < Q; ++i)
            if (cnt[i] > 0 && (best < 0 || cnt[i] > cnt[best])) best = i;
        if (best < 0) break;
        int c = cnt[best];
        printf("    RGB(%3d,%3d,%3d)  x%d\n", sr[best] / c, sg[best] / c, sb[best] / c, c);
        cnt[best] = 0;
    }
    printf("[SAMPLE] matching now: RGB(%d,%d,%d) +/- %d  (ENEMY_COLOR=%d)\n",
           TARGET_R, TARGET_G, TARGET_B, COLOR_TOLERANCE, ENEMY_COLOR);
}

int main(void) {
    SetProcessDPIAware();
    timeBeginPeriod(1);

    g_rng = (uint32_t)GetTickCount64() ^ ((uint32_t)GetCurrentProcessId() << 16) ^ 0x9E3779B9u;
    if (g_rng == 0) g_rng = 0x1234567u;

    printf("=====================================================\n");
    printf("  Valorant HEAD Aimbot (calm) - NO TRIGGER\n");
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
        memset(hwid, 0, sizeof(hwid));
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
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = AIM_SCAN_SIZE;
    bmi.bmiHeader.biHeight = -AIM_SCAN_SIZE;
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
    printf("Screen       : %d x %d  (crosshair pixel %d,%d)\n",
           GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), cx, cy);
    printf("Color        : RGB(%d,%d,%d) +/- %d (Purple)\n",
           TARGET_R, TARGET_G, TARGET_B, COLOR_TOLERANCE);
    printf("Aimbot       : F7 | HEAD | no trigger | smooth %.2f/%.2f | speed %.0f/%.0f\n",
           AIM_SMOOTH_NEAR, AIM_SMOOTH_FAR, AIM_SPEED_NEAR, AIM_SPEED_FAR);
    printf("Sample color : F9 | Quit : F10\n");
    printf("Status       : OFF\n\n");
    SetConsoleTitleA("Valorant Head Aimbot - OFF");

    bool aimOn = false;
    bool aimHas = false;
    AimPoint aimLast = {0, 0, 0, 0};
    ULONGLONG aimReactAt = 0;
    ULONGLONG aimLockAt = 0;
    ULONGLONG aimLostAt = 0;
    ULONGLONG lastAimDbg = 0;
    ULONGLONG lastFrame = GetTickCount64();

    for (;;) {
        if (keyTapped(KEY_QUIT)) break;

        if (keyTapped(KEY_AIM_TOGGLE)) {
            aimOn = !aimOn;
            aimHas = false;
            g_aimSInit = false;
            g_accX = g_accY = 0.0f;
            printf("Aimbot : %s\n", aimOn ? "ON" : "OFF");
            SetConsoleTitleA(aimOn ? "Valorant Head Aimbot - ON"
                                   : "Valorant Head Aimbot - OFF");
        }

        if (keyTapped(KEY_SAMPLE)) sampleColors();

        if (!aimOn || !isValorantForeground()) {
            aimHas = false;
            g_aimSInit = false;
            lastFrame = GetTickCount64();
            Sleep(1);
            continue;
        }

        int tx, ty;
        crosshairCenter(tx, ty);
        if (!grabScreen(tx, ty)) { Sleep(1); continue; }

        ULONGLONG now = GetTickCount64();
        ULONGLONG dt = now - lastFrame;
        if (dt > 20) dt = 20;
        if (dt == 0) dt = 1;
        lastFrame = now;

        // ---------- Aimbot (F7) : HEAD ONLY ----------
        AimPoint p = {0, 0, 0, 0};
        bool found = aimFind(p, aimHas, aimLast.dx, aimLast.dy);

        if (found) {
            if (!aimHas) {
                aimReactAt = now + (ULONGLONG)randRange(AIM_REACT_MIN, AIM_REACT_MAX);
                aimLockAt  = aimReactAt;
                g_aimSInit = false;
                g_accX = g_accY = 0.0f;
            }
            aimLast = p;
            aimHas = true;
            aimLostAt = now;

            if (!g_aimSInit) {
                g_aimSx = (float)p.dx;
                g_aimSy = (float)p.dy;
                g_aimSInit = true;
            } else {
                g_aimSx += ((float)p.dx - g_aimSx) * AIM_TGT_ALPHA;
                g_aimSy += ((float)p.dy - g_aimSy) * AIM_TGT_ALPHA;
            }
        } else if (aimHas && (now - aimLostAt) > AIM_LOST_MS) {
            aimHas = false;
            g_aimSInit = false;
            g_accX = g_accY = 0.0f;
        }

        if (aimHas && now >= aimReactAt && g_aimSInit) {
            float ramp = 0.0f;
            if (now > aimLockAt) {
                ramp = (float)(now - aimLockAt) / (float)AIM_RAMP_MS;
                if (ramp > 1.0f) ramp = 1.0f;
            }

            float adx = g_aimSx;
            float ady = g_aimSy;
            if (adx * adx + ady * ady > AIM_DEADZONE * AIM_DEADZONE)
                aimMove(adx, ady, (float)dt, ramp);
            else {
                g_accX *= 0.75f;
                g_accY *= 0.75f;
            }
        }

        if (now - lastAimDbg >= 500) {
            lastAimDbg = now;
            if (aimHas)
                printf("[AIM] head dx=%d dy=%d px=%d h=%d\n",
                       aimLast.dx, aimLast.dy, aimLast.pixels, aimLast.height);
            else
                printf("[AIM] ON - no target in FOV %dpx\n", AIM_FOV);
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
