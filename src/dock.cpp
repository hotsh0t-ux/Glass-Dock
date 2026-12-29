#include "apps.h"
#include "gfx.h"
#include "system.h"
#include "tray.h"
#include "ui.h"
#include "anim.h"

using namespace Gdiplus;

namespace {

enum class Kind { Start, App, Separator, TrayArrow, Control, Clock };

struct Item {
    Kind kind;
    std::wstring key;
    float base = 0;           // resting width
    float x = 0, w = 0;       // current position inside the window
    float zoom = 1;
};

constexpr UINT_PTR kFrameTimer = 1, kRefreshTimer = 2, kEdgeTimer = 3, kScreenTimer = 4;

HWND g_dock = nullptr;
AppModel g_apps;
std::vector<Item> g_items;
Motion g_slide;
std::vector<TrayIcon> g_trayIcons;
HWINEVENTHOOK g_eventHooks[2] = {};
Surface g_canvas;
Backdrop g_backdrop;
float g_scale = 1, g_dpiScale = 1;
int g_winX = 0, g_winY = 0, g_winW = 0, g_winH = 0;
float g_hover = 0;            // 0..1 magnification strength
float g_mouseX = -1000;
bool g_inside = false;
int g_hoverItem = -1;
bool g_dirty = true;
bool g_fullscreen = false;
bool g_game = false;        // full-screen app is a game: never reveal
bool g_revealed = false;    // dock pulled up over a full-screen app
ULONGLONG g_leftAt = 0;
bool g_appbar = false;
bool g_affinityOk = false;
std::wstring g_bounceKey;
ULONGLONG g_bounceStart = 0;
std::wstring g_clockText;
UINT g_taskbarCreated = 0, g_shellHook = 0;
UINT g_frameInterval = 0;

float S(float v) { return v * g_scale; }

bool Live() { return g_settings.liveGlass && g_affinityOk && !g_captureSeesDock; }

constexpr float kStatus = 96, kTray = 26, kIcon = 48, kGap = 8, kPad = 12, kDockH = 70, kBottom = 10, kHead = 66, kZoom = 0.55f;

void SetFrameRate(UINT ms) {
    if (ms == g_frameInterval) return;
    g_frameInterval = ms;
    SetTimer(g_dock, kFrameTimer, ms, nullptr);
}

void BuildItems() {
    // Shrink everything when many open apps would not fit across the screen.
    float needed = 2 * kPad + kStatus + 2 * (kIcon + kGap) + 3 * (9 + kGap) + 86 + 220;
    g_trayIcons = TrayIcons();
    needed += g_apps.Apps().size() * (kIcon + kGap) + kTray + kGap;
    float wanted = g_dpiScale * g_settings.size / 100.f;
    g_scale = std::min(wanted, GetSystemMetrics(SM_CXSCREEN) / needed);

    std::vector<Item> items;
    auto add = [&](Kind k, float base, const std::wstring& key = L"") {
        Item it;
        it.kind = k;
        it.base = S(base);
        it.key = key;
        for (const auto& old : g_items)
            if (old.kind == k && old.key == key) it.zoom = old.zoom;
        items.push_back(it);
    };
    add(Kind::Start, kIcon);
    add(Kind::Separator, 9);
    bool separated = false;
    for (const auto& a : g_apps.Apps()) {
        if (!a.pinned && !separated) { add(Kind::Separator, 9); separated = true; }
        add(Kind::App, kIcon, a.key);
    }
    add(Kind::Separator, 9);
    if (!g_trayIcons.empty()) add(Kind::TrayArrow, kTray);
    add(Kind::Control, kStatus);
    add(Kind::Clock, 86);
    g_items = std::move(items);
    g_hoverItem = -1;
}

float RestWidth() {
    float w = S(kPad) * 2;
    for (const auto& it : g_items) w += it.base;
    if (!g_items.empty()) w += S(kGap) * (g_items.size() - 1);
    return w;
}

void PlaceWindow() {
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    g_winW = static_cast<int>(RestWidth() + S(220));
    g_winH = static_cast<int>(S(kHead + kDockH + kBottom));
    g_winX = (sw - g_winW) / 2;
    g_winY = sh - g_winH;
    g_canvas.Resize(g_winW, g_winH);
    g_dirty = true;
}

// Current item positions, including magnification.
void Layout() {
    float total = S(kPad) * 2 + S(kGap) * (g_items.empty() ? 0 : g_items.size() - 1);
    for (auto& it : g_items) {
        it.w = it.base * it.zoom;
        total += it.w;
    }
    float x = (g_winW - total) / 2 + S(kPad);
    for (auto& it : g_items) {
        it.x = x;
        x += it.w + S(kGap);
    }
}

// Moves zoom factors towards their targets. Returns true while still moving.
bool Animate() {
    bool moving = false;
    float target = g_inside ? 1.f : 0.f;
    g_hover += (target - g_hover) * 0.3f;
    if (std::fabs(target - g_hover) < 0.01f) g_hover = target;
    else moving = true;

    // Distances are measured on the resting layout so icons do not chase the pointer.
    float x = (g_winW - RestWidth()) / 2 + S(kPad);
    for (auto& it : g_items) {
        float centre = x + it.base / 2;
        x += it.base + S(kGap);
        float want = 1;
        if (it.kind == Kind::Start || it.kind == Kind::App) {
            float d = std::fabs(g_mouseX - centre) / S(130);
            if (d < 1) {
                float c = std::cos(d * 1.5708f);
                want = 1 + kZoom * c * c * g_hover;
            }
        }
        float next = it.zoom + (want - it.zoom) * 0.45f;
        if (std::fabs(next - want) < 0.004f) next = want;
        else moving = true;
        if (next != it.zoom) g_dirty = true;
        it.zoom = next;
    }
    return moving;
}

const DockApp* FindApp(const std::wstring& key) {
    for (const auto& a : g_apps.Apps()) if (a.key == key) return &a;
    return nullptr;
}

std::wstring ClockText() {
    wchar_t time[32] = L"", date[32] = L"";
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, nullptr, nullptr, time, 32);
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, nullptr, L"ddd d MMM", date, 32, nullptr);
    return std::wstring(time) + L"\n" + date;
}

