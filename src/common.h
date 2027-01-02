// GlassDock - shared declarations
#pragma once
#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#include <winsock2.h>
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <dwmapi.h>
#include <objbase.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
using std::min;
using std::max;
#include <gdiplus.h>

constexpr UINT WM_APP_SYSUPDATE = WM_APP + 1;   // background system state changed
constexpr UINT WM_APP_APPBAR    = WM_APP + 2;   // appbar notifications
constexpr UINT WM_APP_FRAME     = WM_APP + 4;   // time to draw the dock's next frame (+3 is in tray.h)
constexpr UINT WM_APP_ICONOF    = WM_APP + 5;   // where is the icon of window wParam? fills RECT* lParam, 1 if it has one

struct Settings {
    bool liquid = true;        // false = frosted blur
    bool liveGlass = true;     // sample the screen behind the dock
    bool hideTaskbar = true;   // false = only auto-hide
    int size = 75;             // dock size, percent
    int icon = 100;            // app icon size within the dock, percent
    int clear = 75;            // glass transparency, 0 = tinted .. 100 = clear
    bool reserve = false;      // keep maximised windows above the dock
    bool genie = true;         // genie effect on minimise and restore
};
extern Settings g_settings;
extern HINSTANCE g_instance;

std::wstring DataDir();                 // %APPDATA%\GlassDock
void SaveSettings();
void LogLine(const std::wstring& text);
// Guards a risky Windows feature: if the app died inside it last time, it is skipped.
bool FeatureBegin(const wchar_t* name);
void FeatureEnd(const wchar_t* name);
bool SystemUsesLightTheme();
void OpenUri(const wchar_t* uri);
float DpiScaleFor(HWND hwnd);
void QuitApp();
extern bool g_captureSeesDock;  // true if Windows ignores "exclude from capture"
void ApplyTaskbarMode();
