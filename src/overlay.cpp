#include "overlay.h"

#include <dwmapi.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>

namespace lfc {

namespace {
constexpr const wchar_t* kOverlayClass = L"LiteFpsCounterOverlay";
// 클라이언트 영역에 직접 그린 제목 표시줄/탭 줄 높이 추정치 (96 DPI 기준).
// Chrome/Edge 탭 줄 ≈ 41, Windows Terminal ≈ 40, 탐색기 탭 ≈ 40, Electron 제목 표시줄 30~40.
constexpr int kCustomTitleBarPx = 44;
}

LRESULT CALLBACK Overlay::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCHITTEST:
        return HTTRANSPARENT; // 클릭스루
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

bool Overlay::Create(HINSTANCE inst) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &Overlay::WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = kOverlayClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    const DWORD exStyle = WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_LAYERED;
    hwnd_ = CreateWindowExW(exStyle, kOverlayClass, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, inst, nullptr);
    return hwnd_ != nullptr && renderer_.Dc() != nullptr;
}

void Overlay::Destroy() {
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void Overlay::ApplyConfig(const Config& cfg) {
    cfg_ = cfg;
    rendered_ = false;
    if (visible_) Render();
}

void Overlay::SetLines(const std::wstring& line1, const std::wstring& line2) {
    if (line1 == lines_[0] && line2 == lines_[1]) return;
    lines_[0] = line1;
    lines_[1] = line2;
    rendered_ = false;
    if (visible_) Render();
}

void Overlay::UpdatePlacement(HWND target) {
    if (!hwnd_ || !target) return;

    HMONITOR mon = MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    UINT dpiX = 96, dpiY = 96;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpiX, &dpiY))) dpiX = 96;

    RECT ref = mi.rcMonitor;
    int topInset = 0;
    if (cfg_.anchor == Anchor::Window) {
        // 투명 그림자를 제외한 실제 창 경계
        RECT frame{};
        if (FAILED(DwmGetWindowAttribute(target, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame))))
            GetWindowRect(target, &frame);
        // 창모드 게임에서 제목 표시줄을 가리지 않도록 클라이언트(게임 화면) 영역 기준으로 배치
        RECT wr = frame;
        RECT cr{};
        if (GetClientRect(target, &cr) && cr.right > cr.left && cr.bottom > cr.top) {
            MapWindowPoints(target, HWND_DESKTOP, reinterpret_cast<POINT*>(&cr), 2);
            wr = cr;
        }
        // 브라우저·터미널·탐색기·Electron 앱처럼 제목 표시줄/탭 줄을 클라이언트 영역 안에 직접 그리는 창:
        // 캡션 스타일이 있는데 클라이언트가 창 맨 위에서 시작하면, 위쪽 모서리 배치 시 그 줄 아래로 내린다.
        // (전체 모니터를 덮는 창 = 테두리 없는 전체화면 게임은 제외)
        const LONG style = GetWindowLongW(target, GWL_STYLE);
        const bool hasCaption = (style & WS_CAPTION) == WS_CAPTION;
        const bool coversMonitor = EqualRect(&frame, &mi.rcMonitor) != FALSE;
        if (hasCaption && !coversMonitor && wr.top - frame.top < MulDiv(4, static_cast<int>(dpiX), 96))
            topInset = MulDiv(kCustomTitleBarPx, static_cast<int>(dpiX), 96);
        RECT clipped{};
        // 최대화 창처럼 모니터 밖으로 살짝 나가는 경우 모니터 안으로 제한
        if (IntersectRect(&clipped, &wr, &mi.rcMonitor)) ref = clipped;
    }
    ref_ = ref;
    topInset_ = topInset;

    if (dpiX != dpi_) {
        dpi_ = dpiX;
        rendered_ = false;
    }
    if (!rendered_) {
        Render(); // 크기·위치 함께 갱신
    } else {
        const POINT p = CornerPosition();
        if (p.x != pos_.x || p.y != pos_.y) {
            pos_ = p;
            SetWindowPos(hwnd_, HWND_TOPMOST, pos_.x, pos_.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            return;
        }
    }
    if (visible_ && IsCovered()) {
        // 테두리 없는 전체화면 게임 등이 TOPMOST 로 위에 올라온 경우에만 Z-order 재확인
        // (매 주기 무조건 SetWindowPos 하면 창 메시지·DWM 재평가가 불필요하게 생긴다)
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
}

bool Overlay::IsCovered() const {
    RECT mine{};
    GetWindowRect(hwnd_, &mine);
    HWND above = GetWindow(hwnd_, GW_HWNDPREV);
    for (int i = 0; above && i < 64; ++i, above = GetWindow(above, GW_HWNDPREV)) {
        if (!IsWindowVisible(above)) continue;
        RECT r{}, x{};
        if (GetWindowRect(above, &r) && IntersectRect(&x, &r, &mine)) return true;
    }
    return false;
}

void Overlay::SetVisible(bool visible) {
    if (!hwnd_ || visible == visible_) return;
    visible_ = visible;
    if (visible) {
        if (!rendered_) Render();
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    } else {
        ShowWindow(hwnd_, SW_HIDE);
    }
}

POINT Overlay::CornerPosition() const {
    const int m = MulDiv(cfg_.marginPx, static_cast<int>(dpi_), 96);
    POINT p{};
    switch (cfg_.corner) {
    case Corner::TopRight:
        p = {ref_.right - m - width_, ref_.top + topInset_ + m};
        break;
    case Corner::BottomRight:
        p = {ref_.right - m - width_, ref_.bottom - m - height_};
        break;
    case Corner::BottomLeft:
        p = {ref_.left + m, ref_.bottom - m - height_};
        break;
    case Corner::TopLeft:
    default:
        p = {ref_.left + m, ref_.top + topInset_ + m};
        break;
    }
    return p;
}

void Overlay::Render() {
    if (!hwnd_ || lines_[0].empty()) return;
    if (!renderer_.Render(cfg_, lines_[0], lines_[1], dpi_)) return;
    width_ = renderer_.Width();
    height_ = renderer_.Height();
    pos_ = CornerPosition();
    POINT src{0, 0};
    SIZE size{width_, height_};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(hwnd_, nullptr, &pos_, &size, renderer_.Dc(), &src, 0, &bf, ULW_ALPHA);
    rendered_ = true;
}

} // namespace lfc