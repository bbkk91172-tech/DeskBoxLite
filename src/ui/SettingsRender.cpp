#include "ui/SettingsWindow.h"
#include "ui/BoxWindow.h"
#include "win/Backdrop.h"

#include <algorithm>
#include <cmath>
#include <cwchar>

namespace dbl::ui {

namespace {

template <typename T>
void SafeRelease(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

D2D1_COLOR_F RgbColor(uint8_t r, uint8_t g, uint8_t b, float a = 1.0f) {
    return D2D1::ColorF(static_cast<float>(r) / 255.0f,
                        static_cast<float>(g) / 255.0f,
                        static_cast<float>(b) / 255.0f,
                        a);
}

D2D1_COLOR_F LerpColor(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return D2D1::ColorF(a.r + (b.r - a.r) * t,
                        a.g + (b.g - a.g) * t,
                        a.b + (b.b - a.b) * t,
                        a.a + (b.a - a.a) * t);
}

IDWriteTextFormat* MakeTextFormat(
    IDWriteFactory* dw,
    const wchar_t* family,
    float size,
    DWRITE_FONT_WEIGHT weight,
    DWRITE_TEXT_ALIGNMENT hAlign,
    DWRITE_PARAGRAPH_ALIGNMENT vAlign,
    bool wrap,
    bool ellipsis) {
    if (!dw) return nullptr;
    IDWriteTextFormat* fmt = nullptr;
    HRESULT hr = dw->CreateTextFormat(
        family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        size, L"zh-CN", &fmt);
    if (FAILED(hr) || !fmt) {
        hr = dw->CreateTextFormat(
            L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            size, L"zh-CN", &fmt);
    }
    if (!fmt) return nullptr;

    fmt->SetTextAlignment(hAlign);
    fmt->SetParagraphAlignment(vAlign);
    fmt->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    if (ellipsis && !wrap) {
        DWRITE_TRIMMING trimming{};
        trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
        IDWriteInlineObject* sign = nullptr;
        if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(fmt, &sign)) && sign) {
            fmt->SetTrimming(&trimming, sign);
            sign->Release();
        }
    }
    return fmt;
}

void FillPoly(ID2D1RenderTarget* rt, ID2D1Brush* brush, const D2D1_POINT_2F* pts, UINT32 n) {
    if (!rt || !brush || !pts || n < 3) return;
    ID2D1Factory* factory = nullptr;
    rt->GetFactory(&factory);
    if (!factory) return;

    ID2D1PathGeometry* geom = nullptr;
    ID2D1GeometrySink* sink = nullptr;
    if (SUCCEEDED(factory->CreatePathGeometry(&geom)) && geom &&
        SUCCEEDED(geom->Open(&sink)) && sink) {
        sink->SetFillMode(D2D1_FILL_MODE_WINDING);
        sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLines(pts + 1, n - 1);
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        rt->FillGeometry(geom, brush);
    }
    SafeRelease(sink);
    SafeRelease(geom);
    SafeRelease(factory);
}

void FillContentPane(ID2D1RenderTarget* rt,
                     ID2D1SolidColorBrush* brush,
                     const D2D1_RECT_F& r,
                     float topLeftRadius,
                     const D2D1_COLOR_F& fill,
                     const D2D1_COLOR_F& border) {
    if (!rt || !brush) return;
    ID2D1Factory* factory = nullptr;
    rt->GetFactory(&factory);
    if (!factory) return;

    const float rad = std::clamp(topLeftRadius, 0.0f, std::min(r.right - r.left, r.bottom - r.top) * 0.5f);
    ID2D1PathGeometry* geom = nullptr;
    ID2D1GeometrySink* sink = nullptr;
    if (SUCCEEDED(factory->CreatePathGeometry(&geom)) && geom &&
        SUCCEEDED(geom->Open(&sink)) && sink) {
        sink->BeginFigure(D2D1::Point2F(r.left, r.top + rad), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddArc(D2D1::ArcSegment(
            D2D1::Point2F(r.left + rad, r.top),
            D2D1::SizeF(rad, rad), 0.0f,
            D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        sink->AddLine(D2D1::Point2F(r.right, r.top));
        sink->AddLine(D2D1::Point2F(r.right, r.bottom));
        sink->AddLine(D2D1::Point2F(r.left, r.bottom));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();

        brush->SetColor(fill);
        rt->FillGeometry(geom, brush);

        brush->SetColor(border);
        rt->DrawGeometry(geom, brush, 1.0f);
    }
    SafeRelease(sink);
    SafeRelease(geom);
    SafeRelease(factory);
}

void DrawBrandMark(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const D2D1_RECT_F& r) {
    if (!rt || !brush) return;
    ID2D1Factory* factory = nullptr;
    rt->GetFactory(&factory);
    if (!factory) return;

    const float w = r.right - r.left;
    const float h = r.bottom - r.top;
    const float x = r.left;
    const float y = r.top;

    // Three floating oblique dark obsidian & frosted smoked-glass cards (matches app.ico)
    struct CardDef {
        float dx, dy;
        float r, g, b, a;
        float sr, sg, sb, sa;
    };
    const CardDef cards[3] = {
        {0.02f, 0.02f, 0.11f, 0.12f, 0.14f, 1.00f, 0.34f, 0.37f, 0.42f, 0.65f}, // Back: matte obsidian
        {0.18f, 0.14f, 0.19f, 0.21f, 0.25f, 1.00f, 0.50f, 0.54f, 0.60f, 0.72f}, // Middle: dark charcoal
        {0.34f, 0.26f, 0.56f, 0.59f, 0.64f, 0.52f, 0.86f, 0.89f, 0.94f, 0.88f}, // Front: smoked frosted glass
    };
    const float cw = w * 0.62f;
    const float ch = h * 0.56f;
    const float skew = h * 0.16f;

    for (const auto& c : cards) {
        const float lx = x + w * c.dx;
        const float ty = y + h * c.dy;
        const D2D1_POINT_2F pts[4] = {
            D2D1::Point2F(lx,      ty + skew),
            D2D1::Point2F(lx + cw, ty),
            D2D1::Point2F(lx + cw, ty + ch),
            D2D1::Point2F(lx,      ty + ch + skew)
        };
        ID2D1PathGeometry* geom = nullptr;
        ID2D1GeometrySink* sink = nullptr;
        if (SUCCEEDED(factory->CreatePathGeometry(&geom)) && geom &&
            SUCCEEDED(geom->Open(&sink)) && sink) {
            sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLines(pts + 1, 3);
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            brush->SetColor(D2D1::ColorF(c.r, c.g, c.b, c.a));
            rt->FillGeometry(geom, brush);
            brush->SetColor(D2D1::ColorF(c.sr, c.sg, c.sb, c.sa));
            rt->DrawGeometry(geom, brush, 0.9f);
        }
        SafeRelease(sink);
        SafeRelease(geom);
    }
    SafeRelease(factory);
}

void DrawCrescentMoon(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float cx, float cy, float radius, float strokeW) {
    if (!rt || !brush) return;
    ID2D1Factory* factory = nullptr;
    rt->GetFactory(&factory);
    if (!factory) return;

    ID2D1PathGeometry* outer = nullptr;
    ID2D1GeometrySink* sink = nullptr;
    if (SUCCEEDED(factory->CreatePathGeometry(&outer)) && outer &&
        SUCCEEDED(outer->Open(&sink)) && sink) {
        // Outer crescent arc + inner cutout arc (closed clean crescent shape)
        const D2D1_POINT_2F pTop = D2D1::Point2F(cx + radius * 0.25f, cy - radius * 0.92f);
        const D2D1_POINT_2F pBot = D2D1::Point2F(cx + radius * 0.72f, cy + radius * 0.58f);
        sink->BeginFigure(pTop, D2D1_FIGURE_BEGIN_FILLED);
        sink->AddArc(D2D1::ArcSegment(
            pBot, D2D1::SizeF(radius, radius), 0.0f,
            D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
        sink->AddArc(D2D1::ArcSegment(
            pTop, D2D1::SizeF(radius * 0.80f, radius * 0.80f), 0.0f,
            D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        rt->DrawGeometry(outer, brush, strokeW);
    }
    SafeRelease(sink);
    SafeRelease(outer);
    SafeRelease(factory);
}

void DrawTeardrop(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float cx, float topY, float w, float h, float strokeW) {
    if (!rt || !brush) return;
    ID2D1Factory* factory = nullptr;
    rt->GetFactory(&factory);
    if (!factory) return;

    ID2D1PathGeometry* geom = nullptr;
    ID2D1GeometrySink* sink = nullptr;
    if (SUCCEEDED(factory->CreatePathGeometry(&geom)) && geom &&
        SUCCEEDED(geom->Open(&sink)) && sink) {
        const float hw = w * 0.5f;
        const float midY = topY + h * 0.62f;
        const float botY = topY + h;
        sink->BeginFigure(D2D1::Point2F(cx, topY), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddBezier(D2D1::BezierSegment(
            D2D1::Point2F(cx + hw * 0.45f, topY + h * 0.25f),
            D2D1::Point2F(cx + hw, topY + h * 0.42f),
            D2D1::Point2F(cx + hw, midY)));
        sink->AddBezier(D2D1::BezierSegment(
            D2D1::Point2F(cx + hw, botY - h * 0.08f),
            D2D1::Point2F(cx + hw * 0.48f, botY),
            D2D1::Point2F(cx, botY)));
        sink->AddBezier(D2D1::BezierSegment(
            D2D1::Point2F(cx - hw * 0.48f, botY),
            D2D1::Point2F(cx - hw, botY - h * 0.08f),
            D2D1::Point2F(cx - hw, midY)));
        sink->AddBezier(D2D1::BezierSegment(
            D2D1::Point2F(cx - hw, topY + h * 0.42f),
            D2D1::Point2F(cx - hw * 0.45f, topY + h * 0.25f),
            D2D1::Point2F(cx, topY)));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        rt->DrawGeometry(geom, brush, strokeW);
    }
    SafeRelease(sink);
    SafeRelease(geom);
    SafeRelease(factory);
}

void DrawMagnetIcon(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float ox, float oy, float s, float strokeW) {
    if (!rt || !brush) return;
    ID2D1Factory* factory = nullptr;
    rt->GetFactory(&factory);
    if (!factory) return;

    ID2D1PathGeometry* geom = nullptr;
    ID2D1GeometrySink* sink = nullptr;
    if (SUCCEEDED(factory->CreatePathGeometry(&geom)) && geom &&
        SUCCEEDED(geom->Open(&sink)) && sink) {
        // Outer U-shape
        sink->BeginFigure(D2D1::Point2F(ox + 4.0f * s, oy + 3.5f * s), D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLine(D2D1::Point2F(ox + 4.0f * s, oy + 10.5f * s));
        sink->AddArc(D2D1::ArcSegment(
            D2D1::Point2F(ox + 16.0f * s, oy + 10.5f * s),
            D2D1::SizeF(6.0f * s, 6.0f * s), 0.0f,
            D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        sink->AddLine(D2D1::Point2F(ox + 16.0f * s, oy + 3.5f * s));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);

        // Inner U-shape
        sink->BeginFigure(D2D1::Point2F(ox + 7.4f * s, oy + 3.5f * s), D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLine(D2D1::Point2F(ox + 7.4f * s, oy + 10.5f * s));
        sink->AddArc(D2D1::ArcSegment(
            D2D1::Point2F(ox + 12.6f * s, oy + 10.5f * s),
            D2D1::SizeF(2.6f * s, 2.6f * s), 0.0f,
            D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        sink->AddLine(D2D1::Point2F(ox + 12.6f * s, oy + 3.5f * s));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);

        sink->Close();
        rt->DrawGeometry(geom, brush, strokeW);
    }
    SafeRelease(sink);
    SafeRelease(geom);
    SafeRelease(factory);

    // Top pole caps and pole-tip divider bars
    rt->DrawLine(D2D1::Point2F(ox + 3.8f * s, oy + 3.5f * s), D2D1::Point2F(ox + 7.6f * s, oy + 3.5f * s), brush, strokeW);
    rt->DrawLine(D2D1::Point2F(ox + 12.4f * s, oy + 3.5f * s), D2D1::Point2F(ox + 16.2f * s, oy + 3.5f * s), brush, strokeW);
    rt->DrawLine(D2D1::Point2F(ox + 4.0f * s, oy + 7.0f * s), D2D1::Point2F(ox + 7.4f * s, oy + 7.0f * s), brush, strokeW);
    rt->DrawLine(D2D1::Point2F(ox + 12.6f * s, oy + 7.0f * s), D2D1::Point2F(ox + 16.0f * s, oy + 7.0f * s), brush, strokeW);
}

const uint32_t kSwatchColors[6] = {
    0x0078D4u, 0xEF6950u, 0x2D7D46u, 0x8764B8u, 0xD83B01u, 0x038387u
};

const wchar_t* NavTitleFor(int idx) {
    switch (idx) {
        case 0: return L"常规";
        case 1: return L"外观与材质";
        case 2: return L"快捷键与动画";
        case 3: return L"收纳与文件";
        default: return L"常规";
    }
}

} // namespace

// ============================================================================
// Render Target & Text Formats
// ============================================================================

void SettingsWindow::DiscardRenderTarget() {
    for (auto& b : navGrad_) SafeRelease(b);
    SafeRelease(brush_);
    SafeRelease(rt_);
    if (memDc_) {
        if (memOldBmp_) {
            SelectObject(memDc_, memOldBmp_);
            memOldBmp_ = nullptr;
        }
        if (memBmp_) {
            DeleteObject(memBmp_);
            memBmp_ = nullptr;
        }
        DeleteDC(memDc_);
        memDc_ = nullptr;
    }
    memW_ = 0;
    memH_ = 0;
}

bool SettingsWindow::EnsureRenderTarget(int w, int h) {
    if (!hwnd_ || !d2d_ || !d2d_->IsValid() || w <= 0 || h <= 0) return false;

    if (!rt_) {
        D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(dpi_),
            static_cast<float>(dpi_),
            D2D1_RENDER_TARGET_USAGE_NONE,
            D2D1_FEATURE_LEVEL_DEFAULT);

        HRESULT hr = d2d_->d2dFactory->CreateDCRenderTarget(&rtProps, &rt_);
        if (FAILED(hr) || !rt_) {
            rt_ = nullptr;
            return false;
        }

        rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        hr = rt_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &brush_);
        if (FAILED(hr) || !brush_) {
            DiscardRenderTarget();
            return false;
        }

        const D2D1_COLOR_F stops[4][2] = {
            {RgbColor(0x38, 0xBD, 0xF8), RgbColor(0x02, 0x84, 0xC7)}, // 0 General: sky blue
            {RgbColor(0xFF, 0x9F, 0x43), RgbColor(0xEE, 0x5A, 0x52)}, // 1 Appearance: warm coral-amber
            {RgbColor(0x22, 0xD3, 0xEE), RgbColor(0x4F, 0x46, 0xE5)}, // 2 Interaction: cyan-indigo
            {RgbColor(0xF5, 0xBE, 0x41), RgbColor(0x25, 0x8C, 0xF4)}  // 3 Files: golden-blue
        };
        for (int i = 0; i < 4; ++i) {
            D2D1_GRADIENT_STOP gs[2]{};
            gs[0].position = 0.0f;
            gs[0].color = stops[i][0];
            gs[1].position = 1.0f;
            gs[1].color = stops[i][1];
            ID2D1GradientStopCollection* gsobj = nullptr;
            if (SUCCEEDED(rt_->CreateGradientStopCollection(gs, 2, &gsobj)) && gsobj) {
                D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES gp{};
                gp.startPoint = D2D1::Point2F(0.0f, 0.0f);
                gp.endPoint = D2D1::Point2F(20.0f, 20.0f);
                D2D1_BRUSH_PROPERTIES bp{};
                bp.opacity = 1.0f;
                bp.transform._11 = 1.0f; bp.transform._12 = 0.0f;
                bp.transform._21 = 0.0f; bp.transform._22 = 1.0f;
                bp.transform._31 = 0.0f; bp.transform._32 = 0.0f;
                ID2D1LinearGradientBrush* lb = nullptr;
                HRESULT lhr = rt_->CreateLinearGradientBrush(gp, bp, gsobj, &lb);
                gsobj->Release();
                if (SUCCEEDED(lhr) && lb) navGrad_[i] = lb;
            }
        }
    }

    if (!memDc_) {
        HDC screenDc = GetDC(hwnd_);
        memDc_ = CreateCompatibleDC(screenDc);
        ReleaseDC(hwnd_, screenDc);
        if (!memDc_) {
            DiscardRenderTarget();
            return false;
        }
    }

    if (!memBmp_ || memW_ != w || memH_ != h) {
        if (memOldBmp_) {
            SelectObject(memDc_, memOldBmp_);
            memOldBmp_ = nullptr;
        }
        if (memBmp_) {
            DeleteObject(memBmp_);
            memBmp_ = nullptr;
        }

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        memBmp_ = CreateDIBSection(memDc_, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!memBmp_) {
            memW_ = 0;
            memH_ = 0;
            return false;
        }
        memOldBmp_ = static_cast<HBITMAP>(SelectObject(memDc_, memBmp_));
        memW_ = w;
        memH_ = h;
    }

    return true;
}

void SettingsWindow::EnsureTextFormats() {
    ReleaseTextFormats();
    if (!d2d_ || !d2d_->dwriteFactory) return;
    IDWriteFactory* dw = d2d_->dwriteFactory;
    const wchar_t* font = L"Microsoft YaHei UI";

    fmtPageTitle_ = MakeTextFormat(dw, font, 24.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
    fmtSection_ = MakeTextFormat(dw, font, 14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
    fmtCardTitle_ = MakeTextFormat(dw, font, 13.5f, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
    fmtHeroTitle_ = MakeTextFormat(dw, font, 18.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
    fmtCardDesc_ = MakeTextFormat(dw, font, 12.0f, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
    fmtCardDescWrap_ = MakeTextFormat(dw, font, 13.0f, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true, false);
    fmtControl_ = MakeTextFormat(dw, font, 13.0f, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
    fmtButton_ = MakeTextFormat(dw, font, 12.5f, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
    fmtNav_ = MakeTextFormat(dw, font, 13.5f, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
    fmtBadge_ = MakeTextFormat(dw, font, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
    fmtMetric_ = MakeTextFormat(dw, font, 20.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
}

void SettingsWindow::ReleaseTextFormats() {
    SafeRelease(fmtPageTitle_);
    SafeRelease(fmtSection_);
    SafeRelease(fmtCardTitle_);
    SafeRelease(fmtHeroTitle_);
    SafeRelease(fmtCardDesc_);
    SafeRelease(fmtCardDescWrap_);
    SafeRelease(fmtControl_);
    SafeRelease(fmtButton_);
    SafeRelease(fmtNav_);
    SafeRelease(fmtBadge_);
    SafeRelease(fmtMetric_);
}

// ============================================================================
// Color & Primitive Helpers
// ============================================================================

D2D1_COLOR_F SettingsWindow::AccentColor(float alpha, float lighten) const {
    const uint32_t rgb = GetEffectiveAccentRgb(settings_);
    float eff = lighten;
    if (isDark_) {
        const D2D1_COLOR_F base = MakeAccentColor(rgb, 1.0f, 0.0f);
        const float lum = 0.2126f * base.r + 0.7152f * base.g + 0.0722f * base.b;
        if (lum < 0.38f) {
            const float minBoost = std::clamp((0.46f - lum) / std::max(0.05f, 1.0f - lum), 0.36f, 0.70f);
            eff = std::max(eff, minBoost);
        }
    }
    return MakeAccentColor(rgb, alpha, eff);
}

D2D1_COLOR_F SettingsWindow::TextPrimary(bool isDark, float alpha) const {
    return isDark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha) : D2D1::ColorF(0.0f, 0.0f, 0.0f, alpha);
}

D2D1_COLOR_F SettingsWindow::TextSecondary(bool isDark) const {
    return isDark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.62f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.58f);
}

D2D1_COLOR_F SettingsWindow::CardFill(bool isDark) const {
    const dbl::win::MaterialPalette pal = dbl::win::ComputeMaterialPalette(
        settings_.material, isDark, GetEffectiveAccentRgb(settings_), settings_.backgroundOpacity);
    return pal.cardFill;
}

D2D1_COLOR_F SettingsWindow::ControlFill(bool isDark, int state) const {
    if (settings_.material == BackdropMaterial::Solid) {
        if (isDark) {
            if (state == 2) return RgbColor(0x34, 0x34, 0x3C);
            if (state == 1) return RgbColor(0x41, 0x41, 0x4A);
            return RgbColor(0x39, 0x39, 0x42);
        }
        if (state == 2) return RgbColor(0xEA, 0xEC, 0xF0);
        if (state == 1) return RgbColor(0xF2, 0xF4, 0xF7);
        return RgbColor(0xFF, 0xFF, 0xFF);
    }
    if (isDark) {
        if (state == 2) return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.045f);
        if (state == 1) return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.105f);
        return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.068f);
    }
    if (state == 2) return D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.06f);
    if (state == 1) return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f);
    return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.78f);
}

D2D1_COLOR_F SettingsWindow::StrokeColor(bool isDark, float stronger) const {
    float a = (isDark ? 0.075f : 0.07f) * stronger;
    a = std::clamp(a, 0.0f, 0.65f);
    return isDark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, a) : D2D1::ColorF(0.0f, 0.0f, 0.0f, a);
}

void SettingsWindow::FillRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& color) {
    if (!rt_ || !brush_) return;
    const float w = std::max(0.0f, r.right - r.left);
    const float h = std::max(0.0f, r.bottom - r.top);
    const float rad = std::min(radius, std::min(w, h) * 0.5f);
    brush_->SetColor(color);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), brush_);
}

void SettingsWindow::StrokeRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& color, float width) {
    if (!rt_ || !brush_) return;
    const float w = std::max(0.0f, r.right - r.left);
    const float h = std::max(0.0f, r.bottom - r.top);
    const float rad = std::min(radius, std::min(w, h) * 0.5f);
    brush_->SetColor(color);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(r, rad, rad), brush_, width);
}

void SettingsWindow::DrawText(const std::wstring& text, IDWriteTextFormat* fmt, const D2D1_RECT_F& r, const D2D1_COLOR_F& color) {
    if (!rt_ || !brush_ || !fmt || text.empty()) return;
    brush_->SetColor(color);
    rt_->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), fmt, r, brush_, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

float SettingsWindow::MeasureTextWidth(const std::wstring& text, IDWriteTextFormat* fmt) const {
    if (!d2d_ || !d2d_->dwriteFactory || !fmt || text.empty()) return 0.0f;
    IDWriteTextLayout* layout = nullptr;
    float result = 0.0f;
    if (SUCCEEDED(d2d_->dwriteFactory->CreateTextLayout(
            text.c_str(), static_cast<UINT32>(text.size()), fmt, 2000.0f, 200.0f, &layout)) && layout) {
        DWRITE_TEXT_METRICS tm{};
        if (SUCCEEDED(layout->GetMetrics(&tm))) {
            result = tm.widthIncludingTrailingWhitespace;
        }
        layout->Release();
    }
    return result;
}

// ============================================================================
// Main Render
// ============================================================================

void SettingsWindow::Render(HDC targetHdc) {
    if (!hwnd_ || !targetHdc) return;
    RECT rc{};
    if (!GetClientRect(hwnd_, &rc)) return;
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;

    if (!EnsureRenderTarget(w, h)) return;
    RECT bindRc{0, 0, w, h};
    if (FAILED(rt_->BindDC(memDc_, &bindRc))) {
        DiscardRenderTarget();
        return;
    }
    rt_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));
    rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    EnsureLayout();
    isDark_ = ResolveIsDark(settings_.themeMode);

    rt_->BeginDraw();
    rt_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    const float clientW = ToDip(w);
    const float clientH = ToDip(h);

    DrawShell(clientW, clientH, isDark_);
    DrawRows(clientW, isDark_);

    if (!navExpanded_ && hoveredNav_ >= 0 && !dropdownOpen_ && !dialogOpen_) {
        DrawCollapsedNavTooltip(isDark_);
    }
    if (dropdownOpen_) {
        DrawDropdownFlyout(isDark_);
    }
    if (dialogOpen_) {
        DrawModalDialog(isDark_);
    }

    HRESULT hr = rt_->EndDraw();
    if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
        DiscardRenderTarget();
        return;
    }
    if (memDc_) {
        BitBlt(targetHdc, 0, 0, w, h, memDc_, 0, 0, SRCCOPY);
    }
}

// ============================================================================
// Shell (Win11 NavigationView: Title Bar + Sidebar + Elevated Content Pane)
// ============================================================================

void SettingsWindow::DrawShell(float clientW, float clientH, bool isDark) {
    const float navW = navExpanded_ ? kExpandedNavW : kCompactNavW;
    const dbl::win::MaterialPalette pal = dbl::win::ComputeMaterialPalette(
        settings_.material, isDark, GetEffectiveAccentRgb(settings_), settings_.backgroundOpacity);

    brush_->SetColor(pal.navWash);
    if (settings_.material == BackdropMaterial::Solid) {
        rt_->FillRectangle(D2D1::RectF(0, 0, clientW, clientH), brush_);
    } else {
        rt_->FillRectangle(D2D1::RectF(0, 0, navW, clientH), brush_);
        rt_->FillRectangle(D2D1::RectF(navW, 0, clientW, kTitleBarH), brush_);
    }

    FillContentPane(rt_, brush_,
                    D2D1::RectF(navW, kTitleBarH, clientW, clientH),
                    8.0f,
                    pal.contentPane,
                    pal.divider);

    // Subtle top specular highlight & crisp single outer border (DWM border disabled on Win11)
    brush_->SetColor(pal.topHighlight);
    if (clientW > 18.0f) {
        rt_->DrawLine(D2D1::Point2F(8.0f, 1.5f), D2D1::Point2F(clientW - 8.0f, 1.5f), brush_, 1.0f);
    }
    brush_->SetColor(pal.border);
    rt_->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, clientW - 0.5f, clientH - 0.5f), 8.0f, 8.0f),
        brush_, 1.0f);

