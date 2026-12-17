#pragma once

#include <windows.h>
#include <cstdint>
#include <string>

struct Config {
    int width = 0;              // DIPs; 0 = auto from glyph + padding
    int height = 0;             // DIPs; 0 = auto
    float paddingX = 12.0f;     // DIPs, background edge to text edge
    float paddingY = 6.0f;
    int shiftThresholdMs = 200; // Shift held >= this ms counts as long-press (0 = immediate)
    float cornerRadius = 8.0f;  // DIPs
    float fontSize = 16.0f;     // DIPs
    std::wstring fontFace = L"Microsoft YaHei UI";
    uint32_t backgroundColor = 0x50000000u; // #AARRGGBB, alpha in high byte
    uint32_t chineseColor = 0xFFFFFF00u;    // 中
    uint32_t englishColor = 0xFF55FEFFu;    // a
    uint32_t upperCaseColor = 0xFF21FF09u;  // A
    // v0.2.0 I-beam-following overlay options
    bool overlayEnabled = true;              // show state overlay while cursor is I-beam
    float overlayOffsetX = 48.0f;            // DIPs, overlay center relative to cursor center
    float overlayOffsetY = 0.0f;             // DIPs, positive = down
};

Config DefaultConfig();
std::wstring GetExecutableDir();
std::wstring GetConfigFilePath();
bool ParseColorString(const std::wstring& s, uint32_t& argb);
bool LoadConfig(Config& cfg);
bool SaveConfig(const Config& cfg);
