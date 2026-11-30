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
    AppMarker, // 게임이 스스로 남기는 "실제 프레임" 표시 (Reflex PCL / Intel-PresentMon). 표시 소스 선택 대상 아님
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
    case FrameKind::Dwm: return 2;
    default: return 9;
    }
}

// Intel-PresentMon PresentFrameType 값 (Present 마다 실제/생성 프레임 구분, PresentMon 과 같은 정의)
namespace FrameTypeTag {
constexpr uint8_t None = 0;      // 정보 없음
constexpr uint8_t Original = 1;  // 실제(게임이 렌더링한) 프레임
constexpr uint8_t Repeated = 2;
constexpr uint8_t IntelXeFG = 50;
constexpr uint8_t AmdAfmf = 100;
constexpr uint8_t AmdFsrFG = 101;
constexpr bool IsGenerated(uint8_t t) { return t == IntelXeFG || t == AmdAfmf || t == AmdFsrFG; }
} // namespace FrameTypeTag

// AppMarker 출처
namespace MarkerOrigin {
constexpr uint8_t ReflexPcl = 1;     // NVIDIA Reflex PCL PresentStart
constexpr uint8_t IntelAppPresent = 2; // Intel-PresentMon AppPresentStart
} // namespace MarkerOrigin

// 프로세스가 불러온 업스케일·프레임 생성 DLL (ETW 이미지 로드 이벤트로 감지)
namespace Tech {
constexpr uint32_t Dlss = 1u << 0;     // nvngx_dlss.dll
constexpr uint32_t DlssRR = 1u << 1;   // nvngx_dlssd.dll (Ray Reconstruction)
constexpr uint32_t DlssFG = 1u << 2;   // nvngx_dlssg.dll, sl.dlss_g.dll
constexpr uint32_t Fsr = 1u << 3;      // FidelityFX FSR 업스케일러
constexpr uint32_t FsrFG = 1u << 4;    // FidelityFX 프레임 생성(보간)
constexpr uint32_t Xess = 1u << 5;     // libxess.dll
constexpr uint32_t XessFG = 1u << 6;   // libxess_fg.dll
constexpr uint32_t Observed = 1u << 31; // 프로세스 시작부터 지켜봤음 (= DLL 정보가 완전함)
} // namespace Tech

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
    case FrameKind::AppMarker: return L"AppMarker";
    default: return L"?";
    }
}

// ETW 콜백 → 메인 스레드로 넘기는 최소 레코드 (16 bytes)
struct FrameEvent {
    uint64_t qpc;      // 이벤트 헤더의 QPC 타임스탬프 (Present Start 기준)
    uint32_t pid;      // 이벤트 발행 프로세스
    FrameKind kind;    // 소스 구분자
    uint8_t frameType; // DXGI Present: FrameTypeTag (프레임 생성 구분)
    uint8_t origin;    // AppMarker: MarkerOrigin
    uint8_t reserved;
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