    // Title bar brand mark & title
    DrawBrandMark(rt_, brush_, D2D1::RectF(19.0f, 14.0f, 37.0f, 32.0f));
    DrawText(L"DeskBoxLite 设置", fmtCardDesc_, D2D1::RectF(46.0f, 0.0f, clientW - 150.0f, kTitleBarH),
             isDark ? D2D1::ColorF(1, 1, 1, 0.86f) : D2D1::ColorF(0, 0, 0, 0.84f));

    // Caption buttons: 1=min, 2=max/restore, 3=close
    for (int b = 1; b <= 3; ++b) {
        const D2D1_RECT_F br = CaptionButtonRect(b, clientW);
        const bool hov = (hoveredCaptionBtn_ == b);
        const bool press = (pressedCaptionBtn_ == b);
        if (hov || press) {
            if (b == 3) {
                brush_->SetColor(press ? RgbColor(0xA8, 0x23, 0x16) : RgbColor(0xC4, 0x2B, 0x1C));
            } else {
                brush_->SetColor(isDark
                    ? D2D1::ColorF(1.0f, 1.0f, 1.0f, press ? 0.05f : 0.09f)
                    : D2D1::ColorF(0.0f, 0.0f, 0.0f, press ? 0.04f : 0.06f));
            }
            rt_->FillRectangle(br, brush_);
        }

        const float cx = (br.left + br.right) * 0.5f;
        const float cy = (br.top + br.bottom) * 0.5f;
        const bool iconWhite = (b == 3 && (hov || press));
        brush_->SetColor(iconWhite ? D2D1::ColorF(1, 1, 1, 1) : TextPrimary(isDark, 0.88f));

        if (b == 1) {
            rt_->FillRectangle(D2D1::RectF(cx - 5.0f, cy - 0.5f, cx + 5.0f, cy + 0.5f), brush_);
        } else if (b == 2) {
            const bool zoomed = IsZoomed(hwnd_) != FALSE;
            if (!zoomed) {
                D2D1_RECT_F box{cx - 4.5f, cy - 4.5f, cx + 4.5f, cy + 4.5f};
                rt_->DrawRectangle(box, brush_, 1.0f);
            } else {
                rt_->DrawRectangle(D2D1::RectF(cx - 4.0f, cy - 5.0f, cx + 5.0f, cy + 4.0f), brush_, 1.0f);
                rt_->FillRectangle(D2D1::RectF(cx - 5.0f, cy - 3.0f, cx + 3.0f, cy - 2.0f), brush_);
                rt_->FillRectangle(D2D1::RectF(cx - 5.0f, cy - 3.0f, cx - 4.0f, cy + 5.0f), brush_);
                rt_->FillRectangle(D2D1::RectF(cx - 5.0f, cy + 4.0f, cx + 3.0f, cy + 5.0f), brush_);
            }
        } else {
            rt_->DrawLine(D2D1::Point2F(cx - 4.5f, cy - 4.5f), D2D1::Point2F(cx + 4.5f, cy + 4.5f), brush_, 1.2f);
            rt_->DrawLine(D2D1::Point2F(cx - 4.5f, cy + 4.5f), D2D1::Point2F(cx + 4.5f, cy - 4.5f), brush_, 1.2f);
        }
    }

