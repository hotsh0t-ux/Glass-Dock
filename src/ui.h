// The two windows: dock and control panel.
#pragma once
#include "common.h"

HWND CreateDock();
void DestroyDock();
void DockRelayout();

void PanelToggle(int anchorRight, int anchorBottom, float scale);
void PanelHide();
void PanelAppearanceChanged();
HWND CreatePanel();
// Wi-Fi, volume and battery, as shown on the dock's control panel button.
void DrawStatus(Gdiplus::Graphics& g, float x, float y, float w, float h, float scale, const Gdiplus::Color& ink);

void FlyoutToggle(int centreX, int bottom, float scale);  // tray icon pop-up
void FlyoutHide();
