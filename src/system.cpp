#include "system.h"
#include <wlanapi.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <wbemidl.h>
#include <physicalmonitorenumerationapi.h>
#include <highlevelmonitorconfigurationapi.h>
#include <winstring.h>
#include <inspectable.h>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

#ifndef WLAN_AVAILABLE_NETWORK_CONNECTED
#define WLAN_AVAILABLE_NETWORK_CONNECTED 0x00000001
#define WLAN_AVAILABLE_NETWORK_HAS_PROFILE 0x00000002
#endif

namespace {

std::mutex g_lock;
std::condition_variable g_wake;
std::deque<std::function<void()>> g_jobs;
std::thread g_worker;
bool g_stop = false;
HWND g_notify = nullptr;
SystemState g_state;
int g_wantedBrightness = -1;
bool g_refreshQueued = false;

void Post(std::function<void()> job) {
    {
        std::lock_guard<std::mutex> hold(g_lock);
        g_jobs.push_back(std::move(job));
    }
    g_wake.notify_one();
}

void Notify() {
    if (g_notify) PostMessageW(g_notify, WM_APP_SYSUPDATE, 0, 0);
}

// ---- Radios (Windows.Devices.Radios through its raw COM layout) ------------
// Interface IDs and method order follow Microsoft's published Windows metadata.

const GUID IID_RadioStatics = {0x5fb6a12e, 0x67cb, 0x46ae, {0xaa, 0xe9, 0x65, 0x91, 0x9f, 0x86, 0xef, 0xf4}};
const GUID IID_AsyncInfo_ = {0x00000036, 0x0000, 0x0000, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};

}  // namespace

// Interfaces implemented by Windows, not by us. They must NOT be in an anonymous namespace:
// there the compiler sees no implementation, assumes none exists and breaks the calls.
namespace winabi {
struct IRadioAbi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE SetStateAsync(int state, IUnknown** op) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_StateChanged(void*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_StateChanged(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_State(int* state) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Name(HSTRING* name) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Kind(int* kind) = 0;
};
struct IRadioStaticsAbi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetRadiosAsync(IUnknown** op) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceSelector(HSTRING*) = 0;
    virtual HRESULT STDMETHODCALLTYPE FromIdAsync(HSTRING, IUnknown**) = 0;
    virtual HRESULT STDMETHODCALLTYPE RequestAccessAsync(IUnknown** op) = 0;
};
struct IAsyncInfoAbi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Id(UINT32*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Status(int*) = 0;
};
template <class T>
struct IAsyncOperationAbi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(T*) = 0;
};
struct IVectorViewAbi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32, IRadioAbi**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32*) = 0;
};
// The next two are not documented by Microsoft; layouts follow open-source tools that use them.
struct IQuietHoursAbi : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_UserSelectedProfile(LPWSTR* profile) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_UserSelectedProfile(LPCWSTR profile) = 0;
};
struct IRadioManagerAbi : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE IsRMSupported(DWORD* state) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetUIRadioInstances(IUnknown** list) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSystemRadioState(int* radiosOn, int* extra, int* reason) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetSystemRadioState(int radiosOn) = 0;
};
}  // namespace winabi