    // Hamburger button aligned at (10, 52, 46, 86)
    const D2D1_RECT_F hamR = HamburgerRect();
    if (hamburgerHovered_ || hamburgerPressed_) {
        FillRound(hamR, 6.0f, isDark
            ? D2D1::ColorF(1, 1, 1, hamburgerPressed_ ? 0.045f : 0.08f)
            : D2D1::ColorF(0, 0, 0, hamburgerPressed_ ? 0.035f : 0.055f));
    }
    const float hcx = (hamR.left + hamR.right) * 0.5f;
    const float hcy = (hamR.top + hamR.bottom) * 0.5f;
    brush_->SetColor(TextPrimary(isDark, 0.88f));
    for (int i = -1; i <= 1; ++i) {
        const float ly = hcy + static_cast<float>(i) * 4.5f;
        rt_->FillRectangle(D2D1::RectF(hcx - 6.5f, ly - 0.7f, hcx + 6.5f, ly + 0.7f), brush_);
    }

    // 4 Navigation items
    for (int i = 0; i < static_cast<int>(NavPage::Count); ++i) {
        const D2D1_RECT_F nr = NavItemRect(i);
        const bool selected = (i == static_cast<int>(page_));
        const float cy = (nr.top + nr.bottom) * 0.5f;

        if (selected) {
            FillRound(nr, 6.0f, isDark ? D2D1::ColorF(1, 1, 1, 0.085f) : D2D1::ColorF(0, 0, 0, 0.06f));
        } else if (hoveredNav_ == i) {
            FillRound(nr, 6.0f, isDark ? D2D1::ColorF(1, 1, 1, 0.045f) : D2D1::ColorF(0, 0, 0, 0.035f));
        }

        if (selected) {
            FillRound(D2D1::RectF(nr.left + 3.0f, cy - 8.0f, nr.left + 6.0f, cy + 8.0f), 1.5f, AccentColor());
        }

        const D2D1_RECT_F iconR = navExpanded_
            ? D2D1::RectF(nr.left + 12.0f, cy - 10.0f, nr.left + 32.0f, cy + 10.0f)
            : D2D1::RectF((nr.left + nr.right) * 0.5f - 9.0f, cy - 9.0f, (nr.left + nr.right) * 0.5f + 9.0f, cy + 9.0f);
        DrawNavIcon(i, iconR, selected);

        if (navExpanded_) {
            DrawText(NavTitleFor(i), fmtNav_, D2D1::RectF(nr.left + 42.0f, nr.top, nr.right - 8.0f, nr.bottom),
                     TextPrimary(isDark, selected ? 1.0f : 0.88f));
        }
    }

