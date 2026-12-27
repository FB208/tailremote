#include "PanelInternal.h"

namespace panel_ui {

ThemeState theme{};

int px(int n) { return MulDiv(n, theme.dpi * theme.textScale, 9600); }
float pxf(float n) { return n * float(theme.dpi * theme.textScale) / 9600.0f; }

D2D1_COLOR_F d2dColor(COLORREF c, float a) {
    return D2D1::ColorF(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, a);
}

ComPtr<ID2D1SolidColorBrush> makeBrush(COLORREF c, float a) {
    ComPtr<ID2D1SolidColorBrush> br;
    theme.drawingTarget()->CreateSolidColorBrush(d2dColor(c, a), &br);
    return br;
}

void applyTextRenderingParams() {
    if (!theme.drawingTarget() || !theme.dwFactory)
        return;
    // Use NATURAL at standard DPI (<150%) and NATURAL_SYMMETRIC at HiDPI (>=150%).
    const DWRITE_RENDERING_MODE mode =
        theme.dpi >= 144 ? DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC : DWRITE_RENDERING_MODE_NATURAL;
    theme.drawingTarget()->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    ComPtr<IDWriteRenderingParams> baseParams, customParams;
    if (SUCCEEDED(theme.dwFactory->CreateRenderingParams(&baseParams)) && baseParams) {
        if (SUCCEEDED(theme.dwFactory->CreateCustomRenderingParams(
                baseParams->GetGamma(),
                0.0f,
                baseParams->GetClearTypeLevel(),
                baseParams->GetPixelGeometry(),
                mode,
                &customParams)) && customParams) {
            theme.drawingTarget()->SetTextRenderingParams(customParams.Get());
        }
    }
}

void ensureD2D() {
    if (!theme.d2dFactory)
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, theme.d2dFactory.GetAddressOf());
    if (!theme.dwFactory)
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown **>(theme.dwFactory.GetAddressOf()));
    if (!theme.d2dRT && theme.d2dFactory) {
        auto props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
        theme.d2dFactory->CreateDCRenderTarget(&props, &theme.d2dRT);
        if (theme.d2dRT) {
            theme.d2dRT->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            applyTextRenderingParams();
        }
    }
}

void fillRoundRect(float x, float y, float w, float h, float r, COLORREF fill, COLORREF edge,
                   float edgeAlpha, float stroke) {
    if (w <= 0 || h <= 0)
        return;
    D2D1_ROUNDED_RECT rr{D2D1::RectF(x, y, x + w, y + h), r, r};
    auto fbr = makeBrush(fill);
    theme.drawingTarget()->FillRoundedRectangle(rr, fbr.Get());
    if (stroke > 0.0f && edgeAlpha > 0.0f) {
        D2D1_ROUNDED_RECT er{D2D1::RectF(x + 0.5f, y + 0.5f, x + w - 0.5f, y + h - 0.5f), r, r};
        auto ebr = makeBrush(edge, edgeAlpha);
        theme.drawingTarget()->DrawRoundedRectangle(er, ebr.Get(), stroke);
    }
}

void fillGradientButton(float x, float y, float w, float h, float r, COLORREF topCol, COLORREF botCol,
                        float highlightAlpha) {
    if (w <= 0 || h <= 0)
        return;
    D2D1_GRADIENT_STOP stops[2] = {
        {0.0f, d2dColor(topCol)},
        {1.0f, d2dColor(botCol)},
    };
    ComPtr<ID2D1GradientStopCollection> coll;
    if (SUCCEEDED(theme.drawingTarget()->CreateGradientStopCollection(stops, 2, &coll))) {
        ComPtr<ID2D1LinearGradientBrush> grad;
        auto props = D2D1::LinearGradientBrushProperties(D2D1::Point2F(x, y), D2D1::Point2F(x, y + h));
        if (SUCCEEDED(theme.drawingTarget()->CreateLinearGradientBrush(props, coll.Get(), &grad))) {
            theme.drawingTarget()->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), grad.Get());
        }
    }
    if (!theme.highContrast && highlightAlpha > 0.0f) {
        D2D1_GRADIENT_STOP edgeStops[2] = {
            {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, highlightAlpha)},
            {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.04f)},
        };
        ComPtr<ID2D1GradientStopCollection> ecoll;
        if (SUCCEEDED(theme.drawingTarget()->CreateGradientStopCollection(edgeStops, 2, &ecoll))) {
            ComPtr<ID2D1LinearGradientBrush> egrad;
            auto props = D2D1::LinearGradientBrushProperties(D2D1::Point2F(x, y), D2D1::Point2F(x, y + h));
            if (SUCCEEDED(theme.drawingTarget()->CreateLinearGradientBrush(props, ecoll.Get(), &egrad))) {
                theme.drawingTarget()->DrawRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(x + 0.5f, y + 0.5f, x + w - 0.5f, y + h - 0.5f), r, r),
                    egrad.Get(), 1.0f);
            }
        }
    }
}

