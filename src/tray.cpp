#include "tray.h"
#include <tlhelp32.h>
#include <shlwapi.h>
#include <map>

using namespace Gdiplus;

namespace {

// Wire format sent by Shell_NotifyIcon: handles are 32 bits wide on every system.
struct WireIcon {
    DWORD cbSize, hWnd, uID, uFlags, uCallbackMessage, hIcon;
    WCHAR szTip[128];
    DWORD dwState, dwStateMask;
    WCHAR szInfo[256];
    DWORD uVersion;
    WCHAR szInfoTitle[64];
    DWORD dwInfoFlags;
    GUID guidItem;
    DWORD hBalloonIcon;
};
struct WireMessage { DWORD signature, message; WireIcon icon; };

HWND g_tray = nullptr, g_notify = nullptr;
std::vector<TrayIcon> g_icons;

HWND Handle(DWORD value) { return reinterpret_cast<HWND>(static_cast<LONG_PTR>(static_cast<LONG>(value))); }

void Changed() { if (g_notify) PostMessageW(g_notify, WM_APP_TRAY, 0, 0); }

// Draws another app's icon over black and over white; the difference is its transparency.
// This works for every icon format and for handles owned by other processes.
std::shared_ptr<Bitmap> CopyImage(HICON icon) {
    int n = 32;  // unless the icon says otherwise: resizing small icons is what blurs them
    ICONINFO info{};
    if (GetIconInfo(icon, &info)) {
        BITMAP bm{};
        if (info.hbmColor && GetObjectW(info.hbmColor, sizeof(bm), &bm) && bm.bmWidth >= 8)
            n = std::min(static_cast<int>(bm.bmWidth), 64);
        if (info.hbmColor) DeleteObject(info.hbmColor);
        if (info.hbmMask) DeleteObject(info.hbmMask);
    }
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), n, -n, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    HDC dc = CreateCompatibleDC(nullptr);
    uint32_t* px = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&px), nullptr, 0);
    std::shared_ptr<Bitmap> result;
    if (bmp) {
        HGDIOBJ old = SelectObject(dc, bmp);
        std::vector<uint32_t> black(n * n), out(n * n);
        memset(px, 0, n * n * 4);
        bool drawn = DrawIconEx(dc, 0, 0, icon, n, n, 0, nullptr, DI_NORMAL) != 0;
        GdiFlush();
        memcpy(black.data(), px, n * n * 4);
        memset(px, 0xff, n * n * 4);
        drawn = drawn && DrawIconEx(dc, 0, 0, icon, n, n, 0, nullptr, DI_NORMAL) != 0;
        GdiFlush();
        if (drawn) {
            for (int i = 0; i < n * n; ++i) {
                int alpha = std::clamp(255 - (static_cast<int>((px[i] >> 8) & 255) -
                                              static_cast<int>((black[i] >> 8) & 255)), 0, 255);
                uint32_t colour = 0;
                for (int shift = 0; shift < 24; shift += 8)
                    colour |= std::min<uint32_t>((black[i] >> shift) & 255, alpha) << shift;
                out[i] = (static_cast<uint32_t>(alpha) << 24) | colour;
            }
            result = std::make_shared<Bitmap>(n, n, PixelFormat32bppPARGB);
            BitmapData data{};
            Rect r(0, 0, n, n);
            if (result->LockBits(&r, ImageLockModeWrite, PixelFormat32bppPARGB, &data) == Ok) {
                for (int y = 0; y < n; ++y)
                    memcpy(static_cast<BYTE*>(data.Scan0) + static_cast<ptrdiff_t>(y) * data.Stride, &out[y * n], n * 4);
                result->UnlockBits(&data);
            } else {
                result.reset();
            }
        }
        SelectObject(dc, old);
        DeleteObject(bmp);
    }
    DeleteDC(dc);
    return result;
}

