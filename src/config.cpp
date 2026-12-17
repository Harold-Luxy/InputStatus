#include "config.h"
#include "log.h"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <vector>

struct RawEntry {
    std::wstring key;
    std::wstring raw;
};

static std::vector<RawEntry> g_entries;

Config DefaultConfig() { return Config{}; }

std::wstring GetExecutableDir() {
    wchar_t path[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, path, _countof(path));
    std::wstring s(path, n);
    size_t slash = s.find_last_of(L"\\/");
    if (slash != std::wstring::npos) s.resize(slash + 1);
    return s;
}

std::wstring GetConfigFilePath() {
    wchar_t envPath[32768] = {};
    DWORD n = GetEnvironmentVariableW(L"INPUTSTATUS_CONFIG", envPath, _countof(envPath));
    if (n > 0 && n < _countof(envPath)) return std::wstring(envPath, n);
    return GetExecutableDir() + L"config.json";
}

static bool IsHex(wchar_t c) {
    return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
}

bool ParseColorString(const std::wstring& in, uint32_t& argb) {
    size_t a = 0, b = in.size();
    auto ws = [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n'; };
    while (a < b && ws(in[a])) ++a;
    while (b > a && ws(in[b - 1])) --b;
    if (b - a < 7 || in[a] != L'#') return false;
    size_t len = b - a - 1;
    if (len != 6 && len != 8) return false;
    uint32_t v = 0;
    for (size_t i = a + 1; i < b; ++i) {
        if (!IsHex(in[i])) return false;
        v <<= 4;
        wchar_t c = in[i];
        if (c >= L'0' && c <= L'9') v |= (uint32_t)(c - L'0');
        else if (c >= L'a' && c <= L'f') v |= (uint32_t)(c - L'a' + 10);
        else v |= (uint32_t)(c - L'A' + 10);
    }
    argb = (len == 6) ? (0xFF000000u | v) : v;
    return true;
}

static void SkipWs(const std::wstring& s, size_t& i) {
    while (i < s.size() && (s[i] == L' ' || s[i] == L'\t' || s[i] == L'\r' || s[i] == L'\n')) ++i;
}

static bool ParseJsonString(const std::wstring& s, size_t& i, std::wstring& out) {
    if (i >= s.size() || s[i] != L'"') return false;
    ++i;
    out.clear();
    while (i < s.size()) {
        wchar_t c = s[i++];
        if (c == L'"') return true;
        if (c != L'\\') { out.push_back(c); continue; }
        if (i >= s.size()) return false;
        wchar_t e = s[i++];
        switch (e) {
            case L'"': out.push_back(L'"'); break;
            case L'\\': out.push_back(L'\\'); break;
            case L'/': out.push_back(L'/'); break;
            case L'b': out.push_back(L'\b'); break;
            case L'f': out.push_back(L'\f'); break;
            case L'n': out.push_back(L'\n'); break;
            case L'r': out.push_back(L'\r'); break;
            case L't': out.push_back(L'\t'); break;
            case L'u': {
                if (i + 4 > s.size()) return false;
                unsigned v = 0;
                for (int k = 0; k < 4; ++k) {
                    wchar_t h = s[i++];
                    if (!IsHex(h)) return false;
                    v <<= 4;
                    if (h >= L'0' && h <= L'9') v |= (unsigned)(h - L'0');
                    else if (h >= L'a' && h <= L'f') v |= (unsigned)(h - L'a' + 10);
                    else v |= (unsigned)(h - L'A' + 10);
                }
                out.push_back((wchar_t)v);
                break;
            }
            default: return false;
        }
    }
    return false;
}

static bool SkipJsonValue(const std::wstring& s, size_t& i) {
    SkipWs(s, i);
    if (i >= s.size()) return false;
    wchar_t c = s[i];
    if (c == L'"') {
        size_t start = i;
        std::wstring tmp;
        if (!ParseJsonString(s, i, tmp)) return false;
        (void)start;
        return true;
    }
    if (c == L'{' || c == L'[') {
        int depth = 0;
        while (i < s.size()) {
            wchar_t d = s[i];
            if (d == L'"') {
                std::wstring tmp;
                if (!ParseJsonString(s, i, tmp)) return false;
                continue;
            }
            if (d == L'{' || d == L'[') ++depth;
            else if (d == L'}' || d == L']') {
                --depth;
                ++i;
                if (depth == 0) return true;
                continue;
            }
            ++i;
        }
        return false;
    }
    size_t start = i;
    while (i < s.size() && s[i] != L',' && s[i] != L'}' && s[i] != L']' &&
           s[i] != L' ' && s[i] != L'\t' && s[i] != L'\r' && s[i] != L'\n') ++i;
    return i > start;
}

static bool ParseConfigText(const std::wstring& text, std::vector<RawEntry>& entries) {
    entries.clear();
    size_t i = 0;
    if (!text.empty() && text[0] == 0xFEFF) i = 1;
    SkipWs(text, i);
    if (i >= text.size() || text[i] != L'{') return false;
    ++i;
    SkipWs(text, i);
    if (i < text.size() && text[i] == L'}') {
        ++i;
        SkipWs(text, i);
        return i >= text.size();
    }
    while (i < text.size()) {
        SkipWs(text, i);
        std::wstring key;
        if (!ParseJsonString(text, i, key)) return false;
        SkipWs(text, i);
        if (i >= text.size() || text[i] != L':') return false;
        ++i;
        SkipWs(text, i);
        size_t vs = i;
        if (!SkipJsonValue(text, i)) return false;
        size_t ve = i;
        while (ve > vs && (text[ve - 1] == L' ' || text[ve - 1] == L'\t' ||
                           text[ve - 1] == L'\r' || text[ve - 1] == L'\n')) --ve;
        entries.push_back({ key, text.substr(vs, ve - vs) });
        SkipWs(text, i);
        if (i >= text.size()) return false;
        if (text[i] == L',') { ++i; continue; }
        if (text[i] == L'}') {
            ++i;
            SkipWs(text, i);
            return i >= text.size();
        }
        return false;
    }
    return false;
}

static const RawEntry* FindEntry(const std::vector<RawEntry>& entries, const wchar_t* key) {
    for (const auto& e : entries) {
        if (e.key == key) return &e;
    }
    return nullptr;
}

static bool ParseIntRaw(const std::wstring& raw, int& out) {
    if (raw.empty()) return false;
    wchar_t* end = nullptr;
    errno = 0;
    long v = wcstol(raw.c_str(), &end, 10);
    if (errno != 0 || end == raw.c_str() || *end != 0) return false;
    out = (int)v;
    return true;
}

static bool ParseFloatRaw(const std::wstring& raw, float& out) {
    if (raw.empty()) return false;
    wchar_t* end = nullptr;
    errno = 0;
    double v = wcstod(raw.c_str(), &end);
    if (errno != 0 || end == raw.c_str() || *end != 0 || !std::isfinite(v)) return false;
    out = (float)v;
    return true;
}

static bool ParseStringRaw(const std::wstring& raw, std::wstring& out) {
    size_t i = 0;
    return ParseJsonString(raw, i, out) && i == raw.size();
}

bool LoadConfig(Config& cfg) {
    cfg = DefaultConfig();
    std::wstring path = GetConfigFilePath();
    LogLine(L"config: path=%ls", path.c_str());
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    std::vector<RawEntry> entries;
    if (h == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) {
            g_entries.clear();
            LogLine(L"config: not found, using defaults");
            return true;
        }
        LogLine(L"config: open failed err=%lu", GetLastError());
        g_entries.clear();
        return false;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || size.QuadPart > 1024 * 1024) {
        CloseHandle(h);
        LogLine(L"config: bad size");
        g_entries.clear();
        return false;
    }
    std::string bytes((size_t)size.QuadPart, '\0');
    DWORD read = 0;
    BOOL ok = ReadFile(h, bytes.empty() ? nullptr : &bytes[0], (DWORD)bytes.size(), &read, nullptr);
    CloseHandle(h);
    if (!ok || read != bytes.size()) {
        LogLine(L"config: read failed");
        g_entries.clear();
        return false;
    }
    int wlen = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), nullptr, 0);
    if (wlen < 0) { g_entries.clear(); return false; }
    std::wstring text((size_t)wlen, L'\0');
    if (wlen > 0) MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), &text[0], wlen);
    if (!ParseConfigText(text, entries)) {
        LogLine(L"config: parse failed");
        g_entries.clear();
        return false;
    }
    g_entries = entries;

    auto applyInt = [&](const wchar_t* key, int& dst, int lo, int hi) {
        if (const RawEntry* e = FindEntry(entries, key)) {
            int v = 0;
            if (ParseIntRaw(e->raw, v)) {
                if (v < lo) v = lo;
                if (v > hi) v = hi;
                dst = v;
            } else {
                LogLine(L"config: bad int for %ls", key);
            }
        }
    };
    auto applyFloat = [&](const wchar_t* key, float& dst, float lo, float hi) {
        if (const RawEntry* e = FindEntry(entries, key)) {
            float v = 0;
            if (ParseFloatRaw(e->raw, v)) {
                if (v < lo) v = lo;
                if (v > hi) v = hi;
                dst = v;
            } else {
                LogLine(L"config: bad float for %ls", key);
            }
        }
    };
    auto applyString = [&](const wchar_t* key, std::wstring& dst) {
        if (const RawEntry* e = FindEntry(entries, key)) {
            std::wstring v;
            if (ParseStringRaw(e->raw, v) && !v.empty()) dst = v;
            else LogLine(L"config: bad string for %ls", key);
        }
    };
    auto applyColor = [&](const wchar_t* key, uint32_t& dst) {
        if (const RawEntry* e = FindEntry(entries, key)) {
            std::wstring v;
            uint32_t c = 0;
            if (ParseStringRaw(e->raw, v) && ParseColorString(v, c)) dst = c;
            else LogLine(L"config: bad color for %ls", key);
        }
    };
    auto applyBool = [&](const wchar_t* key, bool& dst) {
        if (const RawEntry* e = FindEntry(entries, key)) {
            std::wstring v = e->raw;
            size_t a = 0, b = v.size();
            while (a < b && (v[a] == L' ' || v[a] == L'\t' || v[a] == L'\r' || v[a] == L'\n')) ++a;
            while (b > a && (v[b - 1] == L' ' || v[b - 1] == L'\t' || v[b - 1] == L'\r' || v[b - 1] == L'\n')) --b;
            v = v.substr(a, b - a);
            if (v == L"true" || v == L"1") dst = true;
            else if (v == L"false" || v == L"0") dst = false;
            else LogLine(L"config: bad bool for %ls", key);
        }
    };

    applyInt(L"width", cfg.width, 0, 2000);
    applyInt(L"height", cfg.height, 0, 2000);
    applyFloat(L"paddingX", cfg.paddingX, 0.0f, 500.0f);
    applyFloat(L"paddingY", cfg.paddingY, 0.0f, 500.0f);
    applyInt(L"shiftThresholdMs", cfg.shiftThresholdMs, 0, 5000);
    applyFloat(L"cornerRadius", cfg.cornerRadius, 0.0f, 1000.0f);
    applyFloat(L"fontSize", cfg.fontSize, 4.0f, 300.0f);
    applyString(L"fontFace", cfg.fontFace);
    applyColor(L"backgroundColor", cfg.backgroundColor);
    applyColor(L"chineseColor", cfg.chineseColor);
    applyColor(L"englishColor", cfg.englishColor);
    applyColor(L"upperCaseColor", cfg.upperCaseColor);
    applyBool(L"overlayEnabled", cfg.overlayEnabled);
    applyFloat(L"overlayOffsetX", cfg.overlayOffsetX, -2000.0f, 2000.0f);
    applyFloat(L"overlayOffsetY", cfg.overlayOffsetY, -2000.0f, 2000.0f);
    LogLine(L"config: width=%d height=%d paddingX=%.2f paddingY=%.2f radius=%.2f fontSize=%.2f font=%ls bg=%08X zh=%08X en=%08X caps=%08X shiftThresholdMs=%d",
            cfg.width, cfg.height, cfg.paddingX, cfg.paddingY,
            cfg.cornerRadius, cfg.fontSize, cfg.fontFace.c_str(),
            cfg.backgroundColor, cfg.chineseColor, cfg.englishColor, cfg.upperCaseColor,
            cfg.shiftThresholdMs);
    LogLine(L"config: overlay=%d offsetCenter=%.1f,%.1f",
            cfg.overlayEnabled ? 1 : 0, cfg.overlayOffsetX, cfg.overlayOffsetY);
    return true;
}

