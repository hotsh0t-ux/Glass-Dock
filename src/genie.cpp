// The window is photographed once, then drawn bent into its dock icon on a click-through
// layered window (CPU only, like the rest of the dock). Based on the idea of src/genie.rs
// in Lumra; see genie_warp.h and THIRD-PARTY.txt.
//
// Everything happens on a thread of its own. Photographing a window waits for the program that
// owns it, and that must never hold up the dock; drawing here also follows the screen's refresh.
//
// A window minimised with its own button is gone before anyone is told. So it is photographed
// when the pointer comes near its buttons, and over the minimise button the picture already
// waits right behind the window, which then uncovers it by disappearing.
#include "genie.h"
#include "genie_warp.h"
#include "gfx.h"
#include "anim.h"
#include <atomic>
#include <map>

namespace {

constexpr float kMs = 380;                       // one way
constexpr float kFadeFrom = 0.86f;               // fades out over the last bit, inside the icon
constexpr size_t kKeptBytes = 80u * 1024 * 1024; // pictures held for restoring
constexpr ULONGLONG kHeldUp = 300;               // a capture taking longer than this is given up
constexpr UINT WM_GENIE = WM_APP, WM_GENIE_QUIT = WM_APP + 1, WM_GENIE_SWITCH = WM_APP + 2;
constexpr UINT_PTR kTrimTimer = 1, kWatchTimer = 2;
constexpr UINT kWatchEvery = 40, kWatchClosely = 10;  // closely while on the button
constexpr ULONGLONG kRefreshEvery = 400;         // a picture waiting for a click is renewed this often

struct Command {
    bool restore;
    HWND window, above;
    RECT icon;
    unsigned number;
};

struct Snapshot {
    GeniePicture picture;
    RECT from{};
    WINDOWPLACEMENT place{};
    DWORD pid = 0;
    ULONGLONG used = 0;
};

enum class Phase { Idle, Ready, Moving, Landed };

// Shared with the dock's thread.
HANDLE g_thread = nullptr;
std::atomic<HWND> g_dock{nullptr};
std::atomic<HWND> g_overlay{nullptr};
std::atomic<ULONGLONG> g_busySince{0};
std::atomic<unsigned> g_number{0};
std::atomic<bool> g_enabled{true};  // the dock's own switch

// Owned by the effect's thread. Never freed: if a program holds that thread up while the dock
// quits, it may still be using them.
struct State {
    std::map<HWND, Snapshot> shots;
    Surface surface;
    std::vector<uint32_t> line[4];
    RECT area{}, icon{};
    HWND window = nullptr, front = nullptr;
    Phase phase = Phase::Idle;
    bool back = false;
    float p = 0;
    GenieBox drawn{};
    LONGLONG last = 0;
    ULONGLONG since = 0, up = 0;
    bool quit = false;
    // Waiting near a window's buttons.
    POINT cursor{};
    HWND refused = nullptr;  // could not be photographed; not tried again until the pointer leaves
    ULONGLONG taken = 0;
    bool over = false;       // on the minimise button itself
    bool raised = false;     // and the button is held down
};
State& g = *new State;

GenieRect ToGenie(const RECT& r) {
    return {static_cast<float>(r.left), static_cast<float>(r.top), static_cast<float>(r.right), static_cast<float>(r.bottom)};
}

bool Wanted() {
    if (!g_enabled) return false;
    ANIMATIONINFO info{sizeof(info), 0};
    SystemParametersInfoW(SPI_GETANIMATION, sizeof(info), &info, 0);
    return info.iMinAnimate != 0;  // Windows' own "animate windows" switch
}

// Windows' own minimise animation, off while ours runs.
void Still(HWND h, BOOL on) { DwmSetWindowAttribute(h, DWMWA_TRANSITIONS_FORCEDISABLED, &on, sizeof(on)); }

void Focus(HWND h) { if (!SetForegroundWindow(h)) SwitchToThisWindow(h, TRUE); }
// SwitchToThisWindow also restores, and restoring twice would shrink a maximised window.
void Restore(HWND h) {
    if (SetForegroundWindow(h)) ShowWindowAsync(h, SW_RESTORE);
    else SwitchToThisWindow(h, TRUE);
}

WINDOWPLACEMENT PlaceOf(HWND h) {
    WINDOWPLACEMENT p{};
    p.length = sizeof(p);
    GetWindowPlacement(h, &p);
    return p;
}

float ScreenScale(HWND h) {
    using DpiFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static const DpiFn monitorDpi = reinterpret_cast<DpiFn>(reinterpret_cast<void*>(
        GetProcAddress(LoadLibraryW(L"shcore.dll"), "GetDpiForMonitor")));
    UINT x = 0, y = 0;
    if (!monitorDpi || FAILED(monitorDpi(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), 0, &x, &y)) || !x) return 1;
    return x / 96.f;
}