namespace {
ComPtr<ID2D1Bitmap> buildShadowBitmap(int cornerPx, int blurPx, COLORREF color, float opacity) {
    if (!theme.panelRT || blurPx < 1)
        return nullptr;
    const int pad = blurPx * 2 + 2;
    const int inner = cornerPx * 2 + 8;
    const int size = inner + pad * 2;
    std::vector<float> a(size * size, 0.0f), tmp(size * size, 0.0f);

    const float x0 = float(pad), y0 = float(pad), x1 = float(pad + inner), y1 = float(pad + inner);
    const float r = float(cornerPx);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            float pxC = float(x) + 0.5f, pyC = float(y) + 0.5f;
            float dx = std::max({x0 + r - pxC, 0.0f, pxC - (x1 - r)});
            float dy = std::max({y0 + r - pyC, 0.0f, pyC - (y1 - r)});
            float dist = std::sqrt(dx * dx + dy * dy) - r;
            if (dist <= -0.5f)
                a[y * size + x] = 1.0f;
            else if (dist < 0.5f)
                a[y * size + x] = 0.5f - dist;
        }
    }

    auto boxBlur = [&](int rad) {
        const float inv = 1.0f / float(rad * 2 + 1);
        for (int y = 0; y < size; ++y) {
            float sum = 0.0f;
            for (int i = -rad; i <= rad; ++i)
                sum += a[y * size + std::clamp(i, 0, size - 1)];
            for (int x = 0; x < size; ++x) {
                tmp[y * size + x] = sum * inv;
                int add = std::min(x + rad + 1, size - 1);
                int rem = std::max(x - rad, 0);
                sum += a[y * size + add] - a[y * size + rem];
            }
        }
        for (int x = 0; x < size; ++x) {
            float sum = 0.0f;
            for (int i = -rad; i <= rad; ++i)
                sum += tmp[std::clamp(i, 0, size - 1) * size + x];
            for (int y = 0; y < size; ++y) {
                a[y * size + x] = sum * inv;
                int add = std::min(y + rad + 1, size - 1);
                int rem = std::max(y - rad, 0);
                sum += tmp[add * size + x] - tmp[rem * size + x];
            }
        }
    };
    const int passRad = std::max(1, int(std::round(blurPx * 0.58f)));
    boxBlur(passRad);
    boxBlur(passRad);
    boxBlur(passRad);

    std::vector<uint8_t> pixels(size * size * 4);
    const float cr = GetRValue(color), cg = GetGValue(color), cb = GetBValue(color);
    for (int i = 0; i < size * size; ++i) {
        float alpha = std::clamp(a[i] * opacity, 0.0f, 1.0f);
        pixels[i * 4 + 0] = uint8_t(cb * alpha + 0.5f);
        pixels[i * 4 + 1] = uint8_t(cg * alpha + 0.5f);
        pixels[i * 4 + 2] = uint8_t(cr * alpha + 0.5f);
        pixels[i * 4 + 3] = uint8_t(alpha * 255.0f + 0.5f);
    }

    ComPtr<ID2D1Bitmap> bmp;
    auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    theme.panelRT->CreateBitmap(D2D1::SizeU(size, size), pixels.data(), size * 4, props, &bmp);
    return bmp;
}

const wchar_t *pickFontFamily() {
    static const std::wstring chosen = []() -> std::wstring {
        if (!theme.dwFactory)
            return L"Segoe UI";
        ComPtr<IDWriteFontCollection> coll;
        if (FAILED(theme.dwFactory->GetSystemFontCollection(&coll)))
            return L"Segoe UI";
        for (const wchar_t *candidate : {L"Inter", L"Segoe UI Variable Text", L"Segoe UI Variable", L"Segoe UI"}) {
            UINT32 idx = 0;
            BOOL exists = FALSE;
            if (SUCCEEDED(coll->FindFamilyName(candidate, &idx, &exists)) && exists)
                return candidate;
        }
        return L"Segoe UI";
    }();
    return chosen.c_str();
}
} // namespace

