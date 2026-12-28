// mw_head.cpp — MW-Head C++ | رأس فقط، بدون طلق تلقائي
// Build (MSVC):  cl /nologo /O2 /EHsc /std:c++17 /utf-8 mw_head.cpp /link user32.lib gdi32.lib winmm.lib
// Build (MinGW): g++ -O2 -std=c++17 -static mw_head.cpp -o mw_head.exe -luser32 -lgdi32 -lwinmm
// Required: interception.dll (x64) next to the exe + Enemy Highlight Color = purple + Windowed Fullscreen

#define _WIN32_WINNT 0x0601
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cwchar>
#include <string>
#include <vector>
#include <random>
#include <chrono>
#include <thread>
#include <algorithm>

// ============================ الإعدادات ============================
static const std::string ENEMY_COLOR = "purple";  // purple | yellow | red
static const int    FOV           = 110;   // نصف قطر البحث حول الكروس هير (بكسل)
static const double DEADZONE      = 0.8;   // أقل من كذا بكسل ما يتحرك
static const double JITTER        = 0.22;  // رجفة بشرية خفيفة (0 = أنعم)
static const double SKIP_PROB     = 0.015; // احتمال يتخطى فريم
static const double MAX_SPEED     = 2200.0;// أقصى سرعة (بكسل/ثانية)
static const double HEAD_BAND     = 0.24;  // أعلى نسبة من الجسم لحساب منتصف الرأس
static const double HEAD_Y_FRAC   = 0.08;  // موقع الرأس من أعلى الكتلة
static const int    MIN_PIXELS    = 8;     // أقل بكسل للون العدو
static const int    COL_GAP       = 6;     // فجوة الأعمدة اللي تفصل عدو عن عدو
static const double STICKY_BONUS  = 14.0;  // أفضلية لآخر هدف
static const bool   ONLY_VALORANT = true;  // يشتغل بس لما VALORANT بالمقدمة
static const bool   AIM_ON_START  = true;
static const bool   DEBUG_MODE    = false; // True = يطبع حالة الهدف كل نص ثانية
static const int    LOOP_HZ       = 250;
static const int    INTERCEPTION_MOUSE_DEVICE = 11; // INTERCEPTION_MOUSE(0)

struct Preset { const char* name; double smooth; double gain; };
static const Preset PRESETS[] = {
    { "ناعم / Legit", 0.075, 0.80 },
    { "متوازن",       0.045, 0.95 },
    { "سريع / Flick", 0.028, 1.10 },
};
static const int PRESET_COUNT = (int)(sizeof(PRESETS) / sizeof(PRESETS[0]));

static int g_colorMode = 0;

static inline bool enemyPixel(const uint8_t* p) {
    const int b = p[0], g = p[1], r = p[2];
    if (g_colorMode == 0) // purple
        return r >= 135 && b >= 140 && g <= 160 && (r - g) >= 40 && (b - g) >= 45;
    if (g_colorMode == 1) // yellow
        return r >= 170 && g >= 140 && b <= 130 && (r - b) >= 60 &&
               (g - b) >= 45 && (r - g) >= -85 && (r - g) <= 85;
    // red
    return r >= 165 && g <= 115 && b <= 115 && (r - g) >= 70 && (r - b) >= 70;
}

// ====================== Interception mouse stroke ======================
struct MouseStroke {
    uint16_t state;
    uint16_t flags;
    int16_t  rolling;
    int32_t  x;
    int32_t  y;
    uint32_t information;
};
static_assert(sizeof(MouseStroke) == 20, "MouseStroke ABI mismatch");

class Mover {
    using fn_create  = void* (*)();
    using fn_destroy = void (*)(void*);
    using fn_send    = int (*)(void*, int, const void*, unsigned int);

