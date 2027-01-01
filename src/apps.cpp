#include "apps.h"
#include "genie.h"
#include <propsys.h>
#include <propkey.h>
#include <cstdio>
#include <map>

using namespace Gdiplus;

namespace {

std::wstring Lower(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(&s[0], static_cast<DWORD>(s.size()));
    return s;
}

std::string Utf8(const std::wstring& s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string out(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, &out[0], n, nullptr, nullptr);
    return out;
}

std::wstring Wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring out(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &out[0], n);
    return out;
}

std::wstring ProcessPath(DWORD pid) {
    std::wstring result;
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t buf[1024];
        DWORD len = 1024;
        if (QueryFullProcessImageNameW(p, 0, buf, &len)) result.assign(buf, len);
        CloseHandle(p);
    }
    return result;
}

std::wstring ProcessAumid(DWORD pid) {
    using Fn = LONG(WINAPI*)(HANDLE, UINT32*, PWSTR);
    static Fn fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetApplicationUserModelId")));
    std::wstring result;
    if (!fn) return result;
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t buf[256];
        UINT32 len = 256;
        if (fn(p, &len, buf) == ERROR_SUCCESS) result = buf;
        CloseHandle(p);
    }
    return result;
}

std::wstring WindowAumid(HWND hwnd) {
    std::wstring result;
    IPropertyStore* store = nullptr;
    if (SUCCEEDED(SHGetPropertyStoreForWindow(hwnd, IID_IPropertyStore, reinterpret_cast<void**>(&store)))) {
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &value)) && value.vt == VT_LPWSTR && value.pwszVal)
            result = value.pwszVal;
        PropVariantClear(&value);
        store->Release();
    }
    return result;
}

IShellItem* ParseItem(const std::wstring& path) {
    IShellItem* item = nullptr;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_IShellItem, reinterpret_cast<void**>(&item))))
        return nullptr;
    return item;
}

std::wstring ItemName(const std::wstring& path) {
    std::wstring name;
    if (IShellItem* item = ParseItem(path)) {
        PWSTR text = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &text)) && text) {
            name = text;
            CoTaskMemFree(text);
        }
        item->Release();
    }
    if (name.size() > 4 && Lower(name.substr(name.size() - 4)) == L".exe") {
        name.resize(name.size() - 4);
        CharUpperBuffW(&name[0], 1);
    }
    return name;
}

std::shared_ptr<Bitmap> FromHBitmap(HBITMAP hbm) {
    BITMAP bm{};
    if (!GetObjectW(hbm, sizeof(bm), &bm) || bm.bmWidth < 16) return nullptr;  // placeholder image
    int w = bm.bmWidth, h = std::abs(bm.bmHeight);
    std::vector<uint32_t> px(static_cast<size_t>(w) * h);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    HDC dc = GetDC(nullptr);
    int lines = GetDIBits(dc, hbm, 0, h, px.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    if (lines != h) return nullptr;
    bool anyAlpha = false;
    for (uint32_t c : px) if (c >> 24) { anyAlpha = true; break; }
    if (!anyAlpha) for (uint32_t& c : px) c |= 0xff000000u;
    // Windows returns some icons premultiplied and others not. A colour channel larger
    // than its alpha proves "not"; reading those as premultiplied gives coloured edges.
    PixelFormat format = PixelFormat32bppPARGB;
    for (uint32_t c : px) {
        uint32_t alpha = c >> 24;
        if (((c >> 16) & 255) > alpha || ((c >> 8) & 255) > alpha || (c & 255) > alpha) {
            format = PixelFormat32bppARGB;
            break;
        }
    }
    auto result = std::make_shared<Bitmap>(w, h, format);
    BitmapData data{};
    Rect r(0, 0, w, h);
    if (result->LockBits(&r, ImageLockModeWrite, format, &data) != Ok) return nullptr;
    for (int y = 0; y < h; ++y)
        memcpy(static_cast<BYTE*>(data.Scan0) + static_cast<ptrdiff_t>(y) * data.Stride,
               &px[static_cast<size_t>(y) * w], static_cast<size_t>(w) * 4);
    result->UnlockBits(&data);
    return result;
}

std::shared_ptr<Bitmap> LoadShellIcon(const std::wstring& path) {
    std::shared_ptr<Bitmap> result;
    if (IShellItem* item = ParseItem(path)) {
        IShellItemImageFactory* factory = nullptr;
        if (SUCCEEDED(item->QueryInterface(IID_IShellItemImageFactory, reinterpret_cast<void**>(&factory)))) {
            HBITMAP hbm = nullptr;
            SIZE size{128, 128};
            if (SUCCEEDED(factory->GetImage(size, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbm)) && hbm) {
                result = FromHBitmap(hbm);
                DeleteObject(hbm);
            }
            factory->Release();
        }
        item->Release();
    }
    return result;
}

std::shared_ptr<Bitmap> IconFromFile(const std::wstring& path) {
    SHFILEINFOW info{};
    if (!SHGetFileInfoW(path.c_str(), 0, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON) || !info.hIcon)
        return nullptr;
    std::shared_ptr<Bitmap> result(Bitmap::FromHICON(info.hIcon));
    // FromHICON keeps referring to the icon's pixels, so take a private copy.
    std::shared_ptr<Bitmap> copy(new Bitmap(result->GetWidth(), result->GetHeight(), PixelFormat32bppPARGB));
    Graphics g(copy.get());
    g.DrawImage(result.get(), 0, 0, result->GetWidth(), result->GetHeight());
    DestroyIcon(info.hIcon);
    return copy;
}

std::shared_ptr<Bitmap> IconFromWindow(HWND hwnd) {
    HICON icon = nullptr;
    DWORD_PTR r = 0;
    if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 100, &r)) icon = reinterpret_cast<HICON>(r);
    if (!icon) icon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICON));
    if (!icon) icon = LoadIconW(nullptr, IDI_APPLICATION);
    return std::shared_ptr<Bitmap>(Bitmap::FromHICON(icon));
}