void ensureShadows() {
    if (theme.highContrast || !theme.panelRT)
        return;
    int key = theme.dpi * theme.textScale;
    if (theme.cardShadowBmp && theme.shadowDpi == key && theme.shadowDark == theme.darkMode)
        return;
    theme.shadowDpi = key;
    theme.shadowDark = theme.darkMode;
    theme.cardShadowBmp = buildShadowBitmap(px(14), std::max(4, px(7)), RGB(0, 0, 0), theme.darkMode ? 0.30f : 0.055f);
    theme.btnGlowBmp = buildShadowBitmap(px(9), std::max(3, px(5)), theme.accent, theme.darkMode ? 0.26f : 0.20f);
    theme.greenGlowBmp = buildShadowBitmap(px(9), std::max(3, px(5)), theme.good, theme.darkMode ? 0.28f : 0.20f);
    theme.compactGlowBmp = buildShadowBitmap(px(8), std::max(3, px(4)), theme.accent, theme.darkMode ? 0.24f : 0.18f);
}

void drawNineSliceShadow(ID2D1Bitmap *bmp, float x, float y, float w, float h, int cornerPx, int blurPx, float yOff) {
    if (!bmp || theme.highContrast)
        return;
    auto sz = bmp->GetSize();
    const float pad = float(blurPx * 2 + 2);
    const float b = pad + float(cornerPx) + 2.0f;
    const float dx0 = x - pad, dy0 = y - pad + yOff;
    const float dx3 = x + w + pad, dy3 = y + h + pad + yOff;
    const float dx1 = std::min(dx0 + b, (dx0 + dx3) * 0.5f);
    const float dx2 = std::max(dx3 - b, (dx0 + dx3) * 0.5f);
    const float dy1 = std::min(dy0 + b, (dy0 + dy3) * 0.5f);
    const float dy2 = std::max(dy3 - b, (dy0 + dy3) * 0.5f);
    const float sx[4] = {0.0f, b, sz.width - b, sz.width};
    const float sy[4] = {0.0f, b, sz.height - b, sz.height};
    const float dx[4] = {dx0, dx1, dx2, dx3};
    const float dy[4] = {dy0, dy1, dy2, dy3};
    for (int r = 0; r < 3; ++r) {
        if (dy[r + 1] <= dy[r])
            continue;
        for (int c = 0; c < 3; ++c) {
            if (dx[c + 1] <= dx[c])
                continue;
            theme.drawingTarget()->DrawBitmap(bmp, D2D1::RectF(dx[c], dy[r], dx[c + 1], dy[r + 1]), 1.0f,
                                    D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
                                    D2D1::RectF(sx[c], sy[r], sx[c + 1], sy[r + 1]));
        }
    }
}

void drawText(const std::wstring &text, IDWriteTextFormat *fmt, float x, float y, float w, float h,
              COLORREF color, DWRITE_TEXT_ALIGNMENT align, bool underline, bool wrap) {
    if (!fmt || text.empty() || w <= 0 || h <= 0)
        return;
    ComPtr<IDWriteTextLayout> layoutObj;
    if (FAILED(theme.dwFactory->CreateTextLayout(text.c_str(), UINT32(text.size()), fmt, w, h, &layoutObj)))
        return;
    layoutObj->SetTextAlignment(align);
    layoutObj->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    layoutObj->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    if (underline) {
        layoutObj->SetUnderline(TRUE, DWRITE_TEXT_RANGE{0, UINT32(text.size())});
    }
    if (!wrap) {
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        ComPtr<IDWriteInlineObject> ellipsis;
        theme.dwFactory->CreateEllipsisTrimmingSign(fmt, &ellipsis);
        layoutObj->SetTrimming(&trim, ellipsis.Get());
    }
    auto br = makeBrush(color);
    theme.drawingTarget()->DrawTextLayout(D2D1::Point2F(x, y), layoutObj.Get(), br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

float measureTextWidth(const std::wstring &text, IDWriteTextFormat *fmt) {
    if (!fmt || text.empty())
        return 0.0f;
    ComPtr<IDWriteTextLayout> layoutObj;
    if (FAILED(theme.dwFactory->CreateTextLayout(text.c_str(), UINT32(text.size()), fmt, 2000.0f, 100.0f, &layoutObj)))
        return 0.0f;
    layoutObj->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    DWRITE_TEXT_METRICS m{};
    layoutObj->GetMetrics(&m);
    return m.widthIncludingTrailingWhitespace;
}

float measureWrappedTextHeight(const std::wstring &text, IDWriteTextFormat *fmt, float maxWidth) {
    if (!fmt || text.empty() || maxWidth <= 0.0f)
        return 0.0f;
    ComPtr<IDWriteTextLayout> layoutObj;
    if (FAILED(theme.dwFactory->CreateTextLayout(text.c_str(), UINT32(text.size()), fmt, maxWidth, 1000.0f, &layoutObj)))
        return 0.0f;
    layoutObj->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    DWRITE_TEXT_METRICS m{};
    layoutObj->GetMetrics(&m);
    return m.height;
}

ComPtr<ID2D1StrokeStyle> roundStroke() {
    ComPtr<ID2D1StrokeStyle> style;
    D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    theme.d2dFactory->CreateStrokeStyle(props, nullptr, 0, &style);
    return style;
}

void drawBrandIcon(float x, float y, float w, float h) {
    fillGradientButton(x, y, w, h, pxf(7.0f), RGB(44, 114, 238), RGB(60, 132, 246), 0.16f);
    float cx = x + w * 0.5f, cy = y + h * 0.5f;
    auto br = makeBrush(theme.accentText);
    auto st = roundStroke();
    float sw = std::max(1.4f, pxf(1.55f));
    theme.drawingTarget()->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(cx - pxf(6.2f), cy - pxf(5.0f), cx + pxf(6.2f), cy + pxf(3.2f)),
                          pxf(1.6f), pxf(1.6f)),
        br.Get(), sw, st.Get());
    theme.drawingTarget()->DrawLine(D2D1::Point2F(cx, cy + pxf(3.4f)), D2D1::Point2F(cx, cy + pxf(5.7f)), br.Get(), sw, st.Get());
    theme.drawingTarget()->DrawLine(D2D1::Point2F(cx - pxf(3.4f), cy + pxf(5.7f)),
                          D2D1::Point2F(cx + pxf(3.4f), cy + pxf(5.7f)), br.Get(), sw, st.Get());
}

