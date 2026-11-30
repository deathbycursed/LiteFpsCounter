#include "overlay_render.h"

#include <algorithm>
#include <cmath>
#include <cwchar>

namespace lfc {

namespace {

// 자릿수 맞춤용 앞 공백은 숫자 폭 공백(U+2007)으로 바꾼다. 렌더러가 숫자 한 칸 폭으로 배치하므로
// 가변폭 글꼴(Segoe UI 등)에서도 "99" → "100" 처럼 자릿수가 바뀔 때 글자 위치·상자 폭이 흔들리지 않는다.
std::wstring FigurePad(std::wstring s) {
    for (wchar_t& ch : s) {
        if (ch != L' ') break;
        ch = kFigureSpace;
    }
    return s;
}

std::wstring Pad3(bool valid, int v) {
    wchar_t b[16];
    if (valid) swprintf_s(b, L"%3d", v);
    else swprintf_s(b, L"%3s", L"--");
    return FigurePad(b);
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

void FormatOverlayLines(const Config& c, const OverlayStats& st, std::wstring* line1, std::wstring* line2) {
    const MetricsSnapshot& s = st.shown;
    const bool live = !st.idle && s.hasData;
    const bool zero = !live && c.idleMode == IdleMode::ZeroFps;
    // 프레임 생성 전 FPS: 감지됐을 때만 (꺼져 있으면 기존 표시와 같다)
    const bool fgShow = live && c.showBaseFps && st.fg.active && st.base.hasData;
    const MetricsSnapshot& lowSrc = fgShow ? st.base : s;
    const std::wstring base = std::to_wstring(st.base.fps);
    const std::wstring tech = c.showTech && !c.compact ? st.tech : std::wstring();

    const std::wstring fps = live ? Pad3(true, s.fps) : (zero ? Pad3(true, 0) : Pad3(false, 0));
    wchar_t msBuf[16];
    if (live) swprintf_s(msBuf, L"%4.1f", s.avgMs);
    else swprintf_s(msBuf, L"%4s", L"--");
    const std::wstring ms = FigurePad(msBuf);
    const std::wstring low1 = Pad3(live && lowSrc.low1Valid, lowSrc.low1);
    const std::wstring low01 = Pad3(live && lowSrc.low01Valid, lowSrc.low01);

    std::wstring l1, l2;
    if (c.compact) {
        l1 = fps; // FRAPS 스타일: FPS 숫자만
        if (fgShow) l1 += L" / " + base;
    } else if (c.detailLines == 1) {
        std::vector<std::wstring> parts;
        if (c.showFps) parts.push_back(fps + L" FPS");
        if (c.showFrametime) parts.push_back(ms + L" ms");
        if (!tech.empty()) parts.push_back(tech);
        if (fgShow) parts.push_back(L"생성 전 " + base);
        if (c.showLow1) parts.push_back(L"1% " + low1);
        if (c.showLow01) parts.push_back(L"0.1% " + low01);
        l1 = parts.empty() ? fps + L" FPS" : Join(parts, std::wstring(static_cast<size_t>(c.itemSpacing), L' '));
    } else {
        if (c.showFps && c.showFrametime) l1 = fps + L" FPS (" + ms + L" ms)";
        else if (c.showFps) l1 = fps + L" FPS";
        else if (c.showFrametime) l1 = ms + L" ms";
        if (!tech.empty()) l1 = l1.empty() ? tech : l1 + L"  " + tech;
        std::vector<std::wstring> lows;
        if (fgShow) lows.push_back(L"생성 전 " + base + L" FPS");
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

namespace {

inline uint8_t Coverage(uint32_t px) {
    const uint32_t r = (px >> 16) & 0xFF, g = (px >> 8) & 0xFF, b = px & 0xFF;
    return static_cast<uint8_t>(std::max(r, std::max(g, b)));
}

// GDI 가 흰 글자를 검정 위에 겹쳐 그릴 때와 같은 누적: 1 - (1-a)(1-b)
inline uint8_t Screen(uint8_t a, uint8_t b) {
    return static_cast<uint8_t>(a + b - (a * b + 127) / 255);
}

// 외곽선/그림자를 만들 때 글자를 겹쳐 그릴 위치들
template <typename F>
void ForEachStamp(OutlineMode mode, int ol, F&& f) {
    if (mode == OutlineMode::Outline) {
        for (int dy = -ol; dy <= ol; ++dy)
            for (int dx = -ol; dx <= ol; ++dx)
                if ((dx || dy) && dx * dx + dy * dy <= ol * ol + ol) f(dx, dy);
    } else if (mode == OutlineMode::Shadow) {
        f(ol, ol);
    }
}

void PrepareTextDc(HDC dc) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    SetTextAlign(dc, TA_LEFT | TA_TOP | TA_NOUPDATECP);
}

} // namespace

OverlayRenderer::OverlayRenderer() { memDC_ = CreateCompatibleDC(nullptr); }

OverlayRenderer::~OverlayRenderer() {
    ReleaseTileSurface();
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
    ++fontGen_;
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
    textMask_.assign(static_cast<size_t>(nw) * nh, 0);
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

void OverlayRenderer::ReleaseTileSurface() {
    if (tileDib_) {
        SelectObject(tileDC_, tileOldBmp_);
        DeleteObject(tileDib_);
        tileDib_ = nullptr;
        tileBits_ = nullptr;
        tileW_ = tileH_ = 0;
    }
    if (tileDC_) {
        DeleteDC(tileDC_);
        tileDC_ = nullptr;
    }
}

void OverlayRenderer::EnsureGlyphCache(const Config& cfg, int ol, int extra) {
    if (glyphGen_ == fontGen_ && glyphOl_ == ol && glyphMode_ == cfg.outline && glyphExtra_ == extra) return;
    for (Glyph& g : glyphs_) g = Glyph{};
    extraGlyphs_.clear();
    glyphGen_ = fontGen_;
    glyphOl_ = ol;
    glyphMode_ = cfg.outline;
    glyphExtra_ = extra;
    ReleaseTileSurface(); // 글꼴 크기가 바뀌었을 수 있다
}

const OverlayRenderer::Glyph& OverlayRenderer::GetGlyph(wchar_t c, const Config& cfg, int ol, int extra) {
    Glyph* slot = nullptr;
    if (c < 128) {
        slot = &glyphs_[c];
    } else {
        // ASCII 밖 문자 (한글 "생성 전", "×" 등): 쓰는 글자가 몇 개 안 되므로 작은 목록에 둔다
        for (auto& e : extraGlyphs_)
            if (e.first == c) return e.second;
        extraGlyphs_.emplace_back(c, Glyph{});
        slot = &extraGlyphs_.back().second;
    }
    Glyph& g = *slot;
    if (g.ready) return g;
    g.ready = true;

    TEXTMETRICW tm{};
    GetTextMetricsW(memDC_, &tm); // memDC_ 에 현재 글꼴이 선택된 상태에서 호출된다
    // 진행 폭: GetTextExtentPoint32 는 글꼴에 없는 문자(예: Consolas 의 한글)를 대체 글꼴로 잰다
    // (GetCharWidth32 는 대체 글꼴을 모른다). 글자 간격은 배치 단계에서 더하므로 잠시 0 으로.
    const int oldExtra = SetTextCharacterExtra(memDC_, 0);
    SIZE adv{};
    GetTextExtentPoint32W(memDC_, &c, 1, &adv);
    SetTextCharacterExtra(memDC_, oldExtra);
    g.advance = adv.cx;
    const int margin = ol + std::max<int>(2, tm.tmHeight / 4); // 외곽선 + 글리프가 진행 폭 밖으로 튀어나오는 부분
    const int needW = std::max<int>(tm.tmMaxCharWidth, adv.cx) + std::abs(extra) + 2 * margin;
    const int needH = tm.tmHeight + 2 * margin;
    if (!tileDib_ || needW > tileW_ || needH > tileH_) {
        ReleaseTileSurface();
        tileDC_ = CreateCompatibleDC(nullptr);
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = needW;
        bi.bmiHeader.biHeight = -needH;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        tileDib_ = CreateDIBSection(tileDC_, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!tileDib_) return g;
        tileBits_ = static_cast<uint32_t*>(bits);
        tileW_ = needW;
        tileH_ = needH;
        tileOldBmp_ = SelectObject(tileDC_, tileDib_);
    }
    HGDIOBJ oldFont = SelectObject(tileDC_, font_);
    // 글자 간격은 배치 단계에서 더하지만, 대체 글꼴(Consolas 의 한글 등)은 GDI 가 글자 간격에 따라
    // 글리프 자체를 다르게 그리므로 줄 전체를 그릴 때와 같은 값을 걸고 그린다
    SetTextCharacterExtra(tileDC_, extra);
    PrepareTextDc(tileDC_);

    const size_t n = static_cast<size_t>(tileW_) * tileH_;
    std::vector<uint8_t> o(n), t(n);
    std::fill_n(tileBits_, n, 0u);
    ForEachStamp(cfg.outline, ol, [&](int dx, int dy) { TextOutW(tileDC_, margin + dx, margin + dy, &c, 1); });
    GdiFlush();
    for (size_t i = 0; i < n; ++i) o[i] = Coverage(tileBits_[i]);
    std::fill_n(tileBits_, n, 0u);
    TextOutW(tileDC_, margin, margin, &c, 1);
    GdiFlush();
    for (size_t i = 0; i < n; ++i) t[i] = Coverage(tileBits_[i]);
    SelectObject(tileDC_, oldFont);

    // 잉크가 있는 영역만 잘라 저장 (공백은 0x0)
    int bx0 = tileW_, by0 = tileH_, bx1 = -1, by1 = -1;
    for (int y = 0; y < tileH_; ++y)
        for (int x = 0; x < tileW_; ++x)
            if (o[static_cast<size_t>(y) * tileW_ + x] | t[static_cast<size_t>(y) * tileW_ + x]) {
                bx0 = std::min(bx0, x), by0 = std::min(by0, y);
                bx1 = std::max(bx1, x), by1 = std::max(by1, y);
            }
    if (bx1 < 0) return g;
    g.x0 = bx0 - margin;
    g.y0 = by0 - margin;
    g.w = bx1 - bx0 + 1;
    g.h = by1 - by0 + 1;
    g.text.resize(static_cast<size_t>(g.w) * g.h);
    g.outline.resize(static_cast<size_t>(g.w) * g.h);
    for (int y = 0; y < g.h; ++y)
        for (int x = 0; x < g.w; ++x) {
            const size_t src = static_cast<size_t>(by0 + y) * tileW_ + (bx0 + x);
            g.text[static_cast<size_t>(y) * g.w + x] = t[src];
            g.outline[static_cast<size_t>(y) * g.w + x] = o[src];
        }
    return g;
}

void OverlayRenderer::EnsureDigitMetrics() {
    if (digitGen_ == fontGen_) return;
    const int oldExtra = SetTextCharacterExtra(memDC_, 0);
    digitCell_ = 0;
    for (int d = 0; d < 10; ++d) {
        const wchar_t ch = static_cast<wchar_t>(L'0' + d);
        SIZE s{};
        GetTextExtentPoint32W(memDC_, &ch, 1, &s);
        digitAdv_[d] = s.cx;
        digitCell_ = std::max<int>(digitCell_, s.cx);
    }
    SetTextCharacterExtra(memDC_, oldExtra);
    digitGen_ = fontGen_;
}

int OverlayRenderer::LayoutLine(const std::wstring& line, int extra, std::vector<int>* pos, bool* plain) {
    const int len = static_cast<int>(line.size());
    pos->assign(line.size(), 0);
    *plain = true;
    if (len == 0) return 0;
    // GDI 배치(대체 글꼴·글자 간격 포함)를 기준으로 재고, 숫자 칸만 고친다.
    // kFigureSpace 는 글꼴에 없을 수 있으므로 '0' 으로 재고 숫자 칸 폭으로 맞춘다.
    meas_ = line;
    for (wchar_t& ch : meas_)
        if (ch == kFigureSpace) ch = L'0';
    dx_.resize(line.size());
    SIZE ext{};
    if (!GetTextExtentExPointW(memDC_, meas_.c_str(), len, 0, nullptr, dx_.data(), &ext)) {
        int x = 0;
        for (int k = 0; k < len; ++k) {
            SIZE s{};
            GetTextExtentPoint32W(memDC_, &meas_[static_cast<size_t>(k)], 1, &s);
            x += s.cx;
            dx_[static_cast<size_t>(k)] = x;
        }
    }
    int prev = 0, shift = 0;
    for (int k = 0; k < len; ++k) {
        const wchar_t ch = line[static_cast<size_t>(k)];
        const int gdiAdv = dx_[static_cast<size_t>(k)] - prev;
        const bool digit = ch >= L'0' && ch <= L'9';
        if (digit || ch == kFigureSpace) {
            const int adv = digit ? digitAdv_[ch - L'0'] : digitCell_;
            const int center = (digitCell_ - adv) / 2;
            (*pos)[static_cast<size_t>(k)] = prev + shift + center;
            const int fix = digitCell_ + extra - gdiAdv;
            shift += fix;
            if (center || fix || !digit) *plain = false;
        } else {
            (*pos)[static_cast<size_t>(k)] = prev + shift;
        }
        prev = dx_[static_cast<size_t>(k)];
    }
    return prev + shift;
}

bool OverlayRenderer::Render(const Config& cfg, const std::wstring& line1, const std::wstring& line2, UINT dpi) {
    if (!memDC_ || line1.empty()) return false;
    const std::wstring* lines[2] = {&line1, &line2};
    const int lineCount = line2.empty() ? 1 : 2;

    EnsureFont(cfg, dpi);
    HGDIOBJ oldFont = SelectObject(memDC_, font_);
    EnsureDigitMetrics();
    const auto scaled = [dpi](int px) { return MulDiv(px, static_cast<int>(dpi), 96); };
    const int extra = scaled(cfg.letterSpacingPx);
    // 글자 사이 간격 (측정·그리기 모두에 반영)
    SetTextCharacterExtra(memDC_, extra);

    TEXTMETRICW tm{};
    GetTextMetricsW(memDC_, &tm);
    const int lineStep = std::max<int>(1, tm.tmHeight + scaled(cfg.lineSpacingPx)); // 줄 간격
    int lineW[2]{};
    bool plain[2] = {true, true};
    int maxW = 0;
    for (int i = 0; i < lineCount; ++i) {
        lineW[i] = LayoutLine(*lines[i], extra, &pos_[i], &plain[i]);
        maxW = std::max<int>(maxW, lineW[i]);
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
        lx[i] = inset + (rightAlign ? (maxW - lineW[i]) : 0);
        ly[i] = inset + i * lineStep;
    }

    // 글자·외곽선 마스크 만들기
    for (int y = 0; y < H; ++y) {
        std::fill_n(textMask_.data() + static_cast<size_t>(y) * surfW_, W, uint8_t{0});
        std::fill_n(outlineMask_.data() + static_cast<size_t>(y) * surfW_, W, uint8_t{0});
    }
    // 제어 문자·서로게이트 쌍(이모지 등)이 없으면 문자 단위 캐시로 그린다
    bool cacheable = true;
    for (int i = 0; i < lineCount; ++i)
        for (wchar_t ch : *lines[i])
            if (ch < 32 || ch == 127 || (ch >= 0xD800 && ch <= 0xDFFF)) cacheable = false;

    if (glyphCacheEnabled_ && cacheable) {
        // 빠른 경로: 문자별로 캐시된 마스크를 제자리에 겹쳐 놓는다
        EnsureGlyphCache(cfg, ol, extra);
        for (int i = 0; i < lineCount; ++i) {
            // 문자 위치: GDI 가 잰 누적 폭 + 숫자 칸 고정 (LayoutLine)
            const std::wstring& line = *lines[i];
            const int len = static_cast<int>(line.size());
            for (int k = 0; k < len; ++k) {
                const wchar_t ch = line[static_cast<size_t>(k)];
                if (ch == kFigureSpace) continue; // 빈칸
                const Glyph& g = GetGlyph(ch, cfg, ol, extra);
                const int gx = lx[i] + pos_[i][static_cast<size_t>(k)] + g.x0, gy = ly[i] + g.y0;
                for (int r = 0; r < g.h; ++r) {
                    const int dy = gy + r;
                    if (dy < 0 || dy >= H) continue;
                    uint8_t* tRow = textMask_.data() + static_cast<size_t>(dy) * surfW_;
                    uint8_t* oRow = outlineMask_.data() + static_cast<size_t>(dy) * surfW_;
                    const uint8_t* gt = g.text.data() + static_cast<size_t>(r) * g.w;
                    const uint8_t* go = g.outline.data() + static_cast<size_t>(r) * g.w;
                    for (int c = 0; c < g.w; ++c) {
                        const int dx = gx + c;
                        if (dx < 0 || dx >= W) continue;
                        if (gt[c]) tRow[dx] = Screen(tRow[dx], gt[c]);
                        if (go[c]) oRow[dx] = Screen(oRow[dx], go[c]);
                    }
                }
            }
        }
    } else {
        // 기준 경로: 문자열 전체를 GDI 로 그린다 (ASCII 밖 문자, 테스트 비교용)
        auto clearDib = [&] {
            for (int y = 0; y < H; ++y) std::fill_n(bits_ + static_cast<size_t>(y) * surfW_, W, 0u);
        };
        auto drawLines = [&](int dx, int dy) {
            for (int i = 0; i < lineCount; ++i) {
                const int len = static_cast<int>(lines[i]->size());
                if (plain[i]) {
                    TextOutW(memDC_, lx[i] + dx, ly[i] + dy, lines[i]->c_str(), len);
                    continue;
                }
                // 숫자 칸을 고친 줄: 문자별 원점을 직접 지정 (kFigureSpace 는 빈칸).
                // ExtTextOut 은 lpDx 위에 글자 간격(SetTextCharacterExtra)을 한 번 더 더하므로 빼서 넘긴다.
                draw_ = *lines[i];
                for (wchar_t& ch : draw_)
                    if (ch == kFigureSpace) ch = L' ';
                const std::vector<int>& p = pos_[i];
                lpDx_.resize(draw_.size());
                for (int k = 0; k < len; ++k)
                    lpDx_[static_cast<size_t>(k)] =
                        k + 1 < len ? p[static_cast<size_t>(k) + 1] - p[static_cast<size_t>(k)] - extra : 0;
                ExtTextOutW(memDC_, lx[i] + p[0] + dx, ly[i] + dy, 0, nullptr, draw_.c_str(), static_cast<UINT>(len),
                            lpDx_.data());
            }
        };
        auto copyCoverage = [&](std::vector<uint8_t>& mask) {
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x)
                    mask[static_cast<size_t>(y) * surfW_ + x] = Coverage(bits_[static_cast<size_t>(y) * surfW_ + x]);
        };
        PrepareTextDc(memDC_);
        clearDib();
        ForEachStamp(cfg.outline, ol, drawLines);
        GdiFlush();
        copyCoverage(outlineMask_);
        clearDib();
        drawLines(0, 0);
        GdiFlush();
        copyCoverage(textMask_);
    }
    SelectObject(memDC_, oldFont);

    // 합성: 배경 상자 ← 외곽선/그림자 ← 글자, 프리멀티플라이드 BGRA (각 층 색은 설정값)
    const float textA = cfg.textOpacity / 100.0f;
    const float bgA = cfg.bgOpacity / 100.0f;
    const float tR = GetRValue(cfg.textColor), tG = GetGValue(cfg.textColor), tB = GetBValue(cfg.textColor);
    const float oR = GetRValue(cfg.outlineColor), oG = GetGValue(cfg.outlineColor), oB = GetBValue(cfg.outlineColor);
    const float bR = GetRValue(cfg.bgColor) * bgA, bG = GetGValue(cfg.bgColor) * bgA, bB = GetBValue(cfg.bgColor) * bgA;
    // 글자도 외곽선도 없는 픽셀(상자 대부분)은 배경색 하나로 채운다
    const uint32_t bgPixel = (static_cast<uint32_t>(bgA * 255.0f + 0.5f) << 24) |
                             (static_cast<uint32_t>(bR + 0.5f) << 16) | (static_cast<uint32_t>(bG + 0.5f) << 8) |
                             static_cast<uint32_t>(bB + 0.5f);
    for (int y = 0; y < H; ++y) {
        uint32_t* row = bits_ + static_cast<size_t>(y) * surfW_;
        const uint8_t* trow = textMask_.data() + static_cast<size_t>(y) * surfW_;
        const uint8_t* orow = outlineMask_.data() + static_cast<size_t>(y) * surfW_;
        for (int x = 0; x < W; ++x) {
            if ((trow[x] | orow[x]) == 0) {
                row[x] = bgPixel;
                continue;
            }
            const float ta = trow[x] / 255.0f * textA;
            const float oa = orow[x] / 255.0f * textA;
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
    return true;
}

} // namespace lfc