void Draw() {
    const bool light = SystemUsesLightTheme();
    const Color ink = light ? Color(235, 25, 25, 30) : Color(240, 255, 255, 255);
    Layout();
    g_canvas.Clear();

    float left = g_items.empty() ? 0 : g_items.front().x - S(kPad);
    float right = g_items.empty() ? 0 : g_items.back().x + g_items.back().w + S(kPad);
    float top = static_cast<float>(g_winH) - S(kDockH + kBottom);
    POINT origin{g_winX, g_winY};
    DrawGlass(g_canvas, g_backdrop, origin, left, top, right - left, S(kDockH), S(24), g_scale,
              g_settings.liquid, light, true);

    Graphics g(g_canvas.Image());
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetInterpolationMode(InterpolationModeHighQualityBilinear);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);

    const float baseline = top + S(10) + S(kIcon);
    for (size_t i = 0; i < g_items.size(); ++i) {
        const Item& it = g_items[i];
        float size = it.w, y = baseline - size;
        if (it.kind == Kind::Separator) {
            Pen pen(light ? Color(60, 0, 0, 0) : Color(70, 255, 255, 255), S(1));
            float cx = it.x + it.w / 2;
            g.DrawLine(&pen, cx, top + S(16), cx, top + S(kDockH - 16));
        } else if (it.kind == Kind::TrayArrow) {
            Pen pen(ink, S(2.2f));
            pen.SetStartCap(LineCapRound);
            pen.SetEndCap(LineCapRound);
            float cx = it.x + it.w / 2, cy = top + S(kDockH) / 2;
            PointF up[3] = {PointF(cx - S(7), cy + S(3.5f)), PointF(cx, cy - S(3.5f)), PointF(cx + S(7), cy + S(3.5f))};
            g.DrawLines(&pen, up, 3);
        } else if (it.kind == Kind::Start) {
            FillRound(g, Color(225, 45, 110, 235), it.x + size * .04f, y + size * .04f, size * .92f, size * .92f, size * .22f);
            float cell = size * .17f, gap = size * .07f;
            float gx = it.x + (size - cell * 3 - gap * 2) / 2, gy = y + (size - cell * 3 - gap * 2) / 2;
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c)
                    FillRound(g, Color(255, 255, 255, 255), gx + c * (cell + gap), gy + r * (cell + gap), cell, cell, cell * .3f);
        } else if (it.kind == Kind::App) {
            const DockApp* a = FindApp(it.key);
            if (!a) continue;
            float lift = 0;
            if (a->key == g_bounceKey) {
                float t = (GetTickCount64() - g_bounceStart) / 1000.f;
                if (t < 1.5f) lift = std::fabs(std::sin(t * 6.2832f)) * S(16) * (1 - t / 1.5f);
                else g_bounceKey.clear();
            }
            if (a->icon) g.DrawImage(a->icon.get(), RectF(it.x, y - lift, size, size));
            else FillRound(g, Color(200, 130, 130, 140), it.x, y - lift, size, size, size * .22f);
            if (!a->windows.empty()) {
                SolidBrush dot(ink);
                g.FillEllipse(&dot, it.x + size / 2 - S(2), baseline + S(4), S(4), S(4));
            }
        } else if (it.kind == Kind::Control) {
            FillRound(g, light ? Color(45, 0, 0, 0) : Color(36, 255, 255, 255), it.x, top + S(14), it.w, S(kDockH - 28), S(13));
            DrawStatus(g, it.x, top + S(14), it.w, S(kDockH - 28), g_scale, ink);
        } else if (it.kind == Kind::Clock) {
            size_t split = g_clockText.find(L'\n');
            DrawLabel(g, g_clockText.substr(0, split), it.x, top + S(15), it.w, S(22), S(16), ink, true, StringAlignmentCenter);
            if (split != std::wstring::npos)
                DrawLabel(g, g_clockText.substr(split + 1), it.x, top + S(37), it.w, S(18), S(11), ink, false, StringAlignmentCenter);
        }
    }

    // Name bubble over the hovered icon.
    if (g_inside && g_hoverItem >= 0 && g_hoverItem < static_cast<int>(g_items.size()) && g_items[g_hoverItem].kind != Kind::Control) {
        const Item& it = g_items[g_hoverItem];
        std::wstring name;
        if (it.kind == Kind::Start) name = L"Start";
        else if (it.kind == Kind::Control) name = L"Control Panel";
        else if (it.kind == Kind::TrayArrow) name = L"Tray icons";
        else if (it.kind == Kind::App) { if (const DockApp* a = FindApp(it.key)) name = a->name; }
        if (!name.empty()) {
            float w = std::min(S(static_cast<float>(name.size()) * 7.5f + 22), S(220));
            float bx = std::clamp(it.x + it.w / 2 - w / 2, 0.f, g_winW - w);
            float by = std::max(0.f, baseline - it.w - S(32));
            FillRound(g, Color(215, 30, 30, 36), bx, by, w, S(24), S(9));
            DrawLabel(g, name, bx + S(6), by, w - S(12), S(24), S(12), Color(255, 255, 255, 255), false, StringAlignmentCenter);
        }
    }

    float v = g_slide.Value();
    Present(g_dock, g_canvas, g_winX, g_winY + static_cast<int>((1 - v) * S(kDockH + kBottom)),
            static_cast<BYTE>(std::min(1.f, v * 1.6f) * 255));
    g_dirty = false;
}