struct Shortcut { std::wstring file, stem, target, arguments, aumid, icon; size_t order; };

// Shortcuts to Store apps (ChatGPT, Claude...) carry the app ID inside their target
// list, where IShellLink does not report it. It looks like Name_13characters!App.
std::wstring PackageIdInFile(const std::wstring& path) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return L"";
    std::vector<BYTE> data(65536);
    data.resize(fread(data.data(), 1, data.size(), f));
    fclose(f);
    auto at = [&](size_t i) { return static_cast<wchar_t>(data[i] | data[i + 1] << 8); };
    auto part = [](wchar_t c) { return (c < 128 && iswalnum(c)) || c == L'.' || c == L'-' || c == L'_'; };
    std::wstring best;
    for (size_t i = 0; i + 1 < data.size(); ++i) {
        if (at(i) != L'!') continue;
        size_t first = i, end = i + 2;
        while (first >= 2 && part(at(first - 2))) first -= 2;
        while (end + 1 < data.size() && part(at(end))) end += 2;
        std::wstring id;
        for (size_t k = first; k < end; k += 2) id += at(k);
        size_t bang = (i - first) / 2;
        if (bang < 15 || id[bang - 14] != L'_' || bang + 1 >= id.size()) continue;
        if (best.empty() || id.size() < best.size()) best = id;
    }
    return best;
}

bool ReadShortcut(const std::wstring& path, Shortcut& out) {
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                reinterpret_cast<void**>(&link))))
        return false;
    bool loaded = false;
    IPersistFile* file = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file)))) {
        loaded = SUCCEEDED(file->Load(path.c_str(), STGM_READ));
        file->Release();
    }
    if (loaded) {
        wchar_t text[1024] = L"";
        if (link->GetPath(text, 1024, nullptr, 0) == S_OK) out.target = text;
        text[0] = 0;
        if (SUCCEEDED(link->GetArguments(text, 1024))) out.arguments = text;
        wchar_t expanded[1024] = L"";
        int index = 0;
        text[0] = 0;
        if (SUCCEEDED(link->GetIconLocation(text, 1024, &index)) && text[0] &&
            ExpandEnvironmentStringsW(text, expanded, 1024))
            out.icon = expanded;
        IPropertyStore* store = nullptr;
        if (SUCCEEDED(link->QueryInterface(IID_IPropertyStore, reinterpret_cast<void**>(&store)))) {
            PROPVARIANT value;
            PropVariantInit(&value);
            if (SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &value)) && value.vt == VT_LPWSTR && value.pwszVal)
                out.aumid = value.pwszVal;
            PropVariantClear(&value);
            store->Release();
        }
    }
    link->Release();
    if (loaded && out.aumid.empty()) out.aumid = PackageIdInFile(path);
    return loaded;
}

