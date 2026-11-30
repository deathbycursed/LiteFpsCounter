#pragma once
#include "common.h"
#include "dwm_stream_filter.h"
#include "spsc_ring.h"

#include <evntrace.h>
#include <evntcons.h>

#include <atomic>
#include <string>
#include <vector>

namespace lfc {

// ETW Provider 한 개에 대한 구독 계획 (TDH 매니페스트 조회 결과 또는 내장 기본값)
struct ProviderPlan {
    const wchar_t* name = L"";
    GUID guid{};
    UCHAR level = TRACE_LEVEL_INFORMATION;
    ULONGLONG anyKeyword = 0;
    std::vector<USHORT> eventIds;   // EVENT_FILTER_TYPE_EVENT_ID 필터에 넣을 ID
    bool resolvedFromManifest = false;
};

// 이벤트 ID → 의미 매핑 (0xFFFF = 미해결)
struct EventIdMap {
    static constexpr USHORT kNone = 0xFFFF;
    USHORT dxgiPresentStart = kNone, dxgiPresentStop = kNone;
    USHORT dxgiMpoStart = kNone, dxgiMpoStop = kNone;
    USHORT d3d9PresentStart = kNone, d3d9PresentStop = kNone;
    USHORT dxgkPresent = kNone, dxgkFlip = kNone, dxgkBlit = kNone, dxgkFlipMpo = kNone;
    USHORT dwmSchedulePresent = kNone;
};

struct ResolvedProviders {
    ProviderPlan dxgi, d3d9, dxgk, dwm;
    EventIdMap ids;
};

// 실행 시 사용하는 내장 값 (Windows 10/11 매니페스트에서 검증, TDH 호출 없음 → 빠른 시작·저메모리)
ResolvedProviders BuiltinProviders();
// 진단/테스트용: TDH(TdhEnumerateManifestProviderEvents)로 이벤트 ID·키워드·레벨을 이름 기반으로 해석한다.
// 실패한 항목은 내장 값으로 대체한다. 관리자 권한 불필요.
ResolvedProviders ResolveProviders();
std::wstring DescribeProviders(const ResolvedProviders& rp);

class EtwCollector {
public:
    static constexpr const wchar_t* kSessionName = L"LiteFpsCounter_EtwSession";
    static constexpr size_t kRingCapacity = 4096; // 64 KB. 1초 갱신 + 1000 fps 에서도 여유
    static constexpr size_t kMaxTargetPids = 128;

    EtwCollector() = default;
    ~EtwCollector();
    EtwCollector(const EtwCollector&) = delete;
    EtwCollector& operator=(const EtwCollector&) = delete;

    // 잔여(고아) 세션 정리 → 신규 실시간 세션 시작 → Provider 활성화 → Consumer 스레드 기동.
    bool Start(std::wstring* error);
    void Stop();
    bool Running() const { return session_ != 0; }

    // 실시간 세션의 활성 버퍼를 즉시 Consumer로 전달한다 (저빈도 이벤트 지연 제거).
    void Flush();

    // 메인 스레드: 링 버퍼 드레인
    size_t Drain(FrameEvent* out, size_t max) { return ring_.PopMany(out, max); }

    // 메인 스레드: 측정 대상 PID 집합 갱신 (콜백은 원자적 슬롯만 읽는다)
    void SetTargetPids(const uint32_t* pids, size_t count);
    // 메인 스레드: 대상 변경 시 Provider 재구성. 대상 PID 가 8개 이하면 DXGI/D3D9 를 Provider 측 PID
    // 필터로 다시 켜고(다른 프로세스 이벤트 원천 차단), 꺼져 있던 DxgKrnl/DWM 을 다시 켠다.
    // Provider 측 PID 필터가 적용되면 true.
    bool ConfigureTarget(const uint32_t* pids, size_t count);
    // 메인 스레드: 소스 잠금 후 불필요한 Provider 끄기 (Tier 0 → DxgKrnl·DWM 끔, Tier 1 → DWM 끔)
    void TrimProviders(int lockedTier);
    // 메인 스레드: 측정 일시정지 (모든 Provider 끔)
    void DisableAll();
    int EnabledCount() const;
    // 메인 스레드: Dwm-Core 폴백 이벤트 수용 여부
    void SetAcceptDwm(bool accept) { acceptDwm_.store(accept, std::memory_order_relaxed); }
    // 메인 스레드: DxgKrnl 이벤트 수용 여부 (런타임 Present 소스로 잠기면 끈다)
    void SetAcceptKernel(bool accept) { acceptKernel_.store(accept, std::memory_order_relaxed); }
    // 메인 스레드: 대상 창이 있는 모니터의 주사율 (DWM 폴백 시 해당 출력만 집계, 0 = 전체)
    void SetDwmTargetHz(uint32_t hz) { dwmTargetHz_.store(hz, std::memory_order_relaxed); }