void drawLaptopTile(float x, float y, float w, float h, float radius, bool connectedTint, bool isDesktop) {
    float tileR = std::max(radius, w * 0.27f);
    COLORREF tileFill = connectedTint ? theme.goodPill : theme.tint;
    COLORREF glyphCol = connectedTint ? theme.good : theme.accent;
    fillRoundRect(x, y, w, h, tileR, tileFill, theme.ink, theme.highContrast ? 1.0f : 0.0f,
                  theme.highContrast ? 1.0f : 0.0f);
    float cx = x + w * 0.5f, cy = y + h * 0.5f;
    float s = w / 36.0f;
    auto strokeBr = makeBrush(glyphCol);
    auto screenFillBr = makeBrush(glyphCol, theme.darkMode ? 0.24f : 0.20f);
    auto st = roundStroke();
    float sw = std::max(1.45f, 1.65f * s);

    if (isDesktop) {
        // Desktop monitor: rounded screen + center stand neck + clean horizontal foot
        float scrL = cx - 7.4f * s;
        float scrR = cx + 7.4f * s;
        float scrT = cy - 5.9f * s;
        float scrB = cy + 2.9f * s;
        auto scrRR = D2D1::RoundedRect(D2D1::RectF(scrL, scrT, scrR, scrB), 1.8f * s, 1.8f * s);
        theme.drawingTarget()->FillRoundedRectangle(scrRR, screenFillBr.Get());
        theme.drawingTarget()->DrawRoundedRectangle(scrRR, strokeBr.Get(), sw, st.Get());
        theme.drawingTarget()->DrawLine(D2D1::Point2F(cx, scrB + 0.3f * s),
                                        D2D1::Point2F(cx, scrB + 3.1f * s), strokeBr.Get(), sw, st.Get());
        theme.drawingTarget()->DrawLine(D2D1::Point2F(cx - 4.4f * s, scrB + 3.2f * s),
                                        D2D1::Point2F(cx + 4.4f * s, scrB + 3.2f * s), strokeBr.Get(), sw, st.Get());
        return;
    }

    // Screen body (soft translucent accent fill + crisp rounded outline, resting flush on the base)
    float scrL = cx - 6.8f * s;
    float scrR = cx + 6.8f * s;
    float scrT = cy - 4.9f * s;
    float scrB = cy + 4.2f * s;
    auto scrRR = D2D1::RoundedRect(D2D1::RectF(scrL, scrT, scrR, scrB), 1.7f * s, 1.7f * s);
    theme.drawingTarget()->FillRoundedRectangle(scrRR, screenFillBr.Get());
    theme.drawingTarget()->DrawRoundedRectangle(scrRR, strokeBr.Get(), sw, st.Get());

    // Flush rounded laptop base bar (slightly wider & solid pill, matching SF Symbols laptopcomputer)
    float baseH = std::max(1.8f, 2.0f * s);
    float baseY = scrB - baseH * 0.35f;
    auto baseRR = D2D1::RoundedRect(D2D1::RectF(cx - 9.4f * s, baseY, cx + 9.4f * s, baseY + baseH),
                                    baseH * 0.5f, baseH * 0.5f);
    theme.drawingTarget()->FillRoundedRectangle(baseRR, strokeBr.Get());
}

