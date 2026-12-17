#include "render.h"

#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <memory>

static ULONG_PTR g_gdiplusToken = 0;
static bool g_gdiplusInited = false;

bool RenderInit() {
    if (g_gdiplusInited) return true;
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&g_gdiplusToken, &input, nullptr) != Gdiplus::Ok) return false;
    g_gdiplusInited = true;
    return true;
}

void RenderShutdown() {
    if (!g_gdiplusInited) return;
    Gdiplus::GdiplusShutdown(g_gdiplusToken);
    g_gdiplusToken = 0;
    g_gdiplusInited = false;
}

static Gdiplus::Color ToColor(uint32_t argb) {
    return Gdiplus::Color((BYTE)(argb >> 24), (BYTE)(argb >> 16), (BYTE)(argb >> 8), (BYTE)argb);
}

static std::unique_ptr<Gdiplus::FontFamily> CreateFamily(const std::wstring& face) {
    const wchar_t* name = face.empty() ? L"Microsoft YaHei UI" : face.c_str();
    auto f = std::make_unique<Gdiplus::FontFamily>(name);
    if (f->GetLastStatus() != Gdiplus::Ok) {
        f = std::make_unique<Gdiplus::FontFamily>(L"Microsoft YaHei UI");
    }
    if (f->GetLastStatus() != Gdiplus::Ok) {
        f = std::make_unique<Gdiplus::FontFamily>(L"Segoe UI");
    }
    if (f->GetLastStatus() != Gdiplus::Ok) return nullptr;
    return f;
}

static bool MeasureText(Gdiplus::FontFamily* family, float fontSizePx, wchar_t ch,
                        float& outW, float& outH) {
    Gdiplus::Font font(family, fontSizePx, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    if (font.GetLastStatus() != Gdiplus::Ok) return false;
    Gdiplus::Bitmap tmp(1, 1, PixelFormat32bppPARGB);
    if (tmp.GetLastStatus() != Gdiplus::Ok) return false;
    Gdiplus::Graphics g(&tmp);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    Gdiplus::StringFormat fmt(Gdiplus::StringFormat::GenericTypographic());
    fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsNoClip);
    Gdiplus::RectF bounds;
    if (g.MeasureString(&ch, 1, &font, Gdiplus::PointF(0, 0), &fmt, &bounds) != Gdiplus::Ok) return false;
    outW = bounds.Width;
    outH = bounds.Height;
    return outW > 0.0f && outH > 0.0f;
}

bool RenderGlyph(const RenderRequest& req, RenderResult& out) {
    out = RenderResult{};
    if (!g_gdiplusInited) return false;
    wchar_t ch = 0;
    switch (req.glyph) {
        case GlyphKind::CapsA: ch = L'A'; break;
        case GlyphKind::Chinese: ch = L'中'; break;
        case GlyphKind::English: ch = L'a'; break;
        default: return false;
    }
    const float scale = req.scale > 0.0f ? req.scale : 1.0f;
    auto family = CreateFamily(req.fontFace);
    if (!family) return false;
    const float fontPx = std::max(1.0f, req.fontSizeDip * scale);

    float textW = 0.0f, textH = 0.0f;
    if (!MeasureText(family.get(), fontPx, ch, textW, textH)) return false;

    const float padX = std::max(0.0f, req.paddingXDip * scale);
    const float padY = std::max(0.0f, req.paddingYDip * scale);
    int w, h;
    if (req.widthDip > 0.0f) w = std::max(1, (int)std::floor(req.widthDip * scale + 0.5f));
    else w = std::max(1, (int)std::ceil(textW + padX * 2.0f - 0.001f));
    if (req.heightDip > 0.0f) h = std::max(1, (int)std::floor(req.heightDip * scale + 0.5f));
    else h = std::max(1, (int)std::ceil(textH + padY * 2.0f - 0.001f));

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP hbm = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hbm || !bits) {
        if (hbm) DeleteObject(hbm);
        return false;
    }
    ZeroMemory(bits, (SIZE_T)w * 4 * (SIZE_T)h);

    {
        Gdiplus::Bitmap bmp(w, h, w * 4, PixelFormat32bppPARGB, (BYTE*)bits);
        if (bmp.GetLastStatus() != Gdiplus::Ok) {
            DeleteObject(hbm);
            return false;
        }
        Gdiplus::Graphics g(&bmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        Gdiplus::SolidBrush bgBrush(ToColor(req.backgroundColor));
        float radius = std::min(req.cornerRadiusDip * scale, std::min((float)w, (float)h) * 0.5f);
        if (radius > 0.25f) {
            float d = radius * 2.0f;
            Gdiplus::GraphicsPath path;
            path.AddArc(0.0f, 0.0f, d, d, 180.0f, 90.0f);
            path.AddArc((float)w - d, 0.0f, d, d, 270.0f, 90.0f);
            path.AddArc((float)w - d, (float)h - d, d, d, 0.0f, 90.0f);
            path.AddArc(0.0f, (float)h - d, d, d, 90.0f, 90.0f);
            path.CloseFigure();
            g.FillPath(&bgBrush, &path);
        } else {
            g.FillRectangle(&bgBrush, 0, 0, w, h);
        }

        Gdiplus::Font font(family.get(), fontPx, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::StringFormat fmt(Gdiplus::StringFormat::GenericTypographic());
        fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsNoClip);
        Gdiplus::SolidBrush fgBrush(ToColor(req.textColor));
        float x = ((float)w - textW) * 0.5f;
        float y = ((float)h - textH) * 0.5f;
        g.DrawString(&ch, 1, &font, Gdiplus::PointF(x, y), &fmt, &fgBrush);
    }

    out.bitmap = hbm;
    out.widthPx = w;
    out.heightPx = h;
    return true;
}
