#pragma once

#include <windows.h>

enum class ImeMode {
    Unknown = 0,
    Chinese = 1,
    English = 2,
};

// Parse the taskbar input indicator's UIA Name.
// Microsoft Pinyin uses 中文模式 / 英语模式 (and legacy 英文输入);
// the Microsoft Store 中文输入法 (BingKeyboard) uses 英文模式.
inline ImeMode ParseImeName(const wchar_t* name) {
    if (!name) return ImeMode::Unknown;
    if (wcsstr(name, L"中文模式")) return ImeMode::Chinese;
    if (wcsstr(name, L"英文模式") || wcsstr(name, L"英语模式") || wcsstr(name, L"英文输入")) {
        return ImeMode::English;
    }
    return ImeMode::Unknown;
}

// Host window receives this message when the Chinese/English mode changes.
// wParam is (WPARAM)ImeMode.
constexpr UINT WM_APP_IME_STATE = WM_APP + 1;

bool StartImeWatcher(HWND notifyWnd);
void StopImeWatcher();
void RequestImeReacquire();
void RequestImeRefresh();
void SetImePollingActive(bool active);
