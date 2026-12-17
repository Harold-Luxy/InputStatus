#pragma once

#include <windows.h>

enum class ImeMode {
    Unknown = 0,
    Chinese = 1,
    English = 2,
};

// Host window receives this message when the Chinese/English mode changes.
// wParam is (WPARAM)ImeMode.
constexpr UINT WM_APP_IME_STATE = WM_APP + 1;

bool StartImeWatcher(HWND notifyWnd);
void StopImeWatcher();
void RequestImeReacquire();
