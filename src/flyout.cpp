// The pop-up behind the dock's up arrow: app tray icons in a small glass grid.
#include "gfx.h"
#include "tray.h"
#include "ui.h"
#include "anim.h"

using namespace Gdiplus;

namespace {

constexpr UINT_PTR kTimer = 1, kMotionTimer = 2;
constexpr float kCell = 40, kPad = 8, kName = 22;
constexpr int kColumns = 5;

HWND g_window = nullptr;
Surface g_canvas;
Backdrop g_backdrop;
std::vector<TrayIcon> g_icons;
float g_scale = 1;
int g_centre = 0, g_bottom = 0, g_x = 0, g_y = 0, g_hover = -1;
bool g_live = false;

float S(float v) { return v * g_scale; }

int Columns() { return std::clamp(static_cast<int>(g_icons.size()), 3, kColumns); }

int IconAt(int x, int y) {
    float cx = (x - S(kPad)) / S(kCell), cy = (y - S(kPad)) / S(kCell);
    if (cx < 0 || cy < 0 || cx >= Columns()) return -1;
    int i = static_cast<int>(cy) * Columns() + static_cast<int>(cx);
    return i < static_cast<int>(g_icons.size()) ? i : -1;
}

bool UpdateBackdrop() {
    int pad = static_cast<int>(S(24));
    RECT rc{g_x - pad, g_y - pad, g_x + g_canvas.Width() + pad, g_y + g_canvas.Height() + pad};
    return g_backdrop.Update(rc, g_live, static_cast<int>(S(g_settings.liquid ? 7.f : 16.f) * std::clamp((100 - g_settings.clear) / 50.f, 0.4f, 1.f)));
}

Motion g_motion;

void PresentMoving() {
    float v = g_motion.Value();
    Present(g_window, g_canvas, g_x, g_y + static_cast<int>((1 - v) * 18 * g_scale), static_cast<BYTE>(v * 255));
}

void StepMotion() {
    g_motion.Advance(170);
    PresentMoving();
    if (g_motion.Moving()) return;
    KillTimer(g_window, kMotionTimer);
    if (g_motion.Gone()) ShowWindow(g_window, SW_HIDE);
}

void Render() {
    g_icons = TrayIcons();
    if (g_icons.empty()) { FlyoutHide(); return; }
    int rows = (static_cast<int>(g_icons.size()) + Columns() - 1) / Columns();
    int width = static_cast<int>(S(kPad * 2 + Columns() * kCell));
    int height = static_cast<int>(S(kPad * 2 + rows * kCell + kName));
    bool resized = width != g_canvas.Width() || height != g_canvas.Height();
    g_canvas.Resize(width, height);
    int sw = GetSystemMetrics(SM_CXSCREEN);
    g_x = std::clamp(g_centre - width / 2, 4, std::max(4, sw - width - 4));
    g_y = std::max(0, g_bottom - height);
    if (resized || !g_backdrop.Valid()) UpdateBackdrop();
    g_canvas.Clear();
    static bool dark = false;
    dark = DarkBehind(g_backdrop, POINT{g_x, g_y}, 0, 0, static_cast<float>(width), static_cast<float>(height),
                      SystemUsesLightTheme(), dark);
    const bool light = !dark;
    DrawGlass(g_canvas, g_backdrop, POINT{g_x, g_y}, 0, 0, static_cast<float>(width), static_cast<float>(height),
              S(18), g_scale, g_settings.liquid, light, false);
    Graphics g(g_canvas.Image());
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    Color ink = light ? Color(235, 20, 20, 26) : Color(245, 255, 255, 255);
    for (int i = 0; i < static_cast<int>(g_icons.size()); ++i) {
        float x = S(kPad + (i % Columns()) * kCell), y = S(kPad + (i / Columns()) * kCell);
        if (i == g_hover)
            FillRound(g, light ? Color(70, 0, 0, 0) : Color(55, 255, 255, 255), x + S(2), y + S(2), S(kCell - 4), S(kCell - 4), S(9));
        Bitmap* image = g_icons[i].image.get();
        // Show the app's own pixels unscaled when they are a sensible size; that is sharpest.
        float size = static_cast<float>(image->GetWidth());
        if (size < S(16) * 0.9f || size > S(24)) size = S(20);
        DrawIconOn(g, g_icons[i].image, RectF(std::floor(x + (S(kCell) - size) / 2), std::floor(y + (S(kCell) - size) / 2), size, size), dark);
    }
    if (g_hover >= 0 && g_hover < static_cast<int>(g_icons.size())) {
        const std::wstring& tip = g_icons[g_hover].tip;
        DrawLabel(g, tip.substr(0, tip.find(L'\n')), S(kPad), height - S(kName + 4), width - S(kPad * 2), S(kName),
                  S(11), ink, false, StringAlignmentCenter);
    }
    PresentMoving();
}

LRESULT CALLBACK FlyoutProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
    switch (msg) {
        case WM_TIMER:
            if (wp == kMotionTimer) { StepMotion(); return 0; }
            if (!g_motion.Shown()) return 0;
            if (UpdateBackdrop() || TrayIcons().size() != g_icons.size()) Render();
            return 0;
        case WM_MOUSEMOVE: {
            int i = IconAt(x, y);
            if (i != g_hover) { g_hover = i; Render(); }
            return 0;
        }
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
        case WM_LBUTTONDBLCLK: {
            int i = IconAt(x, y);
            if (i < 0) return 0;
            std::wstring id = g_icons[i].id;
            if (!g_icons[i].program.empty()) {  // known only from Windows' records
                TrayOpen(id);
                FlyoutHide();
                return 0;
            }
            POINT p;
            GetCursorPos(&p);
            if (msg == WM_LBUTTONUP) { TrayClick(id, WM_LBUTTONDOWN, p); TrayClick(id, WM_LBUTTONUP, p); }
            else if (msg == WM_RBUTTONUP) { TrayClick(id, WM_RBUTTONDOWN, p); TrayClick(id, WM_RBUTTONUP, p); FlyoutHide(); }
            else TrayClick(id, WM_LBUTTONDBLCLK, p);
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) FlyoutHide();
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) FlyoutHide();  // clicked somewhere else
            return 0;
        case WM_CLOSE:
            FlyoutHide();
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

void FlyoutHide() {
    if (!g_window || !IsWindowVisible(g_window) || !g_motion.Shown()) return;
    KillTimer(g_window, kTimer);
    g_motion.To(false);
    SetTimer(g_window, kMotionTimer, 10, nullptr);
}

void FlyoutToggle(int centreX, int bottom, float scale) {
    if (!g_window) {
        WNDCLASSW wc{};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = FlyoutProc;
        wc.hInstance = g_instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"GlassDockFlyout";
        RegisterClassW(&wc);
        g_window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName,
                                   L"GlassDock tray", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, g_instance, nullptr);
        if (!g_window) return;
    }
    if (IsWindowVisible(g_window) && g_motion.Shown()) { FlyoutHide(); return; }
    g_live = g_settings.liveGlass && SetWindowDisplayAffinity(g_window, 0x11) != 0;
    g_live = g_live && !g_captureSeesDock;
    if (!g_settings.liveGlass) SetWindowDisplayAffinity(g_window, WDA_NONE);
    g_scale = scale;
    g_centre = centreX;
    g_bottom = bottom;
    g_hover = -1;
    g_backdrop.Invalidate();
    g_motion.To(true);
    Render();
    ShowWindow(g_window, SW_SHOW);
    SetTimer(g_window, kMotionTimer, 10, nullptr);
    SetForegroundWindow(g_window);
    SetTimer(g_window, kTimer, g_live ? 60 : 250, nullptr);
}