// How much smaller or larger the program draws than the window appears. Programs that do not
// know about display scaling are enlarged by Windows, but photographed at their own size.
float OwnScale(HWND h) { return DpiScaleFor(h) / ScreenScale(h); }

RECT FrameOf(HWND h) {
    RECT r{};
    if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r)))) GetWindowRect(h, &r);
    return r;
}

bool Capture(HWND h, Snapshot& shot) {
    // A program that is busy would keep PrintWindow waiting until it is done.
    DWORD_PTR answer = 0;
    if (IsHungAppWindow(h) || !SendMessageTimeoutW(h, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 80, &answer)) return false;
    RECT outer{}, inner{};
    if (!GetWindowRect(h, &outer)) return false;
    if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &inner, sizeof(inner)))) inner = outer;
    if (!IntersectRect(&inner, &inner, &outer)) return false;  // drop the invisible border
    const float k = OwnScale(h);
    auto own = [k](LONG v) { return static_cast<int>(std::lround(v * k)); };
    const int ow = own(outer.right - outer.left), oh = own(outer.bottom - outer.top);
    const int left = own(inner.left - outer.left), top = own(inner.top - outer.top);
    const int w = std::min(own(inner.right - inner.left), ow - left);
    const int height = std::min(own(inner.bottom - inner.top), oh - top);
    Surface full;
    if (w < 1 || height < 1 || !full.Resize(ow, oh)) return false;
    if (!PrintWindow(h, full.Dc(), 2 /* PW_RENDERFULLCONTENT */)) return false;
    GdiFlush();
    std::vector<uint32_t> px(static_cast<size_t>(w) * height);
    uint32_t anything = 0;
    for (int y = 0; y < height; ++y) {
        const uint32_t* in = full.Pixels() + static_cast<size_t>(y + top) * ow + left;
        uint32_t* out = &px[static_cast<size_t>(y) * w];
        for (int x = 0; x < w; ++x) {
            anything |= in[x];
            out[x] = in[x] | 0xff000000u;
        }
    }
    if (!(anything & 0x00ffffff)) return false;  // all black: this program does not let itself be copied
    // Round the corners as Windows 11 does, except for maximised windows.
    const float radius = IsZoomed(h) ? 0.f : 8 * DpiScaleFor(h);
    const int n = static_cast<int>(std::ceil(radius));
    if (2 * n < w && 2 * n < height)
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                const float away = std::hypot(radius - x - 0.5f, radius - y - 0.5f);
                const auto a = static_cast<uint32_t>(std::max(0.f, std::min(1.f, radius - away + 0.5f)) * 256);
                for (int cy : {y, height - 1 - y})
                    for (int cx : {x, w - 1 - x}) {
                        uint32_t& c = px[static_cast<size_t>(cy) * w + cx];
                        c = GenieFade(c, a);
                    }
            }
    shot.picture.Build(w, height, std::move(px));
    shot.from = inner;
    shot.place = PlaceOf(h);
    GetWindowThreadProcessId(h, &shot.pid);
    shot.used = GetTickCount64();
    return true;
}

