#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00

#include <windows.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <sddl.h>

#include <cmath>
#include <cstdio>
#include <vector>

#include "config.h"
#include "ime_uia.h"
#include "log.h"
#include "render.h"
#include "shift_predict.h"
#include "inputstatus_version_generated.h"

static const wchar_t* kHostClass = L"InputStatusHost";
static const wchar_t* kOverlayClass = L"InputStatusOverlay";
static const wchar_t* kMutexName = L"Local\\InputStatus_SingleInstance";
static const int kAppIconId = 101;

static const UINT WM_APP_TRAY = WM_APP + 20;
static const UINT_PTR kTrayId = 1;
static const UINT_PTR kCapsTimerId = 1;
static const UINT_PTR kShiftTimerId = 2;
static const UINT_PTR kCursorTimerId = 3;
static const UINT_PTR kImePredictTimerId = 4;
static const ULONGLONG kImePredictTimeoutMs = 300;

static const int kCmdOverlayDurationBase = 1100;
static const int kCmdReload = 1010;
static const int kCmdExit = 1011;
static const int kCmdAutostart = 1012;

struct OverlayDurationChoice {
    const wchar_t* label;
    int ms;
};

static const OverlayDurationChoice kOverlayDurations[] = {
    { L"常驻", 0 },
    { L"0.5秒", 500 },
    { L"1秒", 1000 },
    { L"2秒", 2000 },
    { L"3秒", 3000 },
};
static const int kOverlayDurationCount = (int)(sizeof(kOverlayDurations) / sizeof(kOverlayDurations[0]));
static const wchar_t* kOverlaySettingsRegPath = L"Software\\InputStatus";
static const wchar_t* kOverlayDurationRegValue = L"OverlayDurationMs";
static const wchar_t* kRunKeyPath = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* kRunValueName = L"InputStatus";

static HINSTANCE g_hInst = nullptr;
static HWND g_host = nullptr;
static HWND g_overlay = nullptr;
static Config g_cfg;
static ShiftPrediction g_shiftPredict;
static bool g_capsOn = false;
static bool g_shiftPhysDown = false;
static bool g_shiftLongHeld = false;
static bool g_visible = false;
static bool g_trayAdded = false;
static HICON g_trayIcon = nullptr;
static HICON g_iconBig = nullptr;
static HICON g_iconSmall = nullptr;
static bool g_iconBigOwned = false;
static bool g_iconSmallOwned = false;
static HBITMAP g_layerBitmap = nullptr;
static GlyphKind g_renderGlyph = GlyphKind::None;
static float g_renderScale = 0.0f;
static int g_winX = 0, g_winY = 0, g_winW = 0, g_winH = 0;
static UINT g_msgTaskbarCreated = 0;
static int g_overlayDurationMs = 0;          // 0 = permanent, otherwise milliseconds
static ULONGLONG g_overlayDeadlineTick = 0;  // timed display deadline (GetTickCount64)
static GlyphKind g_prevGlyph = GlyphKind::None;
static bool g_prevIBeam = false;
static HCURSOR g_ibeamCursor = nullptr;
static HMONITOR g_dpiCacheMonitor = nullptr;
static float g_dpiCacheScale = 0.0f;

static void UpdateOverlay(bool force);

static void LogIntegrityLevel() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return;
    DWORD len = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &len);
    if (len > 0) {
        std::vector<BYTE> buf(len);
        if (GetTokenInformation(token, TokenIntegrityLevel, buf.data(), len, &len)) {
            TOKEN_MANDATORY_LABEL* tml = (TOKEN_MANDATORY_LABEL*)buf.data();
            LPWSTR s = nullptr;
            if (ConvertSidToStringSidW(tml->Label.Sid, &s)) {
                LogLine(L"integrity=%ls", s);
                LocalFree(s);
            }
        }
    }
    CloseHandle(token);
}

static bool IsValidOverlayDuration(int ms) {
    for (int i = 0; i < kOverlayDurationCount; ++i) {
        if (kOverlayDurations[i].ms == ms) return true;
    }
    return false;
}

static int LoadOverlayDurationMs() {
    DWORD value = 0;
    DWORD size = sizeof(value);
    LONG r = RegGetValueW(HKEY_CURRENT_USER, kOverlaySettingsRegPath, kOverlayDurationRegValue,
                          RRF_RT_REG_DWORD, nullptr, &value, &size);
    if (r == ERROR_SUCCESS && IsValidOverlayDuration((int)value)) return (int)value;
    return 0;
}

