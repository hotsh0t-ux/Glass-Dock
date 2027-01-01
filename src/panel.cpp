// The Mac-style control panel.
#include "gfx.h"
#include "icons.h"
#include "system.h"
#include "ui.h"
#include "anim.h"

using namespace Gdiplus;

namespace {

enum class Hit {
    None, WifiToggle, WifiList, BtToggle, BtOpen, Airplane, Focus, Night,
    Brightness, Mute, Volume, Output, Prev, Play, Next, Back, Network, WifiSettings, Location, Power
};

struct Zone { RectF r; Hit hit; int index; };

constexpr UINT_PTR kTimer = 1, kMotionTimer = 2;
constexpr float kW = 340, kMainH = 492, kListRow = 38;

HWND g_panel = nullptr;
Surface g_canvas;
Backdrop g_backdrop;
std::vector<Zone> g_zones;
float g_scale = 1;
int g_right = 0, g_bottom = 0, g_x = 0, g_y = 0;
bool g_listView = false;
bool g_affinityOk = false;
Hit g_drag = Hit::None;
RectF g_volumeTrack, g_brightTrack;
float g_volume = 0;
bool g_muted = false, g_hasAudio = false;
ULONGLONG g_shownAt = 0;

float S(float v) { return v * g_scale; }
bool Live() { return g_settings.liveGlass && g_affinityOk && !g_captureSeesDock; }

struct Theme { Color ink, dim, tile, off, track; };
bool g_darkBehind = false;
Theme Colors() {
    if (!g_darkBehind)
        return {Color(235, 20, 20, 26), Color(150, 20, 20, 26), Color(150, 255, 255, 255), Color(45, 0, 0, 0), Color(45, 0, 0, 0)};
    return {Color(245, 255, 255, 255), Color(160, 255, 255, 255), Color(46, 255, 255, 255), Color(55, 255, 255, 255), Color(60, 255, 255, 255)};
}
const Color kBlue(255, 10, 122, 255), kOrange(255, 255, 149, 0), kIndigo(255, 94, 92, 230);

// How many waves the speaker shows.
int Waves(float volume) { return volume <= 0 ? 0 : volume < 0.34f ? 1 : volume < 0.67f ? 2 : 3; }

void Circle(Graphics& g, const Theme& t, float x, float y, float d, bool on, Icon icon,
            const Color& lit = kBlue, int level = 3) {
    SolidBrush fill(on ? lit : t.off);
    g.FillEllipse(&fill, x, y, d, d);
    DrawIcon(g, icon, x + d / 2, y + d / 2, d * 0.58f, on ? Color(255, 255, 255, 255) : t.ink, level);
}

void Zone_(float x, float y, float w, float h, Hit hit, int index = 0) {
    g_zones.push_back({RectF(x, y, w, h), hit, index});
}

void Tile(Graphics& g, const Theme& t, float x, float y, float w, float h) {
    FillRound(g, t.tile, x, y, w, h, S(16));
}

RectF Slider(Graphics& g, const Theme& t, float x, float y, float w, float value, bool enabled) {
    float h = S(22);
    FillRound(g, t.track, x, y, w, h, h / 2);
    if (enabled) {
        float fill = h + (w - h) * std::clamp(value, 0.f, 1.f);
        FillRound(g, Color(235, 255, 255, 255), x, y, fill, h, h / 2);
        SolidBrush knob(Color(255, 255, 255, 255));
        Pen rim(Color(50, 0, 0, 0), S(1));
        g.FillEllipse(&knob, x + fill - h, y, h, h);
        g.DrawEllipse(&rim, x + fill - h, y, h, h);
    }
    return RectF(x, y, w, h);
}

void DrawMain(Graphics& g, const SystemState& st) {
    Theme t = Colors();
    const float m = S(12);

    // Connectivity tile
    Tile(g, t, m, m, S(172), S(164));
    auto row = [&](float y, bool on, Icon icon, const wchar_t* title, const std::wstring& sub,
                   const Color& lit = kBlue) {
        Circle(g, t, m + S(10), y, S(36), on, icon, lit);
        DrawLabel(g, title, m + S(52), y, S(116), S(19), S(13), t.ink, true);
        DrawLabel(g, sub, m + S(52), y + S(18), S(116), S(17), S(11), t.dim);
    };
    std::wstring wifi = !st.wifiPresent ? L"Not available" : !st.wifiOn ? L"Off" : st.ssid.empty() ? L"On" : st.ssid;
    row(m + S(12), st.wifiOn, Icon::Wifi, L"Wi-Fi", wifi);
    Zone_(m + S(10), m + S(12), S(36), S(36), Hit::WifiToggle);
    Zone_(m + S(50), m + S(8), S(120), S(44), Hit::WifiList);
    row(m + S(64), st.btOn, Icon::Bluetooth, L"Bluetooth", !st.btPresent ? L"Not available" : !st.btOn ? L"Off" : st.btDevice.empty() ? L"On" : st.btDevice);
    Zone_(m + S(10), m + S(64), S(36), S(36), Hit::BtToggle);
    Zone_(m + S(50), m + S(60), S(120), S(44), Hit::BtOpen);
    row(m + S(116), st.airplane == 1, Icon::Plane, L"Airplane",
        st.airplane < 0 ? L"Open settings" : st.airplane ? L"On" : L"Off", kOrange);
    Zone_(m + S(6), m + S(112), S(162), S(44), Hit::Airplane);

    // Focus and night light
    auto small = [&](float y, Icon icon, const wchar_t* a, const wchar_t* b, Hit hit, bool on, const Color& lit) {
        float x = m + S(182);
        Tile(g, t, x, y, S(134), S(77));
        Circle(g, t, x + S(10), y + S(21), S(34), on, icon, lit);
        DrawLabel(g, a, x + S(50), y + S(20), S(84), S(18), S(12), t.ink, true);
        DrawLabel(g, b, x + S(50), y + S(38), S(84), S(18), S(12), t.ink, true);
        Zone_(x, y, S(134), S(77), hit);
    };
    small(m, Icon::Moon, L"Do Not", L"Disturb", Hit::Focus, st.dnd == 1, kIndigo);
    small(m + S(87), Icon::Night, L"Night", L"Light", Hit::Night, st.night == 1, kOrange);

    // Display
    float y = m + S(174);
    Tile(g, t, m, y, S(316), S(70));
    DrawLabel(g, L"Display", m + S(12), y + S(7), S(200), S(20), S(13), t.ink, true);
    DrawIcon(g, Icon::Sun, m + S(22), y + S(45), S(20), t.ink);
    bool canDim = st.brightness >= 0;
    g_brightTrack = Slider(g, t, m + S(40), y + S(34), S(264), st.brightness / 100.f, canDim);
    if (!canDim) DrawLabel(g, L"Not adjustable on this screen", g_brightTrack.X, g_brightTrack.Y,
                           g_brightTrack.Width, g_brightTrack.Height, S(11), t.dim, false, StringAlignmentCenter);
    else Zone_(g_brightTrack.X, g_brightTrack.Y - S(6), g_brightTrack.Width, S(34), Hit::Brightness);

    // Sound
    y += S(80);
    Tile(g, t, m, y, S(316), S(70));
    DrawLabel(g, L"Sound", m + S(12), y + S(7), S(200), S(20), S(13), t.ink, true);
    DrawIcon(g, g_muted ? Icon::Muted : Icon::Speaker, m + S(22), y + S(45), S(21), t.ink, Waves(g_volume));
    Zone_(m + S(8), y + S(31), S(30), S(30), Hit::Mute);
    g_volumeTrack = Slider(g, t, m + S(40), y + S(34), S(236), g_muted ? 0 : g_volume, g_hasAudio);
    Zone_(g_volumeTrack.X, g_volumeTrack.Y - S(6), g_volumeTrack.Width, S(34), Hit::Volume);
    Circle(g, t, m + S(282), y + S(32), S(26), false, Icon::Chevron);
    Zone_(m + S(280), y + S(30), S(32), S(32), Hit::Output);

    // Media: what is playing, with controls for it
    y += S(80);
    Tile(g, t, m, y, S(316), S(100));
    float artX = m + S(10), artY = y + S(10), side = S(46);
    if (st.media && st.art) {
        g.DrawImage(st.art.get(), RectF(artX, artY, side, side));
    } else {
        FillRound(g, Color(50, 128, 128, 140), artX, artY, side, side, S(9));
        DrawIcon(g, Icon::Note, artX + side / 2, artY + side / 2, S(22), t.dim);
    }
    std::wstring who = st.artist;
    if (who.empty()) who = st.player;
    else if (!st.player.empty()) who += L" \u00b7 " + st.player;
    DrawLabel(g, st.media ? st.title : L"Nothing playing", m + S(66), y + S(13), S(240), S(20), S(13), t.ink, true);
    DrawLabel(g, st.media ? who : L"Play music or a video to see it here", m + S(66), y + S(33), S(240), S(18), S(11), t.dim);
    const Icon icons[] = {Icon::Prev, st.media && st.playing ? Icon::Pause : Icon::Play, Icon::Next};
    const Hit hits[] = {Hit::Prev, Hit::Play, Hit::Next};
    for (int i = 0; i < 3; ++i) {
        float x = m + S(80) + i * S(56);
        DrawIcon(g, icons[i], x + S(22), y + S(78), S(24), t.ink);
        Zone_(x, y + S(60), S(44), S(36), hits[i]);
    }

    SYSTEM_POWER_STATUS power{};
    y += S(106);
    if (GetSystemPowerStatus(&power) && power.BatteryLifePercent <= 100 && !(power.BatteryFlag & 128)) {
        Tile(g, t, m, y, S(316), S(28));
        DrawBattery(g, m + S(14), y + S(8), S(24), S(12), power.BatteryLifePercent, power.ACLineStatus == 1, t.ink);
        std::wstring text = L"Battery " + std::to_wstring(power.BatteryLifePercent) + L"%" +
                            (power.ACLineStatus == 1 ? L" \u00b7 plugged in" : L"");
        DrawLabel(g, text, m + S(48), y, S(250), S(28), S(12), t.ink);
        Zone_(m, y, S(316), S(28), Hit::Power);
    }
}

int ListCount(const SystemState& st) { return static_cast<int>(std::min<size_t>(st.networks.size(), 7)); }

float ListHeight(const SystemState& st) {
    return 12 + 48 + std::max(ListCount(st), 1) * kListRow + 50 + 12;
}

void DrawList(Graphics& g, const SystemState& st) {
    Theme t = Colors();
    const float m = S(12);
    Circle(g, t, m, m + S(6), S(28), false, Icon::Back);
    Zone_(m, m, S(40), S(40), Hit::Back);
    DrawLabel(g, L"Wi-Fi", m + S(40), m, S(180), S(40), S(15), t.ink, true);
    // Switch
    float sx = m + S(268), sy = m + S(8);
    FillRound(g, st.wifiOn ? kBlue : t.off, sx, sy, S(46), S(24), S(12));
    SolidBrush knob(Color(255, 255, 255, 255));
    g.FillEllipse(&knob, sx + (st.wifiOn ? S(24) : S(2)), sy + S(2), S(20), S(20));
    Zone_(sx, sy - S(6), S(48), S(36), Hit::WifiToggle);

    float y = m + S(48);
    int count = ListCount(st);
    Tile(g, t, m, y, S(316), std::max(count, 1) * S(kListRow));
    if (st.wifiListBlocked) {
        DrawLabel(g, L"Turn on location access to list networks", m, y, S(316), S(kListRow), S(12), t.ink, false, StringAlignmentCenter);
        Zone_(m, y, S(316), S(kListRow), Hit::Location);
    } else if (count == 0) {
        DrawLabel(g, st.wifiOn ? L"Searching for networks\u2026" : L"Wi-Fi is off", m, y, S(316), S(kListRow), S(12), t.dim, false, StringAlignmentCenter);
    }
    for (int i = 0; i < count && !st.wifiListBlocked; ++i) {
        const WifiNetwork& n = st.networks[i];
        float ry = y + i * S(kListRow);
        Circle(g, t, m + S(8), ry + S(6), S(26), n.connected, Icon::Wifi, kBlue, n.signal < 34 ? 1 : n.signal < 67 ? 2 : 3);
        DrawLabel(g, n.ssid, m + S(42), ry, S(200), S(kListRow), S(13), n.signal < 25 ? t.dim : t.ink, n.connected);
        if (n.secured) DrawIcon(g, Icon::Lock, m + S(270), ry + S(19), S(15), t.dim);
        if (n.connected) DrawIcon(g, Icon::Check, m + S(296), ry + S(19), S(15), t.ink);
        Zone_(m, ry, S(316), S(kListRow), Hit::Network, i);
    }
    y += std::max(count, 1) * S(kListRow) + S(10);
    Tile(g, t, m, y, S(316), S(40));
    DrawLabel(g, L"Wi-Fi settings\u2026", m + S(14), y, S(260), S(40), S(13), t.ink);
    Zone_(m, y, S(316), S(40), Hit::WifiSettings);
}

bool UpdateBackdrop() {
    int pad = static_cast<int>(S(28));
    RECT rc{g_x - pad, g_y - pad, g_x + g_canvas.Width() + pad, g_y + g_canvas.Height() + pad};
    return g_backdrop.Update(rc, Live(), static_cast<int>(S(g_settings.liquid ? 7.f : 16.f) * std::clamp((100 - g_settings.clear) / 50.f, 0.4f, 1.f)));
}

Motion g_motion;

void PresentMoving() {
    float v = g_motion.Value();
    Present(g_panel, g_canvas, g_x, g_y + static_cast<int>((1 - v) * 18 * g_scale), static_cast<BYTE>(v * 255));
}

void StepMotion() {
    g_motion.Advance(170);
    PresentMoving();
    if (g_motion.Moving()) return;
    KillTimer(g_panel, kMotionTimer);
    if (g_motion.Gone()) ShowWindow(g_panel, SW_HIDE);
}

void Render() {
    SystemState st = SystemSnapshot();
    SYSTEM_POWER_STATUS power{};
    bool battery = GetSystemPowerStatus(&power) && power.BatteryLifePercent <= 100 && !(power.BatteryFlag & 128);
    float h = g_listView ? ListHeight(st) : battery ? kMainH : kMainH - 34;
    int width = static_cast<int>(S(kW)), height = static_cast<int>(S(h));
    bool resized = width != g_canvas.Width() || height != g_canvas.Height();
    g_canvas.Resize(width, height);
    int sw = GetSystemMetrics(SM_CXSCREEN);
    g_x = std::clamp(g_right - width, static_cast<int>(S(8)), std::max(static_cast<int>(S(8)), sw - width - static_cast<int>(S(8))));
    g_y = std::max(0, g_bottom - height);
    if (resized || !g_backdrop.Valid()) UpdateBackdrop();
    g_canvas.Clear();
    g_darkBehind = DarkBehind(g_backdrop, POINT{g_x, g_y}, 0, 0, static_cast<float>(width), static_cast<float>(height),
                              SystemUsesLightTheme(), g_darkBehind);
    DrawGlass(g_canvas, g_backdrop, POINT{g_x, g_y}, 0, 0, static_cast<float>(width), static_cast<float>(height),
              S(24), g_scale, g_settings.liquid, !g_darkBehind, false);
    g_zones.clear();
    Graphics g(g_canvas.Image());
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    if (g_listView) DrawList(g, st);
    else DrawMain(g, st);
    PresentMoving();
}

void ReadAudio() { g_hasAudio = GetVolume(g_volume, g_muted); }

void DragTo(float x) {
    const RectF& r = g_drag == Hit::Volume ? g_volumeTrack : g_brightTrack;
    float v = std::clamp((x - r.X - r.Height / 2) / (r.Width - r.Height), 0.f, 1.f);
    if (g_drag == Hit::Volume) {
        SetVolume(v);
        g_volume = v;
        if (v > 0) g_muted = false;
    } else {
        SystemSetBrightness(static_cast<int>(v * 100 + 0.5f));
    }
    Render();
}

void Press(float x, float y) {
    Zone zone{RectF(), Hit::None, 0};
    for (const auto& z : g_zones)
        if (z.r.Contains(x, y)) { zone = z; break; }
    SystemState st = SystemSnapshot();
    auto open = [](const wchar_t* uri) { PanelHide(); OpenUri(uri); };
    switch (zone.hit) {
        case Hit::WifiToggle: if (st.wifiPresent) SystemSetWifi(!st.wifiOn); break;
        case Hit::WifiList: g_listView = true; SystemRefresh(true); break;
        case Hit::BtToggle: if (st.btPresent) SystemSetBluetooth(!st.btOn); break;
        case Hit::BtOpen: open(L"ms-settings:bluetooth"); return;
        case Hit::Airplane:
            if (st.airplane < 0) { open(L"ms-settings:network-airplanemode"); return; }
            SystemSetAirplane(!st.airplane);
            break;
        case Hit::Focus:
            if (st.dnd < 0) { open(L"ms-settings:notifications"); return; }
            SystemSetDnd(!st.dnd);
            break;
        case Hit::Night:
            if (st.night < 0) { open(L"ms-settings:nightlight"); return; }
            SystemSetNight(!st.night);
            break;
        case Hit::Power: open(L"ms-settings:powersleep"); return;
        case Hit::Output: open(L"ms-settings:sound"); return;
        case Hit::WifiSettings: open(L"ms-settings:network-wifi"); return;
        case Hit::Location: open(L"ms-settings:privacy-location"); return;
        case Hit::Mute: SetMuted(!g_muted); g_muted = !g_muted; break;
        case Hit::Brightness:
        case Hit::Volume:
            g_drag = zone.hit;
            SetCapture(g_panel);
            DragTo(x);
            return;
        case Hit::Prev: SystemMediaCommand(VK_MEDIA_PREV_TRACK); break;
        case Hit::Play: SystemMediaCommand(VK_MEDIA_PLAY_PAUSE); break;
        case Hit::Next: SystemMediaCommand(VK_MEDIA_NEXT_TRACK); break;
        case Hit::Back: g_listView = false; break;
        case Hit::Network:
            if (zone.index < static_cast<int>(st.networks.size())) {
                const WifiNetwork& n = st.networks[zone.index];
                if (n.connected) break;
                if (!n.profile.empty()) SystemConnect(n.profile);
                else open(L"ms-availablenetworks:");  // Windows asks for the password
            }
            break;
        default: return;
    }
    Render();
}

LRESULT CALLBACK PanelProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_TIMER:
            if (wp == kMotionTimer) { StepMotion(); return 0; }
            if (!g_motion.Shown()) return 0;
            if (IsWindowVisible(hwnd)) {
                static int ticks = 0;
                ++ticks;
                bool changed = UpdateBackdrop();
                if (ticks % 10 == 0 && g_drag == Hit::None) {
                    float v = g_volume; bool m = g_muted;
                    ReadAudio();
                    changed |= v != g_volume || m != g_muted;
                }
                if (ticks % 60 == 0) SystemRefresh(g_listView);
                if (ticks % 16 == 0) SystemRefreshMedia();  // about once a second
                if (changed) Render();
            }
            return 0;
        case WM_APP_SYSUPDATE:
            if (IsWindowVisible(hwnd)) Render();
            return 0;
        case WM_RBUTTONUP: {
            // Right-click any control for its full Windows settings page.
            for (const auto& z : g_zones) {
                if (!z.r.Contains(static_cast<float>(GET_X_LPARAM(lp)), static_cast<float>(GET_Y_LPARAM(lp)))) continue;
                const wchar_t* uri = nullptr;
                switch (z.hit) {
                    case Hit::WifiToggle: case Hit::WifiList: uri = L"ms-settings:network-wifi"; break;
                    case Hit::BtToggle: case Hit::BtOpen: uri = L"ms-settings:bluetooth"; break;
                    case Hit::Airplane: uri = L"ms-settings:network-airplanemode"; break;
                    case Hit::Focus: uri = L"ms-settings:notifications"; break;
                    case Hit::Night: uri = L"ms-settings:nightlight"; break;
                    case Hit::Brightness: uri = L"ms-settings:display"; break;
                    case Hit::Mute: case Hit::Volume: uri = L"ms-settings:sound"; break;
                    default: break;
                }
                if (uri) { PanelHide(); OpenUri(uri); }
                break;
            }
            return 0;
        }
        case WM_LBUTTONDOWN:
            Press(static_cast<float>(GET_X_LPARAM(lp)), static_cast<float>(GET_Y_LPARAM(lp)));
            return 0;
        case WM_MOUSEMOVE:
            if (g_drag != Hit::None) DragTo(static_cast<float>(GET_X_LPARAM(lp)));
            return 0;
        case WM_LBUTTONUP:
        case WM_CAPTURECHANGED:
            if (g_drag != Hit::None) {
                g_drag = Hit::None;
                if (msg == WM_LBUTTONUP) ReleaseCapture();
            }
            return 0;
        case WM_MOUSEWHEEL: {
            float step = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 0.05f : -0.05f;
            SetVolume(g_volume + step);
            ReadAudio();
            Render();
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) PanelHide();
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                // Clicking the dock does not deactivate us, so this is a click elsewhere.
                PanelHide();
            }
            return 0;
        case WM_CLOSE:
            PanelHide();
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