namespace {
using namespace winabi;

// Poll an async operation for up to three seconds and fetch its result.
template <class T>
bool Await(IUnknown* op, T* result) {
    if (!op) return false;
    IAsyncInfoAbi* info = nullptr;
    bool ok = false;
    if (SUCCEEDED(op->QueryInterface(IID_AsyncInfo_, reinterpret_cast<void**>(&info)))) {
        int status = 0;
        for (int i = 0; i < 300; ++i) {
            if (FAILED(info->get_Status(&status)) || status != 0) break;
            Sleep(10);
        }
        if (status == 1)
            ok = SUCCEEDED(static_cast<IAsyncOperationAbi<T>*>(static_cast<IInspectable*>(op))->GetResults(result));
        info->Release();
    }
    op->Release();
    return ok;
}

IRadioStaticsAbi* RadioStatics() {
    HMODULE dll = LoadLibraryW(L"combase.dll");
    if (!dll) return nullptr;
    using Create = HRESULT(WINAPI*)(PCNZWCH, UINT32, HSTRING*);
    using Delete = HRESULT(WINAPI*)(HSTRING);
    using Factory = HRESULT(WINAPI*)(HSTRING, REFIID, void**);
    auto create = reinterpret_cast<Create>(reinterpret_cast<void*>(GetProcAddress(dll, "WindowsCreateString")));
    auto destroy = reinterpret_cast<Delete>(reinterpret_cast<void*>(GetProcAddress(dll, "WindowsDeleteString")));
    auto factory = reinterpret_cast<Factory>(reinterpret_cast<void*>(GetProcAddress(dll, "RoGetActivationFactory")));
    if (!create || !destroy || !factory) return nullptr;
    const wchar_t name[] = L"Windows.Devices.Radios.Radio";
    HSTRING hs = nullptr;
    IRadioStaticsAbi* statics = nullptr;
    if (SUCCEEDED(create(name, static_cast<UINT32>(wcslen(name)), &hs))) {
        if (FAILED(factory(hs, IID_RadioStatics, reinterpret_cast<void**>(&statics)))) statics = nullptr;
        destroy(hs);
    }
    return statics;
}

constexpr int kRadioWifi = 1, kRadioBluetooth = 3, kRadioOn = 1, kRadioOff = 2;

template <class Fn>
void ForEachRadio(Fn fn) {
    IRadioStaticsAbi* statics = RadioStatics();
    if (!statics) return;
    IUnknown* op = nullptr;
    IVectorViewAbi* list = nullptr;
    if (SUCCEEDED(statics->GetRadiosAsync(&op)) && Await(op, &list) && list) {
        UINT32 n = 0;
        list->get_Size(&n);
        for (UINT32 i = 0; i < n; ++i) {
            IRadioAbi* radio = nullptr;
            if (FAILED(list->GetAt(i, &radio)) || !radio) continue;
            fn(statics, radio);
            radio->Release();
        }
        list->Release();
    }
    statics->Release();
}

void ReadRadios(SystemState& s) {
    ForEachRadio([&](IRadioStaticsAbi*, IRadioAbi* radio) {
        int kind = 0, state = 0;
        radio->get_Kind(&kind);
        radio->get_State(&state);
        if (kind == kRadioWifi) { s.wifiPresent = true; s.wifiOn |= state == kRadioOn; }
        if (kind == kRadioBluetooth) { s.btPresent = true; s.btOn |= state == kRadioOn; }
    });
}

void SetRadio(int wanted, bool on) {
    if (!FeatureBegin(L"bluetooth")) return;
    ForEachRadio([&](IRadioStaticsAbi* statics, IRadioAbi* radio) {
        int kind = 0;
        radio->get_Kind(&kind);
        if (kind != wanted) return;
        IUnknown* op = nullptr;
        int access = 0;
        if (SUCCEEDED(statics->RequestAccessAsync(&op))) Await(op, &access);
        op = nullptr;
        int result = 0;
        if (SUCCEEDED(radio->SetStateAsync(on ? kRadioOn : kRadioOff, &op))) Await(op, &result);
        if (result != 1)  // not "Allowed": let the user do it in Settings
            OpenUri(wanted == kRadioWifi ? L"ms-settings:network-wifi" : L"ms-settings:bluetooth");
    });
    FeatureEnd(L"bluetooth");
}

// ---- Wi-Fi list ------------------------------------------------------------

std::wstring SsidText(const DOT11_SSID& s) {
    int len = static_cast<int>(std::min<ULONG>(s.uSSIDLength, 32));
    const char* p = reinterpret_cast<const char*>(s.ucSSID);
    int n = MultiByteToWideChar(CP_UTF8, 0, p, len, nullptr, 0);
    std::wstring out(std::max(n, 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, p, len, &out[0], n);
    return out;
}

void ReadWifi(SystemState& s, bool scan) {
    HANDLE wlan = nullptr;
    DWORD version = 0;
    if (WlanOpenHandle(2, nullptr, &version, &wlan) != ERROR_SUCCESS) return;
    PWLAN_INTERFACE_INFO_LIST ifs = nullptr;
    if (WlanEnumInterfaces(wlan, nullptr, &ifs) == ERROR_SUCCESS && ifs && ifs->dwNumberOfItems) {
        s.wifiPresent = true;
        GUID id = ifs->InterfaceInfo[0].InterfaceGuid;
        if (scan) WlanScan(wlan, &id, nullptr, nullptr, nullptr);

        PWLAN_CONNECTION_ATTRIBUTES conn = nullptr;
        DWORD size = 0;
        DWORD err = WlanQueryInterface(wlan, &id, wlan_intf_opcode_current_connection, nullptr, &size,
                                       reinterpret_cast<PVOID*>(&conn), nullptr);
        if (err == ERROR_SUCCESS && conn) {
            if (conn->isState == wlan_interface_state_connected)
                s.ssid = SsidText(conn->wlanAssociationAttributes.dot11Ssid);
            WlanFreeMemory(conn);
        }

        PWLAN_AVAILABLE_NETWORK_LIST list = nullptr;
        err = WlanGetAvailableNetworkList(wlan, &id, 0, nullptr, &list);
        if (err == ERROR_ACCESS_DENIED) s.wifiListBlocked = true;
        if (err == ERROR_SUCCESS && list) {
            for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
                const WLAN_AVAILABLE_NETWORK& n = list->Network[i];
                WifiNetwork net;
                net.ssid = SsidText(n.dot11Ssid);
                if (net.ssid.empty()) continue;
                net.signal = static_cast<int>(n.wlanSignalQuality);
                net.secured = n.bSecurityEnabled != 0;
                net.connected = (n.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) != 0;
                if (n.dwFlags & WLAN_AVAILABLE_NETWORK_HAS_PROFILE) net.profile = n.strProfileName;
                auto same = std::find_if(s.networks.begin(), s.networks.end(),
                                         [&](const WifiNetwork& o) { return o.ssid == net.ssid; });
                if (same == s.networks.end()) s.networks.push_back(net);
                else {
                    same->connected |= net.connected;
                    same->signal = std::max(same->signal, net.signal);
                    if (same->profile.empty()) same->profile = net.profile;
                }
            }
            WlanFreeMemory(list);
            std::stable_sort(s.networks.begin(), s.networks.end(), [](const WifiNetwork& a, const WifiNetwork& b) {
                if (a.connected != b.connected) return a.connected;
                return a.signal > b.signal;
            });
        }
    }
    if (ifs) WlanFreeMemory(ifs);
    WlanCloseHandle(wlan, nullptr);
}

// ---- Brightness: WMI for laptop panels, DDC/CI for external monitors -------

// Reads the level when set < 0, otherwise applies it. Returns -1 if unsupported.
int WmiBrightness(int set) {
    IWbemLocator* locator = nullptr;
    IWbemServices* services = nullptr;
    int result = -1;
    if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator,
                                reinterpret_cast<void**>(&locator))))
        return -1;
    BSTR ns = SysAllocString(L"ROOT\\WMI");
    if (SUCCEEDED(locator->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &services))) {
        CoSetProxyBlanket(services, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                          RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
        BSTR wql = SysAllocString(L"WQL");
        BSTR query = SysAllocString(set < 0 ? L"SELECT * FROM WmiMonitorBrightness"
                                            : L"SELECT * FROM WmiMonitorBrightnessMethods");
        IEnumWbemClassObject* rows = nullptr;
        if (SUCCEEDED(services->ExecQuery(wql, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                                          nullptr, &rows))) {
            IWbemClassObject* row = nullptr;
            ULONG got = 0;
            if (rows->Next(2000, 1, &row, &got) == S_OK && got) {
                VARIANT v;
                VariantInit(&v);
                if (set < 0) {
                    if (SUCCEEDED(row->Get(L"CurrentBrightness", 0, &v, nullptr, nullptr)) &&
                        SUCCEEDED(VariantChangeType(&v, &v, 0, VT_I4)))
                        result = v.lVal;
                } else if (SUCCEEDED(row->Get(L"__PATH", 0, &v, nullptr, nullptr)) && v.vt == VT_BSTR) {
                    BSTR cls = SysAllocString(L"WmiMonitorBrightnessMethods");
                    BSTR method = SysAllocString(L"WmiSetBrightness");
                    IWbemClassObject *klass = nullptr, *signature = nullptr, *args = nullptr;
                    if (SUCCEEDED(services->GetObject(cls, 0, nullptr, &klass, nullptr)) &&
                        SUCCEEDED(klass->GetMethod(method, 0, &signature, nullptr)) && signature &&
                        SUCCEEDED(signature->SpawnInstance(0, &args))) {
                        VARIANT timeout, level;
                        VariantInit(&timeout);
                        VariantInit(&level);
                        timeout.vt = VT_I4;   timeout.lVal = 1;
                        level.vt = VT_UI1;    level.bVal = static_cast<BYTE>(set);
                        args->Put(L"Timeout", 0, &timeout, 0);
                        args->Put(L"Brightness", 0, &level, 0);
                        if (SUCCEEDED(services->ExecMethod(v.bstrVal, method, 0, nullptr, args, nullptr, nullptr)))
                            result = set;
                    }
                    if (args) args->Release();
                    if (signature) signature->Release();
                    if (klass) klass->Release();
                    SysFreeString(cls);
                    SysFreeString(method);
                }
                VariantClear(&v);
                row->Release();
            }
            rows->Release();
        }
        SysFreeString(wql);
        SysFreeString(query);
        services->Release();
    }
    SysFreeString(ns);
    locator->Release();
    return result;
}