// The picture still shows the window where it will come back.
bool StillTrue(HWND h, const Snapshot& shot) {
    const WINDOWPLACEMENT now = PlaceOf(h);
    const bool wasMax = shot.place.showCmd == SW_SHOWMAXIMIZED, willMax = (now.flags & WPF_RESTORETOMAXIMIZED) != 0;
    return wasMax == willMax && EqualRect(&now.rcNormalPosition, &shot.place.rcNormalPosition) &&
           MonitorFromRect(&shot.from, MONITOR_DEFAULTTONULL);
}

// Forget windows that are gone, and the oldest beyond the limit.
void Trim() {
    size_t bytes = 0;
    for (auto it = g.shots.begin(); it != g.shots.end();) {
        DWORD pid = 0;
        GetWindowThreadProcessId(it->first, &pid);
        if (pid != it->second.pid) { it = g.shots.erase(it); continue; }
        bytes += it->second.picture.Bytes();
        ++it;
    }
    while (bytes > kKeptBytes && g.shots.size() > 1) {
        auto oldest = g.shots.begin();
        for (auto it = g.shots.begin(); it != g.shots.end(); ++it)
            if (it->second.used < oldest->second.used) oldest = it;
        bytes -= oldest->second.picture.Bytes();
        g.shots.erase(oldest);
    }
    if (g.shots.empty()) KillTimer(g_overlay, kTrimTimer);
    else SetTimer(g_overlay, kTrimTimer, 5000, nullptr);
}

struct Band { const Snapshot* shot; const GenieShape* shape; int from, to; std::vector<uint32_t>* line; };

void DrawBand(const Band& b) {
    GenieDraw(b.shot->picture, *b.shape, g.surface.Pixels(), g.surface.Width(), g.surface.Height(),
              static_cast<float>(g.area.left), static_cast<float>(g.area.top), b.from, b.to, *b.line);
}

void Draw() {
    const auto it = g.shots.find(g.window);
    if (it == g.shots.end()) return;
    const int w = g.surface.Width(), h = g.surface.Height();
    const GenieShape shape(ToGenie(it->second.from), ToGenie(g.icon), g.p);
    const GenieBox box = shape.Bounds(static_cast<float>(g.area.left), static_cast<float>(g.area.top), w, h);
    GdiFlush();
    // Only what was drawn last time needs wiping, and only that and the new part presenting.
    for (int y = g.drawn.t; y < g.drawn.b; ++y)
        memset(g.surface.Pixels() + static_cast<size_t>(y) * w + g.drawn.l, 0, static_cast<size_t>(g.drawn.r - g.drawn.l) * 4);

    // Large pictures are shared out over a few processor cores.
    const int rows = box.b - box.t;
    const int bands = static_cast<int64_t>(rows) * (box.r - box.l) > 400000 ? 4 : 1;
    Band band[4];
    TP_WORK* work[4] = {};
    for (int i = 0; i < bands; ++i) {
        band[i] = {&it->second, &shape, box.t + rows * i / bands, box.t + rows * (i + 1) / bands, &g.line[i]};
        if (i) work[i] = CreateThreadpoolWork([](PTP_CALLBACK_INSTANCE, void* b, PTP_WORK) { DrawBand(*static_cast<Band*>(b)); },
                                              &band[i], nullptr);
        if (work[i]) SubmitThreadpoolWork(work[i]);
    }
    for (int i = 0; i < bands; ++i) {
        if (!work[i]) { DrawBand(band[i]); continue; }
        WaitForThreadpoolWorkCallbacks(work[i], FALSE);
        CloseThreadpoolWork(work[i]);
    }

    RECT dirty{box.l, box.t, box.r, box.b};
    const RECT old{g.drawn.l, g.drawn.t, g.drawn.r, g.drawn.b};
    UnionRect(&dirty, &dirty, &old);
    g.drawn = box.r > box.l && box.b > box.t ? box : GenieBox{};
    const float fade = std::min(1.f, (1 - g.p) / (1 - kFadeFrom));
    POINT at{g.area.left, g.area.top}, zero{};
    SIZE size{w, h};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, static_cast<BYTE>(fade * 255), AC_SRC_ALPHA};
    UPDATELAYEREDWINDOWINFO info{};
    info.cbSize = sizeof(info);
    info.pptDst = &at;
    info.psize = &size;
    info.hdcSrc = g.surface.Dc();
    info.pptSrc = &zero;
    info.pblend = &blend;
    info.dwFlags = ULW_ALPHA;
    info.prcDirty = &dirty;
    UpdateLayeredWindowIndirect(g_overlay, &info);
}