void drawLinkIcon(float cx, float cy, COLORREF color) {
    auto br = makeBrush(color);
    auto st = roundStroke();
    float sw = std::max(1.45f, pxf(1.6f));
    D2D1_MATRIX_3X2_F prev;
    theme.drawingTarget()->GetTransform(&prev);
    theme.drawingTarget()->SetTransform(D2D1::Matrix3x2F::Rotation(-45.0f) * D2D1::Matrix3x2F::Translation(cx, cy) * prev);
    theme.drawingTarget()->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(-pxf(6.4f), -pxf(2.5f), -pxf(0.4f), pxf(2.5f)), pxf(2.5f), pxf(2.5f)),
        br.Get(), sw, st.Get());
    theme.drawingTarget()->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(pxf(0.4f), -pxf(2.5f), pxf(6.4f), pxf(2.5f)), pxf(2.5f), pxf(2.5f)),
        br.Get(), sw, st.Get());
    theme.drawingTarget()->DrawLine(D2D1::Point2F(-pxf(2.2f), 0.0f), D2D1::Point2F(pxf(2.2f), 0.0f), br.Get(), sw, st.Get());
    theme.drawingTarget()->SetTransform(prev);
}

void drawCheckIcon(float cx, float cy, COLORREF color) {
    auto br = makeBrush(color);
    auto st = roundStroke();
    float sw = std::max(1.55f, pxf(1.75f));
    theme.drawingTarget()->DrawLine(D2D1::Point2F(cx - pxf(4.6f), cy + pxf(0.3f)),
                          D2D1::Point2F(cx - pxf(1.2f), cy + pxf(3.6f)), br.Get(), sw, st.Get());
    theme.drawingTarget()->DrawLine(D2D1::Point2F(cx - pxf(1.2f), cy + pxf(3.6f)),
                          D2D1::Point2F(cx + pxf(5.0f), cy - pxf(3.4f)), br.Get(), sw, st.Get());
}

void drawArrowUpRight(float cx, float cy, COLORREF color) {
    auto br = makeBrush(color);
    auto st = roundStroke();
    float sw = std::max(1.35f, pxf(1.5f));
    float s = pxf(3.2f);
    theme.drawingTarget()->DrawLine(D2D1::Point2F(cx - s, cy + s), D2D1::Point2F(cx + s, cy - s), br.Get(), sw, st.Get());
    theme.drawingTarget()->DrawLine(D2D1::Point2F(cx - s * 0.15f, cy - s), D2D1::Point2F(cx + s, cy - s), br.Get(), sw, st.Get());
    theme.drawingTarget()->DrawLine(D2D1::Point2F(cx + s, cy - s), D2D1::Point2F(cx + s, cy + s * 0.15f), br.Get(), sw, st.Get());
}

void drawCheckbox(float x, float y, float size, bool checked, bool hot, bool enabled) {
    float r = pxf(4.5f);
    if (checked) {
        if (!enabled) {
            fillRoundRect(x, y, size, size, r, theme.muted, theme.muted, 0.0f, 0.0f);
        } else {
            fillGradientButton(x, y, size, size, r,
                               hot ? RGB(48, 120, 242) : RGB(45, 117, 240),
                               hot ? RGB(66, 138, 252) : RGB(58, 130, 246), 0.14f);
        }
        auto br = makeBrush(theme.accentText);
        auto st = roundStroke();
        float sw = std::max(1.5f, pxf(1.7f));
        theme.drawingTarget()->DrawLine(D2D1::Point2F(x + size * 0.24f, y + size * 0.52f),
                              D2D1::Point2F(x + size * 0.43f, y + size * 0.72f), br.Get(), sw, st.Get());
        theme.drawingTarget()->DrawLine(D2D1::Point2F(x + size * 0.43f, y + size * 0.72f),
                              D2D1::Point2F(x + size * 0.77f, y + size * 0.30f), br.Get(), sw, st.Get());
    } else {
        COLORREF boxEdge = hot ? theme.accent : (theme.darkMode ? RGB(78, 78, 84) : RGB(206, 210, 218));
        fillRoundRect(x, y, size, size, r, theme.card, boxEdge, 1.0f, 1.2f);
    }
}

