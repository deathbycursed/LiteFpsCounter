#pragma once
#include "common.h"

#include <cstddef>
#include <string>

namespace lfc {

// ---------------------------------------------------------------------------
// 업스케일러 / 프레임 생성 감지
//
// - 어떤 기술을 쓰는지: 게임 프로세스가 불러온 DLL 을 ETW 이미지 로드 이벤트로 본다 (게임에 손대지 않음).
// - 프레임 생성 전 FPS: 게임이 실제로 렌더링한 프레임을 따로 센다.
//     · Intel-PresentMon PresentFrameType (Intel XeFG, AMD FSR FG/AFMF 가 Present 마다 실제/생성 구분을 남김)
//     · NVIDIA Reflex PCL 지연 마커 PRESENT_START (DLSS FG 게임은 Reflex 가 필수라 항상 있음)
// - 배율: 화면 FPS ÷ 생성 전 FPS
// ---------------------------------------------------------------------------

struct KnownDll {
    const wchar_t* name; // 파일 이름 (소문자)
    uint32_t tech;       // Tech:: 플래그
};
// 비트 i = KnownDlls()[i]
const KnownDll* KnownDlls(size_t* count) noexcept;

// 이미지 경로(예: \Device\HarddiskVolume3\Games\X\nvngx_dlss.dll)의 파일 이름이 목록에 있으면 그 비트, 없으면 0.
// ETW 콜백에서 호출하므로 할당하지 않는다.
uint32_t KnownDllBit(const wchar_t* path, size_t len) noexcept;
// DLL 비트 집합 → Tech:: 플래그
uint32_t TechFromDllMask(uint32_t mask) noexcept;

// NVIDIA PCL(Reflex) 지연 마커. TraceLogging 이벤트라 이벤트마다 딸려 오는 메타데이터
// (EVENT_HEADER_EXT_TYPE_EVENT_SCHEMA_TL)로 이벤트 이름과 필드 위치를 찾는다.
constexpr uint32_t kPclPresentStart = 4; // PCLSTATS_PRESENT_START
struct PclMarker {
    uint32_t marker = 0;
    uint64_t frameId = 0;
    bool hasFrameId = false;
};
// PCLStatsEvent / ReflexStatsEvent 이고 Marker 필드를 읽었으면 true. 할당 없음.
bool ParsePclMarker(const uint8_t* meta, size_t metaSize, const uint8_t* payload, size_t payloadSize,
                    PclMarker* out) noexcept;

// 화면 FPS 와 생성 전 FPS 로 프레임 생성 여부·배율을 판정한다 (켜질 때 1.6배, 꺼질 때 1.3배 히스테리시스).
struct FrameGenState {
    bool active = false;
    int multiplier = 0; // ×N (2~8)
    bool operator==(const FrameGenState&) const = default;
};
FrameGenState EvaluateFrameGen(double shownFps, double baseFps, const FrameGenState& prev);

// 표시할 기술 이름. 예: "DLSS", "DLSS FG ×4", "DLSS + FSR FG ×2", "FG ×2". 아무것도 없으면 빈 문자열.
// fgTag: 관측된 생성 프레임 종류 (FrameTypeTag::IntelXeFG 등, 없으면 0)
std::wstring TechLabel(uint32_t tech, uint8_t fgTag, const FrameGenState& fg);

} // namespace lfc