void Rest() {
    if (g.over) SetTimer(g_overlay, kWatchTimer, kWatchEvery, nullptr);
    g.phase = Phase::Idle;
    g.window = nullptr;
    g.over = g.raised = false;
    g.surface.Resize(1, 1);  // it can be as large as the screen
}

void Finish() {
    if (g.phase == Phase::Idle) return;
    if (g.phase == Phase::Ready) {  // the button was not pressed after all
        ShowWindow(g_overlay, SW_HIDE);
        if (g.over && IsWindow(g.window)) Still(g.window, FALSE);
        g.shots.erase(g.window);
        return Rest();
    }
    ShowWindow(g_overlay, SW_HIDE);
    const bool there = IsWindow(g.window), iconic = there && IsIconic(g.window);
    // Cut short on the way out of the dock: the window still has to come back.
    if (g.back && g.phase == Phase::Moving && iconic) ShowWindowAsync(g.window, SW_RESTORE);
    if (there) Still(g.window, FALSE);
    // Once the window is open again it can change, so its picture is of no more use.
    if (g.back || !iconic) g.shots.erase(g.window);
    Rest();
}

void Land() {
    g.phase = Phase::Landed;
    g.since = GetTickCount64();
    g.up = 0;
    // Someone who has moved on to another window meanwhile keeps the keyboard.
    HWND front = GetForegroundWindow();
    const bool movedOn = front && front != g.front && front != g.window;
    if (movedOn && !(PlaceOf(g.window).flags & WPF_RESTORETOMAXIMIZED)) {
        ShowWindowAsync(g.window, SW_SHOWNOACTIVATE);
        return;
    }
    if (movedOn) ShowWindowAsync(g.window, SW_RESTORE);
    else Restore(g.window);
}

void Step() {
    LARGE_INTEGER now, rate;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&rate);
    const float passed = std::min(50.f, (now.QuadPart - g.last) * 1000.f / rate.QuadPart);
    g.last = now.QuadPart;
    const ULONGLONG tick = GetTickCount64();
    if (!IsWindow(g.window)) return Finish();
    const bool iconic = IsIconic(g.window);
    if (g.phase == Phase::Landed) {  // stay until the real window has appeared underneath
        if (!iconic && !g.up) g.up = tick;
        if ((g.up && tick - g.up > 70) || tick - g.since > 1000) Finish();
        return;
    }
    // It did not want to minimise (for example a program run as administrator), or
    // something else has brought it back.
    if (!iconic && tick - g.since > 300) return Finish();
    g.p = std::max(0.f, std::min(1.f, g.p + (g.back ? -passed : passed) / kMs));
    Draw();
    if (!g.back && g.p >= 1) Finish();
    else if (g.back && g.p <= 0) Land();
}

// Draws the first picture, `p` of the way in.
bool Prepare(HWND window, const RECT& icon, float p) {
    const Snapshot& shot = g.shots[window];
    if (shot.from.top >= (icon.top + icon.bottom) / 2) return false;  // lies below its icon
    UnionRect(&g.area, &shot.from, &icon);
    if (!g.surface.Resize(g.area.right - g.area.left, g.area.bottom - g.area.top)) return false;
    g.surface.Clear();
    g.drawn = {0, 0, g.surface.Width(), g.surface.Height()};  // presents all of it the first time
    g.window = window;
    g.icon = icon;
    g.p = p;
    Draw();
    return true;
}