static void SaveOverlayDurationMs(int ms) {
    HKEY key = nullptr;
    LONG r = RegCreateKeyExW(HKEY_CURRENT_USER, kOverlaySettingsRegPath, 0, nullptr, 0,
                             KEY_SET_VALUE, nullptr, &key, nullptr);
    if (r != ERROR_SUCCESS) {
        LogLine(L"overlay duration: RegCreateKeyExW failed err=%ld", (long)r);
        return;
    }
    DWORD v = (DWORD)ms;
    r = RegSetValueExW(key, kOverlayDurationRegValue, 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
    RegCloseKey(key);
    if (r != ERROR_SUCCESS) {
        LogLine(L"overlay duration: RegSetValueExW failed err=%ld", (long)r);
    } else {
        LogLine(L"overlay duration saved: %d ms", ms);
    }
}

static bool ReadAutostartCommand(std::wstring& command) {
    command.clear();
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD bytes = 0;
    LONG r = RegQueryValueExW(key, kRunValueName, nullptr, &type, nullptr, &bytes);
    if (r != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) ||
        bytes <= sizeof(wchar_t) || bytes % sizeof(wchar_t) != 0) {
        RegCloseKey(key);
        return false;
    }
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    r = RegQueryValueExW(key, kRunValueName, nullptr, &type, (LPBYTE)&value[0], &bytes);
    RegCloseKey(key);
    if (r != ERROR_SUCCESS) return false;
    size_t nul = value.find(L'\0');
    if (nul != std::wstring::npos) value.resize(nul);
    if (value.empty()) return false;
    command = std::move(value);
    return true;
}

static bool BuildAutostartCommand(std::wstring& command, std::wstring& error) {
    command.clear();
    error.clear();
    wchar_t exePath[32768] = {};
    DWORD exeLen = GetModuleFileNameW(nullptr, exePath, _countof(exePath));
    if (exeLen == 0 || exeLen >= _countof(exePath)) {
        error = L"无法获取当前 exe 路径";
        return false;
    }
    command = L"\"" + std::wstring(exePath, exeLen) + L"\"";
    // run.cmd starts the exe with its project config selected by environment
    // variable. Carry that same path into the Run command so direct startup
    // uses the user's configuration even though run.cmd is not invoked.
    wchar_t configPath[32768] = {};
    DWORD configLen = GetEnvironmentVariableW(L"INPUTSTATUS_CONFIG", configPath, _countof(configPath));
    if (configLen > 0 && configLen < _countof(configPath)) {
        command += L" --config \"" + std::wstring(configPath, configLen) + L"\"";
    }
    return true;
}

static bool IsAutostartEnabled() {
    std::wstring stored;
    if (!ReadAutostartCommand(stored)) return false;
    std::wstring expected;
    std::wstring error;
    if (!BuildAutostartCommand(expected, error)) return false;
    return _wcsicmp(stored.c_str(), expected.c_str()) == 0;
}

static bool SetAutostart(bool enable, std::wstring& error) {
    error.clear();
    if (enable) {
        std::wstring command;
        if (!BuildAutostartCommand(command, error)) return false;
        HKEY key = nullptr;
        LONG r = RegCreateKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, nullptr, 0,
                                 KEY_SET_VALUE, nullptr, &key, nullptr);
        if (r != ERROR_SUCCESS) {
            error = L"无法打开开机启动注册表键（错误 " + std::to_wstring(r) + L"）";
            return false;
        }
        r = RegSetValueExW(key, kRunValueName, 0, REG_SZ,
                           (const BYTE*)command.c_str(),
                           (DWORD)((command.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(key);
        if (r != ERROR_SUCCESS) {
            error = L"写入开机启动注册表失败（错误 " + std::to_wstring(r) + L"）";
            return false;
        }
        LogLine(L"autostart enabled: %ls", command.c_str());
        return true;
    }
    HKEY key = nullptr;
    LONG r = RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_SET_VALUE, &key);
    if (r == ERROR_FILE_NOT_FOUND) {
        LogLine(L"autostart disabled (Run key absent)");
        return true;
    }
    if (r != ERROR_SUCCESS) {
        error = L"无法打开开机启动注册表键（错误 " + std::to_wstring(r) + L"）";
        return false;
    }
    r = RegDeleteValueW(key, kRunValueName);
    RegCloseKey(key);
    if (r != ERROR_SUCCESS && r != ERROR_FILE_NOT_FOUND) {
        error = L"删除开机启动注册表项失败（错误 " + std::to_wstring(r) + L"）";
        return false;
    }
    LogLine(L"autostart disabled");
    return true;
}

static void ToggleAutostart() {
    bool enable = !IsAutostartEnabled();
    std::wstring error;
    if (!SetAutostart(enable, error)) {
        LogLine(L"autostart toggle failed: %ls", error.c_str());
        std::wstring message = L"设置开机自动启动失败：\n" + error;
        MessageBoxW(g_host, message.c_str(), L"InputStatus", MB_OK | MB_ICONWARNING);
    }
}

static void ClampWindowToMonitor(HMONITOR mon, int& x, int& y, int w, int h) {
    if (!mon) return;
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return;
    const RECT& r = mi.rcWork;
    int maxX = r.right - w;
    int maxY = r.bottom - h;
    if (maxX < r.left) x = r.left;
    else {
        if (x < r.left) x = r.left;
        if (x > maxX) x = maxX;
    }
    if (maxY < r.top) y = r.top;
    else {
        if (y < r.top) y = r.top;
        if (y > maxY) y = maxY;
    }
}

static float DpiScaleForMonitor(HMONITOR mon) {
    if (mon && mon == g_dpiCacheMonitor && g_dpiCacheScale > 0.0f) {
        return g_dpiCacheScale;
    }
    UINT dpiX = 96, dpiY = 96;
    float scale;
    if (mon && SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) && dpiX != 0) {
        scale = (float)dpiX / 96.0f;
    } else {
        UINT dpi = GetDpiForSystem();
        if (dpi == 0) dpi = 96;
        scale = (float)dpi / 96.0f;
    }
    if (mon) {
        g_dpiCacheMonitor = mon;
        g_dpiCacheScale = scale;
    }
    return scale;
}