bool UpdateBackdrop() {
    int pad = static_cast<int>(S(28));
    RECT rc{g_winX - pad, g_winY + static_cast<int>(S(kHead)) - pad, g_winX + g_winW + pad,
            g_winY + g_winH + pad};
    int blur = static_cast<int>(S(g_settings.liquid ? 3.f : 14.f));
    return g_backdrop.Update(rc, Live(), blur);
}

// Proves whether Windows really leaves the dock out of screen captures: paint one marker
// pixel and look for it. If it shows up, "live" glass would only be capturing itself.
void Wake();
void CheckCapture() {
    if (!g_settings.liveGlass || !g_affinityOk || g_fullscreen || g_slide.Moving()) return;
    Draw();
    int px = static_cast<int>((g_items.front().x + g_items.back().x + g_items.back().w) / 2);
    int py = g_winH - static_cast<int>(S(kBottom + 5));
    uint32_t* pixels = g_canvas.Pixels();
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 3; ++x) pixels[(py + y) * g_winW + px + x] = 0xff01fe02u;
    Present(g_dock, g_canvas, g_winX, g_winY);
    DwmFlush();
    Sleep(60);
    HDC screen = GetDC(nullptr);
    COLORREF seen = GetPixel(screen, g_winX + px + 1, g_winY + py + 1);
    ReleaseDC(nullptr, screen);
    g_captureSeesDock = seen == RGB(0x01, 0xfe, 0x02);
    LogLine(g_captureSeesDock ? L"Capture check: dock IS visible to capture, using wallpaper glass"
                              : L"Capture check: dock is excluded, live glass ok");
    g_backdrop.Invalidate();
    Wake();
}

void Frame() {
    if (g_slide.Moving()) { g_slide.Advance(220); g_dirty = true; }
    if (g_slide.Gone()) {  // finished sliding away
        if (IsWindowVisible(g_dock)) ShowWindow(g_dock, SW_HIDE);
        return;
    }
    static ULONGLONG lastCapture = 0;
    static int quiet = 0;
    bool moving = Animate();
    ULONGLONG now = GetTickCount64();
    bool bouncing = !g_bounceKey.empty();
    bool animating = moving || bouncing || g_slide.Moving();
    if (!animating || now - lastCapture >= 33) {
        lastCapture = now;
        if (UpdateBackdrop()) { g_dirty = true; quiet = 0; }
        else if (quiet < 100) ++quiet;
    }
    if (g_dirty || bouncing) Draw();
    // Fast while animating, slower when the background has stopped changing.
    if (animating) SetFrameRate(15);
    else if (!Live()) SetFrameRate(250);
    else SetFrameRate(quiet > 10 ? 120 : 33);
}