void Show(HWND behind) {
    SetWindowPos(g_overlay, behind, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// Sets off, in front of everything except the dock.
void Go(HWND above, bool back) {
    g.front = GetForegroundWindow();
    g.back = back;
    if (g.over) SetTimer(g_overlay, kWatchTimer, kWatchEvery, nullptr);
    g.over = g.raised = false;
    g.phase = Phase::Moving;
    Show(HWND_TOPMOST);
    if (above) Show(above);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    g.last = now.QuadPart;
    g.since = GetTickCount64();
}

bool Start(const Command& c, bool back) {
    if (!Prepare(c.window, c.icon, back ? 1.f : 0.f)) return false;
    Go(c.above, back);
    DwmFlush();  // the picture is there before the window goes
    Still(c.window, TRUE);
    return true;
}

// ---- Windows minimised with their own button ---------------------------------

// The pointer is where a window has its buttons, or about to get there.
bool NearButtons(HWND h, POINT at) {
    DWORD pid = 0;
    if (!h || IsIconic(h) || !GetWindowThreadProcessId(h, &pid) || pid == GetCurrentProcessId()) return false;
    const LONG style = GetWindowLongW(h, GWL_STYLE);
    if (!(style & WS_MINIMIZEBOX) || !(style & (WS_CAPTION | WS_THICKFRAME))) return false;
    const RECT r = FrameOf(h);
    const float s = ScreenScale(h);
    if (at.x < r.right - 230 * s || at.x >= r.right || at.y < r.top || at.y >= r.top + 52 * s) return false;
    QUERY_USER_NOTIFICATION_STATE state;  // never disturb a game
    return FAILED(SHQueryUserNotificationState(&state)) || state != QUNS_RUNNING_D3D_FULL_SCREEN;
}

bool OverMinimize(HWND h, POINT at) {
    // An ordinary title bar. Windows draws its buttons, all equally wide, and says where; the window
    // itself would answer with the positions of older versions of Windows.
    RECT client{};
    GetClientRect(h, &client);
    MapWindowPoints(h, nullptr, reinterpret_cast<POINT*>(&client), 2);
    if (!PtInRect(&client, at)) {
        const float s = ScreenScale(h);
        RECT outer{}, buttons{};
        GetWindowRect(h, &outer);
        float right = static_cast<float>(FrameOf(h).right), each = 46 * s;
        if (std::fabs(OwnScale(h) - 1) < 0.01f &&
            SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CAPTION_BUTTON_BOUNDS, &buttons, sizeof(buttons))) &&
            buttons.right - buttons.left > 60 * s) {
            right = static_cast<float>(outer.left + buttons.right);
            each = (buttons.right - buttons.left) / 3.f;
        }
        return at.x >= right - 3 * each && at.x < right - 2 * each;
    }
    // A program that Windows enlarges expects the point in its own, smaller coordinates.
    POINT own = at;
    PhysicalToLogicalPointForPerMonitorDPI(h, &own);
    bool drawsOwn = false;
    HWND inner = WindowFromPoint(at);  // some title bars are a window of their own
    for (HWND ask : {inner, h}) {
        DWORD_PTR hit = HTNOWHERE;
        if (ask == h && inner == h && drawsOwn) break;
        SendMessageTimeoutW(ask, WM_NCHITTEST, 0, MAKELPARAM(own.x, own.y), SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &hit);
        if (hit == HTMINBUTTON) return true;
        if (hit == HTMAXBUTTON || hit == HTCLOSE) return false;
        if (hit == HTCLIENT || hit == static_cast<DWORD_PTR>(HTTRANSPARENT)) drawsOwn = true;
    }
    if (!drawsOwn) return false;
    // Programs that draw their own buttons do not say; the minimise button is the third from the right.
    const float fromRight = (FrameOf(h).right - at.x) / ScreenScale(h), down = (at.y - FrameOf(h).top) / ScreenScale(h);
    return fromRight > 58 && fromRight < 150 && down < 44;
}

bool Photograph(HWND h) {
    RECT icon{};
    DWORD_PTR has = 0;
    if (!Wanted() || !SendMessageTimeoutW(g_dock, WM_APP_ICONOF, reinterpret_cast<WPARAM>(h), reinterpret_cast<LPARAM>(&icon),
                                          SMTO_ABORTIFHUNG, 100, &has) || !has) return false;
    Snapshot shot;
    g_busySince = GetTickCount64();
    const bool ok = Capture(h, shot);
    g_busySince = 0;
    if (IsIconic(h)) return g.phase == Phase::Ready;  // pressed just now: the picture we have will do
    if (!ok) return false;
    g.shots[h] = std::move(shot);
    if (!Prepare(h, icon, 0)) { g.shots.erase(h); return false; }
    g.taken = GetTickCount64();
    g.phase = Phase::Ready;
    return true;
}

