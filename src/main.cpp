#include "gfx.h"
#include "system.h"
#include "tray.h"
#include "ui.h"
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>

Settings g_settings;
bool g_captureSeesDock = false;
HINSTANCE g_instance = nullptr;

namespace {
int g_originalTaskbar = -1;  // state to put back on exit; -1 = untouched

std::wstring IniPath() { return DataDir() + L"\\settings.ini"; }

int ReadInt(const wchar_t* key, int fallback) {
    return GetPrivateProfileIntW(L"GlassDock", key, fallback, IniPath().c_str());
}

void WriteInt(const wchar_t* key, int value) {
    WritePrivateProfileStringW(L"GlassDock", key, std::to_wstring(value).c_str(), IniPath().c_str());
}

// Hidden taskbars are also made invisible and click-through, so a flash from Explorer
// re-showing one is not seen. The window property remembers what we changed.
void ShowTaskbars(bool show) {
    for (const wchar_t* cls : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"}) {
        HWND bar = nullptr;
        while ((bar = RealTaskbar(cls, bar)) != nullptr) {
            LONG_PTR ex = GetWindowLongPtrW(bar, GWL_EXSTYLE);
            if (!show && !GetPropW(bar, L"GlassDockFaded") && !(ex & WS_EX_LAYERED)) {
                SetPropW(bar, L"GlassDockFaded", reinterpret_cast<HANDLE>(1));
                SetWindowLongPtrW(bar, GWL_EXSTYLE, ex | WS_EX_LAYERED | WS_EX_TRANSPARENT);
                SetLayeredWindowAttributes(bar, 0, 0, LWA_ALPHA);
            } else if (show && GetPropW(bar, L"GlassDockFaded")) {
                SetLayeredWindowAttributes(bar, 0, 255, LWA_ALPHA);
                SetWindowLongPtrW(bar, GWL_EXSTYLE, ex & ~static_cast<LONG_PTR>(WS_EX_LAYERED | WS_EX_TRANSPARENT));
                RemovePropW(bar, L"GlassDockFaded");
            }
            if (!!IsWindowVisible(bar) != show) ShowWindow(bar, show ? SW_SHOWNA : SW_HIDE);
        }
    }
}

bool SetTaskbarState(int state) {
    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    abd.hWnd = RealTaskbar(L"Shell_TrayWnd");
    if (!abd.hWnd) return false;
    abd.lParam = state;
    SHAppBarMessage(ABM_SETSTATE, &abd);
    return true;
}

void RestoreTaskbar() {
    int original = g_originalTaskbar >= 0 ? g_originalTaskbar : ReadInt(L"originalTaskbar", -1);
    if (original < 0) return;
    ShowTaskbars(true);
    if (SetTaskbarState(original)) WriteInt(L"originalTaskbar", -1);
    g_originalTaskbar = -1;
}

DWORD g_mainThread = 0;

// "name.dll+0x1234" for a code address.
std::wstring Describe(DWORD64 address) {
    HMODULE module = nullptr;
    wchar_t path[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(address), &module))
        GetModuleFileNameW(module, path, MAX_PATH);
    const wchar_t* name = wcsrchr(path, L'\\');
    wchar_t text[360];
    swprintf(text, 360, L"%ls+0x%llX", name ? name + 1 : path,
             static_cast<unsigned long long>(address - reinterpret_cast<DWORD64>(module)));
    return text;
}

// Log the chain of calls that led to the fault.
void LogStack(CONTEXT context) {
    for (int i = 0; i < 32 && context.Rip; ++i) {
        LogLine(L"  at " + Describe(context.Rip));
        DWORD64 base = 0;
        PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &base, nullptr);
        if (function) {
            void* data = nullptr;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, function, &context, &data, &frame, nullptr);
        } else {
            // No unwind data (for example a jump to a bad address): the caller is on top of the stack.
            SIZE_T read = 0;
            DWORD64 next = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(context.Rsp), &next,
                                   sizeof(next), &read)) break;
            context.Rip = next;
            context.Rsp += 8;
        }
    }
}

