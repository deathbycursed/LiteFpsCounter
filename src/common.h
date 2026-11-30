#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>

namespace lfc {

constexpr wchar_t kAppName[] = L"LiteFpsCounter";

// 트레이 앱(LiteFpsCounter.exe)과 설정 편집기(LiteFpsConfig.exe) 사이 약속
constexpr wchar_t kMainWindowClass[] = L"LiteFpsCounterMain";
constexpr wchar_t kEditorExeName[] = L"LiteFpsConfig.exe";
// 편집기 → 트레이 앱: wParam 1 = 편집기 열림(단축키 입력 칸이 조합키를 받도록 전역 단축키 일시 해제),
// 0 = 닫힘(다시 등록). lParam = 편집기 창 HWND (편집기가 비정상 종료해도 트레이 앱이 감지해 복구)
constexpr UINT kMsgEditorHotkeys = WM_APP + 3;

// 프레임 이벤트 소스 구분자.
// Tier 0: 그래픽 런타임 Present (DXGI / D3D9)
// Tier 1: 커널 DxgKrnl Present/Flip/Blit (Vulkan, OpenGL 등 런타임 이벤트가 없는 경우)
// Tier 2: Dwm-Core 합성 프레임 (일반 데스크톱 앱 폴백)
enum class FrameKind : uint8_t {
    Dxgi = 0,
    D3d9,
    DxgkPresent,
    DxgkFlip,
    DxgkBlit,
    DxgkFlipMpo,
    Dwm,
    Count
};
constexpr int kKindCount = static_cast<int>(FrameKind::Count);

constexpr int KindTier(FrameKind k) {
    switch (k) {
    case FrameKind::Dxgi:
    case FrameKind::D3d9: return 0;
    case FrameKind::DxgkPresent:
    case FrameKind::DxgkFlip:
    case FrameKind::DxgkBlit:
    case FrameKind::DxgkFlipMpo: return 1;
    default: return 2;
    }
}

// 같은 Tier 안에서의 우선순위 (작을수록 우선)
constexpr int KindPriority(FrameKind k) { return static_cast<int>(k); }

inline const wchar_t* KindName(FrameKind k) {
    switch (k) {
    case FrameKind::Dxgi: return L"DXGI";
    case FrameKind::D3d9: return L"D3D9";
    case FrameKind::DxgkPresent: return L"DxgKrnl.Present";
    case FrameKind::DxgkFlip: return L"DxgKrnl.Flip";
    case FrameKind::DxgkBlit: return L"DxgKrnl.Blit";
    case FrameKind::DxgkFlipMpo: return L"DxgKrnl.FlipMPO";
    case FrameKind::Dwm: return L"DWM";
    default: return L"?";
    }
}

// ETW 콜백 → 메인 스레드로 넘기는 최소 레코드 (16 bytes)
struct FrameEvent {
    uint64_t qpc;      // 이벤트 헤더의 QPC 타임스탬프 (Present Start 기준)
    uint32_t pid;      // 이벤트 발행 프로세스
    FrameKind kind;    // 소스 구분자
    uint8_t reserved[3];
};
static_assert(sizeof(FrameEvent) == 16);

inline uint64_t QpcNow() {
    LARGE_INTEGER li;
    QueryPerformanceCounter(&li);
    return static_cast<uint64_t>(li.QuadPart);
}

inline uint64_t QpcFrequency() {
    static const uint64_t f = [] {
        LARGE_INTEGER li;
        QueryPerformanceFrequency(&li);
        return static_cast<uint64_t>(li.QuadPart);
    }();
    return f;
}

} // namespace lfc