    HMODULE dll_ = nullptr;
    void* ctx_ = nullptr;
    fn_destroy destroy_ = nullptr;
    fn_send send_ = nullptr;
    bool interception_ok_ = false;

public:
    bool init() {
        wchar_t exePath[MAX_PATH];
        DWORD n = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring dir;
        if (n > 0 && n < MAX_PATH) {
            dir.assign(exePath, n);
            size_t pos = dir.find_last_of(L"\\/");
            if (pos != std::wstring::npos) dir.resize(pos);
        }
        HMODULE h = nullptr;
        if (!dir.empty()) h = LoadLibraryW((dir + L"\\interception.dll").c_str());
        if (!h) h = LoadLibraryW(L"interception.dll");
        if (!h) return false;

        auto createFn  = (fn_create) GetProcAddress(h, "interception_create_context");
        auto destroyFn = (fn_destroy)GetProcAddress(h, "interception_destroy_context");
        auto sendFn    = (fn_send)   GetProcAddress(h, "interception_send");
        if (!createFn || !destroyFn || !sendFn) { FreeLibrary(h); return false; }

        void* ctx = createFn();
        if (!ctx) { FreeLibrary(h); return false; }

        dll_ = h;
        ctx_ = ctx;
        destroy_ = destroyFn;
        send_ = sendFn;
        interception_ok_ = true;
        return true;
    }

    bool interceptionOk() const { return interception_ok_; }

    void move(int dx, int dy) {
        if (!dx && !dy) return;
        if (interception_ok_) {
            MouseStroke s{};
            s.x = dx;
            s.y = dy;
            send_(ctx_, INTERCEPTION_MOUSE_DEVICE, &s, 1);
        } else {
            INPUT in{};
            in.type = INPUT_MOUSE;
            in.mi.dx = dx;
            in.mi.dy = dy;
            in.mi.dwFlags = MOUSEMOVE;
            SendInput(1, &in, sizeof(in));
        }
    }

    void close() {
        if (destroy_ && ctx_) { destroy_(ctx_); ctx_ = nullptr; }
        if (dll_) { FreeLibrary(dll_); dll_ = nullptr; }
        interception_ok_ = false;
    }
};

// ============================ Foreground check ============================
static bool foregroundIsValorant() {
    HWND hwnd = GetForegroundWindow();
    if (!hwnd) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return false;

    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return false;

    wchar_t buf[520];
    DWORD size = 520;
    BOOL ok = QueryFullProcessImageNameW(proc, 0, buf, &size);
    CloseHandle(proc);
    if (!ok) return false;

    for (DWORD i = 0; i < size; ++i) {
        if (buf[i] >= L'a' && buf[i] <= L'z') buf[i] = (wchar_t)(buf[i] - 32);
    }
    return std::wcsstr(buf, L"VALORANT") != nullptr;
}

// ============================ Screen capture ============================
struct ScreenGrab {
    int w = 0, h = 0, x0 = 0, y0 = 0;
    HDC screenDc = nullptr, memDc = nullptr;
    HBITMAP bmp = nullptr, oldBmp = nullptr;
    uint8_t* bits = nullptr;

    bool init(int left, int top, int width, int height) {
        x0 = left; y0 = top; w = width; h = height;
        screenDc = GetDC(nullptr);
        if (!screenDc) return false;
        memDc = CreateCompatibleDC(screenDc);
        if (!memDc) return false;

        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h; // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;

        void* pixels = nullptr;
        bmp = CreateDIBSection(memDc, &bi, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (!bmp) return false;
        oldBmp = (HBITMAP)SelectObject(memDc, bmp);
        bits = (uint8_t*)pixels;
        return true;
    }

    bool grab() {
        return BitBlt(memDc, 0, 0, w, h, screenDc, x0, y0, SRCCOPY) != 0;
    }

    void release() {
        if (oldBmp && memDc) { SelectObject(memDc, oldBmp); oldBmp = nullptr; }
        if (bmp) { DeleteObject(bmp); bmp = nullptr; }
        if (memDc) { DeleteDC(memDc); memDc = nullptr; }
        if (screenDc) { ReleaseDC(nullptr, screenDc); screenDc = nullptr; }
    }

    ~ScreenGrab() { release(); }
};

// ============================ Target solver ============================
struct Target { double x = 0.0, y = 0.0; };

class AimSolver {
public:
    AimSolver(int w, int h)
        : w_(w), h_(h), mask_((size_t)w * (size_t)h, 0),
          colMin_(w), colMax_(w), colCnt_(w) {}