static void InvalidateDpiScaleCache() {
    g_dpiCacheMonitor = nullptr;
    g_dpiCacheScale = 0.0f;
}

static bool IsIBeamCursorHandle(HCURSOR hCursor) {
    if (!hCursor) return false;
    if (!g_ibeamCursor) g_ibeamCursor = LoadCursorW(nullptr, IDC_IBEAM);
    return g_ibeamCursor != nullptr && hCursor == g_ibeamCursor;
}

static bool QueryCursorState(POINT& pt, bool& isIBeam) {
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci)) {
        isIBeam = false;
        return false;
    }
    pt = ci.ptScreenPos;
    isIBeam = ((ci.flags & CURSOR_SHOWING) != 0) && IsIBeamCursorHandle(ci.hCursor);
    return true;
}

static GlyphKind ComputeGlyph() {
    if (g_capsOn) {
        if (g_shiftLongHeld) return GlyphKind::English; // CapsLock on + Shift long-held -> lower-case "a"
        return GlyphKind::CapsA;                    // CapsLock on + Shift not held -> "A"
    }
    if (g_shiftLongHeld) return GlyphKind::CapsA;    // CapsLock off + Shift long-held -> "A"
    if (g_shiftPredict.effectiveMode() == ImeMode::Chinese) return GlyphKind::Chinese;
    if (g_shiftPredict.effectiveMode() == ImeMode::English) return GlyphKind::English;
    return GlyphKind::None;
}

static bool IsShiftKey(USHORT vk) {
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT;
}

static void MarkShiftMouseChord() {
    if (g_shiftPredict.OnChordActivity()) LogLine(L"Shift chord: mouse button down");
}

static void PollShiftChordMouse() {
    if (!g_shiftPhysDown || g_shiftPredict.chordDirty()) return;
    static const int buttons[] = { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2 };
    for (int b : buttons) {
        if (GetAsyncKeyState(b) & 0x8000) {
            MarkShiftMouseChord();
            return;
        }
    }
}

// Registering mouse Raw Input only while Shift is physically down catches
// button clicks shorter than the 30 ms polling interval without paying
// WM_INPUT mouse-move traffic for the rest of the session. PollShiftChordMouse
// remains as a fallback if registration fails.
static void SetShiftMouseRawInput(bool enable) {
    RAWINPUTDEVICE rid{};
    rid.usUsagePage = 0x01;
    rid.usUsage = 0x02;
    rid.dwFlags = enable ? RIDEV_INPUTSINK : RIDEV_REMOVE;
    rid.hwndTarget = enable ? g_host : nullptr;
    if (!RegisterRawInputDevices(&rid, 1, sizeof(rid))) {
        LogLine(L"RegisterRawInputDevices(mouse) enable=%d failed err=%lu",
                enable ? 1 : 0, GetLastError());
    }
}

static bool TryPredictImeOnShiftRelease() {
    ShiftPredictAttempt attempt = g_shiftPredict.AttemptOnShiftRelease(GetTickCount64(), g_prevIBeam);
    if (attempt.action == ShiftPredictAction::SkipChord) {
        LogLine(L"IME predict skipped: modified Shift chord");
        return false;
    }
    if (attempt.action == ShiftPredictAction::SkipRecentUiaState) {
        LogLine(L"IME predict skipped: recent UIA update");
        return false;
    }
    if (attempt.action != ShiftPredictAction::Predict) return false;
    if (!SetTimer(g_host, kImePredictTimerId, (UINT)kImePredictTimeoutMs, nullptr)) {
        LogLine(L"IME predict skipped: SetTimer failed");
        return false;
    }
    g_shiftPredict.CommitPrediction(attempt.predictedMode);
    LogLine(L"IME predict mode=%d confirmed=%d timeout=%d ms",
            (int)attempt.predictedMode, (int)g_shiftPredict.confirmedMode(), (int)kImePredictTimeoutMs);
    return true;
}

