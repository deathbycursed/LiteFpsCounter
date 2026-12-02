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
    // 보조 Provider: 프로세스 DLL 로드(업스케일러 감지) / NVIDIA Reflex PCL 마커 / Intel-PresentMon 프레임 종류
    ProviderPlan kproc, pcl, ipm;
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
    // 메인 스레드: 프레임 생성 감지용 Provider 구독 (대상 PID 필터는 ConfigureTarget 값 사용).
    // ipm = Intel-PresentMon 프레임 종류·AppPresent, pcl = NVIDIA Reflex PCL 마커 (이벤트가 많아 필요할 때만)
    void SetFrameGenProviders(bool ipm, bool pcl);
    // 메인 스레드: 소스 잠금 후 불필요한 Provider 끄기 (Tier 0 → DxgKrnl·DWM 끔, Tier 1 → DWM 끔)
    void TrimProviders(int lockedTier);
    // 메인 스레드: 런타임 Present(DXGI/D3D9) 소스로 잠긴 뒤 호출. 프로세스가 8개를 넘어 Provider PID 필터 없이
    // 켰던 대상(브라우저·Electron 앱 등)이면, 잠긴 PID 를 넣은 8개로 필터를 걸어 다시 켠다.
    // 그러면 다른 앱(배경화면·영상·다른 게임 등)의 DXGI/D3D9 Present 이벤트가 아예 생기지 않는다. 다시 켰으면 true
    bool NarrowTargetFilter(uint32_t lockedPid, const uint32_t* pids, size_t count);
    // Provider 측 PID 필터에 넣은 PID 수 (0 = 필터 없음, 콜백에서 거름)
    size_t ProviderPidFilterCount() const { return filterPidCount_; }
    // 진단: 시작 전에 부르면 공용 버퍼 대신 기존 코어별 ETW 버퍼로 세션을 만든다 (비교용)
    void SetPerCpuBuffers(bool on) { perCpuBuffers_ = on; }
    bool SharedBuffers() const { return sharedBuffers_; }
    // 메인 스레드: 측정 일시정지 (프로세스 DLL 감시를 뺀 모든 Provider 끔)
    void DisableAll();
    // 메인 스레드: 대상이 DO_NOT_WAIT Present 를 쓰는 것이 보이면 Present 끝 이벤트(성공 여부)도 구독한다.
    // 평소에는 Present 시작 이벤트만 받는다 (게임이 기록하는 ETW 이벤트가 프레임당 1개). 켰으면 true
    bool UpdatePresentStop();
    bool PresentStopEnabled() const { return presentStop_.load(std::memory_order_relaxed); }

    // 메인 스레드: 정렬된 PID 집합이 불러온 업스케일·프레임 생성 DLL → Tech:: 플래그
    uint32_t TechForPids(const uint32_t* sortedPids, size_t count) const;
    // 메인 스레드: DLL 감시를 켠 뒤에 시작한 프로세스인가 (= 불러온 DLL 을 빠짐없이 봤다). 핸들을 열지 않는다
    bool StartedAfterImageWatch(uint32_t pid) const;
    // 메인 스레드: 감시 시작 전부터 있었고 아직 살아 있는 프로세스 수 (진단)
    size_t PreexistingCount() const;
    int EnabledCount() const;
    bool PclEnabled() const { return enabled_[kPcl]; }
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
        uint64_t markers = 0;     // 생성 전 프레임 마커 (Reflex PCL / Intel AppPresent)
        uint64_t frameTypes = 0;  // Intel-PresentMon 프레임 종류 이벤트
        ULONG etwEventsLost = 0;  // 세션 레벨 손실
        ULONG etwBuffersLost = 0;
        ULONG etwBuffers = 0;     // 세션이 잡은 버퍼 수 (커널 메모리 = 이 수 × 8 KB)
    };
    Stats GetStats();

    const ResolvedProviders& Providers() const { return providers_; }
    const std::wstring& EnableLog() const { return enableLog_; }

    // 세션명으로 잔여 세션을 중지한다 (앱 시작 시 / 비상 종료 경로). 중지한 세션이 있었으면 true.
    static bool StopSessionByName();

    // 테스트용: ETW 세션 없이 이벤트 처리 경로를 시험한다 (내장 Provider 값으로 준비)
    void PrepareForTest() { providers_ = BuiltinProviders(); }
    void HandleEventForTest(const EVENT_RECORD* rec) { HandleEvent(rec); }

