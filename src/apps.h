// Running windows, pinned apps and their icons.
#pragma once
#include "common.h"

struct DockApp {
    std::wstring key;      // lower-case identity (AppUserModelID or exe path)
    std::wstring launch;   // what ShellExecute opens
    std::wstring name;
    std::vector<HWND> windows;
    bool pinned = false;
    std::shared_ptr<Gdiplus::Bitmap> icon;
};

class AppModel {
public:
    void LoadPins();
    bool Refresh();                       // true when the dock needs redrawing
    std::vector<DockApp>& Apps() { return apps_; }
    void Activate(const std::wstring& key);
    void Launch(const std::wstring& key);
    void TogglePin(const std::wstring& key);
    void CloseAll(const std::wstring& key);
private:
    DockApp* Find(const std::wstring& key);
    void SavePins() const;
    std::vector<DockApp> pins_;
    std::vector<DockApp> apps_;
    std::wstring signature_;
};