    bool find(const uint8_t* px, double cx, double cy,
              bool hasLast, const Target& last, Target& out) {
        for (int x = 0; x < w_; ++x) {
            colMin_[x] = h_;
            colMax_[x] = -1;
            colCnt_[x] = 0;
        }

        for (int y = 0; y < h_; ++y) {
            const uint8_t* row = px + (size_t)y * (size_t)w_ * 4;
            uint8_t* mrow = &mask_[(size_t)y * (size_t)w_];
            for (int x = 0; x < w_; ++x) {
                const bool e = enemyPixel(row + (size_t)x * 4);
                mrow[x] = e ? 1 : 0;
                if (e) {
                    if (y < colMin_[x]) colMin_[x] = y;
                    if (y > colMax_[x]) colMax_[x] = y;
                    ++colCnt_[x];
                }
            }
        }

        bool found = false;
        double bestScore = 1e18;

        int x = 0;
        while (x < w_) {
            while (x < w_ && colCnt_[x] == 0) ++x;
            if (x >= w_) break;

            int segStart = x, segEnd = x, cur = x;
            for (;;) {
                int next = cur + 1;
                while (next < w_ && colCnt_[next] == 0) ++next;
                if (next < w_ && (next - cur) <= COL_GAP) {
                    cur = next;
                    segEnd = next;
                } else {
                    break;
                }
            }
            x = cur + 1;

            int y0 = h_, y1 = -1, total = 0;
            for (int c = segStart; c <= segEnd; ++c) {
                if (colCnt_[c] == 0) continue;
                if (colMin_[c] < y0) y0 = colMin_[c];
                if (colMax_[c] > y1) y1 = colMax_[c];
                total += colCnt_[c];
            }
            if (total < MIN_PIXELS || y0 <= 1) continue;

            const int bh = std::max(2, (int)std::lround((double)(y1 - y0 + 1) * HEAD_BAND));
            const int yEnd = std::min(h_, y0 + bh);

            long long sumX = 0;
            int cnt = 0;
            for (int r = y0; r < yEnd; ++r) {
                const uint8_t* mrow = &mask_[(size_t)r * (size_t)w_];
                for (int c = segStart; c <= segEnd; ++c) {
                    if (mrow[c]) {
                        sumX += c;
                        ++cnt;
                    }
                }
            }
            if (cnt == 0) continue;

            const double hx = (double)sumX / (double)cnt;
            const double hy = (double)y0 +
                std::max(1.0, (double)(y1 - y0 + 1) * HEAD_Y_FRAC);
            const double dist = std::hypot(hx - cx, hy - cy);
            if (dist > FOV) continue;

            double score = dist;
            if (hasLast && std::fabs(hx - last.x) < 22.0 &&
                std::fabs(hy - last.y) < 32.0)
                score -= STICKY_BONUS;

            if (score < bestScore) {
                bestScore = score;
                out.x = hx;
                out.y = hy;
                found = true;
            }
        }
        return found;
    }

private:
    int w_, h_;
    std::vector<uint8_t> mask_;
    std::vector<int> colMin_, colMax_, colCnt_;
};

// ================================ main ================================
int main() {
    SetConsoleOutputCP(CP_UTF8);
    SetProcessDPIAware();
    timeBeginPeriod(1);

    if (ENEMY_COLOR == "yellow") g_colorMode = 1;
    else if (ENEMY_COLOR == "red") g_colorMode = 2;
    else g_colorMode = 0;

    Mover mover;
    const bool driverOk = mover.init();

    std::printf("==========================================================\n");
    std::printf(" MW-Head C++ | رأس فقط | بدون طلق تلقائي\n");
    if (driverOk) std::printf(" Input backend: Interception driver (kernel) OK\n");
    else          std::printf(" Input backend: SendInput (WinAPI)\n");
    std::printf(" Color: %s | FOV: %d px | Loop: %d Hz\n",
                ENEMY_COLOR.c_str(), FOV, LOOP_HZ);
    std::printf(" F7: تشغيل/إيقاف | F8: النمط | F9: خروج\n");
    std::printf(" Enemy Highlight Color = %s + Windowed Fullscreen\n",
                ENEMY_COLOR.c_str());
    std::printf("==========================================================\n");

    const int W = FOV * 2;
    const int H = FOV * 2;
    const int sw = GetSystemMetrics(SM_CXSCREEN);
    const int sh = GetSystemMetrics(SM_CYSCREEN);

    ScreenGrab grab;
    if (!grab.init(sw / 2 - FOV, sh / 2 - FOV, W, H)) {
        std::printf("فشل إنشاء كابتشر الشاشة\n");
        mover.close();
        timeEndPeriod(1);
        return 1;
    }

    AimSolver solver(W, H);

    std::mt19937_64 rng(std::random_device{}());
    std::uniform_real_distribution<double> uni01(0.0, 1.0);
    std::uniform_real_distribution<double> uniMod(0.88, 1.12);
    std::uniform_real_distribution<double> uniModTime(0.12, 0.30);
    std::normal_distribution<double> gauss(0.0, JITTER > 0.0 ? JITTER : 1.0);

    using Clock = std::chrono::steady_clock;
    auto nowSec = []() {
        return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
    };

    bool aimOn = AIM_ON_START;
    int presetIdx = 1;
    double accX = 0.0, accY = 0.0;
    Target last{};
    bool hasLast = false;
    double nextMod = 0.0, nextFg = 0.0, nextDbg = 0.0;
    double modNow = 1.0;
    bool fgOk = true;
    bool prevF7 = false, prevF8 = false, prevF9 = false;
    const double period = 1.0 / LOOP_HZ;
    double tLast = nowSec();

    std::printf("جاهز — AIM %s\n", aimOn ? "ON" : "OFF");

    for (;;) {
        const double tNow = nowSec();
        double dt = tNow - tLast;
        tLast = tNow;
        if (dt <= 0.0005) dt = period;

        const bool f7 = (GetAsyncKeyState(VK_F7) & 0x8000) != 0;
        const bool f8 = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
        const bool f9 = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;

        if (f9 && !prevF9) break;

        if (f7 && !prevF7) {
            aimOn = !aimOn;
            accX = accY = 0.0;
            hasLast = false;
            std::printf("AIM: %s\n", aimOn ? "ON" : "OFF");
        }
        if (f8 && !prevF8) {
            presetIdx = (presetIdx + 1) % PRESET_COUNT;
            std::printf("النمط: %s\n", PRESETS[presetIdx].name);
        }
        prevF7 = f7; prevF8 = f8; prevF9 = f9;

        if (ONLY_VALORANT) {
            if (tNow >= nextFg) {
                fgOk = foregroundIsValorant();
                nextFg = tNow + 0.20;
            }
        } else {
            fgOk = true;
        }

        if (aimOn && fgOk) {
            if (grab.grab()) {
                Target tgt{};
                if (solver.find(grab.bits, (double)FOV, (double)FOV,
                                hasLast, last, tgt)) {
                    last = tgt;
                    hasLast = true;

                    const double dx = tgt.x - FOV;
                    const double dy = tgt.y - FOV;
                    const double d = std::hypot(dx, dy);

                    if (d >= DEADZONE && uni01(rng) >= SKIP_PROB) {
                        if (tNow >= nextMod) {
                            modNow = uniMod(rng);
                            nextMod = tNow + uniModTime(rng);
                        }
                        const Preset& pr = PRESETS[presetIdx];
                        const double alpha =
                            1.0 - std::exp(-std::min(dt, 0.02) / pr.smooth);
                        const double ease = 0.55 + 0.45 * std::min(1.0, d / 45.0);
                        const double k = alpha * ease * pr.gain * modNow;

                        double stepX = dx * k;
                        double stepY = dy * k;
                        const double len = std::hypot(stepX, stepY);
                        const double maxStep = MAX_SPEED * dt;
                        if (len > maxStep && len > 0.0) {
                            stepX *= maxStep / len;
                            stepY *= maxStep / len;
                        }
                        if (JITTER > 0.0) {
                            stepX += gauss(rng);
                            stepY += gauss(rng);
                        }

                        accX += stepX;
                        accY += stepY;
                        const int ix = (int)std::llround(accX);
                        const int iy = (int)std::llround(accY);
                        if (ix || iy) {
                            accX -= ix;
                            accY -= iy;
                            mover.move(ix, iy);
                        }
                    } else if (d < DEADZONE) {
                        accX *= 0.5;
                        accY *= 0.5;
                    }

                    if (DEBUG_MODE && tNow >= nextDbg) {
                        std::printf("target x=%.1f y=%.1f dist=%.1f\n",
                                    tgt.x, tgt.y, d);
                        nextDbg = tNow + 0.5;
                    }
                } else {
                    hasLast = false;
                    accX *= 0.3;
                    accY *= 0.3;
                }
            }
        } else {
            hasLast = false;
        }

        const double spent = nowSec() - tNow;
        if (spent < period) {
            std::this_thread::sleep_for(
                std::chrono::duration<double>(period - spent));
        }
    }

    mover.close();
    grab.release();
    timeEndPeriod(1);
    std::printf("\nتم الإغلاق.\n");
    return 0;
}