void drawRotateIcon(float cx, float cy, COLORREF color) {
    auto br = makeBrush(color);
    auto st = roundStroke();
    float sw = std::max(1.35f, pxf(1.5f));
    float rad = pxf(5.2f);
    constexpr float kDegToRad = 3.14159265f / 180.0f;
    const float startAng = 40.0f * kDegToRad;
    const float endAng = -40.0f * kDegToRad;
    const D2D1_POINT_2F startPt = D2D1::Point2F(cx + std::cos(startAng) * rad, cy + std::sin(startAng) * rad);
    const D2D1_POINT_2F endPt = D2D1::Point2F(cx + std::cos(endAng) * rad, cy + std::sin(endAng) * rad);
    const float head = pxf(2.7f);
    const float wing1Ang = -175.0f * kDegToRad;
    const float wing2Ang = -85.0f * kDegToRad;
    const D2D1_POINT_2F wing1 = D2D1::Point2F(endPt.x + std::cos(wing1Ang) * head, endPt.y + std::sin(wing1Ang) * head);
    const D2D1_POINT_2F wing2 = D2D1::Point2F(endPt.x + std::cos(wing2Ang) * head, endPt.y + std::sin(wing2Ang) * head);

    if (theme.d2dFactory) {
        ComPtr<ID2D1PathGeometry> geom;
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(theme.d2dFactory->CreatePathGeometry(&geom)) && SUCCEEDED(geom->Open(&sink))) {
            sink->BeginFigure(startPt, D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddArc(D2D1::ArcSegment(endPt, D2D1::SizeF(rad, rad), 0.0f,
                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->BeginFigure(wing1, D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine(endPt);
            sink->AddLine(wing2);
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            if (SUCCEEDED(sink->Close())) {
                theme.drawingTarget()->DrawGeometry(geom.Get(), br.Get(), sw, st.Get());
                return;
            }
        }
    }
    theme.drawingTarget()->DrawLine(wing1, endPt, br.Get(), sw, st.Get());
    theme.drawingTarget()->DrawLine(endPt, wing2, br.Get(), sw, st.Get());
}

// 绘制面板标题栏右上角的矢量齿轮设置图标
void drawGearIcon(float cx, float cy, COLORREF color) {
    auto br = makeBrush(color);
    auto st = roundStroke();
    float sw = std::max(1.2f, pxf(1.3f));
    float bodyR = pxf(3.8f);
    float innerR = pxf(1.6f);
    float toothIn = pxf(3.8f);
    float toothOut = pxf(5.5f);
    theme.drawingTarget()->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), bodyR, bodyR), br.Get(), sw);
    theme.drawingTarget()->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), innerR, innerR), br.Get(), std::max(1.0f, pxf(1.1f)));
    for (int i = 0; i < 8; ++i) {
        float ang = float(i) * (3.14159265f * 0.25f);
        float c = std::cos(ang), s = std::sin(ang);
        theme.drawingTarget()->DrawLine(D2D1::Point2F(cx + c * toothIn, cy + s * toothIn),
                                        D2D1::Point2F(cx + c * toothOut, cy + s * toothOut),
                                        br.Get(), std::max(1.3f, pxf(1.45f)), st.Get());
    }
}

void drawUpdateArrowCircle(float cx, float cy, float r, COLORREF circleColor, COLORREF arrowColor) {
    auto cbr = makeBrush(circleColor);
    theme.drawingTarget()->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), cbr.Get());
    auto abr = makeBrush(arrowColor);
    auto st = roundStroke();
    float sw = std::max(1.4f, pxf(1.6f));
    float halfH = r * 0.44f;
    float wing = r * 0.36f;
    theme.drawingTarget()->DrawLine(D2D1::Point2F(cx, cy + halfH), D2D1::Point2F(cx, cy - halfH), abr.Get(), sw, st.Get());
    theme.drawingTarget()->DrawLine(D2D1::Point2F(cx - wing, cy - halfH + wing), D2D1::Point2F(cx, cy - halfH), abr.Get(), sw, st.Get());
    theme.drawingTarget()->DrawLine(D2D1::Point2F(cx + wing, cy - halfH + wing), D2D1::Point2F(cx, cy - halfH), abr.Get(), sw, st.Get());
}