std::shared_ptr<Bitmap> ShortcutIcon(const std::wstring& path) {
    Shortcut s;
    if (!ReadShortcut(path, s)) return nullptr;
    std::shared_ptr<Bitmap> icon;
    if (s.icon.size() > 4 && Lower(s.icon.substr(s.icon.size() - 4)) == L".ico") icon = LoadShellIcon(s.icon);
    if (!icon && !s.aumid.empty()) icon = LoadShellIcon(L"shell:AppsFolder\\" + s.aumid);
    if (!icon && !s.target.empty()) icon = LoadShellIcon(s.target);
    return icon;
}

std::shared_ptr<Bitmap> CachedIcon(const std::wstring& launch, HWND hwnd) {
    static std::map<std::wstring, std::shared_ptr<Bitmap>> cache;
    auto it = cache.find(launch);
    if (it != cache.end()) return it->second;
    std::shared_ptr<Bitmap> icon;
    if (launch.size() > 4 && Lower(launch.substr(launch.size() - 4)) == L".lnk") icon = ShortcutIcon(launch);
    if (!icon) icon = LoadShellIcon(launch);
    if (!icon && hwnd) icon = IconFromWindow(hwnd);
    if (!icon) icon = IconFromFile(launch);
    if (icon) cache[launch] = icon;
    return icon;
}

bool IsAppWindow(HWND hwnd) {
    if (!IsWindowVisible(hwnd)) return false;
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (!(ex & WS_EX_APPWINDOW)) {
        if (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return false;
        if (GetWindow(hwnd, GW_OWNER)) return false;
    }
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId()) return false;
    wchar_t cls[64] = L"";
    GetClassNameW(hwnd, cls, 64);
    if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"Shell_TrayWnd")) return false;
    return GetWindowTextLengthW(hwnd) > 0;
}

struct Running {
    HWND hwnd;
    std::wstring key, exe, launch, aumid, package;   // package: the Store identity of the process
};

BOOL CALLBACK Collect(HWND hwnd, LPARAM param) {
    if (!IsAppWindow(hwnd)) return TRUE;
    // Identity lookups are slow enough to cache per window.
    static std::map<std::pair<HWND, DWORD>, Running> cache;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    auto& out = *reinterpret_cast<std::vector<Running>*>(param);
    auto found = cache.find({hwnd, pid});
    if (found != cache.end()) { out.push_back(found->second); return TRUE; }

    std::wstring exe = ProcessPath(pid);
    std::wstring aumid = WindowAumid(hwnd);
    if (aumid.empty()) aumid = ProcessAumid(pid);
    Running r{hwnd, L"", Lower(exe), exe, Lower(aumid), Lower(ProcessAumid(pid))};
    // Store app frames can appear before their ID is set; try again on the next pass.
    const wchar_t* host = L"applicationframehost.exe";
    if (aumid.empty() && r.exe.size() >= wcslen(host) &&
        r.exe.compare(r.exe.size() - wcslen(host), wcslen(host), host) == 0)
        return TRUE;
    if (!aumid.empty()) {
        std::wstring shellPath = L"shell:AppsFolder\\" + aumid;
        if (IShellItem* item = ParseItem(shellPath)) {
            item->Release();
            r.key = Lower(aumid);
            r.launch = shellPath;
        }
    }
    if (r.key.empty()) r.key = r.exe;
    if (r.key.empty()) return TRUE;
    if (cache.size() > 512) cache.clear();
    cache[{hwnd, pid}] = r;
    out.push_back(r);
    return TRUE;
}

std::wstring PinFile() { return DataDir() + L"\\pins.txt"; }

// ---- Windows taskbar pins --------------------------------------------------

// Byte offset of a UTF-16 file name in the blob, ignoring case; odd offsets occur.
size_t FindName(const std::vector<BYTE>& blob, const std::wstring& name) {
    const std::wstring wanted = Lower(name);
    for (size_t i = 0; i + wanted.size() * 2 <= blob.size(); ++i) {
        size_t n = 0;
        for (; n < wanted.size(); ++n) {
            std::wstring c(1, static_cast<wchar_t>(blob[i + n * 2] | blob[i + n * 2 + 1] << 8));
            if (Lower(c)[0] != wanted[n]) break;
        }
        if (n == wanted.size()) return i;
    }
    return blob.size();
}