void Record(const WireMessage& m) {
    const WireIcon& w = m.icon;
    std::wstring id;
    if (w.uFlags & NIF_GUID) {
        wchar_t text[48] = L"";
        StringFromGUID2(w.guidItem, text, 48);
        id = text;
    } else {
        id = std::to_wstring(w.hWnd) + L":" + std::to_wstring(w.uID);
    }
    auto it = std::find_if(g_icons.begin(), g_icons.end(), [&](const TrayIcon& t) { return t.id == id; });

    if (m.message == NIM_DELETE) {
        if (it != g_icons.end()) { g_icons.erase(it); Changed(); }
        return;
    }
    if (m.message == NIM_SETVERSION) {
        if (it != g_icons.end()) it->version = w.uVersion;
        return;
    }
    if (m.message != NIM_ADD && m.message != NIM_MODIFY) return;
    bool added = it == g_icons.end();
    if (added) {
        TrayIcon t;
        t.id = id;
        g_icons.push_back(t);
        it = g_icons.end() - 1;
    }
    it->owner = Handle(w.hWnd);
    it->uid = w.uID;
    if (w.uFlags & NIF_MESSAGE) it->callback = w.uCallbackMessage;
    if (w.uFlags & NIF_TIP) it->tip.assign(w.szTip, wcsnlen(w.szTip, 128));
    if ((w.uFlags & NIF_STATE) && (w.dwStateMask & NIS_HIDDEN)) it->hidden = (w.dwState & NIS_HIDDEN) != 0;
    if ((w.uFlags & NIF_ICON) && w.hIcon)
        it->image = CopyImage(reinterpret_cast<HICON>(Handle(w.hIcon)));
    Changed();
}

LRESULT CALLBACK TrayProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COPYDATA && lp) {
        const COPYDATASTRUCT& data = *reinterpret_cast<const COPYDATASTRUCT*>(lp);
        if (data.dwData == 1 && data.lpData && data.cbData >= offsetof(WireMessage, icon) + offsetof(WireIcon, szInfo)) {
            WireMessage m{};
            memcpy(&m, data.lpData, std::min<size_t>(data.cbData, sizeof(m)));
            Record(m);
        }
    }
    // Explorer still has to see everything (icons, app bars, shell commands).
    if (msg == WM_COPYDATA || msg == WM_ACTIVATEAPP || msg == WM_COMMAND || msg >= WM_USER) {
        if (HWND real = RealTaskbar(L"Shell_TrayWnd")) {
            if (msg == WM_USER + 372) { PostMessageW(real, msg, wp, lp); return 0; }
            return SendMessageW(real, msg, wp, lp);
        }
        if (msg == WM_COPYDATA) return TRUE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---- Apps that were already in the tray ------------------------------------
// Windows 11 records every tray icon under NotifyIconSettings. Apps that do not
// re-add their icon for us are filled in from there while they are running.

std::wstring BaseName(const std::wstring& path) {
    size_t slash = path.find_last_of(L'\\');
    std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    if (!name.empty()) CharLowerBuffW(&name[0], static_cast<DWORD>(name.size()));
    return name;
}

// Paths are stored as "{known-folder-id}\rest".
std::wstring ExpandPath(const std::wstring& path) {
    if (path.size() < 39 || path[0] != L'{') return path;
    GUID folder;
    if (FAILED(CLSIDFromString(path.substr(0, 38).c_str(), &folder))) return path;
    PWSTR base = nullptr;
    std::wstring result = path;
    if (SUCCEEDED(SHGetKnownFolderPath(folder, 0, nullptr, &base))) result = base + path.substr(38);
    CoTaskMemFree(base);
    return result;
}

std::map<std::wstring, DWORD> RunningPrograms() {
    std::map<std::wstring, DWORD> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snap, &entry); more; more = Process32NextW(snap, &entry))
        out[BaseName(entry.szExeFile)] = entry.th32ProcessID;
    CloseHandle(snap);
    return out;
}

std::shared_ptr<Bitmap> FromPng(const std::vector<BYTE>& bytes) {
    IStream* stream = SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size()));
    if (!stream) return nullptr;
    std::shared_ptr<Bitmap> result;
    {
        Bitmap source(stream);
        if (source.GetLastStatus() == Ok && source.GetWidth()) {
            result = std::make_shared<Bitmap>(source.GetWidth(), source.GetHeight(), PixelFormat32bppPARGB);
            Graphics g(result.get());
            g.DrawImage(&source, 0, 0, source.GetWidth(), source.GetHeight());
        }
    }
    stream->Release();
    return result;
}