    // Bottom-left memory readout
    if (navExpanded_) {
        DrawText(L"内存  " + memoryValueText_, fmtCardDesc_, MemoryFooterRect(clientH), TextSecondary(isDark));
    }

    // Page title inside elevated content pane
    DrawText(NavTitleFor(static_cast<int>(page_)), fmtPageTitle_,
             D2D1::RectF(navW + 28.0f, 60.0f, clientW - 32.0f, 96.0f), TextPrimary(isDark));
}

void SettingsWindow::DrawCollapsedNavTooltip(bool isDark) {
    if (hoveredNav_ < 0 || hoveredNav_ >= static_cast<int>(NavPage::Count)) return;
    const D2D1_RECT_F nr = NavItemRect(hoveredNav_);
    const std::wstring text = NavTitleFor(hoveredNav_);
    const float tw = MeasureTextWidth(text, fmtCardDesc_);
    const float pw = tw + 20.0f;
    const float ph = 28.0f;
    const float px = kCompactNavW + 4.0f;
    const float py = (nr.top + nr.bottom - ph) * 0.5f;
    const D2D1_RECT_F tip = D2D1::RectF(px, py, px + pw, py + ph);

    FillRound(D2D1::RectF(tip.left - 2.0f, tip.top - 1.0f, tip.right + 2.0f, tip.bottom + 4.0f),
              8.0f, D2D1::ColorF(0, 0, 0, isDark ? 0.24f : 0.10f));
    FillRound(tip, 6.0f, isDark ? RgbColor(0x2C, 0x2C, 0x34) : RgbColor(0xFF, 0xFF, 0xFF));
    StrokeRound(tip, 6.0f, isDark ? D2D1::ColorF(1, 1, 1, 0.12f) : D2D1::ColorF(0, 0, 0, 0.09f), 1.0f);
    DrawText(text, fmtCardDesc_, D2D1::RectF(tip.left + 10.0f, tip.top, tip.right - 10.0f, tip.bottom),
             TextPrimary(isDark, 0.94f));
}

// ============================================================================
// Rows & Cards
// ============================================================================