// The taskbar's order is kept in an undocumented blob that names each shortcut,
// so their positions in it give the order without decoding the rest.
std::vector<Shortcut> TaskbarShortcuts() {
    std::vector<Shortcut> found;
    wchar_t appData[MAX_PATH] = L"";
    GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
    const std::wstring folder =
        std::wstring(appData) + L"\\Microsoft\\Internet Explorer\\Quick Launch\\User Pinned\\TaskBar\\";

    std::vector<BYTE> blob;
    const wchar_t* key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Taskband";
    DWORD bytes = 0;
    if (!RegGetValueW(HKEY_CURRENT_USER, key, L"Favorites", RRF_RT_REG_BINARY, nullptr, nullptr, &bytes) && bytes) {
        blob.resize(bytes);
        if (RegGetValueW(HKEY_CURRENT_USER, key, L"Favorites", RRF_RT_REG_BINARY, nullptr, blob.data(), &bytes))
            blob.clear();
    }

    WIN32_FIND_DATAW item;
    HANDLE search = FindFirstFileW((folder + L"*.lnk").c_str(), &item);
    if (search == INVALID_HANDLE_VALUE) return found;
    do {
        Shortcut s;
        s.file = folder + item.cFileName;
        s.stem = item.cFileName;
        s.stem.resize(s.stem.size() - 4);
        if (!ReadShortcut(s.file, s)) continue;
        s.order = FindName(blob, item.cFileName);
        found.push_back(s);
    } while (FindNextFileW(search, &item));
    FindClose(search);
    std::stable_sort(found.begin(), found.end(),
                     [](const Shortcut& a, const Shortcut& b) { return a.order < b.order; });
    return found;
}

}  // namespace

void AppModel::LoadPins() {
    pins_.clear();
    if (FILE* f = _wfopen(PinFile().c_str(), L"rb")) {
        char line[4096];
        while (fgets(line, sizeof(line), f)) {
            std::wstring w = Wide(line);
            while (!w.empty() && (w.back() == L'\n' || w.back() == L'\r')) w.pop_back();
            size_t a = w.find(L'|'), b = a == std::wstring::npos ? a : w.find(L'|', a + 1);
            if (b == std::wstring::npos) continue;
            DockApp app;
            app.key = w.substr(0, a);
            app.launch = w.substr(a + 1, b - a - 1);
            // Our shortcut copies are stored relative to the data folder, so it can be moved.
            if (app.launch.rfind(L"%DATA%", 0) == 0) app.launch = DataDir() + app.launch.substr(6);
            app.name = w.substr(b + 1);
            size_t d = app.name.find(L'|');
            if (d != std::wstring::npos) { app.exe = app.name.substr(d + 1); app.name.resize(d); }
            app.pinned = true;
            pins_.push_back(app);
        }
        fclose(f);
        // Earlier versions could not identify Store apps and keyed them by shortcut.
        bool repaired = false;
        for (auto& p : pins_) {
            if (p.key != Lower(p.launch)) continue;
            Shortcut s;
            if (!ReadShortcut(p.launch, s) || s.aumid.empty()) continue;
            p.key = Lower(s.aumid);
            repaired = true;
            LogLine(L"Pin identified: " + p.name + L" = " + p.key);
        }
        if (repaired) SavePins();
        return;
    }
    // First run: a few standard apps, skipping any that are not installed.
    wchar_t win[MAX_PATH], sys[MAX_PATH];
    GetWindowsDirectoryW(win, MAX_PATH);
    GetSystemDirectoryW(sys, MAX_PATH);
    wchar_t pf86[MAX_PATH] = L"";
    GetEnvironmentVariableW(L"ProgramFiles(x86)", pf86, MAX_PATH);
    const std::wstring candidates[] = {
        std::wstring(win) + L"\\explorer.exe",
        std::wstring(pf86) + L"\\Microsoft\\Edge\\Application\\msedge.exe",
        L"shell:AppsFolder\\windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel",
        std::wstring(sys) + L"\\notepad.exe",
    };
    for (const auto& path : candidates) {
        IShellItem* item = ParseItem(path);
        if (!item) continue;
        item->Release();
        DockApp app;
        app.launch = path;
        app.key = Lower(path);
        if (path.rfind(L"shell:AppsFolder\\", 0) == 0) app.key = app.key.substr(17);
        app.name = ItemName(path);
        if (app.name.empty()) app.name = L"Settings";
        app.pinned = true;
        pins_.push_back(app);
    }
    SavePins();
}

