// Running windows, pinned apps and their icons.
#pragma once
#include "common.h"

struct DockApp {
    std::wstring key;      // lower-case identity (AppUserModelID or exe path)
    std::wstring launch;   // what ShellExecute opens
    std::wstring name;
    std::wstring exe;      // pinned from a shortcut: the program it starts, lower case
    std::vector<HWND> windows;
    bool pinned = false;
    std::shared_ptr<Gdiplus::Bitmap> icon;
};

class AppModel {
public:
    void LoadPins();
    bool ImportTaskbar();                 // take over the pins of the Windows taskbar
    bool Refresh();                       // true when the dock needs redrawing
    std::vector<DockApp>& Apps() { return apps_; }
    void Activate(const std::wstring& key);
    void Launch(const std::wstring& key);
    void TogglePin(const std::wstring& key);
    void CloseAll(const std::wstring& key);
    // Drag and drop: put `key` where `target` is (behind it when `after`).
    void Move(const std::wstring& key, const std::wstring& target, bool after);
private:
    DockApp* Find(const std::wstring& key);
    void SavePins() const;
    std::vector<DockApp> pins_;
    std::vector<DockApp> apps_;
    std::wstring signature_;
};