void SettingsWindow::DrawRows(float clientW, bool isDark) {
    const float navW = navExpanded_ ? kExpandedNavW : kCompactNavW;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const float clientH = ToDip(rc.bottom - rc.top);

    rt_->PushAxisAlignedClip(D2D1::RectF(navW, kContentTopInset, clientW, clientH), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    D2D1_MATRIX_3X2_F saved{};
    rt_->GetTransform(&saved);
    D2D1_MATRIX_3X2_F offsetM = saved;
    if (pageAnimStartMs_ != 0) {
        const uint64_t now = GetTickCount64();
        if (now - pageAnimStartMs_ < 180) {
            const float t = static_cast<float>(now - pageAnimStartMs_) / 180.0f;
            const float ease = 1.0f - std::pow(1.0f - t, 3.0f);
            offsetM._32 = saved._32 + (1.0f - ease) * 8.0f;
        }
    }
    rt_->SetTransform(&offsetM);

    for (size_t i = 0; i < rows_.size(); ++i) {
        RowModel& r = rows_[i];
        if (r.cardRect.bottom < kContentTopInset - 12.0f) continue;
        if (r.cardRect.top > clientH + 12.0f) break;
        DrawRowCard(r, isDark);
    }

    rt_->SetTransform(&saved);
    rt_->PopAxisAlignedClip();

    if (hasScrollbar_) {
        const bool active = scrollbarHovered_ || draggingScrollbar_;
        FillRound(scrollbarTrackRect_, 3.0f,
                  isDark ? D2D1::ColorF(1, 1, 1, active ? 0.06f : 0.025f) : D2D1::ColorF(0, 0, 0, 0.03f));
        FillRound(scrollbarThumbRect_, 3.0f,
                  isDark ? D2D1::ColorF(1, 1, 1, active ? 0.45f : 0.26f) : D2D1::ColorF(0, 0, 0, active ? 0.38f : 0.22f));
    }
}

void SettingsWindow::DrawRowCard(RowModel& row, bool isDark) {
    if (row.kind == RowKind::SectionHeader) {
        DrawText(row.title, fmtSection_,
                 D2D1::RectF(row.cardRect.left + 2.0f, row.cardRect.top + 2.0f, row.cardRect.right, row.cardRect.bottom),
                 TextPrimary(isDark, 0.92f));
        return;
    }

    const int rowIdx = rows_.empty() ? -1 : static_cast<int>(&row - rows_.data());
    const bool isHovered = (hoveredRowIndex_ == rowIdx);
    const bool isPressed = (pressedRowIndex_ == rowIdx);
    const bool interactive = (row.kind == RowKind::Toggle || row.kind == RowKind::Dropdown ||
                              row.kind == RowKind::Buttons || row.kind == RowKind::Hotkey ||
                              row.kind == RowKind::Slider || row.kind == RowKind::Swatches);
    const bool isDisabledRow = !row.enabled;
    const float cy = (row.cardRect.top + row.cardRect.bottom) * 0.5f;

    FillRound(row.cardRect, 6.0f, CardFill(isDark));
    if (interactive && row.enabled && (isHovered || isPressed)) {
        FillRound(row.cardRect, 6.0f, isDark
            ? D2D1::ColorF(1, 1, 1, isPressed ? 0.02f : 0.035f)
            : D2D1::ColorF(0, 0, 0, 0.02f));
    }
    StrokeRound(row.cardRect, 6.0f, StrokeColor(isDark), 1.0f);

    if (focusedRowIndex_ == rowIdx && interactive) {
        StrokeRound(row.cardRect, 6.0f, AccentColor(0.85f), 1.5f);
    }

    const float textCy = row.stacked ? (row.cardRect.top + 30.0f) : cy;
    const D2D1_RECT_F iconR = D2D1::RectF(row.cardRect.left + 16.0f, textCy - 10.0f, row.cardRect.left + 36.0f, textCy + 10.0f);
    if (row.icon != IconKind::None) {
        DrawItemIcon(row.icon, iconR, isDark, !isDisabledRow);
    }

    float textLeft = (row.icon != IconKind::None) ? (row.cardRect.left + 52.0f) : (row.cardRect.left + 18.0f);
    float textRight = row.cardRect.right - 18.0f;
    if (!row.stacked && row.ctrl1Rect.right > row.ctrl1Rect.left) {
        textRight = std::max(textLeft, row.ctrl1Rect.left - 12.0f);
    }

    const bool hasDesc = !row.desc.empty();
    const D2D1_COLOR_F titleCol = TextPrimary(isDark, isDisabledRow ? 0.48f : 0.96f);
    if (hasDesc) {
        DrawText(row.title, fmtCardTitle_,
                 D2D1::RectF(textLeft, textCy - 20.0f, textRight, textCy), titleCol);
        D2D1_COLOR_F descCol = TextSecondary(isDark);
        if (row.id == ItemId::Hotkey && !hotkeyStatusText_.empty()) {
            if (hotkeyError_) {
                descCol = isDark ? RgbColor(0xFF, 0x7A, 0x70) : RgbColor(0xC4, 0x2B, 0x1C);
            } else if (!recordingHotkey_) {
                descCol = isDark ? RgbColor(0x6C, 0xCB, 0x5F) : RgbColor(0x0F, 0x7B, 0x0F);
            }
        }
        if (isDisabledRow) descCol.a *= 0.65f;
        DrawText(row.desc, fmtCardDesc_,
                 D2D1::RectF(textLeft, textCy + 1.0f, textRight, textCy + 20.0f), descCol);
    } else {
        const float titleTop = row.stacked ? (row.cardRect.top + 8.0f) : row.cardRect.top;
        const float titleBot = row.stacked ? (row.cardRect.top + 52.0f) : row.cardRect.bottom;
        DrawText(row.title, fmtCardTitle_,
                 D2D1::RectF(textLeft, titleTop, textRight, titleBot), titleCol);
    }

    switch (row.kind) {
        case RowKind::Toggle:
            DrawToggleControl(row.ctrl1Rect, GetToggleVisualProgress(row.id, row.toggleOn, row.boxId),
                              isDark, isHovered, isPressed, row.enabled);
            break;

        case RowKind::Dropdown: {
            const bool open = dropdownOpen_ && dropdownItemId_ == row.id;
            DrawDropdownControl(row.ctrl1Rect, row.valueText, isDark, isHovered, open, row.enabled);
            break;
        }

        case RowKind::Slider:
            DrawSliderControl(row, isDark);
            break;

        case RowKind::Swatches:
            DrawSwatchesControl(row, isDark);
            break;

        case RowKind::Buttons: {
            const int pSlot = (pressedRowIndex_ == rowIdx) ? pressedSlot_ : 0;
            const int hSlot = (hoveredRowIndex_ == rowIdx) ? hoveredSlot_ : 0;
            if (!row.btn1Text.empty()) {
                DrawButtonControl(row.ctrl1Rect, row.btn1Text, row.btn1Accent, isDark,
                                  hSlot == 1, pSlot == 1, row.enabled);
            }
            if (!row.btn2Text.empty()) {
                DrawButtonControl(row.ctrl2Rect, row.btn2Text, false, isDark,
                                  hSlot == 2, pSlot == 2, row.enabled);
            }
            if (!row.btn3Text.empty()) {
                DrawButtonControl(row.ctrl3Rect, row.btn3Text, false, isDark,
                                  hSlot == 3, pSlot == 3, row.enabled);
            }
            break;
        }

        case RowKind::Hotkey: {
            const D2D1_RECT_F r = row.ctrl1Rect;
            const bool hov = (hoveredRowIndex_ == rowIdx && hoveredSlot_ == 1);
            const bool press = (pressedRowIndex_ == rowIdx && pressedSlot_ == 1);
            if (recordingHotkey_) {
                FillRound(r, 4.0f, AccentColor(0.18f));
                StrokeRound(r, 4.0f, AccentColor(0.95f), 1.5f);
            } else {
                FillRound(r, 4.0f, ControlFill(isDark, press ? 2 : (hov ? 1 : 0)));
                StrokeRound(r, 4.0f, hov ? AccentColor(0.6f) : StrokeColor(isDark, 1.4f), 1.0f);
            }
            DrawText(row.btn1Text, fmtButton_, r, recordingHotkey_ ? AccentColor(1.0f, 0.2f) : TextPrimary(isDark));

            if (row.ctrl2Rect.right > row.ctrl2Rect.left) {
                DrawButtonControl(row.ctrl2Rect, row.btn2Text, false, isDark,
                                  (hoveredRowIndex_ == rowIdx && hoveredSlot_ == 2),
                                  (pressedRowIndex_ == rowIdx && pressedSlot_ == 2),
                                  settings_.hotkey.vk != 0);
            }
            break;
        }

        case RowKind::Metric:
            DrawText(row.valueText, fmtMetric_, row.ctrl1Rect, AccentColor());
            break;

        default:
            break;
    }
}

// ============================================================================
// Controls
// ============================================================================

void SettingsWindow::DrawToggleControl(const D2D1_RECT_F& r, float progress, bool isDark, bool hovered, bool pressed, bool enabled) {
    const float h = r.bottom - r.top;
    const float rad = h * 0.5f;
    const D2D1_COLOR_F offTrack = isDark ? D2D1::ColorF(1, 1, 1, 0.05f) : D2D1::ColorF(0, 0, 0, 0.05f);
    const D2D1_COLOR_F onTrack = AccentColor(1.0f, isDark ? 0.06f : 0.0f);
    D2D1_COLOR_F trackCol = LerpColor(offTrack, onTrack, progress);

    if (hovered && enabled && progress < 0.99f) {
        trackCol = LerpColor(trackCol, AccentColor(1.0f), 0.18f);
    }
    if (!enabled) trackCol.a *= 0.45f;

    FillRound(r, rad, trackCol);
    if (progress < 0.98f) {
        const float strokeA = (isDark ? 0.42f : 0.38f) * (1.0f - progress) * (enabled ? 1.0f : 0.4f);
        const D2D1_COLOR_F sc = isDark ? D2D1::ColorF(1, 1, 1, strokeA) : D2D1::ColorF(0, 0, 0, strokeA);
        StrokeRound(r, rad, sc, 1.0f);
    }

    float knobR = hovered && enabled ? 6.5f : 6.0f;
    if (pressed && enabled) knobR = 5.6f;
    const float leftCx = r.left + h * 0.5f;
    const float rightCx = r.right - h * 0.5f;
    const float cx = leftCx + (rightCx - leftCx) * std::clamp(progress, 0.0f, 1.0f);
    const float cy = (r.top + r.bottom) * 0.5f;

    const D2D1_COLOR_F offKnob = isDark ? D2D1::ColorF(1, 1, 1, 0.88f) : D2D1::ColorF(0, 0, 0, 0.62f);
    const float onLum = 0.2126f * onTrack.r + 0.7152f * onTrack.g + 0.0722f * onTrack.b;
    const D2D1_COLOR_F onKnob = onLum > 0.60f ? RgbColor(0x18, 0x18, 0x1C, 1.0f) : RgbColor(0xFF, 0xFF, 0xFF, 1.0f);
    D2D1_COLOR_F knobCol = LerpColor(offKnob, onKnob, progress);
    if (!enabled) knobCol.a *= 0.5f;

    brush_->SetColor(knobCol);
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), knobR, knobR), brush_);
}

void SettingsWindow::DrawDropdownControl(const D2D1_RECT_F& r, const std::wstring& text, bool isDark, bool hovered, bool open, bool enabled) {
    const int state = !enabled ? 0 : (hovered || open ? 1 : 0);
    FillRound(r, 4.0f, ControlFill(isDark, state));
    StrokeRound(r, 4.0f, open ? AccentColor(0.85f) : StrokeColor(isDark, 1.3f), 1.0f);

    DrawText(text, fmtControl_, D2D1::RectF(r.left + 12.0f, r.top, r.right - 28.0f, r.bottom),
             enabled ? TextPrimary(isDark) : TextSecondary(isDark));

    const float cx = r.right - 15.0f;
    const float cy = (r.top + r.bottom) * 0.5f;
    brush_->SetColor(enabled ? TextPrimary(isDark, 0.75f) : TextSecondary(isDark));
    const float dir = open ? -1.0f : 1.0f;
    rt_->DrawLine(D2D1::Point2F(cx - 4.0f, cy - 2.0f * dir), D2D1::Point2F(cx, cy + 2.0f * dir), brush_, 1.3f);
    rt_->DrawLine(D2D1::Point2F(cx, cy + 2.0f * dir), D2D1::Point2F(cx + 4.0f, cy - 2.0f * dir), brush_, 1.3f);
}