bool AppModel::ImportTaskbar() {
    const std::vector<Shortcut> shortcuts = TaskbarShortcuts();
    if (shortcuts.empty()) return false;
    const std::wstring copies = DataDir() + L"\\pins";
    CreateDirectoryW(copies.c_str(), nullptr);
    std::vector<DockApp> imported;
    std::wstring names;
    for (const auto& s : shortcuts) {
        DockApp app;
        app.name = s.stem;
        app.pinned = true;
        // Our own copy, so unpinning it from Windows later does not break the dock.
        app.launch = copies + L"\\" + s.stem + L".lnk";
        if (!CopyFileW(s.file.c_str(), app.launch.c_str(), FALSE)) continue;
        std::wstring target = Lower(s.target);
        app.key = s.aumid.empty() ? target : Lower(s.aumid);
        // With arguments (web apps, updaters) the program alone does not identify the app.
        if (s.arguments.empty() || s.arguments.find(L"--source-shortcut-location") == s.arguments.find_first_not_of(L' '))
            app.exe = target;
        if (app.key == L"microsoft.windows.explorer") {
            wchar_t win[MAX_PATH];
            GetWindowsDirectoryW(win, MAX_PATH);
            app.exe = Lower(std::wstring(win) + L"\\explorer.exe");
        }
        if (app.key.empty()) app.key = Lower(app.launch);
        imported.push_back(app);
        names += L" [" + s.stem + L"]";
    }
    if (imported.empty()) return false;
    // Keep what was there before, in case the old pins are wanted back.
    CopyFileW(PinFile().c_str(), (DataDir() + L"\\pins.before-import.txt").c_str(), FALSE);
    pins_ = imported;
    SavePins();
    signature_.clear();
    LogLine(L"Imported taskbar pins:" + names);
    return true;
}

void AppModel::SavePins() const {
    FILE* f = _wfopen(PinFile().c_str(), L"wb");
    if (!f) return;
    for (const auto& p : pins_) {
        std::wstring launch = p.launch;
        if (launch.rfind(DataDir() + L"\\", 0) == 0) launch = L"%DATA%" + launch.substr(DataDir().size());
        std::string line = Utf8(p.key + L"|" + launch + L"|" + p.name + L"|" + p.exe) + "\n";
        fputs(line.c_str(), f);
    }
    fclose(f);
}

bool AppModel::Refresh() {
    std::vector<Running> running;
    EnumWindows(Collect, reinterpret_cast<LPARAM>(&running));

    std::vector<DockApp> next = pins_;
    for (auto& a : next) { a.windows.clear(); a.pinned = true; }
    for (const auto& r : running) {
        DockApp* target = nullptr;
        for (auto& a : next)
            if (a.key == r.key || (a.pinned && ((!r.aumid.empty() && a.key == r.aumid) ||
                                                (!r.package.empty() && a.key == r.package)))) { target = &a; break; }
        // Otherwise match by program, unless the window belongs to a more specific app.
        if (!target && r.key == r.exe)
            for (auto& a : next)
                if (a.pinned && (a.key == r.exe || a.exe == r.exe)) { target = &a; break; }
        if (!target) {
            static std::map<std::wstring, bool> logged;  // once each, to diagnose unmatched pins
            if (!logged[r.key]) {
                logged[r.key] = true;
                LogLine(L"Running, not pinned: " + r.key + L" (window id: " + r.aumid + L", package: " + r.package + L")");
            }
            DockApp a;
            a.key = r.key;
            a.launch = r.launch;
            a.name = ItemName(r.launch);
            if (a.name.empty()) {
                wchar_t title[128] = L"";
                GetWindowTextW(r.hwnd, title, 128);
                a.name = title;
            }
            next.push_back(a);
            target = &next.back();
        }
        target->windows.push_back(r.hwnd);
    }
    // Keep unpinned apps in the order they first appeared, not in z-order.
    std::stable_sort(next.begin(), next.end(), [this](const DockApp& a, const DockApp& b) {
        if (a.pinned != b.pinned) return a.pinned;
        if (a.pinned) return false;
        auto index = [this](const std::wstring& key) {
            for (size_t i = 0; i < apps_.size(); ++i) if (apps_[i].key == key) return i;
            return apps_.size();
        };
        return index(a.key) < index(b.key);
    });

    std::wstring signature;
    for (auto& a : next) {
        a.icon = CachedIcon(a.launch, a.windows.empty() ? nullptr : a.windows.front());
        signature += a.key + (a.windows.empty() ? L"0" : L"1") + (a.pinned ? L"p;" : L";");
    }
    apps_ = std::move(next);
    bool changed = signature != signature_;
    signature_ = signature;
    return changed;
}