LONG WINAPI OnCrash(EXCEPTION_POINTERS* info) {
    const EXCEPTION_RECORD& r = *info->ExceptionRecord;
    wchar_t text[200];
    swprintf(text, 200, L"CRASH code 0x%08lX on %ls thread", r.ExceptionCode,
             GetCurrentThreadId() == g_mainThread ? L"main" : L"background");
    LogLine(text);
    if (r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r.NumberParameters >= 2) {
        const wchar_t* what = r.ExceptionInformation[0] == 0 ? L"read" : r.ExceptionInformation[0] == 1 ? L"write" : L"run";
        swprintf(text, 200, L"  tried to %ls address 0x%llX", what,
                 static_cast<unsigned long long>(r.ExceptionInformation[1]));
        LogLine(text);
    }
    LogStack(*info->ContextRecord);
    RestoreTaskbar();
    return EXCEPTION_CONTINUE_SEARCH;
}

void OnAbort() {
    LogLine(L"CRASH: the program aborted");
    RestoreTaskbar();
    _exit(3);
}

void LogWindowsVersion() {
    using Fn = LONG(WINAPI*)(OSVERSIONINFOW*);
    auto fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")));
    OSVERSIONINFOW v{};
    v.dwOSVersionInfoSize = sizeof(v);
    if (fn && fn(&v) == 0) LogLine(L"---- GlassDock 1.1.0 starting, Windows build " + std::to_wstring(v.dwBuildNumber));
}
}  // namespace

std::wstring DataDir() {
    static std::wstring dir;
    if (dir.empty()) {
        // Portable: with "portable.txt" beside the program, everything stays in its folder.
        wchar_t exe[MAX_PATH] = L"";
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring folder = exe;
        folder.resize(folder.find_last_of(L'\\') + 1);
        if (GetFileAttributesW((folder + L"portable.txt").c_str()) != INVALID_FILE_ATTRIBUTES) {
            const std::wstring data = folder + L"data";
            if (CreateDirectoryW(data.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS) {
                dir = data;
                return dir;
            }
        }
        wchar_t base[MAX_PATH] = L".";
        SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, base);
        dir = std::wstring(base) + L"\\GlassDock";
        CreateDirectoryW(dir.c_str(), nullptr);
    }
    return dir;
}

void SaveSettings() {
    WriteInt(L"liquid", g_settings.liquid);
    WriteInt(L"liveGlass", g_settings.liveGlass);
    WriteInt(L"hideTaskbar", g_settings.hideTaskbar);
    WriteInt(L"size", g_settings.size);
    WriteInt(L"icon", g_settings.icon);
    WriteInt(L"clear", g_settings.clear);
    WriteInt(L"reserve", g_settings.reserve);
    WriteInt(L"genie", g_settings.genie);
}

bool FeatureBegin(const wchar_t* name) {
    std::wstring key = std::wstring(L"busy_") + name;
    static std::wstring active;  // features this run has already entered at least once
    if (active.find(key + L";") == std::wstring::npos) {
        if (ReadInt(key.c_str(), 0)) return false;
        LogLine(L"Starting " + std::wstring(name));
    }
    WriteInt(key.c_str(), 1);
    active += key + L";";
    return true;
}

void FeatureEnd(const wchar_t* name) {
    static std::wstring done;
    if (done.find(std::wstring(name) + L";") == std::wstring::npos) {
        LogLine(L"Finished " + std::wstring(name));
        done += std::wstring(name) + L";";
    }
    WriteInt((std::wstring(L"busy_") + name).c_str(), 0);
}

void LogLine(const std::wstring& text) {
    if (FILE* f = _wfopen((DataDir() + L"\\log.txt").c_str(), L"ab")) {
        char buf[1024];
        int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, buf, sizeof(buf), nullptr, nullptr);
        if (n > 0) fprintf(f, "%s\r\n", buf);
        fclose(f);
    }
}

bool SystemUsesLightTheme() {
    DWORD value = 0, size = sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
    return value != 0;
}

void OpenUri(const wchar_t* uri) {
    ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL);
}

