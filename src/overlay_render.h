#pragma once
#include "config.h"
#include "metrics.h"

#include <string>
#include <vector>

namespace lfc {

// 오버레이에 표시할 줄 구성. 실제 오버레이(LiteFpsCounter)와 설정 편집기 미리보기(LiteFpsConfig)가
// 같은 규칙을 써서 미리보기 = 실제 화면이 되도록 한다.
void FormatOverlayLines(const Config& c, const MetricsSnapshot& s, bool idle, std::wstring* line1,
                        std::wstring* line2);

// GDI 그레이스케일 AA 글리프 마스크 → 32비트 프리멀티플라이드 BGRA 비트맵 합성.
// 결과는 Dc() 에 선택된 DIB 의 (0,0)-(Width, Height) 영역 (UpdateLayeredWindow / AlphaBlend 용).
//
// 외곽선은 글자를 여러 위치에 겹쳐 그려 만드는데, 매번 문자열 전체를 다시 그리면 비용이 크다.
// 그래서 문자(ASCII)마다 글자·외곽선 마스크를 한 번만 그려 캐시하고, 이후에는 문자 위치에 복사만 한다.
// 글꼴·크기·두께·DPI·외곽선 설정이 바뀌면 캐시를 버린다.
class OverlayRenderer {
public:
    OverlayRenderer();
    ~OverlayRenderer();
    OverlayRenderer(const OverlayRenderer&) = delete;
    OverlayRenderer& operator=(const OverlayRenderer&) = delete;

    // line2 가 비면 1줄. 위쪽/아래쪽 오른편 모서리면 줄을 오른쪽 정렬한다.
    bool Render(const Config& cfg, const std::wstring& line1, const std::wstring& line2, UINT dpi);
    HDC Dc() const { return memDC_; }
    int Width() const { return width_; }
    int Height() const { return height_; }

    // 테스트용: 글리프 캐시를 끄면 문자열 전체를 GDI 로 직접 그린다 (기준 결과)
    void SetGlyphCacheEnabled(bool on) { glyphCacheEnabled_ = on; }
    // 테스트용: 합성 결과 픽셀 (행 간격 = Stride())
    const uint32_t* Pixels() const { return bits_; }
    int Stride() const { return surfW_; }

private:
    struct Glyph {
        bool ready = false;
        int advance = 0;  // 문자 진행 폭 (글자 간격 제외)
        int x0 = 0, y0 = 0; // 잘라낸 마스크 왼쪽 위가 문자 원점에서 떨어진 거리
        int w = 0, h = 0;
        std::vector<uint8_t> text, outline; // w*h
    };

    void EnsureFont(const Config& cfg, UINT dpi);
    bool EnsureSurface(int w, int h);
    void ReleaseSurface();
    void EnsureGlyphCache(const Config& cfg, int ol);
    const Glyph& GetGlyph(wchar_t c, const Config& cfg, int ol);
    void ReleaseTileSurface();

    HDC memDC_ = nullptr;
    HBITMAP dib_ = nullptr;
    HGDIOBJ oldBmp_ = nullptr;
    uint32_t* bits_ = nullptr;
    int surfW_ = 0, surfH_ = 0;
    std::vector<uint8_t> textMask_, outlineMask_;

    HFONT font_ = nullptr;
    std::wstring fontName_;
    int fontSizePt_ = 0, fontWeight_ = 0;
    UINT fontDpi_ = 0;
    uint32_t fontGen_ = 0; // 글꼴을 새로 만들 때마다 증가 (글리프 캐시 무효화 키)

    // 글리프 캐시
    bool glyphCacheEnabled_ = true;
    Glyph glyphs_[128];
    uint32_t glyphGen_ = UINT32_MAX;
    int glyphOl_ = -1;
    OutlineMode glyphMode_ = OutlineMode::None;
    HDC tileDC_ = nullptr;
    HBITMAP tileDib_ = nullptr;
    HGDIOBJ tileOldBmp_ = nullptr;
    uint32_t* tileBits_ = nullptr;
    int tileW_ = 0, tileH_ = 0;

    int width_ = 0, height_ = 0;
};

} // namespace lfc