int DdcBrightness(int set) {
    HMONITOR monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    DWORD count = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(monitor, &count) || !count) return -1;
    std::vector<PHYSICAL_MONITOR> list(count);
    if (!GetPhysicalMonitorsFromHMONITOR(monitor, count, list.data())) return -1;
    int result = -1;
    DWORD lo = 0, cur = 0, hi = 0;
    if (GetMonitorBrightness(list[0].hPhysicalMonitor, &lo, &cur, &hi) && hi > lo) {
        if (set < 0) result = static_cast<int>((cur - lo) * 100 / (hi - lo));
        else if (SetMonitorBrightness(list[0].hPhysicalMonitor, lo + (hi - lo) * set / 100)) result = set;
    }
    DestroyPhysicalMonitors(count, list.data());
    return result;
}

int Brightness(int set) {
    int r = WmiBrightness(set);
    return r >= 0 ? r : DdcBrightness(set);
}

// ---- Do Not Disturb, airplane mode, night light ----------------------------

const GUID CLSID_QuietHours = {0xf53321fa, 0x34f8, 0x4b7f, {0xb9, 0xa3, 0x36, 0x18, 0x77, 0xcb, 0x94, 0xcf}};
const GUID IID_QuietHours = {0x6bff4732, 0x81ec, 0x4ffb, {0xae, 0x67, 0xb6, 0xc1, 0xbc, 0x29, 0x63, 0x1f}};
const GUID CLSID_RadioManager = {0x581333f6, 0x28db, 0x41be, {0xbc, 0x7a, 0xff, 0x20, 0x1f, 0x12, 0xf3, 0xf6}};
const GUID IID_RadioManager = {0xdb3afbfb, 0x08e6, 0x46c6, {0xaa, 0x70, 0xbf, 0x9a, 0x34, 0xc3, 0x0a, 0xb7}};

