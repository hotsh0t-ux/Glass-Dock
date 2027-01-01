// Show/hide animation shared by the dock and its pop-ups.
#pragma once
#include "common.h"
#include <atomic>

// Waits for the screen's next refresh, so animations are as smooth as the screen allows.
class FramePacer {
public:
    void Wait() {
        const ULONGLONG before = GetTickCount64();
        if (FAILED(DwmFlush())) { Sleep(8); return; }
        // With the screen off there is nothing to wait for; do not spin then.
        quick_ = GetTickCount64() - before < 2 ? quick_ + 1 : 0;
        if (quick_ > 20) Sleep(8);
    }
private:
    int quick_ = 0;
};

// Posts `message` to a window once per screen refresh while running. A new one is sent only
// after Done(), so slow drawing skips frames instead of queueing them up.
class FrameClock {
public:
    void Run(HWND window, UINT message) {
        window_ = window;
        message_ = message;
        if (!go_) go_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!thread_) thread_ = CreateThread(nullptr, 0, Loop, this, 0, nullptr);
        SetEvent(go_);
    }
    void Pause() { if (go_) ResetEvent(go_); }
    void Done() { pending_ = false; }
    void Stop() {
        if (!thread_) return;
        quit_ = true;
        SetEvent(go_);
        WaitForSingleObject(thread_, 1000);
        CloseHandle(thread_);
        thread_ = nullptr;
    }
private:
    static DWORD WINAPI Loop(void* self) {
        auto& c = *static_cast<FrameClock*>(self);
        FramePacer pacer;
        while (WaitForSingleObject(c.go_, INFINITE) == WAIT_OBJECT_0 && !c.quit_) {
            pacer.Wait();
            if (!c.pending_.exchange(true) && !PostMessageW(c.window_, c.message_, 0, 0)) c.pending_ = false;
        }
        return 0;
    }
    HANDLE go_ = nullptr, thread_ = nullptr;
    std::atomic<bool> pending_{false}, quit_{false};
    std::atomic<HWND> window_{nullptr};
    std::atomic<UINT> message_{0};
};

// Seconds since the previous call, limited so that a pause does not become a jump.
class FrameTime {
public:
    float Next(float longest = 0.04f) {
        LARGE_INTEGER now, rate;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&rate);
        const double passed = last_ ? static_cast<double>(now.QuadPart - last_) / rate.QuadPart : 0;
        last_ = now.QuadPart;
        return std::min(longest, static_cast<float>(passed));
    }
private:
    LONGLONG last_ = 0;
};

// How far to move towards a goal in this frame; the same speed at any frame rate.
inline float Towards(float seconds, float pace) { return 1 - std::exp(-seconds / pace); }

// A distance that springs back to 0 without overshooting. It keeps its speed when moved again
// half-way, and behaves the same at any frame rate.
struct Spring {
    float x = 0, v = 0;
    bool Resting() const { return x == 0 && v == 0; }
    void Advance(float seconds, float stiffness = 20) {
        const float a = v + stiffness * x, e = std::exp(-stiffness * seconds);
        x = (x + a * seconds) * e;
        v = (v - stiffness * a * seconds) * e;
        if (std::fabs(x) < 0.2f && std::fabs(v) < 4) x = v = 0;
    }
};

// Visibility runs from 0 (hidden) to 1 (shown) and can be reversed part-way.
class Motion {
public:
    void To(bool shown, bool instant = false) {
        Advance();
        target_ = shown ? 1.f : 0.f;
        if (instant) value_ = target_;
    }
    // Call once per frame; returns the eased visibility.
    float Advance(float milliseconds = 200) {
        ULONGLONG now = GetTickCount64();
        float step = std::min<float>(static_cast<float>(now - last_), 40.f) / milliseconds;
        last_ = now;
        value_ = target_ > value_ ? std::min(target_, value_ + step) : std::max(target_, value_ - step);
        return Value();
    }
    float Value() const { float rest = 1 - value_; return 1 - rest * rest * rest; }  // ease-out
    bool Moving() const { return value_ != target_; }
    bool Shown() const { return target_ > 0; }       // shown or on its way in
    bool Gone() const { return value_ == 0 && target_ == 0; }
private:
    float value_ = 0, target_ = 0;
    ULONGLONG last_ = 0;
};
