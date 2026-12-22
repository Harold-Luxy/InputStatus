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

// Pure taskbar-indicator selection policy, shared by production code and tests.
// Tiers: 1 = input indicator with a recognized mode; 2 = other SystemTray
// NormalButton with a recognized mode; 3 = any input indicator (fallback).
struct ImeIndicatorCandidate {
    const wchar_t* name = nullptr;
    const wchar_t* className = nullptr;
};

inline int ImeIndicatorTier(const wchar_t* name, const wchar_t* className) {
    bool normalTrayButton = className && wcscmp(className, L"SystemTray.NormalButton") == 0;
    bool inputIndicator = name && wcsstr(name, L"任务栏输入指示") != nullptr;
    ImeMode parsed = ParseImeName(name);
    if (inputIndicator && parsed != ImeMode::Unknown) return 1;
    if (normalTrayButton && parsed != ImeMode::Unknown) return 2;
    if (inputIndicator) return 3;
    return 0;
}

inline int SelectImeIndicatorIndex(const ImeIndicatorCandidate* candidates, int count) {
    if (!candidates || count <= 0) return -1;
    int bestIndex = -1;
    int bestTier = 4;
    for (int i = 0; i < count; ++i) {
        int tier = ImeIndicatorTier(candidates[i].name, candidates[i].className);
        if (tier > 0 && tier < bestTier) {
            bestTier = tier;
            bestIndex = i;
        }
    }
    return bestIndex;
}

// Host window receives this message when the Chinese/English mode changes.
// wParam is (WPARAM)ImeMode.
constexpr UINT WM_APP_IME_STATE = WM_APP + 1;

bool StartImeWatcher(HWND notifyWnd);
void StopImeWatcher();
void RequestImeReacquire();
void RequestImeRefresh();
void SetImePollingActive(bool active);