// Reads Do Not Disturb when set < 0, otherwise switches it. Returns the state or -1.
int DoNotDisturb(int set) {
    IQuietHoursAbi* quiet = nullptr;
    if (FAILED(CoCreateInstance(CLSID_QuietHours, nullptr, CLSCTX_LOCAL_SERVER, IID_QuietHours,
                                reinterpret_cast<void**>(&quiet))))
        return -1;
    int result = -1;
    if (set >= 0) {
        if (SUCCEEDED(quiet->put_UserSelectedProfile(set ? L"Microsoft.QuietHoursProfile.PriorityOnly"
                                                        : L"Microsoft.QuietHoursProfile.Unrestricted")))
            result = set;
    } else {
        LPWSTR profile = nullptr;
        if (SUCCEEDED(quiet->get_UserSelectedProfile(&profile)) && profile) {
            result = wcsstr(profile, L"Unrestricted") ? 0 : 1;
            CoTaskMemFree(profile);
        }
    }
    quiet->Release();
    return result;
}

int Airplane(int set) {
    IRadioManagerAbi* manager = nullptr;
    if (FAILED(CoCreateInstance(CLSID_RadioManager, nullptr, CLSCTX_LOCAL_SERVER, IID_RadioManager,
                                reinterpret_cast<void**>(&manager))))
        return -1;
    int result = -1;
    if (set >= 0) {
        if (SUCCEEDED(manager->SetSystemRadioState(set ? 0 : 1))) result = set;
    } else {
        int radiosOn = 0, extra = 0, reason = 0;
        if (SUCCEEDED(manager->GetSystemRadioState(&radiosOn, &extra, &reason))) result = radiosOn ? 0 : 1;
    }
    manager->Release();
    return result;
}