void DrawStatus(Graphics& g, float x, float y, float w, float h, float scale, const Color& ink) {
    SystemState st = SystemSnapshot();
    float level = 0;
    bool muted = false;
    bool audio = GetVolume(level, muted);
    SYSTEM_POWER_STATUS power{};
    bool battery = GetSystemPowerStatus(&power) && power.BatteryLifePercent <= 100 && !(power.BatteryFlag & 128);
    Color faded(90, ink.GetR(), ink.GetG(), ink.GetB());
    float icon = 17 * scale, cy = y + h / 2, cx = x + 9 * scale + icon / 2;
    if (!battery) cx = x + w / 2 - icon * 0.7f;
    DrawIcon(g, st.airplane == 1 ? Icon::Plane : Icon::Wifi, cx, cy, icon,
             st.airplane == 1 || !st.wifiPresent || st.wifiOn ? ink : faded);
    cx += icon * 1.4f;
    DrawIcon(g, !audio || muted || level <= 0 ? Icon::Muted : Icon::Speaker, cx, cy, icon * 1.1f, ink, Waves(level));
    if (battery) {
        float bx = cx + icon * 0.85f;
        DrawBattery(g, bx, cy - 11 * scale, 26 * scale, 12 * scale, power.BatteryLifePercent, power.ACLineStatus == 1, ink);
        DrawLabel(g, std::to_wstring(power.BatteryLifePercent) + L"%", bx - 6 * scale, cy + 3 * scale, 38 * scale,
                  14 * scale, 10.5f * scale, ink, false, StringAlignmentCenter);
    }
}