void OnMinimized(HWND h);

void Watch() {
    POINT at;
    if (g.phase == Phase::Moving || g.phase == Phase::Landed || !GetCursorPos(&at)) return;
    // Noticed here sooner than Windows announces it.
    auto gone = [] { return g.phase == Phase::Ready && IsIconic(g.window); };
    if (gone()) return OnMinimized(g.window);
    const bool down = GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) < 0;
    if (g.phase == Phase::Ready && g.over && down != g.raised) {
        // Pressed: the picture, which looks just like the window, comes to the front. So the next
        // window cannot show through between this one going and the effect starting.
        g.raised = down;
        Show(down ? HWND_TOPMOST : g.window);
    }
    const bool due = g.phase == Phase::Ready && GetTickCount64() - g.taken >= kRefreshEvery;
    if (at.x == g.cursor.x && at.y == g.cursor.y && !due) return;
    g.cursor = at;
    HWND h = GetAncestor(WindowFromPoint(at), GA_ROOT);
    const bool near_ = NearButtons(h, at);
    // It can go at any moment in between, and is then no longer found under the pointer.
    if (gone()) return OnMinimized(g.window);
    if (!near_) {
        Finish();
        g.refused = nullptr;
        return;
    }
    if (h == g.refused) return;
    if (g.phase == Phase::Ready && g.window != h) Finish();
    // Not while the button is held down: the click is about to happen.
    if ((g.phase != Phase::Ready || (due && !down)) && !Photograph(h)) {
        Finish();
        g.refused = h;
        return;
    }
    const bool over = OverMinimize(h, at);
    if (gone()) return OnMinimized(g.window);
    if (over == g.over) return;
    g.over = over;
    g.raised = false;
    Still(h, over);
    SetTimer(g_overlay, kWatchTimer, over ? kWatchClosely : kWatchEvery, nullptr);
    if (over) Show(h);
    else ShowWindow(g_overlay, SW_HIDE);
}

void OnMinimized(HWND h) {
    if (g.phase != Phase::Ready || h != g.window) return;
    if (g.over) return Go(g_dock, false);
    // By keyboard, say: Windows plays its own effect, but the picture serves for restoring.
    ShowWindow(g_overlay, SW_HIDE);
    Rest();
    Trim();
}

void Run(const Command& c) {
    if (g.phase == Phase::Moving && g.window == c.window) {  // clicked again on the way: turn round
        g.back = !g.back;
        g.front = GetForegroundWindow();
        return;
    }
    Finish();
    if (!IsWindow(c.window)) return;
    if (c.restore) {
        if (!IsIconic(c.window)) return Focus(c.window);
        // Only windows we photographed when they went in can come out the same way.
        const auto it = g.shots.find(c.window);
        if (it != g.shots.end() && StillTrue(c.window, it->second)) {
            it->second.used = GetTickCount64();
            if (Start(c, true)) return;
        }
        g.shots.erase(c.window);
        return Restore(c.window);
    }
    if (IsIconic(c.window)) return;
    const ULONGLONG began = GetTickCount64();
    Snapshot shot;
    g_busySince = began;
    const bool ok = Capture(c.window, shot);
    g_busySince = 0;
    const bool late = GetTickCount64() - began > kHeldUp;
    if (late && g_number != c.number) return;  // the dock has dealt with later clicks itself
    g.shots.erase(c.window);
    if (ok && !late) {
        g.shots[c.window] = std::move(shot);
        Trim();
        Start(c, false);
    }
    ShowWindowAsync(c.window, SW_MINIMIZE);
}