// NVIDIA's tray icons belong to background services; the thing to open is NVIDIA App.
std::wstring NvidiaApp(const std::wstring& name) {
    if (name != L"nvcontainer.exe" && name != L"nvdisplay.container.exe") return L"";
    wchar_t path[MAX_PATH];
    DWORD n = ExpandEnvironmentStringsW(L"%ProgramW6432%\\NVIDIA Corporation\\NVIDIA app\\CEF\\NVIDIA app.exe", path, MAX_PATH);
    return n && n <= MAX_PATH && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES ? path : L"";
}

std::vector<TrayIcon> Recorded() {
    static std::vector<TrayIcon> cache;
    static ULONGLONG readAt = 0;
    if (readAt && GetTickCount64() - readAt < 4000) return cache;
    readAt = GetTickCount64();
    static std::map<std::wstring, std::shared_ptr<Bitmap>> images;
    std::vector<TrayIcon> found;
    std::vector<std::wstring> seen;
    auto running = RunningPrograms();
    HKEY root;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0, KEY_READ, &root)) return cache = found;
    wchar_t child[128];
    for (DWORD i = 0;; ++i) {
        DWORD length = 128;
        if (RegEnumKeyExW(root, i, child, &length, nullptr, nullptr, nullptr, nullptr)) break;
        wchar_t raw[1024] = L"", tip[256] = L"";
        DWORD bytes = sizeof(raw);
        if (RegGetValueW(root, child, L"ExecutablePath", RRF_RT_REG_SZ, nullptr, raw, &bytes)) continue;
        std::wstring program = ExpandPath(raw), name = BaseName(program);
        if (name == L"explorer.exe" || name == L"glassdock.exe" || !running.count(name)) continue;
        std::wstring app = NvidiaApp(name);
        if (!app.empty()) { program = app; name = BaseName(app); }
        if (std::find(seen.begin(), seen.end(), name) != seen.end()) continue;
        TrayIcon t;
        t.id = std::wstring(L"rec:") + child;
        t.program = program;
        bytes = sizeof(tip);
        if (RegGetValueW(root, child, L"InitialTooltip", RRF_RT_REG_SZ, nullptr, tip, &bytes) || !tip[0])
            t.tip = name.substr(0, name.rfind(L'.'));
        else t.tip = tip;
        if (!app.empty()) t.tip = L"NVIDIA App";
        auto& image = images[t.id];
        DWORD size = 0;
        if (!image && !RegGetValueW(root, child, L"IconSnapshot", RRF_RT_REG_BINARY, nullptr, nullptr, &size) && size) {
            std::vector<BYTE> png(size);
            if (!RegGetValueW(root, child, L"IconSnapshot", RRF_RT_REG_BINARY, nullptr, png.data(), &size))
                image = FromPng(png);
        }
        if (!image) {
            SHFILEINFOW info{};
            if (SHGetFileInfoW(program.c_str(), 0, &info, sizeof(info), SHGFI_ICON | SHGFI_SMALLICON) && info.hIcon) {
                image = CopyImage(info.hIcon);
                DestroyIcon(info.hIcon);
            }
        }
        if (!image) continue;
        t.image = image;
        seen.push_back(name);
        found.push_back(t);
    }
    RegCloseKey(root);
    static size_t logged = 0;
    if (found.size() != logged) {
        logged = found.size();
        std::wstring names;
        for (const auto& t : found) names += L" " + BaseName(t.program);
        LogLine(L"Tray icons taken from Windows records:" + names);
    }
    return cache = found;
}

struct WindowSearch { std::wstring name; HWND found; };

BOOL CALLBACK FindProgramWindow(HWND hwnd, LPARAM param) {
    auto& search = *reinterpret_cast<WindowSearch*>(param);
    if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) || !GetWindowTextLengthW(hwnd)) return TRUE;
    DWORD pid = 0, length = 1024;
    GetWindowThreadProcessId(hwnd, &pid);
    wchar_t path[1024];
    if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        if (QueryFullProcessImageNameW(process, 0, path, &length) && BaseName(path) == search.name) search.found = hwnd;
        CloseHandle(process);
    }
    return search.found == nullptr;
}

}  // namespace

