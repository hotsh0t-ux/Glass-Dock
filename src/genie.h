// Mac-style "genie" minimise and restore for windows with an icon in the dock.
#pragma once
#include "common.h"

// These return at once: the work is done on a thread of its own, which falls back to the usual
// minimise or restore if the effect is not possible for this window. They return false when the
// caller should do it in the usual way itself (animations are off, or the thread is held up).
// Asking again while the window is on its way turns it round.
// `icon` is the app's icon on screen, `above` the dock window the effect stays behind.
bool GenieMinimize(HWND window, const RECT& icon, HWND above);
bool GenieRestore(HWND window, const RECT& icon, HWND above);
// Also plays the effect for windows minimised with their own button. `dock` answers WM_APP_ICONOF.
void GenieStart(HWND dock);
void GenieShutdown();
// Turns the effect on or off. While it is off, Windows minimises and restores as usual.
void GenieEnable(bool on);