void SettingsWindow::DrawButtonControl(const D2D1_RECT_F& r, const std::wstring& text, bool accent, bool isDark, bool hovered, bool pressed, bool enabled) {
    if (r.right <= r.left) return;
    D2D1_COLOR_F textCol;
    if (accent) {
        const float light = isDark ? 0.04f : 0.0f;
        float factor = pressed ? 0.84f : (hovered ? 1.10f : 1.0f);
        D2D1_COLOR_F bg = AccentColor(1.0f, light);
        bg.r = std::clamp(bg.r * factor, 0.0f, 1.0f);
        bg.g = std::clamp(bg.g * factor, 0.0f, 1.0f);
        bg.b = std::clamp(bg.b * factor, 0.0f, 1.0f);
        if (!enabled) bg.a = 0.4f;
        FillRound(r, 4.0f, bg);

        const float lum = 0.2126f * bg.r + 0.7152f * bg.g + 0.0722f * bg.b;
        textCol = lum > 0.58f ? RgbColor(0x1B, 0x1B, 0x1E) : RgbColor(0xFF, 0xFF, 0xFF);
        if (!enabled) textCol.a = 0.6f;
    } else {
        const int state = enabled ? (pressed ? 2 : (hovered ? 1 : 0)) : 0;
        FillRound(r, 4.0f, ControlFill(isDark, state));
        StrokeRound(r, 4.0f, StrokeColor(isDark, 1.2f), 1.0f);
        textCol = enabled ? TextPrimary(isDark) : TextSecondary(isDark);
    }
    DrawText(text, fmtButton_, r, textCol);
}

void SettingsWindow::DrawSliderControl(const RowModel& row, bool isDark) {
    const D2D1_RECT_F t = row.trackRect;
    const float cy = (t.top + t.bottom) * 0.5f;
    const float tRatio = std::clamp(static_cast<float>(row.sliderValue - row.sliderMin) /
                                    std::max(1, row.sliderMax - row.sliderMin), 0.0f, 1.0f);
    FillRound(t, 2.0f, isDark ? D2D1::ColorF(1, 1, 1, 0.24f) : D2D1::ColorF(0, 0, 0, 0.20f));
    const float fillW = (t.right - t.left) * tRatio;
    if (fillW > 0.5f) {
        FillRound(D2D1::RectF(t.left, t.top, t.left + fillW, t.bottom), 2.0f, AccentColor());
    }

    const bool active = draggingSlider_ && draggingSliderId_ == row.id;
    const bool hov = (active || (hoveredRowIndex_ >= 0 && hoveredRowIndex_ < static_cast<int>(rows_.size()) &&
                                 rows_[static_cast<size_t>(hoveredRowIndex_)].id == row.id && hoveredSlot_ == 4));
    const float cx = t.left + (t.right - t.left) * tRatio;

    brush_->SetColor(RgbColor(0xFF, 0xFF, 0xFF));
    const float outerR = active ? 10.5f : (hov ? 10.0f : 9.5f);
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), outerR, outerR), brush_);
    if (!isDark) {
        brush_->SetColor(D2D1::ColorF(0, 0, 0, 0.18f));
        rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), outerR, outerR), brush_, 1.0f);
    }
    brush_->SetColor(AccentColor());
    const float innerR = active ? 6.0f : (hov ? 5.8f : 5.0f);
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), innerR, innerR), brush_);

    // Generous gap between 100% thumb and value readout
    const float valLeft = t.right + 18.0f;
    const float valRight = row.cardRect.right - 16.0f;
    DrawText(row.valueText, fmtBadge_, D2D1::RectF(valLeft, cy - 14.0f, valRight, cy + 14.0f), TextPrimary(isDark));
}

void SettingsWindow::DrawSwatchesControl(const RowModel& row, bool isDark) {
    const int rowIdx = static_cast<int>(&row - rows_.data());

    for (int s = 0; s < 6; ++s) {
        const D2D1_RECT_F sr = row.swatchRects[s];
        const float cx = (sr.left + sr.right) * 0.5f;
        const float cy = (sr.top + sr.bottom) * 0.5f;
        const bool selected = (settings_.accentColorMode == AccentColorMode::Custom &&
                               (settings_.customAccentColor & 0xFFFFFFu) == kSwatchColors[s]);
        const bool hov = (hoveredRowIndex_ == rowIdx && hoveredSubIndex_ == s);

        if (selected || hov) {
            StrokeRound(sr, 12.0f, selected ? AccentColor() : TextSecondary(isDark), selected ? 2.0f : 1.2f);
        } else {
            FillRound(sr, 12.0f, ControlFill(isDark, 0));
        }

        brush_->SetColor(MakeAccentColor(kSwatchColors[s], 1.0f, 0.0f));
        rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 7.0f, 7.0f), brush_);
        if (selected) {
            brush_->SetColor(RgbColor(0xFF, 0xFF, 0xFF));
            rt_->DrawLine(D2D1::Point2F(cx - 2.8f, cy), D2D1::Point2F(cx - 0.7f, cy + 2.0f), brush_, 1.5f);
            rt_->DrawLine(D2D1::Point2F(cx - 0.7f, cy + 2.0f), D2D1::Point2F(cx + 3.0f, cy - 2.0f), brush_, 1.5f);
        }
    }

    // Rounded-clipped rainbow hue bar
    const D2D1_RECT_F h = row.trackRect;
    if (rt_ && h.right > h.left) {
        ID2D1GradientStopCollection* stops = nullptr;
        const D2D1_COLOR_F cols[7] = {
            RgbColor(255, 0, 0), RgbColor(255, 255, 0), RgbColor(0, 255, 0),
            RgbColor(0, 255, 255), RgbColor(0, 0, 255), RgbColor(255, 0, 255), RgbColor(255, 0, 0)
        };
        D2D1_GRADIENT_STOP gs[7]{};
        for (int i = 0; i < 7; ++i) {
            gs[i].position = static_cast<float>(i) / 6.0f;
            gs[i].color = cols[i];
        }
        if (SUCCEEDED(rt_->CreateGradientStopCollection(gs, 7, &stops)) && stops) {
            D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES gp{};
            gp.startPoint = D2D1::Point2F(h.left, h.top);
            gp.endPoint = D2D1::Point2F(h.right, h.top);
            D2D1_BRUSH_PROPERTIES bp{};
            bp.opacity = 1.0f;
            bp.transform._11 = 1.0f; bp.transform._12 = 0.0f;
            bp.transform._21 = 0.0f; bp.transform._22 = 1.0f;
            bp.transform._31 = 0.0f; bp.transform._32 = 0.0f;
            ID2D1LinearGradientBrush* lb = nullptr;
            if (SUCCEEDED(rt_->CreateLinearGradientBrush(gp, bp, stops, &lb)) && lb) {
                rt_->FillRoundedRectangle(D2D1::RoundedRect(h, 4.0f, 4.0f), lb);
                lb->Release();
            }
            stops->Release();
        }
        StrokeRound(h, 4.0f, StrokeColor(isDark, 2.2f), 1.0f);

        const float hue = std::clamp(customHue_, 0.0f, 360.0f);
        const float hx = h.left + (h.right - h.left) * (hue / 360.0f);
        const float hy = (h.top + h.bottom) * 0.5f;
        brush_->SetColor(RgbColor(0xFF, 0xFF, 0xFF));
        rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(hx, hy), 7.5f, 8.5f), brush_);
        brush_->SetColor(RgbColor(0x20, 0x20, 0x24));
        rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(hx, hy), 7.5f, 8.5f), brush_, 1.4f);
    }
}

// ============================================================================
// Flyout & Reset Confirm Modal Dialog
// ============================================================================

void SettingsWindow::DrawDropdownFlyout(bool isDark) {
    FillRound(D2D1::RectF(dropdownPopupRect_.left - 4.0f, dropdownPopupRect_.top - 2.0f,
                          dropdownPopupRect_.right + 4.0f, dropdownPopupRect_.bottom + 8.0f),
              10.0f, D2D1::ColorF(0, 0, 0, isDark ? 0.22f : 0.09f));
    FillRound(D2D1::RectF(dropdownPopupRect_.left - 8.0f, dropdownPopupRect_.top - 5.0f,
                          dropdownPopupRect_.right + 8.0f, dropdownPopupRect_.bottom + 14.0f),
              14.0f, D2D1::ColorF(0, 0, 0, isDark ? 0.12f : 0.05f));

    FillRound(dropdownPopupRect_, 8.0f, isDark ? RgbColor(0x2C, 0x2C, 0x32) : RgbColor(0xFA, 0xFA, 0xFC));
    StrokeRound(dropdownPopupRect_, 8.0f, isDark ? D2D1::ColorF(1, 1, 1, 0.12f) : D2D1::ColorF(0, 0, 0, 0.09f), 1.0f);

    int selectedIdx = -1;
    for (size_t i = 0; i < rows_.size(); ++i) {
        if (rows_[i].id == dropdownItemId_ && rows_[i].kind == RowKind::Dropdown) {
            selectedIdx = rows_[i].selectedIndex;
            break;
        }
    }

    const int n = static_cast<int>(dropdownOptions_.size());
    for (int i = 0; i < n; ++i) {
        const float slotTop = dropdownPopupRect_.top + 5.0f + static_cast<float>(i) * 34.0f;
        const D2D1_RECT_F itemR = D2D1::RectF(dropdownPopupRect_.left + 4.0f, slotTop + 1.0f,
                                             dropdownPopupRect_.right - 4.0f, slotTop + 33.0f);
        const bool isSel = (i == selectedIdx);
        const bool isHov = (i == dropdownHoverIndex_ || (dropdownHoverIndex_ < 0 && i == dropdownHighlight_));
        if (isHov) {
            FillRound(itemR, 4.0f, isDark ? D2D1::ColorF(1, 1, 1, 0.08f) : D2D1::ColorF(0, 0, 0, 0.05f));
        } else if (isSel) {
            FillRound(itemR, 4.0f, isDark ? D2D1::ColorF(1, 1, 1, 0.04f) : D2D1::ColorF(0, 0, 0, 0.025f));
        }

        if (isSel) {
            const float cy = (itemR.top + itemR.bottom) * 0.5f;
            FillRound(D2D1::RectF(itemR.left + 4.0f, cy - 8.0f, itemR.left + 7.0f, cy + 8.0f), 1.5f, AccentColor());
        }

        DrawText(dropdownOptions_[static_cast<size_t>(i)], fmtControl_,
                 D2D1::RectF(itemR.left + 16.0f, itemR.top, itemR.right - 10.0f, itemR.bottom), TextPrimary(isDark));
    }
}

