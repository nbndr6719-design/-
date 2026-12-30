// ============================================================================
//  Valorant TriggerBot + Neck Aimbot (calm glide) + SHERIFF Recoil
//  File name: triggerbot.cpp
//  Keys:
//    F7  = Aimbot ON / OFF   (neck lock, smooth, dips below aim on each shot)
//    F8  = Triggerbot ON / OFF
//    F9  = Sample colors at crosshair (calibration)
//    F10 = Quit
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
#define COLOR_TOLERANCE  65    // max difference per channel (0-255)

// ---- Triggerbot (same pixel reading as your original file) ----
#define SCAN_RADIUS      8     // 17x17 box around the crosshair
#define MIN_PIXELS       2
#define REACTION_MIN     15
#define REACTION_MAX     30
#define SHOT_HOLD        30
#define SHOT_COOLDOWN    250   // SHERIFF fire interval (ms) = 4 shots/sec

// ---- Aimbot (true neck + calm glide) ----
#define AIM_FOV          200   // 401x401 scan around crosshair
#define AIM_MIN_PIX      6
#define AIM_BRIDGE       3
#define AIM_STICK_RADIUS 70
#define AIM_LOST_MS      150

// Neck finder: narrowest silhouette row under the head
#define AIM_NECK_ZONE_TOP  12
#define AIM_NECK_ZONE_BOT  33
#define AIM_NECK_NUDGE     1

// Fallback for tiny bodies
#define AIM_HEAD_PCT     30
#define AIM_HEAD_INSET   50

// Target smoothing (kills frame-to-frame shake)
#define AIM_TGT_ALPHA    0.28f

// Human glide (no hard snap)
#define AIM_SMOOTH_NEAR  0.28f
#define AIM_SMOOTH_FAR   0.50f
#define AIM_SPEED_NEAR   750.0f
#define AIM_SPEED_FAR    1700.0f
#define AIM_SPEED_FINE   320.0f
#define AIM_FINE_DIST    10
#define AIM_FAR_DIST     70
#define AIM_MAX_STEP     24
#define AIM_RAMP_MS      150
#define AIM_DEADZONE     2.0f

// Slow hand noise (every 220-380 ms only)
#define AIM_NOISE_MIN_MS 220
#define AIM_NOISE_MAX_MS 380
#define AIM_NOISE_PX     1

#define AIM_REACT_MIN    7
#define AIM_REACT_MAX    18

// ---- Recoil tuned for SHERIFF (semi-auto, heavy vertical kick) ----
#define RECOIL_STEP      10    // px kept below the neck per shot
#define RECOIL_MAX       40    // max accumulated dip
#define RECOIL_KICK      8     // instant downward kick on each shot
#define RECOIL_HOLD      130   // ms to keep the dip after the last shot
#define RECOIL_DECAY     0.10f // px per ms -> back on neck before next shot

#define OFFSET_X         0
#define OFFSET_Y         0

#define KEY_AIM_TOGGLE   VK_F7
#define KEY_TOGGLE       VK_F8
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

static const int AIM_SCAN_SIZE = AIM_FOV * 2 + 1;   // 401

