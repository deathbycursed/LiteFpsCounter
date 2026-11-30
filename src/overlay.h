#pragma once
#include "common.h"
#include "config.h"
#include "overlay_render.h"

#include <string>

namespace lfc {

// 4.4 최소 오버레이 창 (초극소 메모리 백엔드).
// - 별도 프로세스의 독립 최상위 투명 클릭스루 창: WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE |
//   WS_EX_TOOLWINDOW | WS_EX_LAYERED
// - 창 크기는 텍스트 바운딩 박스 + 여백뿐 (전체 화면 투명 창 금지)
// - 그리기는 OverlayRenderer(설정 편집기 미리보기와 공용) → UpdateLayeredWindow
// - SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE) 사용하지 않음
class Overlay {
public:
    bool Create(HINSTANCE inst);
    void Destroy();

    void ApplyConfig(const Config& cfg);
    // 표시할 줄 (최대 2줄, line2 가 비면 1줄). 내용이 바뀐 경우에만 다시 그린다.
    void SetLines(const std::wstring& line1, const std::wstring& line2);
    // 대상 창/모니터 기준으로 위치·DPI 갱신. DPI가 바뀐 경우에만 다시 그린다.
    void UpdatePlacement(HWND target);
    void SetVisible(bool visible);
    bool Visible() const { return visible_; }
    HWND Hwnd() const { return hwnd_; }
    UINT Dpi() const { return dpi_; }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void Render();
    POINT CornerPosition() const;
    bool IsCovered() const; // 보이는 다른 창이 위에서 오버레이를 덮고 있는가

    HWND hwnd_ = nullptr;
    Config cfg_;
    std::wstring lines_[2];
    OverlayRenderer renderer_;

    RECT ref_{0, 0, 0, 0}; // 배치 기준 사각형 (창 경계 또는 모니터)
    int topInset_ = 0;     // 자체 제목 표시줄/탭 줄을 그리는 창에서 위쪽 모서리를 내리는 양
    int width_ = 0, height_ = 0;
    UINT dpi_ = 96;
    POINT pos_{0, 0};
    bool visible_ = false;
    bool rendered_ = false;
};

} // namespace lfc
