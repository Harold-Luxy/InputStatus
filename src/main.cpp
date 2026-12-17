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

#define INPUTSTATUS_VERSION L"0.2.0"

static const wchar_t* kHostClass = L"InputStatusHost";
static const wchar_t* kOverlayClass = L"InputStatusOverlay";
static const wchar_t* kMutexName = L"Local\\InputStatus-v0.2.0_SingleInstance";
static const int kAppIconId = 101;

static const UINT WM_APP_TRAY = WM_APP + 20;
static const UINT_PTR kTrayId = 1;
static const UINT_PTR kCapsTimerId = 1;
static const UINT_PTR kShiftTimerId = 2;
static const UINT_PTR kCursorTimerId = 3;

static const int kCmdToggleOverlay = 1005;
static const int kCmdReload = 1010;
static const int kCmdExit = 1011;

static HINSTANCE g_hInst = nullptr;
static HWND g_host = nullptr;
static HWND g_overlay = nullptr;
static Config g_cfg;
static ImeMode g_imeMode = ImeMode::Unknown;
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
    UINT dpiX = 96, dpiY = 96;
    if (mon && SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) && dpiX != 0) {
        return (float)dpiX / 96.0f;
    }
    UINT dpi = GetDpiForSystem();
    if (dpi == 0) dpi = 96;
    return (float)dpi / 96.0f;
}

static bool IsIBeamCursorHandle(HCURSOR hCursor) {
    if (!hCursor) return false;
    HCURSOR ibeam = LoadCursorW(nullptr, IDC_IBEAM);
    return ibeam != nullptr && hCursor == ibeam;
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
    if (g_imeMode == ImeMode::Chinese) return GlyphKind::Chinese;
    if (g_imeMode == ImeMode::English) return GlyphKind::English;
    return GlyphKind::None;
}

static void HideOverlay() {
    if (g_overlay && g_visible) {
        ShowWindow(g_overlay, SW_HIDE);
        g_visible = false;
        LogLine(L"overlay hide");
    }
}

static void UpdateOverlay(bool force) {
    GlyphKind want = ComputeGlyph();
    if (!g_overlay) return;

    POINT pt{};
    bool isIBeam = false;
    bool cursorOk = QueryCursorState(pt, isIBeam);
    bool show = g_cfg.overlayEnabled && want != GlyphKind::None && cursorOk && isIBeam;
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
            UpdateOverlay(false);
        }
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
        g_shiftPhysDown = shift;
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
    RefreshModifiers();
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
    if (!Shell_NotifyIconW(NIM_ADD, &nid)) {
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
    g_trayAdded = true;
    LogLine(L"tray icon added");
}

static void ReloadConfigAndApply() {
    Config nc = DefaultConfig();
    if (!LoadConfig(nc)) {
        LogLine(L"reload config failed; keeping current config");
        return;
    }
    g_cfg = nc;
    KillTimer(g_host, kShiftTimerId);
    if (g_shiftPhysDown) {
        if (g_cfg.shiftThresholdMs <= 0) {
            g_shiftLongHeld = true;
        } else {
            g_shiftLongHeld = false;
            SetTimer(g_host, kShiftTimerId, (UINT)g_cfg.shiftThresholdMs, nullptr);
        }
    }
    RefreshModifiers();
    UpdateOverlay(true);
    LogLine(L"config reloaded and applied");
}

static void ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | (g_cfg.overlayEnabled ? MF_CHECKED : 0),
                kCmdToggleOverlay, L"常驻悬浮窗");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdReload, L"重新加载配置");
    AppendMenuW(menu, MF_STRING, kCmdExit, L"退出");
    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(g_host);
    int cmd = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                             pt.x, pt.y, 0, g_host, nullptr);
    PostMessageW(g_host, WM_NULL, 0, 0);
    DestroyMenu(menu);
    switch (cmd) {
        case kCmdToggleOverlay:
            g_cfg.overlayEnabled = !g_cfg.overlayEnabled;
            LogLine(L"overlayEnabled=%d", g_cfg.overlayEnabled ? 1 : 0);
            SaveConfig(g_cfg);
            UpdateOverlay(true);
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
            break;
        case WM_APP_IME_STATE:
            g_imeMode = (ImeMode)wParam;
            LogLine(L"IME state=%d", (int)g_imeMode);
            UpdateOverlay(false);
            return 0;
        case WM_APP_TRAY: {
            UINT ev = (UINT)lParam;
            if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) ShowTrayMenu();
            return 0;
        }
        case WM_DISPLAYCHANGE:
            UpdateOverlay(true);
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

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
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
    g_overlay = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT,
        kOverlayClass, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, hInst, nullptr);
    if (!g_overlay) {
        LogLine(L"CreateWindow overlay failed err=%lu", GetLastError());
    }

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
    if (g_layerBitmap) {
        DeleteObject(g_layerBitmap);
        g_layerBitmap = nullptr;
    }
    if (g_overlay && IsWindow(g_overlay)) DestroyWindow(g_overlay);
    if (g_host && IsWindow(g_host)) DestroyWindow(g_host);
    if (g_iconSmallOwned && g_iconSmall) DestroyIcon(g_iconSmall);
    if (g_iconBigOwned && g_iconBig) DestroyIcon(g_iconBig);
    RenderShutdown();
    LogLine(L"=== InputStatus v" INPUTSTATUS_VERSION L" exit ===");
    LogClose();
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    return 0;
}
