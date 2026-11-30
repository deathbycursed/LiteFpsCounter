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

private:
    void EnsureFont(const Config& cfg, UINT dpi);
    bool EnsureSurface(int w, int h);
    void ReleaseSurface();

    HDC memDC_ = nullptr;
    HBITMAP dib_ = nullptr;
    HGDIOBJ oldBmp_ = nullptr;
    uint32_t* bits_ = nullptr;
    int surfW_ = 0, surfH_ = 0;
    std::vector<uint8_t> outlineMask_;

    HFONT font_ = nullptr;
    std::wstring fontName_;
    int fontSizePt_ = 0, fontWeight_ = 0;
    UINT fontDpi_ = 0;

    int width_ = 0, height_ = 0;
};

} // namespace lfc
