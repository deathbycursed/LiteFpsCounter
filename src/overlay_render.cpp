#include "overlay_render.h"

#include <algorithm>
#include <cmath>
#include <cwchar>

namespace lfc {

namespace {

std::wstring Pad3(bool valid, int v) {
    wchar_t b[16];
    if (valid) swprintf_s(b, L"%3d", v);
    else swprintf_s(b, L"%3s", L"--");
    return b;
}

std::wstring Join(const std::vector<std::wstring>& parts, const std::wstring& sep) {
    std::wstring s;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) s += sep;
        s += parts[i];
    }
    return s;
}

} // namespace

void FormatOverlayLines(const Config& c, const MetricsSnapshot& s, bool idle, std::wstring* line1,
                        std::wstring* line2) {
    const bool live = !idle && s.hasData;
    const bool zero = !live && c.idleMode == IdleMode::ZeroFps;

    const std::wstring fps = live ? Pad3(true, s.fps) : (zero ? Pad3(true, 0) : Pad3(false, 0));
    wchar_t msBuf[16];
    if (live) swprintf_s(msBuf, L"%4.1f", s.avgMs);
    else swprintf_s(msBuf, L"%4s", L"--");
    const std::wstring ms = msBuf;
    const std::wstring low1 = Pad3(live && s.low1Valid, s.low1);
    const std::wstring low01 = Pad3(live && s.low01Valid, s.low01);

    std::wstring l1, l2;
    if (c.compact) {
        l1 = fps; // FRAPS 스타일: FPS 숫자만
    } else if (c.detailLines == 1) {
        std::vector<std::wstring> parts;
        if (c.showFps) parts.push_back(fps + L" FPS");
        if (c.showFrametime) parts.push_back(ms + L" ms");
        if (c.showLow1) parts.push_back(L"1% " + low1);
        if (c.showLow01) parts.push_back(L"0.1% " + low01);
        l1 = parts.empty() ? fps + L" FPS" : Join(parts, std::wstring(static_cast<size_t>(c.itemSpacing), L' '));
    } else {
        if (c.showFps && c.showFrametime) l1 = fps + L" FPS (" + ms + L" ms)";
        else if (c.showFps) l1 = fps + L" FPS";
        else if (c.showFrametime) l1 = ms + L" ms";
        std::vector<std::wstring> lows;
        if (c.showLow1) lows.push_back(L"1% " + low1);
        if (c.showLow01) lows.push_back(L"0.1% " + low01);
        l2 = Join(lows, L" | ");
        if (l1.empty()) {
            l1 = l2;
            l2.clear();
        }
        if (l1.empty()) l1 = fps + L" FPS";
    }
    *line1 = l1;
    *line2 = l2;
}

OverlayRenderer::OverlayRenderer() { memDC_ = CreateCompatibleDC(nullptr); }

OverlayRenderer::~OverlayRenderer() {
    ReleaseSurface();
    if (font_) DeleteObject(font_);
    if (memDC_) DeleteDC(memDC_);
}

void OverlayRenderer::EnsureFont(const Config& cfg, UINT dpi) {
    if (font_ && fontDpi_ == dpi && fontSizePt_ == cfg.fontSizePt && fontWeight_ == cfg.fontWeight &&
        fontName_ == cfg.fontName)
        return;
    if (font_) DeleteObject(font_);
    const int px = MulDiv(cfg.fontSizePt, static_cast<int>(dpi), 72);
    font_ = CreateFontW(-px, 0, 0, 0, cfg.fontWeight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
                        CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, cfg.fontName.c_str());
    fontDpi_ = dpi;
    fontSizePt_ = cfg.fontSizePt;
    fontWeight_ = cfg.fontWeight;
    fontName_ = cfg.fontName;
}

bool OverlayRenderer::EnsureSurface(int w, int h) {
    if (bits_ && w <= surfW_ && h <= surfH_) return true;
    ReleaseSurface();
    // 약간의 여유를 두어 숫자 자릿수 변화 때마다 재할당하지 않도록 한다
    const int nw = w + 32, nh = h + 8;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = nw;
    bi.bmiHeader.biHeight = -nh; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    dib_ = CreateDIBSection(memDC_, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib_) return false;
    bits_ = static_cast<uint32_t*>(bits);
    surfW_ = nw;
    surfH_ = nh;
    oldBmp_ = SelectObject(memDC_, dib_);
    outlineMask_.assign(static_cast<size_t>(nw) * nh, 0);
    return true;
}

void OverlayRenderer::ReleaseSurface() {
    if (dib_) {
        SelectObject(memDC_, oldBmp_);
        DeleteObject(dib_);
        dib_ = nullptr;
        bits_ = nullptr;
        surfW_ = surfH_ = 0;
    }
}