void drawUpdateProgressRing(float cx, float cy, float r, bool determinate, float progress, float spinDeg,
                            COLORREF trackColor, COLORREF arcColor) {
    float sw = std::max(1.8f, pxf(2.0f));
    auto trackBr = makeBrush(trackColor, theme.darkMode ? 0.28f : 0.20f);
    theme.drawingTarget()->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), trackBr.Get(), sw);

    auto arcBr = makeBrush(arcColor);
    auto st = roundStroke();
    float startDeg = determinate ? -90.0f : (spinDeg - 90.0f);
    float sweepDeg = determinate ? (360.0f * std::clamp(progress, 0.04f, 1.0f)) : 100.0f;
    int steps = std::max(8, int(sweepDeg / 10.0f));
    D2D1_POINT_2F prev{};
    for (int i = 0; i <= steps; ++i) {
        float ang = (startDeg + sweepDeg * (float(i) / float(steps))) * 3.14159265f / 180.0f;
        D2D1_POINT_2F pt{cx + std::cos(ang) * r, cy + std::sin(ang) * r};
        if (i > 0) theme.drawingTarget()->DrawLine(prev, pt, arcBr.Get(), sw, st.Get());
        prev = pt;
    }
}

void drawToggleSwitch(float x, float y, float w, float h, float t, bool hot, bool enabled) {
    t = std::clamp(t, 0.0f, 1.0f);
    float r = h * 0.5f;
    COLORREF offBg = theme.darkMode ? RGB(66, 72, 84) : RGB(212, 216, 224);
    COLORREF onBg = hot ? theme.accentHover : theme.accent;
    auto blend = [&](COLORREF a, COLORREF b) -> COLORREF {
        return RGB(int(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * t + 0.5f),
                   int(GetGValue(a) + (GetGValue(b) - GetGValue(a)) * t + 0.5f),
                   int(GetBValue(a) + (GetBValue(b) - GetBValue(a)) * t + 0.5f));
    };
    COLORREF track = !enabled ? theme.line : blend(offBg, onBg);
    fillRoundRect(x, y, w, h, r, track, hot && enabled ? theme.accent : theme.line, hot && enabled ? 0.5f : 0.0f, 1.0f);
    float pad = pxf(2.2f);
    float knobD = h - pad * 2.0f;
    float knobX = x + pad + t * (w - knobD - pad * 2.0f);
    float knobY = y + pad;
    auto kbr = makeBrush(RGB(255, 255, 255));
    theme.drawingTarget()->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobX + knobD * 0.5f, knobY + knobD * 0.5f),
                                           knobD * 0.5f, knobD * 0.5f),
                             kbr.Get());
}

void initThemeColors() {
    HIGHCONTRASTW hc{sizeof hc};
    SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0);
    theme.highContrast = (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
    DWORD light = 1, size = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    theme.darkMode = !light && !theme.highContrast;
    auto pick = [&](int role, COLORREF a, COLORREF b) {
        return theme.highContrast ? GetSysColor(role) : light ? a : b;
    };
    theme.bg = pick(COLOR_WINDOW, RGB(250, 250, 252), RGB(28, 28, 30));
    theme.card = pick(COLOR_WINDOW, RGB(255, 255, 255), RGB(38, 38, 41));
    theme.ink = pick(COLOR_WINDOWTEXT, RGB(24, 27, 33), RGB(242, 242, 245));
    theme.muted = pick(COLOR_WINDOWTEXT, RGB(112, 118, 129), RGB(154, 154, 162));
    theme.line = pick(COLOR_WINDOWTEXT, RGB(232, 234, 238), RGB(56, 56, 60));
    theme.dividerLine = pick(COLOR_WINDOWTEXT, RGB(238, 240, 244), RGB(50, 50, 54));
    theme.accent = pick(COLOR_HIGHLIGHT, RGB(52, 124, 243), RGB(66, 138, 255));
    theme.accentHover = pick(COLOR_HIGHLIGHT, RGB(44, 116, 236), RGB(88, 152, 255));
    theme.accentText = pick(COLOR_HIGHLIGHTTEXT, RGB(255, 255, 255), RGB(255, 255, 255));
    theme.tint = pick(COLOR_WINDOW, RGB(236, 243, 255), RGB(38, 50, 70));
    theme.good = pick(COLOR_WINDOWTEXT, RGB(52, 199, 89), RGB(68, 214, 106));
    theme.goodPill = pick(COLOR_WINDOW, RGB(234, 247, 237), RGB(30, 48, 36));
    theme.goodText = pick(COLOR_WINDOWTEXT, RGB(52, 62, 72), RGB(180, 226, 192));
    theme.rowHover = pick(COLOR_WINDOW, RGB(247, 248, 251), RGB(46, 46, 50));
    theme.btnHover = pick(COLOR_WINDOW, RGB(245, 246, 249), RGB(50, 50, 55));
    theme.segTrack = pick(COLOR_WINDOW, RGB(236, 238, 242), RGB(38, 38, 41));
    theme.segSelected = pick(COLOR_WINDOW, RGB(255, 255, 255), RGB(60, 60, 65));
    theme.warnOrange = pick(COLOR_WINDOWTEXT, RGB(214, 118, 24), RGB(245, 166, 62));

    if (theme.surfaceBrush)
        DeleteObject(theme.surfaceBrush);
    theme.surfaceBrush = CreateSolidBrush(theme.bg);

    if (mainWindow) {
        BOOL dark = theme.darkMode ? TRUE : FALSE;
        DwmSetWindowAttribute(mainWindow, 20, &dark, sizeof dark);
        DWORD corner = 2; // DWMWCP_ROUND
        DwmSetWindowAttribute(mainWindow, 33, &corner, sizeof corner);
        COLORREF caption = theme.highContrast ? DWMWA_COLOR_DEFAULT : theme.bg;
        DwmSetWindowAttribute(mainWindow, 35, &caption, sizeof caption);
    }
}

