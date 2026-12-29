// Wi-Fi, Bluetooth, volume, brightness and media keys.
#pragma once
#include "common.h"

struct WifiNetwork {
    std::wstring ssid, profile;
    int signal = 0;
    bool secured = false, connected = false;
};

struct SystemState {
    bool wifiPresent = false, wifiOn = false;
    bool btPresent = false, btOn = false;
    bool wifiListBlocked = false;           // Windows location permission is off
    std::wstring ssid;
    std::vector<WifiNetwork> networks;
    int brightness = -1;                    // -1 = not adjustable
    int dnd = -1, night = -1, airplane = -1;  // 1 on, 0 off, -1 Windows would not say
    std::wstring btDevice;                  // connected Bluetooth device(s)
    bool media = false, playing = false;    // something is in Windows' media controls
    std::wstring title, artist, player;
    std::shared_ptr<Gdiplus::Bitmap> art;
};

void SystemStart(HWND notify);              // start the background worker
void SystemStop();
void SystemRefresh(bool scanWifi);
SystemState SystemSnapshot();
void SystemSetWifi(bool on);
void SystemSetBluetooth(bool on);
void SystemSetBrightness(int percent);
void SystemSetDnd(bool on);
void SystemSetNight(bool on);
void SystemSetAirplane(bool on);
void SystemConnect(const std::wstring& profile);

bool GetVolume(float& level, bool& muted);
void SetVolume(float level);
void SetMuted(bool muted);
void SendKey(WORD vk);
void SystemRefreshMedia();                  // cheap; called often while the panel is open
void SystemMediaCommand(WORD vk);           // VK_MEDIA_PLAY_PAUSE, _NEXT_TRACK or _PREV_TRACK