float DpiScaleFor(HWND hwnd) {
    using Fn = UINT(WINAPI*)(HWND);
    static Fn fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow")));
    UINT dpi = fn ? fn(hwnd) : 96;
    return dpi ? dpi / 96.f : 1.f;
}

void ApplyTaskbarMode() {
    ShowTaskbars(!g_settings.hideTaskbar);
}

void QuitApp() {
    RestoreTaskbar();
    PostQuitMessage(0);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int) {
    g_instance = instance;

    // "GlassDock.exe --restore" puts the Windows taskbar back if something went wrong.
    if (commandLine && wcsstr(commandLine, L"--restore")) {
        if (HWND running = FindWindowW(L"GlassDockWindow", nullptr)) {
            PostMessageW(running, WM_CLOSE, 0, 0);
            Sleep(1500);
        }
        RestoreTaskbar();
        ShowTaskbars(true);
        return 0;
    }

    // Starting it again replaces a copy that is already running (or stuck hidden).
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\GlassDockSingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND running = FindWindowW(L"GlassDockWindow", nullptr)) PostMessageW(running, WM_CLOSE, 0, 0);
        DWORD waited = WaitForSingleObject(single, 5000);
        if (waited != WAIT_OBJECT_0 && waited != WAIT_ABANDONED) return 0;
    }
    std::set_terminate(OnAbort);
    signal(SIGABRT, [](int) { OnAbort(); });
    g_mainThread = GetCurrentThreadId();
    LogWindowsVersion();
    // A new version gets to try every feature again.
    if (ReadInt(L"version", 0) != 9) {
        WriteInt(L"hideTaskbar", 1);
        WriteInt(L"liveGlass", 1);
        for (const wchar_t* key : {L"busy_wifi", L"busy_bluetooth", L"busy_brightness", L"busy_dnd", L"busy_airplane", L"busy_night", L"busy_media", L"busy_btname"}) WriteInt(key, 0);
        WriteInt(L"version", 9);
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ULONG_PTR gdiplus = 0;
    Gdiplus::GdiplusStartupInput input;
    Gdiplus::GdiplusStartup(&gdiplus, &input, nullptr);

    g_settings.liquid = ReadInt(L"liquid", 1) != 0;
    g_settings.liveGlass = ReadInt(L"liveGlass", 1) != 0;
    g_settings.hideTaskbar = ReadInt(L"hideTaskbar", 1) != 0;
    g_settings.reserve = ReadInt(L"reserve", 0) != 0;
    g_settings.genie = ReadInt(L"genie", 1) != 0;
    g_settings.size = std::clamp(ReadInt(L"size", 75), 40, 200);
    g_settings.icon = std::clamp(ReadInt(L"icon", 100), 50, 180);
    g_settings.clear = std::clamp(ReadInt(L"clear", 75), 0, 100);

    // Remember how the taskbar was set, then let it auto-hide under the dock.
    // A value left in the file means the last run did not exit cleanly: keep it.
    g_originalTaskbar = ReadInt(L"originalTaskbar", -1);
    if (g_originalTaskbar < 0) {
        APPBARDATA abd{};
        abd.cbSize = sizeof(abd);
        g_originalTaskbar = static_cast<int>(SHAppBarMessage(ABM_GETSTATE, &abd));
        WriteInt(L"originalTaskbar", g_originalTaskbar);
    }
    SetUnhandledExceptionFilter(OnCrash);
    SetTaskbarState(ABS_AUTOHIDE);

    HWND panel = CreatePanel();
    SystemStart(panel);
    int exitCode = 0;
    if (CreateDock()) {
        ApplyTaskbarMode();
        SystemRefresh(false);
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        DestroyDock();
    } else {
        exitCode = 1;
    }
    RestoreTaskbar();
    SystemStop();
    if (panel) DestroyWindow(panel);
    // GDI+ is left running: global bitmaps are still alive and the process is ending.
    LogLine(L"Closed normally");
    CoUninitialize();
    CloseHandle(single);
    return exitCode;
}