// A window opened again in any other way may move and change: forget its picture.
void CALLBACK OnMinimizeEvent(HWINEVENTHOOK, DWORD event, HWND h, LONG object, LONG, DWORD, DWORD) {
    if (object != OBJID_WINDOW) return;
    if (event == EVENT_SYSTEM_MINIMIZESTART) OnMinimized(h);
    else if (!(g.phase != Phase::Idle && h == g.window)) g.shots.erase(h);
}

LRESULT CALLBACK OverlayProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_GENIE: {
            const std::unique_ptr<Command> c(reinterpret_cast<Command*>(lp));
            Run(*c);
            return 0;
        }
        case WM_GENIE_QUIT:
            Finish();
            g.quit = true;
            return 0;
        case WM_GENIE_SWITCH:
            if (g_enabled) {
                if (g_dock) SetTimer(g_overlay, kWatchTimer, kWatchEvery, nullptr);
            } else {  // drop the pictures and stop watching the pointer
                Finish();
                KillTimer(g_overlay, kWatchTimer);
                g.shots.clear();
                g.refused = nullptr;
            }
            return 0;
        case WM_TIMER:
            if (wp == kWatchTimer) Watch();
            else if (g.phase == Phase::Idle) Trim();
            return 0;
        case WM_DISPLAYCHANGE:
            Finish();
            g.shots.clear();
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

DWORD WINAPI Work(void* ready) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = OverlayProc;
    wc.hInstance = g_instance;
    wc.lpszClassName = L"GlassDockGenie";
    RegisterClassW(&wc);
    g_overlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                                wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, g_instance, nullptr);
    SetEvent(ready);
    if (!g_overlay) return 1;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    HWINEVENTHOOK hook = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr, OnMinimizeEvent, 0, 0,
                                         WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (g_dock && g_enabled) SetTimer(g_overlay, kWatchTimer, kWatchEvery, nullptr);
    auto waiting = [] { return g.phase == Phase::Idle || g.phase == Phase::Ready; };
    FramePacer pacer;
    while (!g.quit) {
        MSG msg;
        if (waiting()) {
            if (GetMessageW(&msg, nullptr, 0, 0) <= 0) break;
            DispatchMessageW(&msg);
        }
        while (!g.quit && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        if (waiting() || g.quit) continue;
        pacer.Wait();
        Step();
    }
    if (hook) UnhookWinEvent(hook);
    HWND overlay = g_overlay.exchange(nullptr);
    DestroyWindow(overlay);
    g.shots.clear();
    return 0;
}

bool Begin() {
    if (!g_thread) {
        HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ready) return false;
        g_thread = CreateThread(nullptr, 0, Work, ready, 0, nullptr);
        if (g_thread) WaitForSingleObject(ready, INFINITE);  // only until its window exists
        CloseHandle(ready);
    }
    return g_overlay != nullptr;
}

bool Send(bool restore, HWND window, const RECT& icon, HWND above) {
    const unsigned number = ++g_number;
    if (!Wanted() || !Begin()) return false;
    const ULONGLONG busy = g_busySince;
    if ((busy && GetTickCount64() - busy > kHeldUp)) return false;
    auto* c = new Command{restore, window, above, icon, number};
    if (PostMessageW(g_overlay, WM_GENIE, 0, reinterpret_cast<LPARAM>(c))) return true;
    delete c;
    return false;
}

}  // namespace

bool GenieMinimize(HWND window, const RECT& icon, HWND above) { return Send(false, window, icon, above); }
bool GenieRestore(HWND window, const RECT& icon, HWND above) { return Send(true, window, icon, above); }

void GenieStart(HWND dock) {
    g_dock = dock;
    Begin();
}

void GenieEnable(bool on) {
    g_enabled = on;
    if (g_overlay) PostMessageW(g_overlay, WM_GENIE_SWITCH, 0, 0);
}

void GenieShutdown() {
    if (!g_thread) return;
    if (g_overlay) PostMessageW(g_overlay, WM_GENIE_QUIT, 0, 0);
    WaitForSingleObject(g_thread, 500);  // not longer, in case another program holds it up
    CloseHandle(g_thread);
    g_thread = nullptr;
}
