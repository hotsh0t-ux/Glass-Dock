// The symbols on the control panel and the dock's status button: solid, rounded, phone-style.
#pragma once
#include "common.h"

enum class Icon {
    Wifi, Bluetooth, Plane, Moon, Night, Sun, Speaker, Muted, Play, Pause, Prev, Next, Note,
    Chevron, Back, Lock, Check, Bolt
};

// Draws a symbol in a square of side `size` centred on (cx, cy). `level` is how many of the three
// parts of the Wi-Fi and speaker symbols are at full strength; the others are faint.
void DrawIcon(Gdiplus::Graphics& g, Icon icon, float cx, float cy, float size, const Gdiplus::Color& color, int level = 3);

void DrawBattery(Gdiplus::Graphics& g, float x, float y, float w, float h, int percent, bool charging,
                 const Gdiplus::Color& color);
