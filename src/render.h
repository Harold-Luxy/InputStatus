#pragma once

#include <windows.h>
#include <cstdint>
#include <string>

enum class GlyphKind {
    None = 0,
    CapsA,
    Chinese,
    English,
};

struct RenderRequest {
    GlyphKind glyph = GlyphKind::None;
    std::wstring fontFace = L"Microsoft YaHei UI";
    float fontSizeDip = 16.0f;
    float cornerRadiusDip = 8.0f;
    float paddingXDip = 12.0f;
    float paddingYDip = 6.0f;
    float widthDip = 0.0f;   // 0 = auto
    float heightDip = 0.0f;  // 0 = auto
    uint32_t backgroundColor = 0x50000000u;
    uint32_t textColor = 0xFFFFFF00u;
    float scale = 1.0f;
};

struct RenderResult {
    HBITMAP bitmap = nullptr;
    int widthPx = 0;
    int heightPx = 0;
};

bool RenderInit();
void RenderShutdown();
bool RenderGlyph(const RenderRequest& req, RenderResult& out);
