// Show/hide animation shared by the dock and its pop-ups.
#pragma once
#include "common.h"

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