void Wake() {
    g_dirty = true;
    SetFrameRate(15);
}

void RegisterAppBar(bool on) {
    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    abd.hWnd = g_dock;
    if (!on) {
        if (g_appbar) SHAppBarMessage(ABM_REMOVE, &abd);
        g_appbar = false;
        return;
    }
    abd.uCallbackMessage = WM_APP_APPBAR;
    if (!g_appbar) g_appbar = SHAppBarMessage(ABM_NEW, &abd) != 0;
    if (!g_appbar || !g_settings.reserve) return;  // still registered for full-screen notices
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    abd.uEdge = ABE_BOTTOM;
    abd.rc = RECT{0, sh - static_cast<int>(S(kDockH + kBottom + 4)), sw, sh};
    SHAppBarMessage(ABM_QUERYPOS, &abd);
    abd.rc.top = abd.rc.bottom - static_cast<int>(S(kDockH + kBottom + 4));
    SHAppBarMessage(ABM_SETPOS, &abd);
}

void ApplyCaptureMode() {
    // Keeping our own window out of screen capture is what makes live glass possible.
    const DWORD excludeFromCapture = 0x11;
    if (g_settings.liveGlass) {
        g_affinityOk = SetWindowDisplayAffinity(g_dock, excludeFromCapture) != 0;
        LogLine(g_affinityOk ? L"Live glass: on" : L"Live glass: unavailable, using wallpaper (error " +
                                                        std::to_wstring(GetLastError()) + L")");
    } else {
        SetWindowDisplayAffinity(g_dock, WDA_NONE);
        g_affinityOk = false;
    }
    g_backdrop.Invalidate();
    PanelAppearanceChanged();
}

bool Covers(const RECT& r) {
    return r.left <= 2 && r.top <= 2 && r.right >= GetSystemMetrics(SM_CXSCREEN) - 2 &&
           r.bottom >= GetSystemMetrics(SM_CYSCREEN) - 2;
}

// True when a game, video or slideshow covers the whole primary screen.
bool FullscreenAppActive() {
    // Exclusive-mode games and presentations are reported by Windows itself.
    QUERY_USER_NOTIFICATION_STATE state;
    if (SUCCEEDED(SHQueryUserNotificationState(&state)) &&
        (state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE))
        return true;
    HWND fg = GetForegroundWindow();
    if (!fg || fg == GetShellWindow() || fg == GetDesktopWindow() || IsIconic(fg)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId()) return false;
    wchar_t cls[96] = L"";
    GetClassNameW(fg, cls, 96);
    for (const wchar_t* shell : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Windows.UI.Core.CoreWindow",
                                 L"XamlExplorerHostIslandWindow", L"MultitaskingViewFrame", L"ForegroundStaging"})
        if (!wcscmp(cls, shell)) return false;
    LONG style = GetWindowLongW(fg, GWL_STYLE);
    if (IsZoomed(fg) && ((style & WS_CAPTION) == WS_CAPTION || (style & WS_THICKFRAME))) return false;
    // Judge by the drawing area: a maximised window's frame reaches past the screen edges,
    // but the area inside it stops above the dock.
    RECT client{};
    GetClientRect(fg, &client);
    MapWindowPoints(fg, nullptr, reinterpret_cast<POINT*>(&client), 2);
    if (Covers(client)) return true;
    // Borderless games sometimes report a smaller drawing area than their window.
    RECT window{};
    GetWindowRect(fg, &window);
    return !(GetWindowLongW(fg, GWL_STYLE) & (WS_CAPTION & ~WS_BORDER)) && !IsZoomed(fg) && Covers(window);
}

