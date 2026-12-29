#include "input.h"

namespace {

struct State { bool done = false, ok = false; HWND edit = nullptr; };

LRESULT CALLBACK InputProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    State* s = reinterpret_cast<State*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (s && msg == WM_COMMAND && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL)) {
        s->ok = LOWORD(wp) == IDOK;
        s->done = true;
        return 0;
    }
    if (s && msg == WM_CLOSE) { s->done = true; return 0; }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

bool AskNumber(HWND owner, const wchar_t* title, const wchar_t* prompt, int low, int high, int& value) {
    static bool open = false;
    if (open) return false;
    WNDCLASSW wc{};
    wc.lpfnWndProc = InputProc;
    wc.hInstance = g_instance;
    wc.lpszClassName = L"GlassDockInput";
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wc);

    const float k = DpiScaleFor(owner);
    auto S = [k](int v) { return static_cast<int>(v * k); };
    RECT r{0, 0, S(300), S(128)};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU, ex = WS_EX_TOPMOST | WS_EX_DLGMODALFRAME;
    AdjustWindowRectEx(&r, style, FALSE, ex);
    int w = r.right - r.left, h = r.bottom - r.top;
    HWND hwnd = CreateWindowExW(ex, wc.lpszClassName, title, style, (GetSystemMetrics(SM_CXSCREEN) - w) / 2,
                                (GetSystemMetrics(SM_CYSCREEN) - h) / 2, w, h, nullptr, nullptr, g_instance, nullptr);
    if (!hwnd) return false;
    State state;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&state));

    HFONT font = CreateFontW(-S(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    auto child = [&](const wchar_t* cls, const std::wstring& text, DWORD flags, int x, int y, int cw, int ch, int id) {
        HWND c = CreateWindowExW(wcscmp(cls, L"EDIT") ? 0 : WS_EX_CLIENTEDGE, cls, text.c_str(), WS_CHILD | WS_VISIBLE | flags,
                                 S(x), S(y), S(cw), S(ch), hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                 g_instance, nullptr);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        return c;
    };
    std::wstring label = std::wstring(prompt) + L" (" + std::to_wstring(low) + L" to " + std::to_wstring(high) + L")";
    child(L"STATIC", label, 0, 16, 14, 268, 22, 0);
    state.edit = child(L"EDIT", std::to_wstring(value), WS_TABSTOP | ES_NUMBER, 16, 42, 268, 28, 100);
    child(L"BUTTON", L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, 112, 86, 82, 28, IDOK);
    child(L"BUTTON", L"Cancel", WS_TABSTOP, 202, 86, 82, 28, IDCANCEL);

    open = true;
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    SetFocus(state.edit);
    SendMessageW(state.edit, EM_SETSEL, 0, -1);
    MSG msg;
    while (!state.done) {
        BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) {  // the dock is quitting: pass that on
            if (got == 0) PostQuitMessage(static_cast<int>(msg.wParam));
            break;
        }
        if (IsDialogMessageW(hwnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    wchar_t text[16] = L"";
    GetWindowTextW(state.edit, text, 16);
    DestroyWindow(hwnd);
    DeleteObject(font);
    open = false;
    if (!state.ok || !text[0]) return false;
    value = std::clamp(_wtoi(text), low, high);  // out-of-range numbers snap to the limit
    return true;
}