// Without the app's own callback, the best we can do is bring the app up.
void TrayOpen(const std::wstring& id) {
    for (const auto& t : Recorded()) {
        if (t.id != id) continue;
        WindowSearch search{BaseName(t.program), nullptr};
        EnumWindows(FindProgramWindow, reinterpret_cast<LPARAM>(&search));
        if (search.found) {
            if (IsIconic(search.found)) ShowWindowAsync(search.found, SW_RESTORE);
            SetForegroundWindow(search.found);
        } else {
            ShellExecuteW(nullptr, L"open", t.program.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        LogLine(L"Tray open: " + BaseName(t.program) + (search.found ? L" (switched to its window)" : L" (started)"));
        return;
    }
}

HWND RealTaskbar(const wchar_t* cls, HWND after) {
    HWND bar = after;
    while ((bar = FindWindowExW(nullptr, bar, cls, nullptr)) != nullptr) {
        DWORD pid = 0;
        GetWindowThreadProcessId(bar, &pid);
        if (pid != GetCurrentProcessId()) break;
    }
    return bar;
}

bool TrayStart(HWND notify) {
    g_notify = notify;
    WNDCLASSW wc{};
    wc.lpfnWndProc = TrayProc;
    wc.hInstance = g_instance;
    wc.lpszClassName = L"Shell_TrayWnd";
    RegisterClassW(&wc);
    g_tray = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP,
                             0, 0, 0, 0, nullptr, nullptr, g_instance, nullptr);
    if (!g_tray) return false;
    // Let apps running as administrator reach us too.
    ChangeWindowMessageFilterEx(g_tray, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    TrayKeepOnTop();
    // Ask running apps to add their icons again.
    SendNotifyMessageW(HWND_BROADCAST, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
    return true;
}

void TrayStop() {
    if (!g_tray) return;
    DestroyWindow(g_tray);
    g_tray = nullptr;
    g_icons.clear();
}

void TrayStepAside() {
    if (g_tray) SetWindowPos(g_tray, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void TrayKeepOnTop() {
    // Apps find the taskbar by class name and get the top-most match.
    if (g_tray && FindWindowW(L"Shell_TrayWnd", nullptr) != g_tray)
        SetWindowPos(g_tray, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

std::vector<TrayIcon> TrayIcons() {
    auto dead = std::remove_if(g_icons.begin(), g_icons.end(), [](const TrayIcon& t) { return !IsWindow(t.owner); });
    g_icons.erase(dead, g_icons.end());
    std::vector<TrayIcon> out;
    for (const auto& t : g_icons)
        if (!t.hidden && t.image) out.push_back(t);

    // Add recorded apps that have not registered an icon with us.
    std::vector<std::wstring> live;
    for (const auto& t : g_icons) {
        DWORD pid = 0, length = 1024;
        GetWindowThreadProcessId(t.owner, &pid);
        wchar_t path[1024];
        if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
            if (QueryFullProcessImageNameW(process, 0, path, &length)) live.push_back(BaseName(path));
            CloseHandle(process);
        }
    }
    for (const auto& t : Recorded())
        if (std::find(live.begin(), live.end(), BaseName(t.program)) == live.end()) out.push_back(t);
    return out;
}

void TrayClick(const std::wstring& id, UINT button, POINT at) {
    for (const auto& t : g_icons) {
        if (t.id != id || !t.callback) continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(t.owner, &pid);
        AllowSetForegroundWindow(pid);  // so the app may open its window or menu
        auto send = [&](UINT event) {
            if (t.version >= 4)
                SendNotifyMessageW(t.owner, t.callback, MAKEWPARAM(at.x, at.y), MAKELPARAM(event, t.uid));
            else
                SendNotifyMessageW(t.owner, t.callback, t.uid, event);
        };
        send(button);
        if (button == WM_LBUTTONUP && t.version >= 3) send(WM_USER);  // NIN_SELECT
        if (button == WM_RBUTTONUP && t.version >= 3) send(WM_CONTEXTMENU);
        return;
    }
}