// Windows has no "is this a game" question, so several clues are combined.
bool IsGame(HWND fg) {
    QUERY_USER_NOTIFICATION_STATE state;
    if (SUCCEEDED(SHQueryUserNotificationState(&state)) && state == QUNS_RUNNING_D3D_FULL_SCREEN) return true;

    // Common game engines.
    wchar_t cls[96] = L"";
    GetClassNameW(fg, cls, 96);
    for (const wchar_t* engine : {L"UnityWndClass", L"UnrealWindow", L"SDL_app", L"Valve001", L"GLFW30", L"LWJGL"})
        if (!wcscmp(cls, engine)) return true;

    // Games usually hide the pointer or lock it inside their window. (Video players hide it
    // too, but show it again as soon as the mouse moves, which is why this is remembered
    // only while the pointer is locked.)
    RECT clip{};
    if (GetClipCursor(&clip) && (clip.right - clip.left < GetSystemMetrics(SM_CXVIRTUALSCREEN) ||
                                 clip.bottom - clip.top < GetSystemMetrics(SM_CYVIRTUALSCREEN)))
        return true;

    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    wchar_t path[1024] = L"";
    DWORD len = 1024;
    if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        if (!QueryFullProcessImageNameW(process, 0, path, &len)) path[0] = 0;
        CloseHandle(process);
    }
    if (!path[0]) return false;
    std::wstring lower = path;
    CharLowerBuffW(&lower[0], static_cast<DWORD>(lower.size()));
    for (const wchar_t* folder : {L"\\steamapps\\common\\", L"\\epic games\\", L"\\riot games\\", L"\\xboxgames\\",
                                  L"\\gog galaxy\\games\\", L"\\ea games\\", L"\\ubisoft game launcher\\games\\"})
        if (lower.find(folder) != std::wstring::npos) return true;

    // Programs that Windows Game Bar has already recognised as games.
    HKEY root;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"System\\GameConfigStore\\Children", 0, KEY_READ, &root)) return false;
    bool known = false;
    wchar_t child[128];
    for (DWORD i = 0; !known; ++i) {
        DWORD size = 128;
        if (RegEnumKeyExW(root, i, child, &size, nullptr, nullptr, nullptr, nullptr)) break;
        wchar_t exe[1024];
        DWORD bytes = sizeof(exe);
        if (!RegGetValueW(root, child, L"MatchedExeFullPath", RRF_RT_REG_SZ, nullptr, exe, &bytes))
            known = _wcsicmp(exe, path) == 0;
    }
    RegCloseKey(root);
    return known;
}

// Games get no exit animation: the dock must be out of the way at once.
void SetDockVisible(bool visible) {
    g_slide.To(visible, !visible && g_game);
    if (visible) {
        SetWindowPos(g_dock, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    } else {
        PanelHide();
        FlyoutHide();
    }
    g_dirty = true;
    SetTimer(g_dock, kFrameTimer, g_frameInterval = 10, nullptr);
}

// Runs while a full-screen app is in front: reveal at the bottom edge, unless it is a game.
void WatchEdge() {
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId()) return;
    if (IsGame(fg)) g_game = true;
    POINT p;
    if (!GetCursorPos(&p)) return;
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    bool overDock = p.x >= g_winX && p.x < g_winX + g_winW && p.y >= g_winY + static_cast<int>(S(kHead - 30));
    if (!g_revealed) {
        CURSORINFO cursor{sizeof(cursor)};
        bool pointer = GetCursorInfo(&cursor) && (cursor.flags & CURSOR_SHOWING);
        if (!g_game && pointer && p.y >= sh - 2 && p.x >= 0 && p.x < sw) {
            g_revealed = true;
            g_leftAt = 0;
            SetDockVisible(true);
        }
    } else if (overDock || g_game) {
        g_leftAt = 0;
        if (g_game) { g_revealed = false; SetDockVisible(false); }
    } else if (!g_leftAt) {
        g_leftAt = GetTickCount64();
    } else if (GetTickCount64() - g_leftAt > 500) {
        g_revealed = false;
        SetDockVisible(false);
    }
}

// One line per kind of window that comes to the front, for diagnosing missed full-screen apps.
void LogFront(HWND fg, bool full) {
    static std::vector<std::wstring> seen;
    if (!fg || seen.size() > 60) return;
    wchar_t cls[96] = L"";
    GetClassNameW(fg, cls, 96);
    RECT w{}, c{};
    GetWindowRect(fg, &w);
    GetClientRect(fg, &c);
    MapWindowPoints(fg, nullptr, reinterpret_cast<POINT*>(&c), 2);
    auto text = [](const RECT& r) {
        return std::to_wstring(r.left) + L"," + std::to_wstring(r.top) + L"," + std::to_wstring(r.right) + L"," +
               std::to_wstring(r.bottom);
    };
    std::wstring line = std::wstring(L"Front: ") + cls + L" window " + text(w) + L" inside " + text(c) +
                        L" screen " + std::to_wstring(GetSystemMetrics(SM_CXSCREEN)) + L"x" +
                        std::to_wstring(GetSystemMetrics(SM_CYSCREEN)) + (full ? L" full" : L" not full");
    if (std::find(seen.begin(), seen.end(), line) != seen.end()) return;
    seen.push_back(line);
    LogLine(line);
}