// Night light has no API; Windows keeps its on/off state in this registry blob.
int NightLight(int set) {
    const wchar_t* path = L"Software\\Microsoft\\Windows\\CurrentVersion\\CloudStore\\Store\\DefaultAccount\\Current\\"
                          L"default$windows.data.bluelightreduction.bluelightreductionstate\\"
                          L"windows.data.bluelightreduction.bluelightreductionstate";
    BYTE data[256];
    DWORD size = sizeof(data);
    if (RegGetValueW(HKEY_CURRENT_USER, path, L"Data", RRF_RT_REG_BINARY, nullptr, data, &size) || size < 30 ||
        size > 200 || (data[18] != 0x15 && data[18] != 0x13))
        return -1;  // unfamiliar layout: leave it alone
    int on = data[18] == 0x15 ? 1 : 0;
    if (set < 0 || set == on) return on;
    std::vector<BYTE> next(data, data + size);
    if (set) {
        next.insert(next.begin() + 23, {0x10, 0x00});
        next[18] = 0x15;
    } else {
        if (next[23] != 0x10 || next[24] != 0x00) return -1;
        next.erase(next.begin() + 23, next.begin() + 25);
        next[18] = 0x13;
    }
    for (int i = 10; i < 15; ++i)  // the timestamp has to move forward
        if (next[i] != 0xff) { ++next[i]; break; }
    if (RegSetKeyValueW(HKEY_CURRENT_USER, path, L"Data", REG_BINARY, next.data(), static_cast<DWORD>(next.size())))
        return -1;
    return set;
}

void Refresh(bool scan) {
    SystemState s;
    if (FeatureBegin(L"wifi")) { ReadWifi(s, scan); FeatureEnd(L"wifi"); }
    if (FeatureBegin(L"bluetooth")) { ReadRadios(s); FeatureEnd(L"bluetooth"); }
    if (FeatureBegin(L"brightness")) { s.brightness = Brightness(-1); FeatureEnd(L"brightness"); }
    if (FeatureBegin(L"dnd")) { s.dnd = DoNotDisturb(-1); FeatureEnd(L"dnd"); }
    if (FeatureBegin(L"airplane")) { s.airplane = Airplane(-1); FeatureEnd(L"airplane"); }
    s.night = NightLight(-1);
    {
        std::lock_guard<std::mutex> hold(g_lock);
        g_state = s;
        if (g_wantedBrightness >= 0) g_state.brightness = g_wantedBrightness;
        g_refreshQueued = false;
    }
    Notify();
}

void Worker() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    CoInitializeSecurity(nullptr, -1, nullptr, nullptr, RPC_C_AUTHN_LEVEL_DEFAULT,
                         RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE, nullptr);
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> hold(g_lock);
            g_wake.wait(hold, [] { return g_stop || !g_jobs.empty(); });
            if (g_stop) break;
            job = std::move(g_jobs.front());
            g_jobs.pop_front();
        }
        job();
    }
    CoUninitialize();
}

template <class Fn>
void WithEndpoint(Fn fn) {
    IMMDeviceEnumerator* devices = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void**>(&devices))))
        return;
    IMMDevice* device = nullptr;
    if (SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, &device))) {
        IAudioEndpointVolume* volume = nullptr;
        if (SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                       reinterpret_cast<void**>(&volume)))) {
            fn(volume);
            volume->Release();
        }
        device->Release();
    }
    devices->Release();
}

}  // namespace

void SystemStart(HWND notify) {
    g_notify = notify;
    g_worker = std::thread(Worker);
}

void SystemStop() {
    {
        std::lock_guard<std::mutex> hold(g_lock);
        g_stop = true;
    }
    g_wake.notify_one();
    if (g_worker.joinable()) g_worker.join();
}

void SystemRefresh(bool scanWifi) {
    {
        std::lock_guard<std::mutex> hold(g_lock);
        if (g_refreshQueued && !scanWifi) return;
        g_refreshQueued = true;
    }
    Post([scanWifi] { Refresh(scanWifi); });
}

SystemState SystemSnapshot() {
    std::lock_guard<std::mutex> hold(g_lock);
    return g_state;
}

void SystemSetWifi(bool on) {
    {
        std::lock_guard<std::mutex> hold(g_lock);
        g_state.wifiOn = on;
    }
    Post([on] { SetRadio(kRadioWifi, on); Sleep(600); Refresh(on); });
}

