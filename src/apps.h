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
    // `icon` (where it is on screen) and `dock` are for the minimise effect.
    void Activate(const std::wstring& key, const RECT& icon, HWND dock);
    void Launch(const std::wstring& key);
    void TogglePin(const std::wstring& key);
    void CloseAll(const std::wstring& key);
    // Drag and drop: put `key` where `target` is (behind it when `after`).
    // The new order is only written to disk by SaveMoves, when the icon is dropped.
    void Move(const std::wstring& key, const std::wstring& target, bool after);
    void SaveMoves();
private:
    DockApp* Find(const std::wstring& key);
    void SavePins() const;
    std::vector<DockApp> pins_;
    std::vector<DockApp> apps_;
    std::wstring signature_;
    bool moved_ = false;
};