void CheckFullscreen() {
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (g_fullscreen && pid == GetCurrentProcessId()) return;  // using the revealed dock or its menus
    bool full = FullscreenAppActive();
    LogFront(fg, full);
    static HWND last = nullptr;
    if (full == g_fullscreen && (!full || fg == last)) return;
    last = fg;
    g_fullscreen = full;
    g_revealed = false;
    g_game = full && IsGame(fg);
    wchar_t cls[96] = L"";
    if (full) {
        GetClassNameW(fg, cls, 96);
        LogLine(std::wstring(g_game ? L"Dock hidden for game: " : L"Dock hidden for full-screen window: ") + cls);
        SetTimer(g_dock, kEdgeTimer, 100, nullptr);
        SetDockVisible(false);
    } else {
        LogLine(L"Dock shown again");
        KillTimer(g_dock, kEdgeTimer);
        SetDockVisible(true);
    }
}

void CALLBACK OnShellEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG object, LONG, DWORD, DWORD) {
    if (event == EVENT_SYSTEM_FOREGROUND) {
        CheckFullscreen();
    } else if (object == OBJID_WINDOW && g_settings.hideTaskbar && hwnd) {
        wchar_t cls[32] = L"";
        GetClassNameW(hwnd, cls, 32);
        if (!wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd")) ApplyTaskbarMode();
    }
}

void Rebuild() {
    g_apps.Refresh();
    BuildItems();
    PlaceWindow();
    Wake();
}

int HitTest(float x, float y) {
    float top = g_winH - S(kDockH + kBottom);
    for (size_t i = 0; i < g_items.size(); ++i) {
        const Item& it = g_items[i];
        if (it.kind == Kind::Separator) continue;
        float itemTop = std::min(top, top + S(10) + S(kIcon) - it.w);
        if (x >= it.x - S(kGap) / 2 && x < it.x + it.w + S(kGap) / 2 && y >= itemTop && y < top + S(kDockH))
            return static_cast<int>(i);
    }
    return -1;
}

bool StartsWithWindows() {
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"GlassDock",
                        RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

void SetStartWithWindows(bool on) {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &key))
        return;
    if (on) {
        wchar_t path[MAX_PATH];
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        std::wstring quoted = L"\"" + std::wstring(path) + L"\"";
        RegSetValueExW(key, L"GlassDock", 0, REG_SZ, reinterpret_cast<const BYTE*>(quoted.c_str()),
                       static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, L"GlassDock");
    }
    RegCloseKey(key);
}

enum Command { cmdNew = 1, cmdPin, cmdClose, cmdLiquid, cmdFrosted, cmdLive, cmdHide, cmdStartup, cmdTaskMgr, cmdQuit, cmdReserve, cmdSize = 100 };

void SetSize(int percent) {
    percent = std::clamp(percent, 50, 130);
    if (percent == g_settings.size) return;
    g_settings.size = percent;
    SaveSettings();
    PanelHide();
    Rebuild();
    RegisterAppBar(true);
}

void ShowMenu(int index) {
    std::wstring key;
    if (index >= 0 && g_items[index].kind == Kind::App) key = g_items[index].key;
    HMENU menu = CreatePopupMenu();
    if (!key.empty()) {
        const DockApp* a = FindApp(key);
        if (!a) { DestroyMenu(menu); return; }
        AppendMenuW(menu, MF_STRING | MF_DISABLED, 0, a->name.c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, cmdNew, L"Open new window");
        AppendMenuW(menu, MF_STRING, cmdPin, a->pinned ? L"Unpin from dock" : L"Pin to dock");
        if (!a->windows.empty()) AppendMenuW(menu, MF_STRING, cmdClose, L"Close");
    } else {
        auto check = [](bool b) -> UINT { return MF_STRING | (b ? MF_CHECKED : 0u); };
        AppendMenuW(menu, check(g_settings.liquid), cmdLiquid, L"Liquid glass");
        AppendMenuW(menu, check(!g_settings.liquid), cmdFrosted, L"Frosted blur");
        AppendMenuW(menu, check(g_settings.liveGlass), cmdLive, L"Live background (hides dock from screenshots)");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        HMENU sizes = CreatePopupMenu();
        for (int p : {50, 60, 75, 90, 100, 115})
            AppendMenuW(sizes, check(g_settings.size == p), cmdSize + p, (std::to_wstring(p) + L"%").c_str());
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sizes), L"Dock size (or Ctrl + scroll)");
        AppendMenuW(menu, check(g_settings.reserve), cmdReserve, L"Keep windows above the dock");
        AppendMenuW(menu, check(g_settings.hideTaskbar), cmdHide, L"Hide Windows taskbar completely");
        AppendMenuW(menu, check(StartsWithWindows()), cmdStartup, L"Start with Windows");
        AppendMenuW(menu, MF_STRING, cmdTaskMgr, L"Task Manager");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, cmdQuit, L"Quit GlassDock");
    }
    POINT p;
    GetCursorPos(&p);
    HWND previous = GetForegroundWindow();
    SetForegroundWindow(g_dock);
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, p.x, p.y, 0, g_dock, nullptr);
    DestroyMenu(menu);
    if (previous) SetForegroundWindow(previous);

    if (cmd >= cmdSize) SetSize(cmd - cmdSize);
    switch (cmd) {
        case cmdReserve:
            g_settings.reserve = !g_settings.reserve;
            SaveSettings();
            RegisterAppBar(false);
            RegisterAppBar(true);
            break;
        case cmdNew: g_apps.Launch(key); break;
        case cmdPin: g_apps.TogglePin(key); Rebuild(); break;
        case cmdClose: g_apps.CloseAll(key); break;
        case cmdLiquid: case cmdFrosted:
            g_settings.liquid = cmd == cmdLiquid;
            SaveSettings();
            g_backdrop.Invalidate();
            PanelAppearanceChanged();
            Wake();
            break;
        case cmdLive: g_settings.liveGlass = !g_settings.liveGlass; SaveSettings(); ApplyCaptureMode(); Wake(); break;
        case cmdHide: g_settings.hideTaskbar = !g_settings.hideTaskbar; SaveSettings(); ApplyTaskbarMode(); break;
        case cmdStartup: SetStartWithWindows(!StartsWithWindows()); break;
        case cmdTaskMgr: OpenUri(L"taskmgr.exe"); break;
        case cmdQuit: LogLine(L"Quit from menu"); QuitApp(); break;
    }
}