void SystemSetBluetooth(bool on) {
    {
        std::lock_guard<std::mutex> hold(g_lock);
        g_state.btOn = on;
    }
    Post([on] { SetRadio(kRadioBluetooth, on); Sleep(300); Refresh(false); });
}

void SystemSetBrightness(int percent) {
    bool idle;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        idle = g_wantedBrightness < 0;
        g_wantedBrightness = std::clamp(percent, 0, 100);
        g_state.brightness = g_wantedBrightness;
    }
    // While dragging, only the newest value is sent to the monitor.
    if (!idle) return;
    Post([] {
        for (;;) {
            int value;
            {
                std::lock_guard<std::mutex> hold(g_lock);
                value = g_wantedBrightness;
            }
            Brightness(value);
            std::lock_guard<std::mutex> hold(g_lock);
            if (g_wantedBrightness == value) { g_wantedBrightness = -1; break; }
        }
    });
}

// Shows the new position at once, applies it, then reads back what Windows did.
static void Toggle(int SystemState::*field, const wchar_t* guard, int (*apply)(int), bool on, const wchar_t* settings) {
    {
        std::lock_guard<std::mutex> hold(g_lock);
        g_state.*field = on;
    }
    Post([=] {
        bool ok = false;
        if (FeatureBegin(guard)) {
            ok = apply(on ? 1 : 0) >= 0;
            FeatureEnd(guard);
        }
        LogLine(std::wstring(guard) + (on ? L" on: " : L" off: ") + (ok ? L"done" : L"refused"));
        if (!ok) OpenUri(settings);
        Sleep(700);
        Refresh(false);
    });
}

void SystemSetDnd(bool on) { Toggle(&SystemState::dnd, L"dnd", DoNotDisturb, on, L"ms-settings:notifications"); }
void SystemSetNight(bool on) { Toggle(&SystemState::night, L"night", NightLight, on, L"ms-settings:nightlight"); }
void SystemSetAirplane(bool on) {
    Toggle(&SystemState::airplane, L"airplane", Airplane, on, L"ms-settings:network-airplanemode");
}

void SystemConnect(const std::wstring& profile) {
    Post([profile] {
        HANDLE wlan = nullptr;
        DWORD version = 0;
        if (WlanOpenHandle(2, nullptr, &version, &wlan) != ERROR_SUCCESS) return;
        PWLAN_INTERFACE_INFO_LIST ifs = nullptr;
        if (WlanEnumInterfaces(wlan, nullptr, &ifs) == ERROR_SUCCESS && ifs && ifs->dwNumberOfItems) {
            WLAN_CONNECTION_PARAMETERS p{};
            p.wlanConnectionMode = wlan_connection_mode_profile;
            p.strProfile = profile.c_str();
            p.dot11BssType = dot11_BSS_type_any;
            if (WlanConnect(wlan, &ifs->InterfaceInfo[0].InterfaceGuid, &p, nullptr) != ERROR_SUCCESS)
                OpenUri(L"ms-availablenetworks:");
        }
        if (ifs) WlanFreeMemory(ifs);
        WlanCloseHandle(wlan, nullptr);
        Sleep(2500);
        Refresh(false);
    });
}

bool GetVolume(float& level, bool& muted) {
    bool ok = false;
    WithEndpoint([&](IAudioEndpointVolume* v) {
        BOOL m = FALSE;
        ok = SUCCEEDED(v->GetMasterVolumeLevelScalar(&level)) && SUCCEEDED(v->GetMute(&m));
        muted = m != FALSE;
    });
    return ok;
}

void SetVolume(float level) {
    WithEndpoint([&](IAudioEndpointVolume* v) {
        v->SetMasterVolumeLevelScalar(std::clamp(level, 0.f, 1.f), nullptr);
        if (level > 0) v->SetMute(FALSE, nullptr);
    });
}

void SetMuted(bool muted) {
    WithEndpoint([&](IAudioEndpointVolume* v) { v->SetMute(muted ? TRUE : FALSE, nullptr); });
}

void SendKey(WORD vk) {
    INPUT in[2]{};
    in[0].type = in[1].type = INPUT_KEYBOARD;
    in[0].ki.wVk = in[1].ki.wVk = vk;
    in[0].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
    in[1].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}