private:
    static void WINAPI OnEventRecord(PEVENT_RECORD rec);
    static DWORD WINAPI ConsumerThreadMain(LPVOID param);
    void HandleEvent(const EVENT_RECORD* rec) noexcept;
    bool PidMatches(uint32_t pid) const noexcept;
    enum ProviderIndex { kDxgi = 0, kD3d9, kDxgk, kDwm, kKproc, kPcl, kIpm, kProviderCount };
    const ProviderPlan& Plan(int i) const;
    bool EnableProvider(const ProviderPlan& plan, const uint32_t* pids, size_t pidCount, bool log);
    bool IsPresentStopId(USHORT id) const;
    void DisableProvider(int i);
    void EnableForTarget(int i); // 대상 PID 필터(있으면)를 걸어 다시 켠다
    void Push(uint64_t qpc, uint32_t pid, FrameKind kind, uint8_t frameType = 0, uint8_t origin = 0) noexcept;
    void HandleKernelProcess(const EVENT_RECORD* rec) noexcept;
    void HandlePcl(const EVENT_RECORD* rec) noexcept;
    void TechUpdate(uint32_t pid, uint32_t bit, bool set) noexcept;
    void TechClear(uint32_t pid) noexcept;
    void SnapshotPreexisting();
    void ForgetPreexisting(uint32_t pid) noexcept;

    // DXGI / D3D9 Present Start-Stop 짝 맞춤 (스레드 ID 기준, 고정 크기·무할당)
    struct PendingPresent {
        uint32_t tid;
        uint8_t frameType; // Intel-PresentMon 이 Present 직전에 알려 준 프레임 종류
        uint64_t qpc;
    };
    struct PendingFrameType {
        uint32_t tid;
        uint8_t type;
    };
    static constexpr size_t kPendingSlots = 64;
    static size_t PendingSlot(uint32_t tid) noexcept { return (tid >> 2) & (kPendingSlots - 1); }

    ResolvedProviders providers_;
    std::wstring enableLog_;
    bool enabled_[kProviderCount] = {};
    bool lastPidFiltered_ = false;
    // ConfigureTarget 으로 받은 Provider 측 PID 필터 (0개 = 필터 없음)
    uint32_t filterPids_[MAX_EVENT_FILTER_PID_COUNT] = {};
    size_t filterPidCount_ = 0;
    bool wantIpm_ = false, wantPcl_ = false;
    bool perCpuBuffers_ = false; // 진단 옵션
    bool sharedBuffers_ = false; // 공용 버퍼로 세션을 만들었음
    TRACEHANDLE session_ = 0;
    TRACEHANDLE consumer_ = INVALID_PROCESSTRACE_HANDLE;
    HANDLE thread_ = nullptr;
    std::vector<BYTE> propsBuf_;

    // --- Consumer 스레드 전용 상태 ---
    PendingPresent dxgiPending_[kPendingSlots]{};
    PendingPresent d3d9Pending_[kPendingSlots]{};
    PendingFrameType frameTypePending_[kPendingSlots]{};
    uint32_t pclLastPid_ = 0;
    uint64_t pclLastFrameId_ = 0;
    DwmStreamFilter dwmFilter_;

    // 프로세스별 불러온 DLL 비트 (Consumer 만 쓰고 메인이 읽음). (pid << 32) | dllMask, 0 = 빈 슬롯.
    // 해당 DLL 을 불러온 프로세스(게임)만 들어오므로 작게 둔다.
    static constexpr size_t kTechSlots = 32;
    std::atomic<uint64_t> techSlots_[kTechSlots]{};
    // DLL 감시를 켠 시점에 이미 있던 프로세스 PID (Toolhelp 스냅샷, 핸들을 열지 않음).
    // 프로세스 시작·종료 이벤트가 오면 Consumer 가 지운다 (PID 재사용 대비). 여기에 없는 살아 있는 프로세스는
    // 감시 시작 뒤에 실행됐으므로 불러온 DLL 을 모두 봤다. 0 = 빈 슬롯
    static constexpr size_t kPreSlots = 2048;
    std::atomic<uint32_t> preexisting_[kPreSlots]{};
    size_t preCount_ = 0;          // 스냅샷으로 채운 슬롯 수 (이후 늘지 않는다)
    bool preOverflow_ = false;     // 프로세스가 kPreSlots 보다 많았음 → 아래 순환 기록으로 판단
    // 넘쳤을 때만 쓰는 예비 판단: 감시 시작 후 실행된 프로세스 PID (최근 512개, Consumer 가 순환 기록)
    static constexpr size_t kStartedSlots = 512;
    std::atomic<uint32_t> started_[kStartedSlots]{};
    size_t startedNext_ = 0;
    std::atomic<uint64_t> markers_{0};
    std::atomic<uint64_t> frameTypes_{0};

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
    // Present 끝 이벤트 구독 여부 (메인이 쓰고 Consumer 가 읽음) / 대상이 DO_NOT_WAIT Present 를 썼음 (Consumer → 메인)
    std::atomic<bool> presentStop_{false};
    std::atomic<bool> sawDoNotWait_{false};

    SpscRing<FrameEvent, kRingCapacity> ring_;
};

} // namespace lfc