void Click(int index) {
    if (index < 0) return;
    const Item it = g_items[index];
    if (it.kind != Kind::TrayArrow && it.kind != Kind::Control && it.kind != Kind::Clock) PanelHide();
    if (it.kind == Kind::Control) FlyoutHide();
    if (it.kind == Kind::TrayArrow) {
        // Close the control panel without closing the pop-up we are about to toggle.
        if (HWND panel = FindWindowW(L"GlassDockPanel", nullptr)) if (IsWindowVisible(panel)) PanelHide();
    }
    if (it.kind == Kind::TrayArrow) {
        FlyoutToggle(g_winX + static_cast<int>(it.x + it.w / 2),
                     g_winY + g_winH - static_cast<int>(S(kDockH + kBottom + 10)), g_dpiScale);
        Wake();
        return;
    }
    switch (it.kind) {
        case Kind::Start: SendKey(VK_LWIN); break;
        case Kind::App: {
            const DockApp* a = FindApp(it.key);
            if (a && a->windows.empty()) {
                g_bounceKey = it.key;
                g_bounceStart = GetTickCount64();
            }
            g_apps.Activate(it.key);
            break;
        }
        case Kind::Control:
            PanelToggle(g_winX + static_cast<int>(it.x + it.w / 2 + 170 * g_dpiScale),
                        g_winY + g_winH - static_cast<int>(S(kDockH + kBottom + 12)), g_dpiScale);
            break;
        case Kind::Clock: {
            // Win+N opens the Windows notification centre and calendar.
            INPUT in[4]{};
            for (auto& i : in) i.type = INPUT_KEYBOARD;
            in[0].ki.wVk = VK_LWIN; in[1].ki.wVk = 'N';
            in[2].ki.wVk = 'N'; in[2].ki.dwFlags = KEYEVENTF_KEYUP;
            in[3].ki.wVk = VK_LWIN; in[3].ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(4, in, sizeof(INPUT));
            break;
        }
        default: break;
    }
    Wake();
}