void readTextScale() {
    DWORD scale = 100, bytes = sizeof scale;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Accessibility", L"TextScaleFactor", RRF_RT_REG_DWORD,
                 nullptr, &scale, &bytes);
    theme.textScale = std::clamp<int>(scale, 100, 225);
}

static const wchar_t *localeForLanguage(const std::string &lang) {
    if (lang == "zh-Hans") return L"zh-CN";
    if (lang == "zh-Hant") return L"zh-TW";
    if (lang == "ja") return L"ja-JP";
    if (lang == "ko") return L"ko-KR";
    if (lang == "de") return L"de-DE";
    if (lang == "fr") return L"fr-FR";
    if (lang == "es") return L"es-ES";
    if (lang == "pt") return L"pt-BR";
    if (lang == "en") return L"en-US";
    return nullptr;
}

void initThemeFonts() {
    ensureD2D();
    applyTextRenderingParams();
    readTextScale();
    const wchar_t *family = pickFontFamily();
    wchar_t locale[LOCALE_NAME_MAX_LENGTH]{};
    if (const wchar_t *mapped = localeForLanguage(model.language)) {
        wcscpy_s(locale, mapped);
    } else if (GetUserDefaultLocaleName(locale, ARRAYSIZE(locale)) == 0) {
        wcscpy_s(locale, L"en-US");
    }
    auto makeFmt = [&](float size, DWRITE_FONT_WEIGHT weight) {
        ComPtr<IDWriteTextFormat> fmt;
        theme.dwFactory->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                          DWRITE_FONT_STRETCH_NORMAL, std::round(pxf(size)), locale, &fmt);
        return fmt;
    };
    theme.fmtRegular = makeFmt(13.0f, DWRITE_FONT_WEIGHT_NORMAL);
    theme.fmtMedium = makeFmt(13.0f, DWRITE_FONT_WEIGHT_MEDIUM);
    theme.fmtSemiBold = makeFmt(13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    theme.fmtSmall = makeFmt(12.2f, DWRITE_FONT_WEIGHT_NORMAL);
    theme.fmtTabMedium = makeFmt(12.0f, DWRITE_FONT_WEIGHT_MEDIUM);
    theme.fmtTabSemiBold = makeFmt(12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    theme.fmtPeer = makeFmt(14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    theme.fmtHost = makeFmt(15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    theme.dwFactory->CreateTextFormat(L"Cascadia Mono", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                      DWRITE_FONT_STRETCH_NORMAL, std::round(pxf(11.5f)), locale, &theme.fmtMono);
    if (!theme.fmtMono) {
        theme.dwFactory->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                          DWRITE_FONT_STRETCH_NORMAL, std::round(pxf(11.5f)), locale, &theme.fmtMono);
    }
}

void releaseRenderResources() {
    theme.cardShadowBmp.Reset();
    theme.btnGlowBmp.Reset();
    theme.greenGlowBmp.Reset();
    theme.compactGlowBmp.Reset();
    theme.fmtRegular.Reset();
    theme.fmtMedium.Reset();
    theme.fmtSemiBold.Reset();
    theme.fmtSmall.Reset();
    theme.fmtTabMedium.Reset();
    theme.fmtTabSemiBold.Reset();
    theme.fmtPeer.Reset();
    theme.fmtHost.Reset();
    theme.fmtMono.Reset();
    discardPanelTarget();
    theme.d2dRT.Reset();
    theme.dwFactory.Reset();
    theme.d2dFactory.Reset();
    if (theme.surfaceBrush) { DeleteObject(theme.surfaceBrush); theme.surfaceBrush = nullptr; }
}

} // namespace panel_ui