static void HideOverlay() {
    if (g_overlay && g_visible) {
        ShowWindow(g_overlay, SW_HIDE);
        g_visible = false;
        LogLine(L"overlay hide");
    }
}

static void UpdateOverlay(bool force) {
    PollShiftChordMouse();
    GlyphKind want = ComputeGlyph();
    if (!g_overlay) return;

    POINT pt{};
    bool isIBeam = false;
    bool cursorOk = QueryCursorState(pt, isIBeam);
    if (isIBeam != g_prevIBeam) {
        // The 500 ms UIA fallback poll only runs while the cursor is IBeam.
        // Entering text also requests an immediate read, since the mode may
        // have changed while the cursor was elsewhere.
        SetImePollingActive(isIBeam);
        if (isIBeam) RequestImeRefresh();
    }
    bool baseVisible = want != GlyphKind::None && cursorOk && isIBeam;
    bool trigger = baseVisible && (force || want != g_prevGlyph || (isIBeam && !g_prevIBeam));
    if (trigger) {
        if (g_overlayDurationMs > 0) {
            g_overlayDeadlineTick = GetTickCount64() + (ULONGLONG)g_overlayDurationMs;
            LogLine(L"overlay trigger duration=%d ms", g_overlayDurationMs);
        } else {
            g_overlayDeadlineTick = 0;
        }
    }
    bool show;
    if (g_overlayDurationMs <= 0) {
        show = baseVisible;
    } else {
        show = baseVisible && g_overlayDeadlineTick != 0 &&
               GetTickCount64() < g_overlayDeadlineTick;
    }
    g_prevGlyph = want;
    g_prevIBeam = isIBeam;
    if (!show) {
        // Force a re-render on the next show if the configuration changed
        // while the overlay was hidden (e.g. colours/font updated on reload).
        if (force) g_renderGlyph = GlyphKind::None;
        HideOverlay();
        return;
    }

    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    float scale = DpiScaleForMonitor(mon);
    bool needRender = force || !g_layerBitmap || g_renderGlyph != want ||
                      fabsf(scale - g_renderScale) >= 0.001f;
    ULONGLONG tRender0 = GetTickCount64();
    if (needRender) {
        RenderRequest req;
        req.glyph = want;
        req.fontFace = g_cfg.fontFace;
        req.fontSizeDip = g_cfg.fontSize;
        req.cornerRadiusDip = g_cfg.cornerRadius;
        req.paddingXDip = g_cfg.paddingX;
        req.paddingYDip = g_cfg.paddingY;
        req.widthDip = (float)g_cfg.width;
        req.heightDip = (float)g_cfg.height;
        req.backgroundColor = g_cfg.backgroundColor;
        if (want == GlyphKind::CapsA) req.textColor = g_cfg.upperCaseColor;
        else if (want == GlyphKind::Chinese) req.textColor = g_cfg.chineseColor;
        else req.textColor = g_cfg.englishColor;
        req.scale = scale;

        RenderResult rr;
        if (!RenderGlyph(req, rr)) {
            LogLine(L"render failed glyph=%d", (int)want);
            return;
        }
        if (g_layerBitmap) DeleteObject(g_layerBitmap);
        g_layerBitmap = rr.bitmap;
        g_winW = rr.widthPx;
        g_winH = rr.heightPx;
        g_renderGlyph = want;
        g_renderScale = scale;
    }
    ULONGLONG tRender1 = GetTickCount64();

    // Anchor is the I-beam cursor center (its cursor hotspot) and the center
    // of the overlay window: overlay center = cursor point + configured offset.
    int centerX = pt.x + (int)std::lround(g_cfg.overlayOffsetX * scale);
    int centerY = pt.y + (int)std::lround(g_cfg.overlayOffsetY * scale);
    int x = centerX - g_winW / 2;
    int y = centerY - g_winH / 2;
    ClampWindowToMonitor(mon, x, y, g_winW, g_winH);

    bool wasVisible = g_visible;
    bool moved = (x != g_winX || y != g_winY);
    if (needRender || !wasVisible) {
        HDC screen = GetDC(nullptr);
        HDC mem = CreateCompatibleDC(screen);
        HGDIOBJ old = SelectObject(mem, g_layerBitmap);
        SetWindowPos(g_overlay, HWND_TOPMOST, x, y, g_winW, g_winH,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        POINT src{ 0, 0 };
        POINT dst{ x, y };
        SIZE size{ g_winW, g_winH };
        BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        BOOL ok = UpdateLayeredWindow(g_overlay, screen, &dst, &size, mem, &src, 0, &blend, ULW_ALPHA);
        if (!ok) LogLine(L"UpdateLayeredWindow failed err=%lu", GetLastError());
        SelectObject(mem, old);
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        g_visible = true;
        g_winX = x;
        g_winY = y;
        ULONGLONG tUpdate1 = GetTickCount64();
        LogLine(L"overlay show glyph=%d pos=%d,%d size=%dx%d scale=%.3f renderMs=%llu updateMs=%llu",
                (int)want, x, y, g_winW, g_winH, scale,
                (unsigned long long)(needRender ? (tRender1 - tRender0) : 0),
                (unsigned long long)(tUpdate1 - tRender1));
    } else if (moved) {
        SetWindowPos(g_overlay, HWND_TOPMOST, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        g_winX = x;
        g_winY = y;
    }
}

static void OnShiftPhysicalChanged(bool down) {
    if (!down) {
        KillTimer(g_host, kShiftTimerId);
        if (g_shiftLongHeld) {
            g_shiftLongHeld = false;
            LogLine(L"Shift long-held=0");
        }
        UpdateOverlay(false);
        return;
    }
    if (g_cfg.shiftThresholdMs <= 0) {
        g_shiftLongHeld = true;
        LogLine(L"Shift long-held=1 (threshold=0)");
        UpdateOverlay(false);
        return;
    }
    g_shiftLongHeld = false;
    KillTimer(g_host, kShiftTimerId);
    SetTimer(g_host, kShiftTimerId, (UINT)g_cfg.shiftThresholdMs, nullptr);
    LogLine(L"Shift down, threshold=%d ms", g_cfg.shiftThresholdMs);
}

static void RefreshModifiers() {
    bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    if (shift != g_shiftPhysDown) {
        bool wasDown = g_shiftPhysDown;
        if (!shift && wasDown) {
            PollShiftChordMouse();
            TryPredictImeOnShiftRelease();
            SetShiftMouseRawInput(false);
        }
        g_shiftPhysDown = shift;
        if (shift) {
            bool anotherModifierDown =
                (GetAsyncKeyState(VK_CONTROL) & 0x8000) ||
                (GetAsyncKeyState(VK_MENU) & 0x8000) ||
                (GetAsyncKeyState(VK_LWIN) & 0x8000) ||
                (GetAsyncKeyState(VK_RWIN) & 0x8000);
            g_shiftPredict.OnShiftDown(anotherModifierDown != 0);
            if (anotherModifierDown) {
                LogLine(L"Shift chord: another modifier already down");
            }
            PollShiftChordMouse();
            SetShiftMouseRawInput(true);
        }
        LogLine(L"Shift physical=%d", shift ? 1 : 0);
        OnShiftPhysicalChanged(shift);
    }
}

static void RefreshCaps() {
    bool caps = (GetKeyState(VK_CAPITAL) & 1) != 0;
    if (caps != g_capsOn) {
        g_capsOn = caps;
        LogLine(L"CapsLock=%d", caps ? 1 : 0);
        UpdateOverlay(false);
    }
}

static void HandleRawInput(LPARAM lParam) {
    RAWINPUT raw{};
    UINT size = sizeof(raw);
    if (GetRawInputData((HRAWINPUT)lParam, RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1)
        return;
    if (raw.header.dwType == RIM_TYPEMOUSE) {
        if (g_shiftPhysDown) {
            static const USHORT buttonDownMask =
                RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN |
                RI_MOUSE_MIDDLE_BUTTON_DOWN | RI_MOUSE_BUTTON_4_DOWN |
                RI_MOUSE_BUTTON_5_DOWN;
            if ((raw.data.mouse.usButtonFlags & buttonDownMask) != 0) {
                MarkShiftMouseChord();
            }
        }
        return;
    }
    if (raw.header.dwType != RIM_TYPEKEYBOARD) return;
    USHORT vk = raw.data.keyboard.VKey;
    bool down = (raw.data.keyboard.Flags & RI_KEY_BREAK) == 0;
    if (vk == VK_CAPITAL) {
        LogLine(L"Caps key down=%d keyState=%d asyncLow=%d asyncDown=%d",
                down ? 1 : 0,
                (GetKeyState(VK_CAPITAL) & 1) ? 1 : 0,
                (GetAsyncKeyState(VK_CAPITAL) & 1) ? 1 : 0,
                (GetAsyncKeyState(VK_CAPITAL) & 0x8000) ? 1 : 0);
        if (down) {
            KillTimer(g_host, kCapsTimerId);
            SetTimer(g_host, kCapsTimerId, 25, nullptr);
        }
    }
    if (g_shiftPhysDown && !IsShiftKey(vk)) {
        g_shiftPredict.OnChordActivity();
    }
    RefreshModifiers();
    if (!down && g_prevIBeam) {
        bool ctrlDown = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        bool modeSwitchKey = (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
                              (vk == VK_SPACE && ctrlDown));
        if (modeSwitchKey) RequestImeRefresh();
    }
    if (vk == VK_CAPITAL) RefreshCaps();
}

static void RemoveTrayIcon() {
    if (!g_trayAdded) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_host;
    nid.uID = (UINT)kTrayId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    g_trayAdded = false;
}

static void AddTrayIcon() {
    if (!g_host) return;
    if (!g_trayIcon) g_trayIcon = g_iconSmall ? g_iconSmall : LoadIconW(nullptr, IDI_APPLICATION);
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_host;
    nid.uID = (UINT)kTrayId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = g_trayIcon;
    wcscpy_s(nid.szTip, L"InputStatus v" INPUTSTATUS_VERSION);
    BOOL ok = Shell_NotifyIconW(NIM_ADD, &nid);
    if (!ok) {
        DWORD addErr = GetLastError();
        ok = Shell_NotifyIconW(NIM_MODIFY, &nid);
        if (!ok) {
            LogLine(L"tray icon add failed err=%lu", addErr);
            g_trayAdded = false;
            return;
        }
    }
    g_trayAdded = true;
    LogLine(L"tray icon added");
}

static bool CreateOverlayWindow() {
    if (g_overlay) return true;
    if (!g_hInst) {
        LogLine(L"CreateWindow overlay failed: no instance");
        return false;
    }
    g_overlay = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT,
        kOverlayClass, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, g_hInst, nullptr);
    if (!g_overlay) {
        LogLine(L"CreateWindow overlay failed err=%lu", GetLastError());
        return false;
    }
    return true;
}

static void CloseOverlayWindow() {
    if (g_overlay && IsWindow(g_overlay)) DestroyWindow(g_overlay);
    g_overlay = nullptr;
    if (g_layerBitmap) {
        DeleteObject(g_layerBitmap);
        g_layerBitmap = nullptr;
    }
    g_visible = false;
    g_renderGlyph = GlyphKind::None;
    g_renderScale = 0.0f;
    g_winX = g_winY = g_winW = g_winH = 0;
    g_prevGlyph = GlyphKind::None;
    g_prevIBeam = false;
    g_overlayDeadlineTick = 0;
}

static void ReloadConfigAndApply() {
    Config nc = DefaultConfig();
    if (!LoadConfig(nc)) {
        LogLine(L"reload: config load failed; keeping current state");
        return;
    }
    g_cfg = nc;

    // Soft-restart the overlay and IME watcher so this also clears stale UIA
    // targets and prediction state, without closing the tray application.
    StopImeWatcher();
    SetImePollingActive(false);
    CloseOverlayWindow();
    KillTimer(g_host, kShiftTimerId);
    KillTimer(g_host, kCapsTimerId);
    KillTimer(g_host, kImePredictTimerId);
    g_shiftPredict = ShiftPrediction();
    g_capsOn = false;
    g_shiftPhysDown = false;
    g_shiftLongHeld = false;

    CreateOverlayWindow();
    StartImeWatcher(g_host);
    RefreshCaps();
    RefreshModifiers();
    UpdateOverlay(true);
    LogLine(L"config reloaded and overlay restarted");
}

static void ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    HMENU durationMenu = CreatePopupMenu();
    for (int i = 0; i < kOverlayDurationCount; ++i) {
        UINT flags = MF_STRING;
        if (g_overlayDurationMs == kOverlayDurations[i].ms) flags |= MF_CHECKED;
        AppendMenuW(durationMenu, flags, kCmdOverlayDurationBase + i, kOverlayDurations[i].label);
    }
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)durationMenu, L"悬浮窗持续时间");
    UINT autostartFlags = MF_STRING | (IsAutostartEnabled() ? MF_CHECKED : 0);
    AppendMenuW(menu, autostartFlags, kCmdAutostart, L"开机自动启动");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdReload, L"重新加载");
    AppendMenuW(menu, MF_STRING, kCmdExit, L"退出");
    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(g_host);
    int cmd = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                             pt.x, pt.y, 0, g_host, nullptr);
    PostMessageW(g_host, WM_NULL, 0, 0);
    DestroyMenu(menu);
    int durationIndex = cmd - kCmdOverlayDurationBase;
    if (durationIndex >= 0 && durationIndex < kOverlayDurationCount) {
        g_overlayDurationMs = kOverlayDurations[durationIndex].ms;
        LogLine(L"overlay duration=%d ms", g_overlayDurationMs);
        SaveOverlayDurationMs(g_overlayDurationMs);
        UpdateOverlay(true);
        return;
    }
    switch (cmd) {
        case kCmdAutostart:
            ToggleAutostart();
            break;
        case kCmdReload:
            ReloadConfigAndApply();
            break;
        case kCmdExit:
            DestroyWindow(g_host);
            break;
        default:
            break;
    }
}