LRESULT CALLBACK DockProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_taskbarCreated && g_taskbarCreated) {
        // Explorer restarted (or our own request for tray icons): register again.
        RegisterAppBar(false);
        RegisterAppBar(true);
        ApplyTaskbarMode();
        return 0;
    }
    if (msg == g_shellHook && g_shellHook) {
        SetTimer(hwnd, kRefreshTimer, 80, nullptr);
        return 0;
    }
    switch (msg) {
        case WM_TIMER:
            if (wp == kFrameTimer) Frame();
            else if (wp == kEdgeTimer) WatchEdge();
            else if (wp == kScreenTimer) { TrayKeepOnTop(); CheckFullscreen(); }
            else if (wp == kRefreshTimer) {
                SetTimer(hwnd, kRefreshTimer, 700, nullptr);
                TrayKeepOnTop();
                bool apps = g_apps.Refresh();
                auto tray = TrayIcons();
                bool sameTray = tray.size() == g_trayIcons.size() &&
                    std::equal(tray.begin(), tray.end(), g_trayIcons.begin(), [](const TrayIcon& a, const TrayIcon& b) {
                        return a.id == b.id && a.image == b.image && a.tip == b.tip;
                    });
                if (apps || !sameTray) { BuildItems(); PlaceWindow(); Wake(); }
                static int ticks = 0;
                if (++ticks % 14 == 0) { SystemRefresh(false); Wake(); }  // about every 10 s
                if (ticks == 3) CheckCapture();
                std::wstring clock = ClockText();
                if (clock != g_clockText) { g_clockText = clock; Wake(); }
                if (g_settings.hideTaskbar) ApplyTaskbarMode();
            }
            return 0;
        case WM_MOUSEMOVE: {
            float x = static_cast<float>(GET_X_LPARAM(lp)), y = static_cast<float>(GET_Y_LPARAM(lp));
            if (!g_inside) {
                TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&t);
                g_inside = true;
            }
            g_mouseX = x;
            g_hoverItem = HitTest(x, y);
            Wake();
            return 0;
        }
        case WM_MOUSELEAVE:
            g_inside = false;
            g_hoverItem = -1;
            Wake();
            return 0;
        case WM_LBUTTONUP:
            Click(HitTest(static_cast<float>(GET_X_LPARAM(lp)), static_cast<float>(GET_Y_LPARAM(lp))));
            return 0;
        case WM_MBUTTONUP: {
            int i = HitTest(static_cast<float>(GET_X_LPARAM(lp)), static_cast<float>(GET_Y_LPARAM(lp)));
            if (i >= 0 && g_items[i].kind == Kind::App) g_apps.Launch(g_items[i].key);
            return 0;
        }
        case WM_RBUTTONUP:
            PanelHide();
            ShowMenu(HitTest(static_cast<float>(GET_X_LPARAM(lp)), static_cast<float>(GET_Y_LPARAM(lp))));
            return 0;
        case WM_MOUSEWHEEL:
            if ((GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) || GetAsyncKeyState(VK_CONTROL) < 0)
                SetSize(g_settings.size + (GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 5 : -5));
            return 0;
        case WM_APP_TRAY:
            SetTimer(hwnd, kRefreshTimer, 100, nullptr);
            g_dirty = true;
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_APP_APPBAR:
            if (wp == ABN_FULLSCREENAPP) CheckFullscreen();
            return 0;
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            g_dpiScale = DpiScaleFor(hwnd);
            ReloadWallpaper();
            g_backdrop.Invalidate();
            Rebuild();
            RegisterAppBar(true);
            return 0;
        case WM_SETTINGCHANGE:
            if (wp == SPI_SETDESKWALLPAPER) { ReloadWallpaper(); g_backdrop.Invalidate(); }
            Wake();
            return 0;
        case WM_ENDSESSION:
            if (wp) { LogLine(L"Windows is signing out"); QuitApp(); }
            return 0;
        case WM_CLOSE:
            LogLine(L"Asked to close by another program");
            QuitApp();
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

HWND CreateDock() {
    WNDCLASSW wc{};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = DockProc;
    wc.hInstance = g_instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"GlassDockWindow";
    RegisterClassW(&wc);
    g_dock = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
                             wc.lpszClassName, L"GlassDock", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, g_instance, nullptr);
    if (!g_dock) return nullptr;
    g_dpiScale = g_scale = DpiScaleFor(g_dock);
    g_apps.LoadPins();
    g_clockText = ClockText();
    Rebuild();
    ApplyCaptureMode();
    RegisterAppBar(true);
    UpdateBackdrop();
    Draw();  // starts fully below the edge, then slides in
    g_slide.To(true);
    ShowWindow(g_dock, SW_SHOWNOACTIVATE);
    LogLine(L"Dock shown");

    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_shellHook = RegisterWindowMessageW(L"SHELLHOOK");
    RegisterShellHookWindow(g_dock);
    SetTimer(g_dock, kRefreshTimer, 700, nullptr);
    SetTimer(g_dock, kScreenTimer, 250, nullptr);
    SetFrameRate(33);
    g_eventHooks[0] = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, OnShellEvent, 0, 0,
                                      WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    g_eventHooks[1] = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, OnShellEvent, 0, 0,
                                      WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    TrayStart(g_dock);
    return g_dock;
}

void DestroyDock() {
    if (!g_dock) return;
    TrayStop();
    for (auto hook : g_eventHooks) if (hook) UnhookWinEvent(hook);
    KillTimer(g_dock, kFrameTimer);
    KillTimer(g_dock, kScreenTimer);
    KillTimer(g_dock, kRefreshTimer);
    DeregisterShellHookWindow(g_dock);
    RegisterAppBar(false);
    DestroyWindow(g_dock);
    g_dock = nullptr;
}

void DockRelayout() { if (g_dock) Rebuild(); }