void SettingsWindow::DrawModalDialog(bool isDark) {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const float clientW = ToDip(rc.right - rc.left);
    const float clientH = ToDip(rc.bottom - rc.top);

    brush_->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.44f));
    rt_->FillRectangle(D2D1::RectF(0, 0, clientW, clientH), brush_);

    FillRound(dialogRect_, 10.0f, isDark ? RgbColor(0x2C, 0x2C, 0x32) : RgbColor(0xFA, 0xFA, 0xFC));
    StrokeRound(dialogRect_, 10.0f, isDark ? D2D1::ColorF(1, 1, 1, 0.12f) : D2D1::ColorF(0, 0, 0, 0.08f), 1.0f);

    DrawText(L"恢复默认设置", fmtHeroTitle_,
             D2D1::RectF(dialogRect_.left + 24.0f, dialogRect_.top + 18.0f,
                         dialogRect_.right - 24.0f, dialogRect_.top + 50.0f),
             TextPrimary(isDark));

    const std::wstring body =
        L"确定将以下设置恢复为默认值吗？\n"
        L"• 外观与材质：主题、材质、不透明度、圆角、边框、强调色、标题栏按钮\n"
        L"• 交互与窗口：层级模式、动态层级、双击桌面、动画、窗口吸附、托盘图标\n"
        L"• 性能与文件：性能模式、缩略图、扩展名、单击打开、文件间隔、拖入动作\n\n"
        L"不会更改全局快捷键、开机自启（含静默启动）和收纳根目录，也不会删除任何文件。";
    DrawText(body, fmtCardDescWrap_,
             D2D1::RectF(dialogRect_.left + 24.0f, dialogRect_.top + 56.0f,
                         dialogRect_.right - 24.0f, dialogRect_.bottom - 58.0f),
             isDark ? D2D1::ColorF(1, 1, 1, 0.86f) : D2D1::ColorF(0, 0, 0, 0.84f));

    DrawButtonControl(dialogBtnPrimary_, L"恢复默认", true, isDark,
                      dialogHoverPrimary_, dialogPressedBtn_ == 1, true);
    DrawButtonControl(dialogBtnSecondary_, L"取消", false, isDark,
                      dialogHoverSecondary_, dialogPressedBtn_ == 2, true);
    if (dialogFocusedBtn_ == 1) {
        StrokeRound(dialogBtnPrimary_, 4.0f, TextPrimary(isDark, 0.88f), 1.8f);
    } else if (dialogFocusedBtn_ == 2) {
        StrokeRound(dialogBtnSecondary_, 4.0f, AccentColor(0.90f), 1.8f);
    }
}

// ============================================================================
// Crisp Semantic Vector Icons
// ============================================================================

void SettingsWindow::DrawNavIcon(int navIndex, const D2D1_RECT_F& r, bool /*selected*/) {
    if (!rt_ || !brush_) return;
    const float s = (r.right - r.left) / 20.0f;
    const float ox = r.left;
    const float oy = r.top;

    auto gradBrush = [&](int gi) -> ID2D1Brush* {
        if (gi < 0 || gi >= 4 || !navGrad_[gi]) return brush_;
        navGrad_[gi]->SetStartPoint(D2D1::Point2F(r.left, r.top));
        navGrad_[gi]->SetEndPoint(D2D1::Point2F(r.right, r.bottom));
        return navGrad_[gi];
    };

    switch (navIndex) {
        case 0: {
            // General: clean two-track Win11 settings sliders icon (sky blue gradient)
            ID2D1Brush* gb = gradBrush(0);
            if (gb == brush_) brush_->SetColor(RgbColor(0x02, 0x84, 0xC7));
            rt_->FillRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(ox + 2.5f * s, oy + 5.6f * s, ox + 17.5f * s, oy + 7.6f * s), 1.0f * s, 1.0f * s), gb);
            rt_->FillRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(ox + 2.5f * s, oy + 12.4f * s, ox + 17.5f * s, oy + 14.4f * s), 1.0f * s, 1.0f * s), gb);
            // Knobs with subtle crisp outline
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 7.2f * s, oy + 6.6f * s), 2.8f * s, 2.8f * s), gb);
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 12.8f * s, oy + 13.4f * s), 2.8f * s, 2.8f * s), gb);
            brush_->SetColor(RgbColor(0xFF, 0xFF, 0xFF, 0.90f));
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 7.2f * s, oy + 6.6f * s), 1.15f * s, 1.15f * s), brush_);
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 12.8f * s, oy + 13.4f * s), 1.15f * s, 1.15f * s), brush_);
            break;
        }

        case 1: {
            // Appearance: artist palette (warm coral-amber gradient)
            ID2D1Brush* gb = gradBrush(1);
            if (gb == brush_) brush_->SetColor(RgbColor(0xFF, 0x7A, 0x45));
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 10.0f * s, oy + 10.0f * s), 7.8f * s, 7.2f * s), gb);
            // Paint dots
            brush_->SetColor(RgbColor(0xFF, 0xF3, 0xB0));
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 6.8f * s, oy + 7.4f * s), 1.55f * s, 1.55f * s), brush_);
            brush_->SetColor(RgbColor(0x38, 0xBD, 0xF8));
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 11.2f * s, oy + 6.2f * s), 1.55f * s, 1.55f * s), brush_);
            brush_->SetColor(RgbColor(0x4A, 0xDE, 0x80));
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 14.3f * s, oy + 9.2f * s), 1.55f * s, 1.55f * s), brush_);
            brush_->SetColor(RgbColor(0xC0, 0x84, 0xFC));
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 6.4f * s, oy + 12.0f * s), 1.45f * s, 1.45f * s), brush_);
            // Thumb cutout hint
            brush_->SetColor(isDark_ ? RgbColor(0x1C, 0x1C, 0x22, 0.85f) : RgbColor(0xF6, 0xF7, 0xFA, 0.92f));
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 12.4f * s, oy + 13.6f * s), 2.1f * s, 1.8f * s), brush_);
            break;
        }

        case 2: {
            // Interaction: keyboard body + cyan-indigo motion lightning badge
            ID2D1Brush* gb = gradBrush(2);
            if (gb == brush_) brush_->SetColor(RgbColor(0x4F, 0x46, 0xE5));
            rt_->FillRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(ox + 2.0f * s, oy + 5.2f * s, ox + 18.0f * s, oy + 15.8f * s), 2.4f * s, 2.4f * s), gb);
            // Keycap dots
            brush_->SetColor(RgbColor(0xFF, 0xFF, 0xFF, 0.92f));
            for (int k = 0; k < 4; ++k) {
                const float kx = ox + (4.5f + static_cast<float>(k) * 3.1f) * s;
                rt_->FillRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(kx, oy + 7.6f * s, kx + 2.0f * s, oy + 9.4f * s), 0.5f * s, 0.5f * s), brush_);
            }
            rt_->FillRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(ox + 5.4f * s, oy + 11.4f * s, ox + 14.6f * s, oy + 13.2f * s), 0.7f * s, 0.7f * s), brush_);
            // Lightning spark badge at top-right
            const D2D1_POINT_2F bolt[6] = {
                D2D1::Point2F(ox + 14.6f * s, oy + 1.4f * s),
                D2D1::Point2F(ox + 11.8f * s, oy + 5.8f * s),
                D2D1::Point2F(ox + 13.8f * s, oy + 5.8f * s),
                D2D1::Point2F(ox + 12.6f * s, oy + 9.4f * s),
                D2D1::Point2F(ox + 16.6f * s, oy + 4.8f * s),
                D2D1::Point2F(ox + 14.4f * s, oy + 4.8f * s)
            };
            brush_->SetColor(RgbColor(0xFF, 0xD4, 0x3B));
            FillPoly(rt_, brush_, bolt, 6);
            break;
        }

        case 3:
        default: {
            // Files: sleek folder with tab (golden-blue)
            const D2D1_POINT_2F tab[5] = {
                D2D1::Point2F(ox + 2.0f * s, oy + 4.2f * s),
                D2D1::Point2F(ox + 8.0f * s, oy + 4.2f * s),
                D2D1::Point2F(ox + 9.8f * s, oy + 6.4f * s),
                D2D1::Point2F(ox + 18.0f * s, oy + 6.4f * s),
                D2D1::Point2F(ox + 18.0f * s, oy + 15.8f * s)
            };
            brush_->SetColor(RgbColor(0xE8, 0xA8, 0x20));
            FillPoly(rt_, brush_, tab, 5);
            brush_->SetColor(RgbColor(0xE8, 0xA8, 0x20));
            rt_->FillRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(ox + 2.0f * s, oy + 4.2f * s, ox + 9.2f * s, oy + 10.0f * s), 1.6f * s, 1.6f * s), brush_);
            // Front flap with golden-blue accent gradient
            ID2D1Brush* gb = gradBrush(3);
            if (gb == brush_) brush_->SetColor(RgbColor(0x3B, 0x82, 0xF6));
            rt_->FillRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(ox + 2.0f * s, oy + 7.2f * s, ox + 18.0f * s, oy + 16.4f * s), 2.0f * s, 2.0f * s), gb);
            brush_->SetColor(RgbColor(0xFF, 0xFF, 0xFF, 0.30f));
            rt_->FillRectangle(D2D1::RectF(ox + 4.0f * s, oy + 9.2f * s, ox + 16.0f * s, oy + 10.2f * s), brush_);
            break;
        }
    }
}

