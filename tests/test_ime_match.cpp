#include "ime_uia.h"
#include "test_util.h"

#include <cstdio>

static const wchar_t* kCnMode =
    L"任务栏输入指示 中文模式\n右键单击以打开输入法选项";
static const wchar_t* kEnMode =
    L"任务栏输入指示 英文模式\n右键单击以打开输入法选项";
static const wchar_t* kOldEnMode =
    L"任务栏输入指示 英语模式";
static const wchar_t* kLanguageSelector =
    L"任务栏输入指示 简体中文(中国大陆)\n中文输入法\n若要切换输入法，请按 Windows 键 + 空格键。";

static void TestParseImeName() {
    Check(ParseImeName(kCnMode) == ImeMode::Chinese, "parse new IME 中文模式");
    Check(ParseImeName(kEnMode) == ImeMode::English, "parse new IME 英文模式");
    Check(ParseImeName(kOldEnMode) == ImeMode::English, "parse legacy 英语模式");
    Check(ParseImeName(L"英文输入") == ImeMode::English, "parse legacy 英文输入");
    Check(ParseImeName(kLanguageSelector) == ImeMode::Unknown,
          "language-selector text is not a mode");
    Check(ParseImeName(L"其他按钮") == ImeMode::Unknown, "unrelated text is unknown");
    Check(ParseImeName(L"") == ImeMode::Unknown, "empty name is unknown");
    Check(ParseImeName(nullptr) == ImeMode::Unknown, "null name is unknown");
}

static void TestIndicatorTiers() {
    Check(ImeIndicatorTier(kCnMode, L"SystemTray.NormalButton") == 1,
          "tier1: input indicator with recognized mode");
    Check(ImeIndicatorTier(L"英文模式", L"SystemTray.NormalButton") == 2,
          "tier2: other NormalButton with recognized mode");
    Check(ImeIndicatorTier(kLanguageSelector, L"SystemTray.NormalButton") == 3,
          "tier3: input indicator without recognized mode");
    Check(ImeIndicatorTier(L"任务栏输入指示", L"Image") == 3,
          "tier3: input indicator class is not required");
    Check(ImeIndicatorTier(L"英文模式", L"Image") == 0,
          "tier0: recognized text needs the tray button class");
    Check(ImeIndicatorTier(L"音量", L"SystemTray.NormalButton") == 0,
          "tier0: unrelated tray button");
    Check(ImeIndicatorTier(nullptr, nullptr) == 0,
          "tier0: null candidate");
}

static void TestIndicatorSelection() {
    ImeIndicatorCandidate bothOrders1[] = {
        { kLanguageSelector, L"SystemTray.NormalButton" },
        { kCnMode, L"SystemTray.NormalButton" },
    };
    Check(SelectImeIndicatorIndex(bothOrders1, 2) == 1,
          "select tier1 after static language selector");

    ImeIndicatorCandidate bothOrders2[] = {
        { kCnMode, L"SystemTray.NormalButton" },
        { kLanguageSelector, L"SystemTray.NormalButton" },
    };
    Check(SelectImeIndicatorIndex(bothOrders2, 2) == 0,
          "select tier1 before static language selector");

    ImeIndicatorCandidate firstTier1Wins[] = {
        { kCnMode, L"SystemTray.NormalButton" },
        { kEnMode, L"SystemTray.NormalButton" },
    };
    Check(SelectImeIndicatorIndex(firstTier1Wins, 2) == 0,
          "first tier1 candidate wins tie");

    ImeIndicatorCandidate tier2BeatsTier3[] = {
        { kLanguageSelector, L"SystemTray.NormalButton" },
        { L"英文模式", L"SystemTray.NormalButton" },
    };
    Check(SelectImeIndicatorIndex(tier2BeatsTier3, 2) == 1,
          "tier2 recognized NormalButton beats tier3 indicator");

    ImeIndicatorCandidate tier2BeforeTier3[] = {
        { L"英文模式", L"SystemTray.NormalButton" },
        { kLanguageSelector, L"SystemTray.NormalButton" },
    };
    Check(SelectImeIndicatorIndex(tier2BeforeTier3, 2) == 0,
          "tier2 beats tier3 regardless of order");

    ImeIndicatorCandidate tier1BeatsTier2[] = {
        { L"英文模式", L"SystemTray.NormalButton" },
        { kCnMode, L"SystemTray.NormalButton" },
    };
    Check(SelectImeIndicatorIndex(tier1BeatsTier2, 2) == 1,
          "tier1 input indicator beats tier2 tray button");

    ImeIndicatorCandidate ignoreUnrelated[] = {
        { L"音量", L"SystemTray.NormalButton" },
        { kCnMode, L"SystemTray.NormalButton" },
    };
    Check(SelectImeIndicatorIndex(ignoreUnrelated, 2) == 1,
          "ignore tier0 candidates");

    ImeIndicatorCandidate onlyFallback[] = {
        { L"音量", L"SystemTray.NormalButton" },
        { kLanguageSelector, L"SystemTray.NormalButton" },
    };
    Check(SelectImeIndicatorIndex(onlyFallback, 2) == 1,
          "tier3 fallback selected when no recognized mode exists");

    ImeIndicatorCandidate noMatches[] = {
        { L"音量", L"SystemTray.NormalButton" },
        { L"其他按钮", L"Image" },
    };
    Check(SelectImeIndicatorIndex(noMatches, 2) == -1,
          "no candidate returns -1");
    Check(SelectImeIndicatorIndex(nullptr, 3) == -1, "null candidates returns -1");
    Check(SelectImeIndicatorIndex(noMatches, 0) == -1, "zero candidates returns -1");
}

int main() {
    TestParseImeName();
    TestIndicatorTiers();
    TestIndicatorSelection();
    return FinishTests("ime_match");
}
