// App tray icons. We stand in front of Explorer's taskbar as the window that
// Shell_NotifyIcon talks to, note each icon, and pass every message on.
#pragma once
#include "common.h"

constexpr UINT WM_APP_TRAY = WM_APP + 3;  // the icon list changed

struct TrayIcon {
    std::wstring id, tip;
    HWND owner = nullptr;
    UINT uid = 0, callback = 0, version = 0;
    bool hidden = false;
    std::wstring program;   // set for icons known only from Windows' own records
    std::shared_ptr<Gdiplus::Bitmap> image;
};

bool TrayStart(HWND notify);
void TrayStop();
void TrayKeepOnTop();
// Lets FindWindow("Shell_TrayWnd") find Explorer's taskbar until TrayKeepOnTop.
void TrayStepAside();
std::vector<TrayIcon> TrayIcons();  // visible icons only
void TrayOpen(const std::wstring& id);          // for icons with a program path
void TrayClick(const std::wstring& id, UINT buttonMessage, POINT at);
HWND RealTaskbar(const wchar_t* cls, HWND after = nullptr);  // skips our stand-in