// -------------------- Interception API (loaded at runtime) ------------------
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
        printf("       Copy interception.dll from Interception\\library\\x64\\ next to triggerbot.exe\n");
        return false;
    }
    ic_create_context  = reinterpret_cast<PFN_create_context>(GetProcAddress(dll, "interception_create_context"));
    ic_destroy_context = reinterpret_cast<PFN_destroy_context>(GetProcAddress(dll, "interception_destroy_context"));
    ic_send            = reinterpret_cast<PFN_send>(GetProcAddress(dll, "interception_send"));
    ic_get_hardware_id = reinterpret_cast<PFN_get_hardware_id>(GetProcAddress(dll, "interception_get_hardware_id"));
    if (!ic_create_context || !ic_destroy_context || !ic_send || !ic_get_hardware_id) {
        printf("ERROR: interception.dll is missing expected functions (use the x64 build).\n");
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
static int                 g_shots    = 0;
static HWND                g_fgHwnd   = nullptr;
static bool                g_fgIsVal  = false;

static float               g_recoil      = 0.0f;  // downward aim pull (px)
static ULONGLONG           g_lastShotAt  = 0;

static float               g_aimSx    = 0.0f, g_aimSy = 0.0f;
static bool                g_aimSInit = false;
static float               g_accX     = 0.0f, g_accY  = 0.0f;
static int                 g_noiseX   = 0,   g_noiseY = 0;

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

static inline bool bufTarget(int ox, int oy) {
    if (ox < -AIM_FOV || ox > AIM_FOV || oy < -AIM_FOV || oy > AIM_FOV) return false;
    const unsigned char* p = (const unsigned char*)g_bits
        + ((oy + AIM_FOV) * AIM_SCAN_SIZE + (ox + AIM_FOV)) * 4;
    return isTargetPixel(p[2], p[1], p[0]);
}

static bool grabScreen(int cx, int cy) {
    if (!BitBlt(g_memDC, 0, 0, AIM_SCAN_SIZE, AIM_SCAN_SIZE, g_screenDC,
                cx - AIM_FOV, cy - AIM_FOV, SRCCOPY))
        return false;
    GdiFlush();
    return true;
}

static int countTargetPixels(void) {
    int hits = 0;
    for (int oy = -SCAN_RADIUS; oy <= SCAN_RADIUS; ++oy)
        for (int ox = -SCAN_RADIUS; ox <= SCAN_RADIUS; ++ox)
            if (bufTarget(ox, oy)) ++hits;
    return hits;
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

static void sendLeftClick(void) {
    InterceptionMouseStroke s;
    memset(&s, 0, sizeof(s));
    s.state = INTERCEPTION_MOUSE_LEFT_BUTTON_DOWN;
    ic_send(g_ctx, g_mouse, reinterpret_cast<const InterceptionStroke*>(&s), 1);
    Sleep(SHOT_HOLD);
    memset(&s, 0, sizeof(s));
    s.state = INTERCEPTION_MOUSE_LEFT_BUTTON_UP;
    ic_send(g_ctx, g_mouse, reinterpret_cast<const InterceptionStroke*>(&s), 1);
    ++g_shots;

    // Sheriff recoil: kick فوري + إزاحة تبقى تحت الرقبة
    g_recoil += (float)RECOIL_STEP;
    if (g_recoil > (float)RECOIL_MAX) g_recoil = (float)RECOIL_MAX;
    g_lastShotAt = GetTickCount64();

    sendMouseMove(0, RECOIL_KICK);
    g_aimSy -= (float)RECOIL_KICK;
}

// ===================== Aimbot (neck + calm glide) ===========================
struct AimPoint { int dx, dy, pixels; };

static bool aimFind(AimPoint& out, bool hasLast, int lastDx, int lastDy) {
    const unsigned char* base = (const unsigned char*)g_bits;
    bool haveSeed = false;
    int seedX = 0, seedY = 0;

    if (hasLast) {
        int x0 = lastDx - AIM_STICK_RADIUS; if (x0 < -AIM_FOV) x0 = -AIM_FOV;
        int x1 = lastDx + AIM_STICK_RADIUS; if (x1 >  AIM_FOV) x1 =  AIM_FOV;
        int y0 = lastDy - AIM_STICK_RADIUS; if (y0 < -AIM_FOV) y0 = -AIM_FOV;
        int y1 = lastDy + AIM_STICK_RADIUS; if (y1 >  AIM_FOV) y1 =  AIM_FOV;
        int best = 0x7fffffff;
        for (int oy = y0; oy <= y1; ++oy) {
            const unsigned char* row =
                base + ((oy + AIM_FOV) * AIM_SCAN_SIZE + AIM_FOV) * 4;
            for (int ox = x0; ox <= x1; ++ox) {
                const unsigned char* p = row + ox * 4;
                if (!isTargetPixel(p[2], p[1], p[0])) continue;
                int ddx = ox - lastDx, ddy = oy - lastDy;
                int d2 = ddx * ddx + ddy * ddy;
                if (d2 < best) { best = d2; seedX = ox; seedY = oy; haveSeed = true; }
            }
        }
    }

    if (!haveSeed) {
        const int F2 = AIM_FOV * AIM_FOV;
        int best = 0x7fffffff;
        for (int oy = -AIM_FOV; oy <= AIM_FOV; ++oy) {
            int maxx = (int)std::sqrt((double)(F2 - oy * oy));
            const unsigned char* row =
                base + ((oy + AIM_FOV) * AIM_SCAN_SIZE + AIM_FOV) * 4;
            for (int ox = -maxx; ox <= maxx; ++ox) {
                const unsigned char* p = row + ox * 4;
                if (!isTargetPixel(p[2], p[1], p[0])) continue;
                int d2 = ox * ox + oy * oy;
                if (d2 < best) { best = d2; seedX = ox; seedY = oy; haveSeed = true; }
            }
        }
    }
    if (!haveSeed) return false;

    for (int i = 0; i < AIM_SCAN_SIZE; ++i) {
        g_rowMin[i] =  0x7fffffff;
        g_rowMax[i] = -0x7fffffff;
        g_rowCnt[i] = 0;
    }

    memset(g_seen, 0, sizeof(g_seen));
    int qh = 0, qt = 0;
    int start = (seedY + AIM_FOV) * AIM_SCAN_SIZE + (seedX + AIM_FOV);
    g_seen[start] = 1;
    g_queue[qt++] = start;
    int minY = seedY, maxY = seedY;

    while (qh < qt) {
        int idx = g_queue[qh++];
        int py = idx / AIM_SCAN_SIZE - AIM_FOV;
        int px = idx % AIM_SCAN_SIZE - AIM_FOV;
        if (py < minY) minY = py;
        if (py > maxY) maxY = py;

        int rr = py + AIM_FOV;
        if (px < g_rowMin[rr]) g_rowMin[rr] = px;
        if (px > g_rowMax[rr]) g_rowMax[rr] = px;
        ++g_rowCnt[rr];

        for (int dy = -AIM_BRIDGE; dy <= AIM_BRIDGE; ++dy) {
            int ny = py + dy;
            if (ny < -AIM_FOV || ny > AIM_FOV) continue;
            for (int dx = -AIM_BRIDGE; dx <= AIM_BRIDGE; ++dx) {
                if (!dx && !dy) continue;
                int nx = px + dx;
                if (nx < -AIM_FOV || nx > AIM_FOV) continue;
                int nidx = (ny + AIM_FOV) * AIM_SCAN_SIZE + (nx + AIM_FOV);
                if (g_seen[nidx]) continue;
                const unsigned char* p = base + (size_t)nidx * 4;
                if (!isTargetPixel(p[2], p[1], p[0])) continue;
                g_seen[nidx] = 1;
                g_queue[qt++] = nidx;
            }
        }
    }

    if (qt < AIM_MIN_PIX) return false;

    int height = maxY - minY + 1;
    int tx = 0, ty = 0;
    bool gotNeck = false;

    // ---- true neck: narrowest row under the head ----
    if (height >= 26) {
        int z0 = minY + (height * AIM_NECK_ZONE_TOP) / 100;
        int z1 = minY + (height * AIM_NECK_ZONE_BOT) / 100;
        if (z1 > maxY) z1 = maxY;
        int bestW = 0x7fffffff, bestRow = -1;
        for (int y = z0; y <= z1; ++y) {
            int rr = y + AIM_FOV;
            if (rr < 0 || rr >= AIM_SCAN_SIZE) continue;
            if (g_rowCnt[rr] < 2) continue;
            int w = g_rowMax[rr] - g_rowMin[rr];
            if (w < bestW) { bestW = w; bestRow = rr; }
        }
        if (bestRow >= 0) {
            tx = (g_rowMin[bestRow] + g_rowMax[bestRow]) / 2;
            ty = (bestRow - AIM_FOV) + AIM_NECK_NUDGE;
            gotNeck = true;
        }
    }

    // ---- fallback: top band centroid + inset ----
    if (!gotNeck) {
        int band = (height * AIM_HEAD_PCT) / 100;
        if (band < 3) band = 3;
        int topLimit = minY + band - 1;
        if (topLimit > maxY) topLimit = maxY;
        long hx = 0, hy = 0;
        int hn = 0;
        for (int i = 0; i < qt; ++i) {
            int idx = g_queue[i];
            int py = idx / AIM_SCAN_SIZE - AIM_FOV;
            if (py > topLimit) continue;
            hx += (idx % AIM_SCAN_SIZE) - AIM_FOV;
            hy += py;
            ++hn;
        }
        if (hn < AIM_MIN_PIX) {
            hx = hy = 0; hn = 0;
            for (int i = 0; i < qt; ++i) {
                int idx = g_queue[i];
                hx += (idx % AIM_SCAN_SIZE) - AIM_FOV;
                hy += idx / AIM_SCAN_SIZE - AIM_FOV;
                ++hn;
            }
        } else {
            int inset = (band * AIM_HEAD_INSET) / 100;
            hy += (long)hn * inset;
        }
        tx = (int)(hx / hn);
        ty = (int)(hy / hn);
    }

    out.dx = tx;
    out.dy = ty;
    out.pixels = qt;
    return true;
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
    printf("  Valorant TriggerBot + Neck Aimbot (calm) + SHERIFF Recoil\n");
    printf("=====================================================\n");

    if (!loadInterception()) { timeEndPeriod(1); return 1; }

    g_ctx = ic_create_context();
    if (!g_ctx) {
        printf("ERROR: interception_create_context() failed.\n");
        printf("  1) Install driver as admin then reboot.\n");
        printf("  2) Start triggerbot.exe as administrator.\n");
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
    printf("Triggerbot   : F8 | 17x17 | need %d px | reaction %d-%d ms | cooldown %d ms (Sheriff)\n",
           MIN_PIXELS, REACTION_MIN, REACTION_MAX, SHOT_COOLDOWN);
    printf("Aimbot       : F7 | NECK %d-%d%% | bridge %d | smooth %.2f/%.2f | speed %.0f/%.0f | ramp %d ms | noise %d-%d ms\n",
           AIM_NECK_ZONE_TOP, AIM_NECK_ZONE_BOT, AIM_BRIDGE,
           AIM_SMOOTH_NEAR, AIM_SMOOTH_FAR, AIM_SPEED_NEAR, AIM_SPEED_FAR,
           AIM_RAMP_MS, AIM_NOISE_MIN_MS, AIM_NOISE_MAX_MS);
    printf("Recoil drop  : %d px/shot (+%d kick) | max %d px | hold %d ms | decay %.2f px/ms\n",
           RECOIL_STEP, RECOIL_KICK, RECOIL_MAX, RECOIL_HOLD, RECOIL_DECAY);
    printf("Sample color : F9 | Quit : F10\n");
    printf("Status       : OFF\n\n");
    SetConsoleTitleA("Valorant Trigger+Aim [Sheriff Recoil] - OFF");

    bool trigOn = false;
    bool aimOn  = false;
    bool trigArmed = false;
    ULONGLONG trigReadyAt = 0;
    ULONGLONG nextShotAt = 0;

    bool aimHas = false;
    AimPoint aimLast = {0, 0, 0};
    ULONGLONG aimReactAt = 0;
    ULONGLONG aimLockAt = 0;
    ULONGLONG aimLostAt = 0;
    ULONGLONG lastAimDbg = 0;
    ULONGLONG noiseAt = 0;
    ULONGLONG lastFrame = GetTickCount64();

    for (;;) {
        if (keyTapped(KEY_QUIT)) break;

        if (keyTapped(KEY_TOGGLE)) {
            trigOn = !trigOn;
            trigArmed = false;
            printf("Trigger: %s\n", trigOn ? "ON" : "OFF");
            SetConsoleTitleA((trigOn || aimOn) ? "Valorant Trigger+Aim [Sheriff Recoil] - ON"
                                               : "Valorant Trigger+Aim [Sheriff Recoil] - OFF");
        }

        if (keyTapped(KEY_AIM_TOGGLE)) {
            aimOn = !aimOn;
            aimHas = false;
            g_aimSInit = false;
            g_accX = g_accY = 0.0f;
            g_noiseX = g_noiseY = 0;
            noiseAt = 0;
            printf("Aimbot : %s\n", aimOn ? "ON" : "OFF");
            SetConsoleTitleA((trigOn || aimOn) ? "Valorant Trigger+Aim [Sheriff Recoil] - ON"
                                               : "Valorant Trigger+Aim [Sheriff Recoil] - OFF");
        }

        if (keyTapped(KEY_SAMPLE)) sampleColors();

        if ((!trigOn && !aimOn) || !isValorantForeground()) {
            trigArmed = false;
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

        // recoil recovery when not shooting (Sheriff: back on neck by ~230ms)
        if (g_recoil > 0.0f && (now - g_lastShotAt) > RECOIL_HOLD) {
            g_recoil -= RECOIL_DECAY * (float)dt;
            if (g_recoil < 0.0f) g_recoil = 0.0f;
        }

        bool userFiring = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;

        // ---------- Triggerbot (F8) ----------
        if (trigOn && !userFiring && now >= nextShotAt) {
            int hits = countTargetPixels();
            if (hits >= MIN_PIXELS) {
                if (!trigArmed) {
                    trigArmed = true;
                    trigReadyAt = now + (ULONGLONG)randRange(REACTION_MIN, REACTION_MAX);
                }
                if (now >= trigReadyAt) {
                    sendLeftClick();     // Sheriff: kick 8 + dip 10 تحت الرقبة
                    nextShotAt = GetTickCount64() + SHOT_COOLDOWN;
                    trigArmed = false;
                }
            } else {
                trigArmed = false;
            }
        }

        // ---------- Aimbot (F7) ----------
        if (aimOn) {
            AimPoint p = {0, 0, 0};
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

            if (now >= noiseAt) {
                g_noiseX = randRange(-AIM_NOISE_PX, AIM_NOISE_PX);
                g_noiseY = randRange(-AIM_NOISE_PX, AIM_NOISE_PX);
                noiseAt = now + (ULONGLONG)randRange(AIM_NOISE_MIN_MS, AIM_NOISE_MAX_MS);
            }

            if (aimHas && now >= aimReactAt && g_aimSInit) {
                float ramp = 0.0f;
                if (now > aimLockAt) {
                    ramp = (float)(now - aimLockAt) / (float)AIM_RAMP_MS;
                    if (ramp > 1.0f) ramp = 1.0f;
                }

                float adx = g_aimSx + (float)g_noiseX;
                float ady = g_aimSy + (float)g_noiseY + g_recoil;   // Sheriff recoil dip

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
                    printf("[AIM] lock dx=%d dy=%d px=%d sx=%.0f sy=%.0f rec=%.0f\n",
                           aimLast.dx, aimLast.dy, aimLast.pixels, g_aimSx, g_aimSy, g_recoil);
                else
                    printf("[AIM] ON - no target in FOV %dpx\n", AIM_FOV);
            }
        } else {
            aimHas = false;
            g_aimSInit = false;
        }

        Sleep(1);
    }

    if (g_memDC) { SelectObject(g_memDC, g_oldBmp); DeleteDC(g_memDC); }
    if (g_dib) DeleteObject(g_dib);
    if (g_screenDC) ReleaseDC(nullptr, g_screenDC);
    if (g_ctx) ic_destroy_context(g_ctx);
    timeEndPeriod(1);
    printf("Exit. Shots fired: %d\n", g_shots);
    return 0;
}
