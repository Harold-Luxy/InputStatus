#include "log.h"

#include <cstdarg>
#include <cstdio>
#include <string>

static HANDLE g_logFile = INVALID_HANDLE_VALUE;
static CRITICAL_SECTION g_logCs;
static bool g_logInited = false;
static bool g_logOn = false;

static std::wstring ExeDirectoryForLog() {
    wchar_t path[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, path, _countof(path));
    std::wstring s(path, n);
    size_t slash = s.find_last_of(L"\\/");
    if (slash != std::wstring::npos) s.resize(slash + 1);
    return s;
}

void LogInit() {
    if (g_logInited) return;
    InitializeCriticalSection(&g_logCs);
    g_logInited = true;

    wchar_t val[16] = {};
    DWORD n = GetEnvironmentVariableW(L"INPUTSTATUS_DEBUG", val, _countof(val));
    if (n == 0 || (wcscmp(val, L"1") != 0 && _wcsicmp(val, L"true") != 0)) return;

    std::wstring logPath = ExeDirectoryForLog() + L"debug.log";
    g_logFile = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    g_logOn = (g_logFile != INVALID_HANDLE_VALUE);
}

bool LogEnabled() { return g_logOn; }

void LogLine(const wchar_t* fmt, ...) {
    if (!g_logOn || !g_logInited) return;
    wchar_t body[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(body, _countof(body), _TRUNCATE, fmt, ap);
    va_end(ap);

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t line[2300];
    _snwprintf_s(line, _countof(line), _TRUNCATE, L"[%02d:%02d:%02d.%03d] %ls\r\n",
                 st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, body);

    int bytes = WideCharToMultiByte(CP_UTF8, 0, line, -1, nullptr, 0, nullptr, nullptr);
    if (bytes <= 1) return;
    std::string utf8((size_t)bytes - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, line, -1, &utf8[0], bytes - 1, nullptr, nullptr);

    EnterCriticalSection(&g_logCs);
    if (g_logOn && g_logFile != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(g_logFile, utf8.data(), (DWORD)utf8.size(), &written, nullptr);
    }
    LeaveCriticalSection(&g_logCs);
}

void LogClose() {
    if (!g_logInited) return;
    EnterCriticalSection(&g_logCs);
    if (g_logFile != INVALID_HANDLE_VALUE) {
        CloseHandle(g_logFile);
        g_logFile = INVALID_HANDLE_VALUE;
    }
    g_logOn = false;
    LeaveCriticalSection(&g_logCs);
}