    struct Stats {
        uint64_t callbacks = 0;
        uint64_t pushed = 0;
        uint64_t dropped = 0;     // 링 버퍼 포화로 버린 이벤트
        uint64_t dwmDuplicates = 0; // 같은 VBlank 대상 DWM 재스케줄 (중복 제거됨)
        uint64_t dwmOtherOutput = 0; // 대상이 아닌 모니터의 DWM 합성 (제외됨)
        ULONG etwEventsLost = 0;  // 세션 레벨 손실
        ULONG etwBuffersLost = 0;
    };
    Stats GetStats();

    const ResolvedProviders& Providers() const { return providers_; }
    const std::wstring& EnableLog() const { return enableLog_; }

    // 세션명으로 잔여 세션을 중지한다 (앱 시작 시 / 비상 종료 경로). 중지한 세션이 있었으면 true.
    static bool StopSessionByName();

private:
    static void WINAPI OnEventRecord(PEVENT_RECORD rec);
    static DWORD WINAPI ConsumerThreadMain(LPVOID param);
    void HandleEvent(const EVENT_RECORD* rec) noexcept;
    bool PidMatches(uint32_t pid) const noexcept;
    enum ProviderIndex { kDxgi = 0, kD3d9, kDxgk, kDwm, kProviderCount };
    const ProviderPlan& Plan(int i) const;
    bool EnableProvider(const ProviderPlan& plan, const uint32_t* pids, size_t pidCount, bool log);
    void DisableProvider(int i);
    void Push(uint64_t qpc, uint32_t pid, FrameKind kind) noexcept;

    // DXGI / D3D9 Present Start-Stop 짝 맞춤 (스레드 ID 기준, 고정 크기·무할당)
    struct PendingPresent {
        uint32_t tid;
        uint64_t qpc;
    };
    static constexpr size_t kPendingSlots = 64;
    static size_t PendingSlot(uint32_t tid) noexcept { return (tid >> 2) & (kPendingSlots - 1); }

    ResolvedProviders providers_;
    std::wstring enableLog_;
    bool enabled_[kProviderCount] = {};
    bool lastPidFiltered_ = false;
    TRACEHANDLE session_ = 0;
    TRACEHANDLE consumer_ = INVALID_PROCESSTRACE_HANDLE;
    HANDLE thread_ = nullptr;
    std::vector<BYTE> propsBuf_;

    // --- Consumer 스레드 전용 상태 ---
    PendingPresent dxgiPending_[kPendingSlots]{};
    PendingPresent d3d9Pending_[kPendingSlots]{};
    DwmStreamFilter dwmFilter_;

    // --- 공유 상태 ---
    static constexpr size_t kPidSlots = 256; // open addressing (0 = 빈 슬롯)
    std::atomic<uint32_t> pidSlots_[kPidSlots]{};
    std::atomic<bool> acceptDwm_{true};
    std::atomic<bool> acceptKernel_{true};
    std::atomic<uint64_t> callbacks_{0};
    std::atomic<uint64_t> pushed_{0};
    std::atomic<uint64_t> dropped_{0};
    std::atomic<uint64_t> dwmDuplicates_{0};
    std::atomic<uint64_t> dwmOtherOutput_{0};
    std::atomic<uint32_t> dwmTargetHz_{0};

    SpscRing<FrameEvent, kRingCapacity> ring_;
};

} // namespace lfc