bool OverlayRenderer::Render(const Config& cfg, const std::wstring& line1, const std::wstring& line2, UINT dpi) {
    if (!memDC_ || line1.empty()) return false;
    const std::wstring* lines[2] = {&line1, &line2};
    const int lineCount = line2.empty() ? 1 : 2;

    EnsureFont(cfg, dpi);
    HGDIOBJ oldFont = SelectObject(memDC_, font_);
    const auto scaled = [dpi](int px) { return MulDiv(px, static_cast<int>(dpi), 96); };
    // 글자 사이 간격 (측정·그리기 모두에 반영)
    SetTextCharacterExtra(memDC_, scaled(cfg.letterSpacingPx));

    TEXTMETRICW tm{};
    GetTextMetricsW(memDC_, &tm);
    const int lineStep = std::max<int>(1, tm.tmHeight + scaled(cfg.lineSpacingPx)); // 줄 간격
    SIZE sz[2]{};
    int maxW = 0;
    for (int i = 0; i < lineCount; ++i) {
        GetTextExtentPoint32W(memDC_, lines[i]->c_str(), static_cast<int>(lines[i]->size()), &sz[i]);
        maxW = std::max<int>(maxW, sz[i].cx);
    }

    const double scale = dpi / 96.0;
    // 외곽선/그림자 두께: 0 = 자동(1px × 배율)
    const int ol = cfg.outline == OutlineMode::None
                       ? 0
                       : std::clamp(cfg.outlineSize > 0 ? scaled(cfg.outlineSize) : static_cast<int>(std::lround(scale)),
                                    1, 12);
    // 상자 안쪽 여백: -1 = 자동 (배경이 있으면 4px, 없으면 1px)
    const int pad = cfg.paddingPx >= 0 ? scaled(cfg.paddingPx)
                    : cfg.bgOpacity > 0 ? std::max(2, static_cast<int>(std::lround(4 * scale)))
                                        : std::max(1, static_cast<int>(std::lround(scale)));
    const int inset = pad + ol;
    const int W = std::max(1, maxW + 2 * inset);
    const int H = std::max(1, static_cast<int>(tm.tmHeight) + (lineCount - 1) * lineStep + 2 * inset);
    if (!EnsureSurface(W, H)) {
        SelectObject(memDC_, oldFont);
        return false;
    }
    width_ = W;
    height_ = H;

    const bool rightAlign = cfg.corner == Corner::TopRight || cfg.corner == Corner::BottomRight;
    int lx[2]{}, ly[2]{};
    for (int i = 0; i < lineCount; ++i) {
        lx[i] = inset + (rightAlign ? (maxW - sz[i].cx) : 0);
        ly[i] = inset + i * lineStep;
    }

    auto clear = [&] {
        for (int y = 0; y < H; ++y) std::fill_n(bits_ + static_cast<size_t>(y) * surfW_, W, 0u);
    };
    auto drawLines = [&](int dx, int dy) {
        for (int i = 0; i < lineCount; ++i)
            TextOutW(memDC_, lx[i] + dx, ly[i] + dy, lines[i]->c_str(), static_cast<int>(lines[i]->size()));
    };
    auto coverage = [](uint32_t px) -> uint32_t {
        const uint32_t r = (px >> 16) & 0xFF, g = (px >> 8) & 0xFF, b = px & 0xFF;
        return std::max(r, std::max(g, b));
    };

    SetBkMode(memDC_, TRANSPARENT);
    SetTextColor(memDC_, RGB(255, 255, 255));
    SetTextAlign(memDC_, TA_LEFT | TA_TOP | TA_NOUPDATECP);

    // Pass 1: 외곽선/그림자 마스크
    clear();
    if (cfg.outline == OutlineMode::Outline) {
        for (int dy = -ol; dy <= ol; ++dy)
            for (int dx = -ol; dx <= ol; ++dx)
                if ((dx || dy) && dx * dx + dy * dy <= ol * ol + ol) drawLines(dx, dy);
    } else if (cfg.outline == OutlineMode::Shadow) {
        drawLines(ol, ol);
    }
    GdiFlush();
    for (int y = 0; y < H; ++y) {
        const uint32_t* row = bits_ + static_cast<size_t>(y) * surfW_;
        uint8_t* mrow = outlineMask_.data() + static_cast<size_t>(y) * surfW_;
        for (int x = 0; x < W; ++x) mrow[x] = static_cast<uint8_t>(coverage(row[x]));
    }

    // Pass 2: 글자 마스크
    clear();
    drawLines(0, 0);
    GdiFlush();

    // 합성: 배경 상자 ← 외곽선/그림자 ← 글자, 프리멀티플라이드 BGRA (각 층 색은 설정값)
    const float textA = cfg.textOpacity / 100.0f;
    const float bgA = cfg.bgOpacity / 100.0f;
    const float tR = GetRValue(cfg.textColor), tG = GetGValue(cfg.textColor), tB = GetBValue(cfg.textColor);
    const float oR = GetRValue(cfg.outlineColor), oG = GetGValue(cfg.outlineColor), oB = GetBValue(cfg.outlineColor);
    const float bR = GetRValue(cfg.bgColor) * bgA, bG = GetGValue(cfg.bgColor) * bgA, bB = GetBValue(cfg.bgColor) * bgA;
    for (int y = 0; y < H; ++y) {
        uint32_t* row = bits_ + static_cast<size_t>(y) * surfW_;
        const uint8_t* mrow = outlineMask_.data() + static_cast<size_t>(y) * surfW_;
        for (int x = 0; x < W; ++x) {
            const float ta = coverage(row[x]) / 255.0f * textA;
            const float oa = mrow[x] / 255.0f * textA;
            float r = bR, g = bG, b = bB, a = bgA; // 배경
            r = oR * oa + r * (1 - oa);            // 외곽선
            g = oG * oa + g * (1 - oa);
            b = oB * oa + b * (1 - oa);
            a = oa + a * (1 - oa);
            r = tR * ta + r * (1 - ta); // 글자
            g = tG * ta + g * (1 - ta);
            b = tB * ta + b * (1 - ta);
            a = ta + a * (1 - ta);
            row[x] = (static_cast<uint32_t>(a * 255.0f + 0.5f) << 24) | (static_cast<uint32_t>(r + 0.5f) << 16) |
                     (static_cast<uint32_t>(g + 0.5f) << 8) | static_cast<uint32_t>(b + 0.5f);
        }
    }
    SelectObject(memDC_, oldFont);
    return true;
}

} // namespace lfc