static std::wstring QuoteJsonString(const std::wstring& s) {
    std::wstring out = L"\"";
    for (wchar_t c : s) {
        switch (c) {
            case L'"': out += L"\\\""; break;
            case L'\\': out += L"\\\\"; break;
            case L'\n': out += L"\\n"; break;
            case L'\r': out += L"\\r"; break;
            case L'\t': out += L"\\t"; break;
            default: out.push_back(c); break;
        }
    }
    out.push_back(L'"');
    return out;
}

static std::wstring FormatInt(int v) {
    wchar_t b[32];
    swprintf_s(b, L"%d", v);
    return b;
}

static std::wstring FormatFloat(float v) {
    wchar_t b[64];
    swprintf_s(b, L"%.6g", (double)v);
    return b;
}

static std::wstring FormatColor(uint32_t c) {
    wchar_t b[16];
    swprintf_s(b, L"\"#%08X\"", c);
    return b;
}

static std::wstring FormatBool(bool v) {
    return v ? L"true" : L"false";
}

static void Upsert(std::vector<RawEntry>& entries, const wchar_t* key, const std::wstring& raw) {
    for (auto& e : entries) {
        if (e.key == key) { e.raw = raw; return; }
    }
    entries.push_back({ key, raw });
}

bool SaveConfig(const Config& cfg) {
    std::vector<RawEntry> entries = g_entries;
    Upsert(entries, L"width", FormatInt(cfg.width));
    Upsert(entries, L"height", FormatInt(cfg.height));
    Upsert(entries, L"paddingX", FormatFloat(cfg.paddingX));
    Upsert(entries, L"paddingY", FormatFloat(cfg.paddingY));
    Upsert(entries, L"shiftThresholdMs", FormatInt(cfg.shiftThresholdMs));
    Upsert(entries, L"cornerRadius", FormatFloat(cfg.cornerRadius));
    Upsert(entries, L"fontSize", FormatFloat(cfg.fontSize));
    Upsert(entries, L"fontFace", QuoteJsonString(cfg.fontFace));
    Upsert(entries, L"backgroundColor", FormatColor(cfg.backgroundColor));
    Upsert(entries, L"chineseColor", FormatColor(cfg.chineseColor));
    Upsert(entries, L"englishColor", FormatColor(cfg.englishColor));
    Upsert(entries, L"upperCaseColor", FormatColor(cfg.upperCaseColor));
    Upsert(entries, L"overlayEnabled", FormatBool(cfg.overlayEnabled));
    Upsert(entries, L"overlayOffsetX", FormatFloat(cfg.overlayOffsetX));
    Upsert(entries, L"overlayOffsetY", FormatFloat(cfg.overlayOffsetY));

    std::wstring text = L"{\n";
    for (size_t i = 0; i < entries.size(); ++i) {
        text += L"  " + QuoteJsonString(entries[i].key) + L": " + entries[i].raw;
        if (i + 1 < entries.size()) text += L",";
        text += L"\n";
    }
    text += L"}\n";

    int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string utf8((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), &utf8[0], n, nullptr, nullptr);

    std::wstring path = GetConfigFilePath();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        LogLine(L"config: save open failed err=%lu", GetLastError());
        return false;
    }
    DWORD written = 0;
    BOOL ok = WriteFile(h, utf8.data(), (DWORD)utf8.size(), &written, nullptr);
    CloseHandle(h);
    if (!ok || written != utf8.size()) {
        LogLine(L"config: save write failed");
        return false;
    }
    g_entries = entries;
    LogLine(L"config: saved");
    return true;
}