static void RegisterRawInput() {
    RAWINPUTDEVICE rid{};
    rid.usUsagePage = 0x01;
    rid.usUsage = 0x06;
    rid.dwFlags = RIDEV_INPUTSINK;
    rid.hwndTarget = g_host;
    BOOL ok = RegisterRawInputDevices(&rid, 1, sizeof(rid));
    LogLine(L"RegisterRawInputDevices ok=%d err=%lu", ok, ok ? 0ul : GetLastError());
}

static LRESULT CALLBACK OverlayProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_DPICHANGED: {
            LogLine(L"DPI changed dpi=%u", (unsigned)HIWORD(wParam));
            InvalidateDpiScaleCache();
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
            return 0;
        }
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static LRESULT CALLBACK HostProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (g_msgTaskbarCreated && msg == g_msgTaskbarCreated) {
        LogLine(L"TaskbarCreated broadcast");
        AddTrayIcon();
        RequestImeReacquire();
        return 0;
    }
    switch (msg) {
        case WM_INPUT:
            HandleRawInput(lParam);
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        case WM_TIMER:
            if (wParam == kCapsTimerId) {
                KillTimer(hwnd, kCapsTimerId);
                RefreshCaps();
                return 0;
            }
            if (wParam == kShiftTimerId) {
                KillTimer(hwnd, kShiftTimerId);
                if (g_shiftPhysDown && !g_shiftLongHeld) {
                    g_shiftLongHeld = true;
                    LogLine(L"Shift long-held=1");
                    UpdateOverlay(false);
                }
                return 0;
            }
            if (wParam == kCursorTimerId) {
                UpdateOverlay(false);
                return 0;
            }
            if (wParam == kImePredictTimerId) {
                KillTimer(hwnd, kImePredictTimerId);
                ImeMode predicted = g_shiftPredict.predictedMode();
                if (predicted != ImeMode::Unknown) {
                    ShiftPredictOutcome outcome = g_shiftPredict.OnTimeout();
                    if (outcome == ShiftPredictOutcome::TimeoutDisabled) {
                        LogLine(L"IME predict disabled: misses=%d", g_shiftPredict.consecutiveMisses());
                    }
                    LogLine(L"IME predict timeout: predicted=%d confirmed=%d misses=%d enabled=%d",
                            (int)predicted, (int)g_shiftPredict.confirmedMode(),
                            g_shiftPredict.consecutiveMisses(), g_shiftPredict.enabled() ? 1 : 0);
                    UpdateOverlay(false);
                }
                return 0;
            }
            break;
        case WM_APP_IME_STATE:
            {
                ImeMode newMode = (ImeMode)wParam;
                ImeMode predictedBefore = g_shiftPredict.predictedMode();
                ShiftPredictOutcome outcome = g_shiftPredict.OnImeState(newMode, GetTickCount64());
                if (outcome == ShiftPredictOutcome::Confirmed) {
                    LogLine(L"IME predict confirmed: mode=%d", (int)newMode);
                } else if (outcome == ShiftPredictOutcome::Rejected ||
                           outcome == ShiftPredictOutcome::RejectedDisabled) {
                    LogLine(L"IME predict rejected: predicted=%d actual=%d misses=%d",
                            (int)predictedBefore, (int)newMode, g_shiftPredict.consecutiveMisses());
                    if (outcome == ShiftPredictOutcome::RejectedDisabled) {
                        LogLine(L"IME predict disabled: misses=%d", g_shiftPredict.consecutiveMisses());
                    }
                }
                if (predictedBefore != ImeMode::Unknown) KillTimer(g_host, kImePredictTimerId);
            }
            LogLine(L"IME state=%d", (int)g_shiftPredict.confirmedMode());
            UpdateOverlay(false);
            return 0;
        case WM_APP_TRAY: {
            UINT ev = (UINT)lParam;
            if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) ShowTrayMenu();
            return 0;
        }
        case WM_DISPLAYCHANGE:
            InvalidateDpiScaleCache();
            UpdateOverlay(true);
            return 0;
        case WM_SETTINGCHANGE:
            g_ibeamCursor = nullptr;
            InvalidateDpiScaleCache();
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void ApplyCommandLineConfigOverride() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return;
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--config") == 0 && i + 1 < argc && argv[i + 1][0] != L'\0') {
            SetEnvironmentVariableW(L"INPUTSTATUS_CONFIG", argv[i + 1]);
            ++i;
        } else if (wcsncmp(argv[i], L"--config=", 9) == 0 && argv[i][9] != L'\0') {
            SetEnvironmentVariableW(L"INPUTSTATUS_CONFIG", argv[i] + 9);
        }
    }
    LocalFree(argv);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    ApplyCommandLineConfigOverride();
    using SetDpiCtxFn = BOOL (WINAPI*)(DPI_AWARENESS_CONTEXT);
    SetDpiCtxFn setDpi = (SetDpiCtxFn)GetProcAddress(GetModuleHandleW(L"user32.dll"),
                                                     "SetProcessDpiAwarenessContext");
    if (setDpi) setDpi(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    else SetProcessDPIAware();

    HANDLE mutex = CreateMutexW(nullptr, FALSE, kMutexName);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return 0;
    }
    LogInit();
    LogLine(L"=== InputStatus v" INPUTSTATUS_VERSION L" start ===");
    LogIntegrityLevel();

    if (!RenderInit()) {
        LogLine(L"GDI+ init failed");
        LogClose();
        if (mutex) CloseHandle(mutex);
        return 1;
    }
    g_cfg = DefaultConfig();
    LoadConfig(g_cfg);
    g_overlayDurationMs = LoadOverlayDurationMs();
    LogLine(L"overlay duration loaded=%d ms", g_overlayDurationMs);
    LogLine(L"autostart enabled=%d", IsAutostartEnabled() ? 1 : 0);

    g_hInst = hInst;

    int iconBigW = GetSystemMetrics(SM_CXICON);
    int iconBigH = GetSystemMetrics(SM_CYICON);
    int iconSmallW = GetSystemMetrics(SM_CXSMICON);
    int iconSmallH = GetSystemMetrics(SM_CYSMICON);
    g_iconBig = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(kAppIconId), IMAGE_ICON, iconBigW, iconBigH, LR_DEFAULTCOLOR);
    if (g_iconBig) g_iconBigOwned = true;
    g_iconSmall = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(kAppIconId), IMAGE_ICON, iconSmallW, iconSmallH, LR_DEFAULTCOLOR);
    if (g_iconSmall) g_iconSmallOwned = true;
    if (!g_iconBig) g_iconBig = LoadIconW(nullptr, IDI_APPLICATION);
    if (!g_iconSmall) g_iconSmall = g_iconBig;
    LogLine(L"icons big=%d small=%d sizes=%dx%d/%dx%d",
            g_iconBig ? 1 : 0, g_iconSmall ? 1 : 0, iconBigW, iconBigH, iconSmallW, iconSmallH);

    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = hInst;
    wc.hIcon = g_iconBig;
    wc.hIconSm = g_iconSmall;
    wc.lpfnWndProc = HostProc;
    wc.lpszClassName = kHostClass;
    RegisterClassExW(&wc);
    wc.lpfnWndProc = OverlayProc;
    wc.lpszClassName = kOverlayClass;
    RegisterClassExW(&wc);

    g_host = CreateWindowExW(WS_EX_TOOLWINDOW, kHostClass, L"InputStatus", WS_OVERLAPPED,
                             0, 0, 0, 0, nullptr, nullptr, hInst, nullptr);
    if (!g_host) {
        LogLine(L"CreateWindow host failed err=%lu", GetLastError());
        RenderShutdown();
        LogClose();
        if (mutex) CloseHandle(mutex);
        return 1;
    }
    CreateOverlayWindow();

    AddTrayIcon();
    RegisterRawInput();
    RefreshCaps();
    RefreshModifiers();
    StartImeWatcher(g_host);
    SetTimer(g_host, kCursorTimerId, 30, nullptr);
    UpdateOverlay(true);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    StopImeWatcher();
    RemoveTrayIcon();
    SetShiftMouseRawInput(false);
    CloseOverlayWindow();
    if (g_host && IsWindow(g_host)) DestroyWindow(g_host);
    if (g_iconSmallOwned && g_iconSmall) DestroyIcon(g_iconSmall);
    if (g_iconBigOwned && g_iconBig) DestroyIcon(g_iconBig);
    RenderShutdown();
    LogLine(L"=== InputStatus v" INPUTSTATUS_VERSION L" exit ===");
    LogClose();
    if (mutex) {
        CloseHandle(mutex);
    }
    return 0;
}