DockApp* AppModel::Find(const std::wstring& key) {
    for (auto& a : apps_) if (a.key == key) return &a;
    return nullptr;
}

void AppModel::Launch(const std::wstring& key) {
    if (DockApp* a = Find(key))
        ShellExecuteW(nullptr, L"open", a->launch.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void AppModel::Activate(const std::wstring& key, const RECT& icon, HWND dock) {
    DockApp* a = Find(key);
    if (!a) return;
    std::vector<HWND> list;
    for (HWND h : a->windows) if (IsWindow(h)) list.push_back(h);
    if (list.empty()) { Launch(key); return; }

    HWND fg = GetForegroundWindow();
    HWND target = list.front();
    auto it = std::find(list.begin(), list.end(), fg);
    if (it != list.end()) {
        if (list.size() == 1) {
            if (!GenieMinimize(fg, icon, dock)) ShowWindowAsync(fg, SW_MINIMIZE);
            return;
        }
        // EnumWindows is z-ordered, so the last entry is the least recently used.
        target = list.back();
    }
    if (IsIconic(target)) {
        if (GenieRestore(target, icon, dock)) return;
        // SwitchToThisWindow also restores, and restoring twice would shrink a maximised window.
        if (SetForegroundWindow(target)) ShowWindowAsync(target, SW_RESTORE);
        else SwitchToThisWindow(target, TRUE);
        return;
    }
    if (!SetForegroundWindow(target)) SwitchToThisWindow(target, TRUE);
}

void AppModel::TogglePin(const std::wstring& key) {
    for (auto it = pins_.begin(); it != pins_.end(); ++it) {
        if (it->key == key) { pins_.erase(it); SavePins(); Refresh(); signature_.clear(); return; }
    }
    if (DockApp* a = Find(key)) {
        DockApp copy = *a;
        copy.windows.clear();
        copy.pinned = true;
        pins_.push_back(copy);
        SavePins();
        Refresh();
        signature_.clear();
    }
}

void AppModel::Move(const std::wstring& key, const std::wstring& target, bool after) {
    DockApp* from = Find(key);
    DockApp* to = Find(target);
    if (!from || !to || from == to) return;
    const DockApp moved = *from;
    auto at = [](std::vector<DockApp>& list, const std::wstring& k) {
        return std::find_if(list.begin(), list.end(), [&](const DockApp& a) { return a.key == k; });
    };
    if (to->pinned) {
        // Dropped among the pinned apps: it stays there, pinning it if it was not.
        auto old = at(pins_, key);
        DockApp pin = old != pins_.end() ? *old : moved;
        pin.pinned = true;
        pin.windows.clear();
        if (old != pins_.end()) pins_.erase(old);
        auto where = at(pins_, target);
        if (where != pins_.end() && after) ++where;
        pins_.insert(where, pin);
        moved_ = true;
        if (!moved.pinned) {  // newly pinned: look at everything again
            Refresh();
            signature_.clear();
            return;
        }
    } else if (moved.pinned) {
        return;  // pinned apps stay left of the separator
    }
    // Only the order changes, so there is no need to go through all open windows.
    apps_.erase(at(apps_, key));
    auto where = at(apps_, target);
    if (where != apps_.end() && after) ++where;
    apps_.insert(where, moved);
    signature_.clear();
}

void AppModel::SaveMoves() {
    if (moved_) SavePins();
    moved_ = false;
}

void AppModel::CloseAll(const std::wstring& key) {
    if (DockApp* a = Find(key))
        for (HWND h : a->windows) PostMessageW(h, WM_CLOSE, 0, 0);
}