HWND CreatePanel() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = PanelProc;
    wc.hInstance = g_instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"GlassDockPanel";
    RegisterClassW(&wc);
    g_panel = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName,
                              L"GlassDock Control Panel", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, g_instance, nullptr);
    PanelAppearanceChanged();
    return g_panel;
}

void PanelAppearanceChanged() {
    if (!g_panel) return;
    if (g_settings.liveGlass) g_affinityOk = SetWindowDisplayAffinity(g_panel, 0x11) != 0;
    else { SetWindowDisplayAffinity(g_panel, WDA_NONE); g_affinityOk = false; }
    g_backdrop.Invalidate();
}

void PanelHide() {
    FlyoutHide();
    if (!g_panel || !IsWindowVisible(g_panel) || !g_motion.Shown()) return;
    KillTimer(g_panel, kTimer);
    g_drag = Hit::None;
    g_motion.To(false);
    SetTimer(g_panel, kMotionTimer, 10, nullptr);
    g_shownAt = GetTickCount64();
}

void PanelToggle(int anchorRight, int anchorBottom, float scale) {
    if (!g_panel) return;
    if (IsWindowVisible(g_panel) && g_motion.Shown()) { PanelHide(); return; }
    g_scale = scale;
    g_right = anchorRight;
    g_bottom = anchorBottom;
    g_listView = false;
    ReadAudio();
    SystemRefresh(false);
    SystemRefreshMedia();
    g_backdrop.Invalidate();
    g_motion.To(true);
    Render();
    ShowWindow(g_panel, SW_SHOW);
    SetTimer(g_panel, kMotionTimer, 10, nullptr);
    SetForegroundWindow(g_panel);
    SetTimer(g_panel, kTimer, Live() ? 50 : 100, nullptr);
}