void SettingsWindow::DrawItemIcon(IconKind kind, const D2D1_RECT_F& r, bool isDark, bool enabled) {
    if (!rt_ || !brush_) return;
    const float s = (r.right - r.left) / 20.0f;
    const float ox = r.left;
    const float oy = r.top;
    const D2D1_COLOR_F col = enabled ? TextPrimary(isDark, 0.80f) : TextSecondary(isDark);
    brush_->SetColor(col);
    const float lw = 1.35f * s;

    auto L = [&](float x1, float y1, float x2, float y2) {
        rt_->DrawLine(D2D1::Point2F(ox + x1 * s, oy + y1 * s), D2D1::Point2F(ox + x2 * s, oy + y2 * s), brush_, lw);
    };
    auto RR = [&](float x1, float y1, float x2, float y2, float rad = 2.0f) {
        rt_->DrawRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(ox + x1 * s, oy + y1 * s, ox + x2 * s, oy + y2 * s), rad * s, rad * s), brush_, lw);
    };
    auto FR = [&](float x1, float y1, float x2, float y2, float rad = 1.0f) {
        rt_->FillRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(ox + x1 * s, oy + y1 * s, ox + x2 * s, oy + y2 * s), rad * s, rad * s), brush_);
    };

    switch (kind) {
        case IconKind::Flag:
            L(4, 3, 4, 17);
            L(4, 3.5f, 15.5f, 3.5f); L(15.5f, 3.5f, 13, 6.5f); L(13, 6.5f, 15.5f, 9.5f); L(4, 9.5f, 15.5f, 9.5f);
            break;
        case IconKind::Moon:
            DrawCrescentMoon(rt_, brush_, ox + 10.0f * s, oy + 10.0f * s, 6.6f * s, lw);
            break;
        case IconKind::Tray:
            RR(2.5f, 10.5f, 17.5f, 16.5f, 1.8f);
            L(10, 3.5f, 10, 10.5f);
            L(7, 7.8f, 10, 10.8f); L(13, 7.8f, 10, 10.8f);
            FR(5.0f, 13.0f, 7.0f, 14.2f, 0.5f);
            FR(9.0f, 13.0f, 11.0f, 14.2f, 0.5f);
            FR(13.0f, 13.0f, 15.0f, 14.2f, 0.5f);
            break;
        case IconKind::Palette:
            // Painter's palette with 4 perimeter paint dots and thumb notch (no smiley face)
            rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 10.0f * s, oy + 10.0f * s), 7.4f * s, 6.8f * s), brush_, lw);
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 6.4f * s, oy + 8.6f * s), 1.05f * s, 1.05f * s), brush_);
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 8.8f * s, oy + 6.1f * s), 1.05f * s, 1.05f * s), brush_);
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 12.6f * s, oy + 6.5f * s), 1.05f * s, 1.05f * s), brush_);
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 14.6f * s, oy + 9.4f * s), 1.05f * s, 1.05f * s), brush_);
            rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 11.4f * s, oy + 13.4f * s), 1.7f * s, 1.5f * s), brush_, lw * 0.9f);
            break;
        case IconKind::Layers:
        case IconKind::GridLayer:
            L(10, 3, 17, 6.5f); L(17, 6.5f, 10, 10); L(10, 10, 3, 6.5f); L(3, 6.5f, 10, 3);
            L(3, 10.5f, 10, 14); L(10, 14, 17, 10.5f);
            L(3, 14, 10, 17.5f); L(10, 17.5f, 17, 14);
            break;
        case IconKind::Droplet:
            DrawTeardrop(rt_, brush_, ox + 10.0f * s, oy + 2.8f * s, 10.8f * s, 14.2f * s, lw);
            break;
        case IconKind::Corner:
            // Clean rounded-corner box with top-left highlight arc
            RR(3.5f, 3.5f, 16.5f, 16.5f, 4.2f);
            brush_->SetColor(enabled ? AccentColor(0.95f) : TextSecondary(isDark));
            rt_->DrawLine(D2D1::Point2F(ox + 3.5f * s, oy + 9.5f * s), D2D1::Point2F(ox + 3.5f * s, oy + 7.7f * s), brush_, lw * 1.4f);
            rt_->DrawLine(D2D1::Point2F(ox + 7.7f * s, oy + 3.5f * s), D2D1::Point2F(ox + 9.5f * s, oy + 3.5f * s), brush_, lw * 1.4f);
            brush_->SetColor(col);
            break;
        case IconKind::Border:
            RR(3.5f, 3.5f, 16.5f, 16.5f, 2.5f);
            L(6.5f, 10, 13.5f, 10);
            break;
        case IconKind::Keyboard:
            RR(2.5f, 5, 17.5f, 15, 2.0f);
            L(5, 8.5f, 6, 8.5f); L(8.5f, 8.5f, 9.5f, 8.5f); L(12, 8.5f, 13, 8.5f); L(15, 8.5f, 15.5f, 8.5f);
            L(6, 12, 14, 12);
            break;
        case IconKind::Sparkle:
            L(10, 2.5f, 11.8f, 8.2f); L(11.8f, 8.2f, 17.5f, 10); L(17.5f, 10, 11.8f, 11.8f);
            L(11.8f, 11.8f, 10, 17.5f); L(10, 17.5f, 8.2f, 11.8f); L(8.2f, 11.8f, 2.5f, 10);
            L(2.5f, 10, 8.2f, 8.2f); L(8.2f, 8.2f, 10, 2.5f);
            break;
        case IconKind::Direction:
            L(3, 10, 16, 10); L(11, 5, 16, 10); L(16, 10, 11, 15);
            break;
        case IconKind::Speed:
            rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 10 * s, oy + 11 * s), 7.5f * s, 7.5f * s), brush_, lw);
            L(10, 11, 14.5f, 6.5f);
            FR(8.8f, 10, 11.2f, 12.2f, 1.1f);
            break;
        case IconKind::Play:
            RR(2.5f, 3.5f, 17.5f, 16.5f, 3.0f);
            L(8, 7, 13, 10); L(13, 10, 8, 13); L(8, 13, 8, 7);
            break;
        case IconKind::Magnet:
            DrawMagnetIcon(rt_, brush_, ox, oy, s, lw);
            break;
        case IconKind::Folder:
            L(3, 5, 8, 5); L(8, 5, 9.5f, 7); L(9.5f, 7, 17, 7);
            RR(3, 7, 17, 15.5f, 1.8f);
            break;
        case IconKind::Plus:
            RR(3, 3, 17, 17, 3.0f);
            L(10, 6.5f, 10, 13.5f); L(6.5f, 10, 13.5f, 10);
            break;
        case IconKind::Image:
            RR(3, 3.5f, 17, 16.5f, 2.0f);
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ox + 7 * s, oy + 7.5f * s), 1.5f * s, 1.5f * s), brush_);
            L(4, 14, 8.5f, 10); L(8.5f, 10, 11, 12); L(11, 12, 13.5f, 9.5f); L(13.5f, 9.5f, 16.5f, 13);
            break;
        case IconKind::Tag:
            L(3, 10, 10, 3); L(10, 3, 16.5f, 3); L(16.5f, 3, 16.5f, 10);
            L(16.5f, 10, 10, 16.5f); L(10, 16.5f, 3, 10);
            break;
        case IconKind::CopyMove:
            RR(3, 3, 11, 11, 1.5f); RR(9, 9, 17, 17, 1.5f);
            break;
        case IconKind::Clean:
            L(4, 5, 16, 5); L(8, 5, 8, 3.5f); L(8, 3.5f, 12, 3.5f); L(12, 3.5f, 12, 5);
            L(5.5f, 5, 6.5f, 16.5f); L(14.5f, 5, 13.5f, 16.5f); L(6.5f, 16.5f, 13.5f, 16.5f);
            break;
        case IconKind::Memory:
            RR(4, 4, 16, 16, 2.0f); RR(7.5f, 7.5f, 12.5f, 12.5f, 1.0f);
            L(7, 4, 7, 2); L(13, 4, 13, 2); L(7, 16, 7, 18); L(13, 16, 13, 18);
            L(4, 7, 2, 7); L(4, 13, 2, 13); L(16, 7, 18, 7); L(16, 13, 18, 13);
            break;
        default:
            break;
    }
}

} // namespace dbl::ui
