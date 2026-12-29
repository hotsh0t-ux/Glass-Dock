// A small "type a number" box for the custom settings.
#pragma once
#include "common.h"

// Returns false if cancelled. value holds the current setting on entry.
bool AskNumber(HWND owner, const wchar_t* title, const wchar_t* prompt, int low, int high, int& value);
