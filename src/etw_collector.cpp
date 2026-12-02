#include "etw_collector.h"
#include "framegen.h"

#include <tdh.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstring>
#include <cwchar>

namespace lfc {

namespace {

// 4.1 구독할 ETW Provider
constexpr GUID kDxgiGuid = {0xCA11C036, 0x0102, 0x4A2D, {0xA6, 0xAD, 0xF0, 0x3C, 0xFE, 0xD5, 0xD3, 0xC9}};
constexpr GUID kD3d9Guid = {0x783ACA0A, 0x790E, 0x4D7F, {0x84, 0x51, 0xAA, 0x85, 0x05, 0x11, 0xC6, 0xB9}};
constexpr GUID kDxgkGuid = {0x802EC45A, 0x1E99, 0x4B83, {0x99, 0x20, 0x87, 0xC9, 0x82, 0x77, 0xBA, 0x9D}};
constexpr GUID kDwmGuid  = {0x9E9BBA3C, 0x2E38, 0x40CB, {0x99, 0xF4, 0x9E, 0x82, 0x81, 0x42, 0x51, 0x64}};
// 업스케일러·프레임 생성 감지용 보조 Provider
constexpr GUID kKprocGuid = {0x22FB2CD6, 0x0E7B, 0x422B, {0xA0, 0xC7, 0x2F, 0xAD, 0x1F, 0xD0, 0xE7, 0x16}}; // Microsoft-Windows-Kernel-Process
constexpr GUID kPclGuid   = {0x0D216F06, 0x82A6, 0x4D49, {0xBC, 0x4F, 0x8F, 0x38, 0xAE, 0x56, 0xEF, 0xAB}}; // NVIDIA PCL (Reflex), TraceLogging
constexpr GUID kIpmGuid   = {0xECAA4712, 0x4644, 0x442F, {0xB9, 0x4C, 0xA3, 0x2F, 0x6C, 0xF8, 0xA4, 0x99}}; // Intel-PresentMon

// Kernel-Process 이벤트 ID (WINEVENT_KEYWORD_PROCESS 0x10 / WINEVENT_KEYWORD_IMAGE 0x40)
constexpr USHORT kKprocStart = 1, kKprocStop = 2, kKprocImageLoad = 5, kKprocImageUnload = 6;
// Intel-PresentMon: PresentFrameType_Info (v0/v1 모두 {UINT32 FrameId; UINT8 FrameType; ...}, pack 1),
// AppPresentStart_Info {UINT32 FrameId}
constexpr USHORT kIpmFrameType = 1, kIpmAppPresentStart = 56;

constexpr UCHAR kOpInfo = 0;   // win:Info
constexpr UCHAR kOpStart = 1;  // win:Start
constexpr UCHAR kOpStop = 2;   // win:Stop

constexpr uint32_t kDxgiPresentTest = 0x00000001; // DXGI_PRESENT_TEST: 화면에 표시되지 않는 점검용 Present
// Present 가 실패할 수 있는 경우 (대기열이 차면 기다리지 않고 WAS_STILL_DRAWING 을 돌려준다).
// 이 플래그가 없으면 Present 는 사실상 실패하지 않으므로 시작 이벤트만으로 프레임을 센다
constexpr uint32_t kDxgiPresentDoNotWait = 0x00000008; // DXGI_PRESENT_DO_NOT_WAIT
constexpr uint32_t kD3d9PresentDoNotWait = 0x00000001; // D3DPRESENT_DONOTWAIT

// DxgKrnl의 Performance 채널 키워드는 일부 Windows 버전에서 성능 부작용이 있어 제외한다
// (Intel PresentMon과 동일한 우회책).
constexpr ULONGLONG kDxgkPerformanceKeywordFallback = 0x4000000000000000ull;

struct Wanted {
    const wchar_t* task;
    UCHAR opcode;
    USHORT* out;
    USHORT fallbackId;
    ULONGLONG fallbackKeyword;
    UCHAR fallbackLevel;
};

void TrimRight(std::wstring& s) {
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t')) s.pop_back();
}

std::wstring TdhString(const std::vector<BYTE>& buf, ULONG offset) {
    if (offset == 0 || offset >= buf.size()) return {};
    const wchar_t* p = reinterpret_cast<const wchar_t*>(buf.data() + offset);
    size_t maxChars = (buf.size() - offset) / sizeof(wchar_t);
    std::wstring s(p, wcsnlen(p, maxChars));
    TrimRight(s);
    return s;
}

// 이름이 suffix로 끝나는 키워드 값을 찾는다 (예: "Microsoft-Windows-DxgKrnl/Performance")
ULONGLONG FindKeywordBySuffix(const GUID& guid, const wchar_t* suffix, ULONGLONG fallback) {
    GUID g = guid;
    ULONG size = 0;
    if (TdhEnumerateProviderFieldInformation(&g, EventKeywordInformation, nullptr, &size) != ERROR_INSUFFICIENT_BUFFER)
        return fallback;
    std::vector<BYTE> buf(size);
    auto* fa = reinterpret_cast<PROVIDER_FIELD_INFOARRAY*>(buf.data());
    if (TdhEnumerateProviderFieldInformation(&g, EventKeywordInformation, fa, &size) != ERROR_SUCCESS)
        return fallback;
    const size_t suffixLen = wcslen(suffix);
    for (ULONG i = 0; i < fa->NumberOfElements; ++i) {
        std::wstring name = TdhString(buf, fa->FieldInfoArray[i].NameOffset);
        if (name.size() >= suffixLen && _wcsicmp(name.c_str() + name.size() - suffixLen, suffix) == 0)
            return fa->FieldInfoArray[i].Value;
    }
    return fallback;
}

void ResolveOne(ProviderPlan& plan, Wanted* wanted, size_t wantedCount, ULONGLONG stripKeyword) {
    std::vector<bool> found(wantedCount, false);
    ULONGLONG kw = 0;
    UCHAR level = TRACE_LEVEL_INFORMATION;

    GUID g = plan.guid;
    ULONG size = 0;
    if (TdhEnumerateManifestProviderEvents(&g, nullptr, &size) == ERROR_INSUFFICIENT_BUFFER && size > 0) {
        std::vector<BYTE> buf(size);
        auto* pei = reinterpret_cast<PROVIDER_EVENT_INFO*>(buf.data());
        if (TdhEnumerateManifestProviderEvents(&g, pei, &size) == ERROR_SUCCESS) {
            std::vector<BYTE> info;
            for (ULONG i = 0; i < pei->NumberOfEvents; ++i) {
                EVENT_DESCRIPTOR d = pei->EventDescriptorsArray[i];
                // 관심 있는 opcode만 조회해 TDH 호출 수를 줄인다
                bool opcodeOfInterest = false;
                for (size_t w = 0; w < wantedCount; ++w)
                    if (wanted[w].opcode == d.Opcode) opcodeOfInterest = true;
                if (!opcodeOfInterest) continue;

                ULONG s2 = 0;
                if (TdhGetManifestEventInformation(&g, &d, nullptr, &s2) != ERROR_INSUFFICIENT_BUFFER) continue;
                info.assign(s2, 0);
                auto* tei = reinterpret_cast<TRACE_EVENT_INFO*>(info.data());
                if (TdhGetManifestEventInformation(&g, &d, tei, &s2) != ERROR_SUCCESS) continue;
                std::wstring task = TdhString(info, tei->TaskNameOffset);
                for (size_t w = 0; w < wantedCount; ++w) {
                    if (d.Opcode == wanted[w].opcode && _wcsicmp(task.c_str(), wanted[w].task) == 0) {
                        *wanted[w].out = d.Id;
                        if (!found[w]) {
                            found[w] = true;
                            kw |= d.Keyword;
                            level = std::max(level, d.Level);
                        }
                    }
                }
            }
        }
    }

    bool all = true;
    for (size_t w = 0; w < wantedCount; ++w) {
        if (!found[w]) {
            all = false;
            *wanted[w].out = wanted[w].fallbackId;
            kw |= wanted[w].fallbackKeyword;
            level = std::max(level, wanted[w].fallbackLevel);
        }
    }

    plan.resolvedFromManifest = all;
    plan.anyKeyword = kw & ~stripKeyword;
    plan.level = level;
    plan.eventIds.clear();
    for (size_t w = 0; w < wantedCount; ++w) {
        USHORT id = *wanted[w].out;
        if (std::find(plan.eventIds.begin(), plan.eventIds.end(), id) == plan.eventIds.end())
            plan.eventIds.push_back(id);
    }
}

std::wstring GuidToString(const GUID& g) {
    wchar_t buf[64];
    swprintf_s(buf, L"{%08lX-%04hX-%04hX-%02X%02X-%02X%02X%02X%02X%02X%02X}", g.Data1, g.Data2, g.Data3,
               g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return buf;
}

void PrepareProps(std::vector<BYTE>& buf) {
    const size_t nameBytes = (wcslen(EtwCollector::kSessionName) + 1) * sizeof(wchar_t);
    buf.assign(sizeof(EVENT_TRACE_PROPERTIES) + nameBytes + 64, 0);
    auto* p = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(buf.data());
    p->Wnode.BufferSize = static_cast<ULONG>(buf.size());
    p->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    p->Wnode.ClientContext = 1; // QPC 타임스탬프
    p->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    p->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
}

template <typename T>
bool ReadAt(const EVENT_RECORD* rec, size_t offset, T* out) noexcept {
    if (rec->UserData == nullptr || offset + sizeof(T) > rec->UserDataLength) return false;
    std::memcpy(out, static_cast<const BYTE*>(rec->UserData) + offset, sizeof(T));
    return true;
}

size_t PointerSize(const EVENT_RECORD* rec) noexcept {
    return (rec->EventHeader.Flags & EVENT_HEADER_FLAG_32_BIT_HEADER) ? 4 : 8;
}

void SetPlan(ProviderPlan& p, const wchar_t* name, const GUID& g, UCHAR level, ULONGLONG kw,
             std::initializer_list<USHORT> list) {
    p.name = name;
    p.guid = g;
    p.level = level;
    p.anyKeyword = kw;
    p.eventIds.assign(list.begin(), list.end());
    p.resolvedFromManifest = false;
}

void AddAuxProviders(ResolvedProviders& rp) {
    SetPlan(rp.kproc, L"Microsoft-Windows-Kernel-Process", kKprocGuid, TRACE_LEVEL_INFORMATION, 0x50,
            {kKprocStart, kKprocStop, kKprocImageLoad, kKprocImageUnload});
    // TraceLogging 이벤트는 ID 가 모두 0 이라 ID 필터를 쓰지 않는다 (PID 필터만)
    SetPlan(rp.pcl, L"NVIDIA-PCL (Reflex)", kPclGuid, TRACE_LEVEL_VERBOSE, 0, {});
    SetPlan(rp.ipm, L"Intel-PresentMon", kIpmGuid, TRACE_LEVEL_INFORMATION, 0x21, {kIpmFrameType, kIpmAppPresentStart});
}

} // namespace

// ---------------------------------------------------------------------------
// Provider 해석
// ---------------------------------------------------------------------------
ResolvedProviders ResolveProviders() {
    ResolvedProviders rp;
    auto& ids = rp.ids;

    rp.dxgi.name = L"Microsoft-Windows-DXGI";
    rp.dxgi.guid = kDxgiGuid;
    {
        Wanted w[] = {
            {L"Present", kOpStart, &ids.dxgiPresentStart, 42, 0x8000000000000002ull, TRACE_LEVEL_INFORMATION},
            {L"Present", kOpStop, &ids.dxgiPresentStop, 43, 0x8000000000000002ull, TRACE_LEVEL_INFORMATION},
            {L"PresentMultiplaneOverlay", kOpStart, &ids.dxgiMpoStart, 55, 0x8000000000000002ull, TRACE_LEVEL_INFORMATION},
            {L"PresentMultiplaneOverlay", kOpStop, &ids.dxgiMpoStop, 56, 0x8000000000000002ull, TRACE_LEVEL_INFORMATION},
        };
        ResolveOne(rp.dxgi, w, std::size(w), 0);
    }

    rp.d3d9.name = L"Microsoft-Windows-D3D9";
    rp.d3d9.guid = kD3d9Guid;
    {
        Wanted w[] = {
            {L"Present", kOpStart, &ids.d3d9PresentStart, 1, 0x8000000000000002ull, TRACE_LEVEL_INFORMATION},
            {L"Present", kOpStop, &ids.d3d9PresentStop, 2, 0x8000000000000002ull, TRACE_LEVEL_INFORMATION},
        };
        ResolveOne(rp.d3d9, w, std::size(w), 0);
    }

    rp.dxgk.name = L"Microsoft-Windows-DxgKrnl";
    rp.dxgk.guid = kDxgkGuid;
    {
        const ULONGLONG perfKw = FindKeywordBySuffix(kDxgkGuid, L"/Performance", kDxgkPerformanceKeywordFallback);
        Wanted w[] = {
            {L"Present", kOpInfo, &ids.dxgkPresent, 184, 0x4000000008000001ull, TRACE_LEVEL_INFORMATION},
            {L"Flip", kOpInfo, &ids.dxgkFlip, 168, 0x4000000008000001ull, TRACE_LEVEL_INFORMATION},
            {L"Blit", kOpInfo, &ids.dxgkBlit, 166, 0x4000000008000001ull, TRACE_LEVEL_INFORMATION},
            {L"FlipMultiPlaneOverlay", kOpInfo, &ids.dxgkFlipMpo, 252, 0x4000000008000001ull, TRACE_LEVEL_INFORMATION},
        };
        ResolveOne(rp.dxgk, w, std::size(w), perfKw);
    }

    rp.dwm.name = L"Microsoft-Windows-Dwm-Core";
    rp.dwm.guid = kDwmGuid;
    {
        Wanted w[] = {
            {L"SCHEDULE_PRESENT", kOpStart, &ids.dwmSchedulePresent, 15, 0x8000000000000080ull, TRACE_LEVEL_INFORMATION},
        };
        ResolveOne(rp.dwm, w, std::size(w), 0);
    }
    AddAuxProviders(rp);
    return rp;
}

ResolvedProviders BuiltinProviders() {
    // Windows 10/11 매니페스트에서 검증된 값 (Intel PresentMon 과 동일한 ID). TDH 매니페스트 파싱은
    // 시작 시간과 메모리(최대 수 MB)를 크게 늘리므로 실행 시에는 쓰지 않고, --list-events / 단위 테스트에서
    // 이 값이 실제 매니페스트와 일치하는지만 확인한다.
    ResolvedProviders rp;
    auto& ids = rp.ids;
    ids.dxgiPresentStart = 42;
    ids.dxgiPresentStop = 43;
    ids.dxgiMpoStart = 55;
    ids.dxgiMpoStop = 56;
    ids.d3d9PresentStart = 1;
    ids.d3d9PresentStop = 2;
    ids.dxgkPresent = 184;
    ids.dxgkFlip = 168;
    ids.dxgkBlit = 166;
    ids.dxgkFlipMpo = 252;
    ids.dwmSchedulePresent = 15;

    constexpr UCHAR kInfo = TRACE_LEVEL_INFORMATION;
    SetPlan(rp.dxgi, L"Microsoft-Windows-DXGI", kDxgiGuid, kInfo, 0x8000000000000002ull, {42, 43, 55, 56});
    SetPlan(rp.d3d9, L"Microsoft-Windows-D3D9", kD3d9Guid, kInfo, 0x8000000000000002ull, {1, 2});
    // Base | Present (Performance 채널 키워드 제외)
    SetPlan(rp.dxgk, L"Microsoft-Windows-DxgKrnl", kDxgkGuid, kInfo, 0x0000000008000001ull, {184, 168, 166, 252});
    SetPlan(rp.dwm, L"Microsoft-Windows-Dwm-Core", kDwmGuid, kInfo, 0x8000000000000080ull, {15});
    AddAuxProviders(rp);
    return rp;
}

std::wstring DescribeProviders(const ResolvedProviders& rp) {
    std::wstring s;
    wchar_t line[512];
    for (const ProviderPlan* p : {&rp.dxgi, &rp.d3d9, &rp.dxgk, &rp.dwm, &rp.kproc, &rp.pcl, &rp.ipm}) {
        swprintf_s(line, L"%-28s %s  level=%u  keyword=0x%016llX  source=%s\n    event ids:", p->name,
                   GuidToString(p->guid).c_str(), p->level, p->anyKeyword,
                   p->resolvedFromManifest ? L"manifest(TDH)" : L"built-in");
        s += line;
        for (USHORT id : p->eventIds) {
            swprintf_s(line, L" %u", id);
            s += line;
        }
        s += L"\n";
    }
    const auto& i = rp.ids;
    swprintf_s(line,
               L"map: DXGI Present %u/%u, MPO %u/%u | D3D9 Present %u/%u | DxgKrnl Present %u Flip %u Blit %u FlipMPO %u | "
               L"DWM SCHEDULE_PRESENT %u\n",
               i.dxgiPresentStart, i.dxgiPresentStop, i.dxgiMpoStart, i.dxgiMpoStop, i.d3d9PresentStart,
               i.d3d9PresentStop, i.dxgkPresent, i.dxgkFlip, i.dxgkBlit, i.dxgkFlipMpo, i.dwmSchedulePresent);
    s += line;
    return s;
}

// ---------------------------------------------------------------------------
// 세션 수명 관리
// ---------------------------------------------------------------------------
EtwCollector::~EtwCollector() { Stop(); }

bool EtwCollector::StopSessionByName() {
    std::vector<BYTE> buf;
    PrepareProps(buf);
    return ControlTraceW(0, kSessionName, reinterpret_cast<EVENT_TRACE_PROPERTIES*>(buf.data()),
                         EVENT_TRACE_CONTROL_STOP) == ERROR_SUCCESS;
}

bool EtwCollector::Start(std::wstring* error) {
    if (session_ != 0) return true;
    enableLog_.clear();

    // 4.1 고아 세션 방지: 비정상 종료로 남은 동일 이름 세션을 먼저 정리한다.
    if (StopSessionByName()) enableLog_ += L"잔여(고아) ETW 세션을 발견해 정리했습니다.\n";

    providers_ = BuiltinProviders();
    dwmFilter_.Reset();
    dwmFilter_.SetFrequency(QpcFrequency());

    ULONG st = ERROR_SUCCESS;
    // 코어별 버퍼 대신 공용 버퍼 하나 (EVENT_TRACE_NO_PER_PROCESSOR_BUFFERING): 초당 수백 개 수준이라 경합이 없고,
    // 코어 수만큼 버퍼를 잡지 않으며, Flush 때 Consumer 로 넘어오는 버퍼도 하나다 (이벤트도 시간순으로 온다).
    // 이 모드로 세션을 못 만들면 코어별 버퍼로 다시 시작한다.
    bool shared = !perCpuBuffers_;
    for (int attempt = 0; attempt < 3; ++attempt) {
        PrepareProps(propsBuf_);
        auto* p = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(propsBuf_.data());
        if (shared) p->LogFileMode |= EVENT_TRACE_NO_PER_PROCESSOR_BUFFERING;
        p->BufferSize = 8;       // KB. 저빈도 이벤트만 받으므로 작은 버퍼로 커널·Consumer 메모리 절감
        p->MinimumBuffers = 4;   // (코어별 버퍼면 ETW 가 CPU 수에 맞춰 자동 상향)
        p->MaximumBuffers = 64;
        p->FlushTimer = 1;       // 초. 추가로 매 갱신 주기마다 명시적으로 Flush 한다.
        st = StartTraceW(&session_, kSessionName, p);
        if (st == ERROR_ALREADY_EXISTS) {
            StopSessionByName();
            continue;
        }
        if (st != ERROR_SUCCESS && st != ERROR_ACCESS_DENIED && shared) {
            enableLog_ += L"공용 ETW 버퍼로 세션을 만들지 못해 코어별 버퍼로 다시 시작합니다.\n";
            shared = false;
            continue;
        }
        break;
    }
    sharedBuffers_ = st == ERROR_SUCCESS && shared;
    if (st == ERROR_SUCCESS) enableLog_ += sharedBuffers_ ? L"ETW 버퍼: 공용\n" : L"ETW 버퍼: 코어별\n";
    if (st != ERROR_SUCCESS) {
        session_ = 0;
        if (error) {
            wchar_t buf[256];
            if (st == ERROR_ACCESS_DENIED)
                swprintf_s(buf, L"ETW 세션을 시작할 수 없습니다 (ERROR_ACCESS_DENIED). 관리자 권한으로 실행해야 합니다.");
            else
                swprintf_s(buf, L"ETW 세션을 시작할 수 없습니다 (StartTrace 오류 %lu).", st);
            *error = buf;
        }
        return false;
    }

    int enabled = 0;
    for (int i = 0; i <= kDwm; ++i) {
        enabled_[i] = EnableProvider(Plan(i), nullptr, 0, true);
        if (enabled_[i]) ++enabled;
    }
    // 프로세스 DLL 감시는 측정 일시정지 중에도 켜 둔다 (게임 시작 시 불러오는 DLL 을 놓치지 않도록.
    // 프로세스 시작·종료와 DLL 로드 때만 생기는 드문 이벤트). PCL / Intel-PresentMon 은 대상별로 켠다.
    enabled_[kKproc] = EnableProvider(Plan(kKproc), nullptr, 0, true);
    // DLL 감시를 켠 다음에 스냅샷: 그 사이에 시작한 프로세스는 스냅샷에도 들고 시작 이벤트도 오는데,
    // 시작 이벤트가 오면 Consumer 가 목록에서 지우므로 "감시 뒤에 시작"으로 바르게 판정된다
    if (enabled_[kKproc]) SnapshotPreexisting();
    if (enabled == 0) {
        if (error) *error = L"ETW Provider를 하나도 활성화하지 못했습니다.\n" + enableLog_;
        Stop();
        return false;
    }

    EVENT_TRACE_LOGFILEW lf{};
    lf.LoggerName = const_cast<LPWSTR>(kSessionName);
    lf.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD | PROCESS_TRACE_MODE_RAW_TIMESTAMP;
    lf.EventRecordCallback = &EtwCollector::OnEventRecord;
    lf.Context = this;
    consumer_ = OpenTraceW(&lf);
    if (consumer_ == INVALID_PROCESSTRACE_HANDLE) {
        if (error) {
            wchar_t buf[128];
            swprintf_s(buf, L"OpenTrace 실패 (오류 %lu).", GetLastError());
            *error = buf;
        }
        Stop();
        return false;
    }

    thread_ = CreateThread(nullptr, 64 * 1024, &EtwCollector::ConsumerThreadMain, this,
                           STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!thread_) {
        if (error) *error = L"ETW Consumer 스레드를 만들 수 없습니다.";
        Stop();
        return false;
    }
    return true;
}

const ProviderPlan& EtwCollector::Plan(int i) const {
    switch (i) {
    case kDxgi: return providers_.dxgi;
    case kD3d9: return providers_.d3d9;
    case kDxgk: return providers_.dxgk;
    case kKproc: return providers_.kproc;
    case kPcl: return providers_.pcl;
    case kIpm: return providers_.ipm;
    default: return providers_.dwm;
    }
}

bool EtwCollector::IsPresentStopId(USHORT id) const {
    const EventIdMap& m = providers_.ids;
    return id == m.dxgiPresentStop || id == m.dxgiMpoStop || id == m.d3d9PresentStop;
}

bool EtwCollector::EnableProvider(const ProviderPlan& plan, const uint32_t* pids, size_t pidCount, bool log) {
    // EVENT_FILTER_TYPE_EVENT_ID: 필요한 이벤트 ID만 세션으로 전달 (Windows 8.1+). ID 목록이 없으면(TraceLogging) PID 필터만.
    // DXGI / D3D9 Present 끝 이벤트는 대상이 DO_NOT_WAIT Present 를 쓸 때만 받는다 (UpdatePresentStop)
    const bool presentProvider = &plan == &providers_.dxgi || &plan == &providers_.d3d9;
    const bool skipStop = presentProvider && !presentStop_.load(std::memory_order_relaxed);
    BYTE idBuf[offsetof(EVENT_FILTER_EVENT_ID, Events) + sizeof(USHORT) * MAX_EVENT_FILTER_EVENT_ID_COUNT]{};
    auto* f = reinterpret_cast<EVENT_FILTER_EVENT_ID*>(idBuf);
    f->FilterIn = TRUE;
    size_t count = 0;
    for (USHORT id : plan.eventIds) {
        if (count == MAX_EVENT_FILTER_EVENT_ID_COUNT) break;
        if (skipStop && IsPresentStopId(id)) continue;
        f->Events[count++] = id;
    }
    f->Count = static_cast<USHORT>(count);
    const bool idFilter = count > 0;

    // EVENT_FILTER_TYPE_PID: 사용자 모드 Provider 는 대상 프로세스 안에서 걸러져, 다른 프로세스
    // (백그라운드 게임·브라우저 등)의 이벤트가 아예 기록·전달되지 않는다 (최대 8개 PID).
    ULONG pidBuf[MAX_EVENT_FILTER_PID_COUNT]{};
    const size_t npid = std::min<size_t>(pidCount, MAX_EVENT_FILTER_PID_COUNT);
    for (size_t i = 0; i < npid; ++i) pidBuf[i] = pids[i];

    // fd[0] = 이벤트 ID, fd[1] = PID. ID 필터가 없으면 PID 필터만 앞에 둔다.
    EVENT_FILTER_DESCRIPTOR fd[2]{};
    EVENT_FILTER_DESCRIPTOR* idDesc = &fd[0];
    EVENT_FILTER_DESCRIPTOR* pidDesc = idFilter ? &fd[1] : &fd[0];
    if (idFilter) {
        idDesc->Ptr = reinterpret_cast<ULONGLONG>(idBuf);
        idDesc->Size = static_cast<ULONG>(offsetof(EVENT_FILTER_EVENT_ID, Events) + sizeof(USHORT) * count);
        idDesc->Type = EVENT_FILTER_TYPE_EVENT_ID;
    }
    pidDesc->Ptr = reinterpret_cast<ULONGLONG>(pidBuf);
    pidDesc->Size = static_cast<ULONG>(sizeof(ULONG) * npid);
    pidDesc->Type = EVENT_FILTER_TYPE_PID;

    GUID g = plan.guid;
    auto enable = [&](ULONG filters) {
        ENABLE_TRACE_PARAMETERS params{};
        params.Version = ENABLE_TRACE_PARAMETERS_VERSION_2;
        params.EnableFilterDesc = filters ? fd : nullptr;
        params.FilterDescCount = filters;
        return EnableTraceEx2(session_, &g, EVENT_CONTROL_CODE_ENABLE_PROVIDER, plan.level, plan.anyKeyword, 0, 0,
                              &params);
    };
    const ULONG idCount = idFilter ? 1 : 0;
    const wchar_t* mode = idFilter ? L"event-id + pid filter" : L"pid filter";
    bool pidUsed = npid > 0;
    ULONG st = pidUsed ? enable(idCount + 1) : ERROR_INVALID_PARAMETER;
    if (st != ERROR_SUCCESS && idFilter) {
        pidUsed = false;
        st = enable(1);
        mode = L"event-id filter";
    }
    if (st != ERROR_SUCCESS) {
        st = enable(0); // 필터 미지원 환경: 콜백에서 ID·PID 로 거른다
        mode = L"no filter";
    }
    if (log) {
        wchar_t line[256];
        swprintf_s(line, L"%s: %s%s%s\n", plan.name, st == ERROR_SUCCESS ? L"enabled (" : L"FAILED",
                   st == ERROR_SUCCESS ? mode : L"", st == ERROR_SUCCESS ? L")" : L"");
        enableLog_ += line;
    }
    lastPidFiltered_ = st == ERROR_SUCCESS && pidUsed;
    return st == ERROR_SUCCESS;
}

void EtwCollector::DisableProvider(int i) {
    if (session_ == 0 || !enabled_[i]) return;
    GUID g = Plan(i).guid;
    EnableTraceEx2(session_, &g, EVENT_CONTROL_CODE_DISABLE_PROVIDER, 0, 0, 0, 0, nullptr);
    enabled_[i] = false;
}

void EtwCollector::EnableForTarget(int i) {
    DisableProvider(i); // 필터 교체를 확실히 하기 위해 끄고 다시 켠다
    enabled_[i] = EnableProvider(Plan(i), filterPidCount_ ? filterPids_ : nullptr, filterPidCount_, false);
}

bool EtwCollector::ConfigureTarget(const uint32_t* pids, size_t count) {
    if (session_ == 0) return false;
    // 새 대상은 Present 시작 이벤트만으로 시작한다 (DO_NOT_WAIT 를 쓰면 UpdatePresentStop 이 끝 이벤트를 켠다)
    presentStop_.store(false, std::memory_order_relaxed);
    sawDoNotWait_.store(false, std::memory_order_relaxed);
    // PID 가 8개를 넘으면(브라우저 등) Provider 측 필터를 쓰지 않고 콜백에서 거른다
    const bool usePidFilter = count > 0 && count <= MAX_EVENT_FILTER_PID_COUNT;
    filterPidCount_ = usePidFilter ? count : 0;
    for (size_t k = 0; k < filterPidCount_; ++k) filterPids_[k] = pids[k];
    bool pidFiltered = usePidFilter;
    for (int i : {kDxgi, kD3d9}) {
        EnableForTarget(i);
        pidFiltered = pidFiltered && lastPidFiltered_;
    }
    for (int i : {kDxgk, kDwm})
        if (!enabled_[i]) enabled_[i] = EnableProvider(Plan(i), nullptr, 0, false);
    if (wantIpm_) EnableForTarget(kIpm);
    else DisableProvider(kIpm);
    if (wantPcl_) EnableForTarget(kPcl);
    else DisableProvider(kPcl);
    return pidFiltered;
}

void EtwCollector::SetFrameGenProviders(bool ipm, bool pcl) {
    if (session_ == 0) return;
    if (ipm != wantIpm_) {
        wantIpm_ = ipm;
        if (ipm) EnableForTarget(kIpm);
        else DisableProvider(kIpm);
    }
    if (pcl != wantPcl_) {
        wantPcl_ = pcl;
        if (pcl) EnableForTarget(kPcl);
        else DisableProvider(kPcl);
    }
}

bool EtwCollector::NarrowTargetFilter(uint32_t lockedPid, const uint32_t* pids, size_t count) {
    // 이미 PID 필터가 걸려 있으면(대상 프로세스 8개 이하) 할 일이 없다
    if (session_ == 0 || filterPidCount_ != 0 || lockedPid == 0) return false;
    // 잠긴 PID 를 맨 앞에, 나머지는 트리 순서대로 8개까지. 같은 Tier 의 다른 PID 로 갈아타는 경우는
    // 이 안에서만 가능해지지만, 화면 프레임을 내는 프로세스는 잠긴 PID 하나라 측정에는 영향이 없다
    size_t n = 0;
    filterPids_[n++] = lockedPid;
    for (size_t k = 0; k < count && n < MAX_EVENT_FILTER_PID_COUNT; ++k)
        if (pids[k] != 0 && pids[k] != lockedPid) filterPids_[n++] = pids[k];
    filterPidCount_ = n;
    EnableForTarget(kDxgi);
    EnableForTarget(kD3d9);
    if (wantIpm_) EnableForTarget(kIpm);
    if (wantPcl_) EnableForTarget(kPcl);
    return true;
}

bool EtwCollector::UpdatePresentStop() {
    if (presentStop_.load(std::memory_order_relaxed) || !sawDoNotWait_.load(std::memory_order_acquire)) return false;
    presentStop_.store(true, std::memory_order_release); // 이후 DO_NOT_WAIT Present 는 끝 이벤트로 성공을 확인한다
    if (session_ != 0) {
        EnableForTarget(kDxgi);
        EnableForTarget(kD3d9);
    }
    return true;
}

void EtwCollector::TrimProviders(int lockedTier) {
    // 런타임 Present(DXGI/D3D9)로 잠기면 커널·DWM 이벤트가 필요 없고, DxgKrnl 로 잠기면 DWM 이 필요 없다.
    // (더 높은 Tier 로의 승격을 위해 DXGI/D3D9 는 계속 켜 둔다)
    if (lockedTier <= 0) DisableProvider(kDxgk);
    if (lockedTier <= 1) DisableProvider(kDwm);
}

void EtwCollector::DisableAll() {
    for (int i = 0; i < kProviderCount; ++i)
        if (i != kKproc) DisableProvider(i);
}

uint32_t EtwCollector::TechForPids(const uint32_t* sortedPids, size_t count) const {
    uint32_t mask = 0;
    for (const auto& slot : techSlots_) {
        const uint64_t v = slot.load(std::memory_order_acquire);
        const uint32_t pid = static_cast<uint32_t>(v >> 32);
        if (pid != 0 && std::binary_search(sortedPids, sortedPids + count, pid)) mask |= static_cast<uint32_t>(v);
    }
    return TechFromDllMask(mask);
}

void EtwCollector::SnapshotPreexisting() {
    for (auto& s : preexisting_) s.store(0, std::memory_order_relaxed);
    preCount_ = 0;
    preOverflow_ = false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        preOverflow_ = true; // 목록을 모르면 예비 판단(순환 기록)을 쓴다
        return;
    }
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == 0) continue;
            if (preCount_ == kPreSlots) {
                preOverflow_ = true;
                break;
            }
            preexisting_[preCount_++].store(pe.th32ProcessID, std::memory_order_relaxed);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    std::atomic_thread_fence(std::memory_order_release); // Consumer 시작 전에 채워 둔다
}

void EtwCollector::ForgetPreexisting(uint32_t pid) noexcept {
    for (size_t i = 0; i < preCount_; ++i)
        if (preexisting_[i].load(std::memory_order_relaxed) == pid) preexisting_[i].store(0, std::memory_order_release);
}

bool EtwCollector::StartedAfterImageWatch(uint32_t pid) const {
    // 프로세스 핸들을 열지 않는다. 감시 시작 때 있던 프로세스 목록에 없으면 감시 뒤에 시작한 것이다.
    // (그 PID 의 옛 프로세스가 끝나고 PID 가 재사용됐다면 종료·시작 이벤트로 이미 목록에서 빠졌다.
    //  이벤트가 아직 안 왔으면 "모름" = Reflex 마커를 받는 안전한 쪽으로 판단하고, 매 주기 다시 본다)
    if (!enabled_[kKproc] || pid == 0) return false;
    for (size_t i = 0; i < preCount_; ++i)
        if (preexisting_[i].load(std::memory_order_acquire) == pid) return false;
    if (!preOverflow_) return true;
    // 프로세스가 너무 많아 목록이 넘쳤으면: 감시 시작 후 본 시작 이벤트 기록(최근 512개)에 있을 때만 확실하다
    for (const auto& s : started_)
        if (s.load(std::memory_order_acquire) == pid) return true;
    return false;
}

size_t EtwCollector::PreexistingCount() const {
    size_t n = 0;
    for (size_t i = 0; i < preCount_; ++i)
        if (preexisting_[i].load(std::memory_order_relaxed) != 0) ++n;
    return n;
}

int EtwCollector::EnabledCount() const {
    int n = 0;
    for (bool e : enabled_) n += e ? 1 : 0;
    return n;
}

void EtwCollector::Stop() {
    if (session_ != 0) {
        PrepareProps(propsBuf_);
        ControlTraceW(session_, nullptr, reinterpret_cast<EVENT_TRACE_PROPERTIES*>(propsBuf_.data()),
                      EVENT_TRACE_CONTROL_STOP);
        session_ = 0;
    }
    if (thread_) {
        if (WaitForSingleObject(thread_, 3000) == WAIT_TIMEOUT && consumer_ != INVALID_PROCESSTRACE_HANDLE) {
            CloseTrace(consumer_);
            consumer_ = INVALID_PROCESSTRACE_HANDLE;
            WaitForSingleObject(thread_, 2000);
        }
        CloseHandle(thread_);
        thread_ = nullptr;
    }
    if (consumer_ != INVALID_PROCESSTRACE_HANDLE) {
        CloseTrace(consumer_);
        consumer_ = INVALID_PROCESSTRACE_HANDLE;
    }
}

void EtwCollector::Flush() {
    if (session_ == 0) return;
    PrepareProps(propsBuf_);
    ControlTraceW(session_, nullptr, reinterpret_cast<EVENT_TRACE_PROPERTIES*>(propsBuf_.data()),
                  EVENT_TRACE_CONTROL_FLUSH);
}

EtwCollector::Stats EtwCollector::GetStats() {
    Stats s;
    s.callbacks = callbacks_.load(std::memory_order_relaxed);
    s.pushed = pushed_.load(std::memory_order_relaxed);
    s.dropped = dropped_.load(std::memory_order_relaxed);
    s.dwmDuplicates = dwmDuplicates_.load(std::memory_order_relaxed);
    s.dwmOtherOutput = dwmOtherOutput_.load(std::memory_order_relaxed);
    s.markers = markers_.load(std::memory_order_relaxed);
    s.frameTypes = frameTypes_.load(std::memory_order_relaxed);
    if (session_ != 0) {
        PrepareProps(propsBuf_);
        auto* p = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(propsBuf_.data());
        if (ControlTraceW(session_, nullptr, p, EVENT_TRACE_CONTROL_QUERY) == ERROR_SUCCESS) {
            s.etwEventsLost = p->EventsLost;
            s.etwBuffersLost = p->RealTimeBuffersLost;
            s.etwBuffers = p->NumberOfBuffers;
        }
    }
    return s;
}

DWORD WINAPI EtwCollector::ConsumerThreadMain(LPVOID param) {
    auto* self = static_cast<EtwCollector*>(param);
    SetThreadDescription(GetCurrentThread(), L"LiteFpsCounter ETW Consumer");
    TRACEHANDLE h = self->consumer_;
    ProcessTrace(&h, 1, nullptr, nullptr); // 세션이 중지될 때까지 블록
    return 0;
}

// ---------------------------------------------------------------------------
// 대상 PID 필터 (open addressing, 원자적 슬롯)
// ---------------------------------------------------------------------------
static inline size_t PidHash(uint32_t pid) { return static_cast<size_t>((pid * 2654435761u) >> 24); }

void EtwCollector::SetTargetPids(const uint32_t* pids, size_t count) {
    for (auto& s : pidSlots_) s.store(0, std::memory_order_relaxed);
    count = std::min(count, kMaxTargetPids);
    for (size_t k = 0; k < count; ++k) {
        const uint32_t pid = pids[k];
        if (pid == 0) continue;
        size_t i = PidHash(pid) & (kPidSlots - 1);
        for (size_t n = 0; n < kPidSlots; ++n) {
            uint32_t v = pidSlots_[i].load(std::memory_order_relaxed);
            if (v == pid) break;
            if (v == 0) {
                pidSlots_[i].store(pid, std::memory_order_release);
                break;
            }
            i = (i + 1) & (kPidSlots - 1);
        }
    }
}

bool EtwCollector::PidMatches(uint32_t pid) const noexcept {
    if (pid == 0) return false;
    size_t i = PidHash(pid) & (kPidSlots - 1);
    for (size_t n = 0; n < kPidSlots; ++n) {
        const uint32_t v = pidSlots_[i].load(std::memory_order_acquire);
        if (v == pid) return true;
        if (v == 0) return false;
        i = (i + 1) & (kPidSlots - 1);
    }
    return false;
}

// ---------------------------------------------------------------------------
// ETW 콜백 (Consumer 스레드). 동적 할당·락 금지.
// ---------------------------------------------------------------------------
void WINAPI EtwCollector::OnEventRecord(PEVENT_RECORD rec) {
    static_cast<EtwCollector*>(rec->UserContext)->HandleEvent(rec);
}

void EtwCollector::Push(uint64_t qpc, uint32_t pid, FrameKind kind, uint8_t frameType, uint8_t origin) noexcept {
    FrameEvent e{qpc, pid, kind, frameType, origin, 0};
    if (ring_.Push(e))
        pushed_.store(pushed_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    else
        dropped_.store(dropped_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
}

void EtwCollector::HandleEvent(const EVENT_RECORD* rec) noexcept {
    callbacks_.store(callbacks_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);

    const EVENT_HEADER& h = rec->EventHeader;
    const USHORT id = h.EventDescriptor.Id;
    const uint32_t pid = h.ProcessId;
    const uint32_t tid = h.ThreadId;
    const uint64_t ts = static_cast<uint64_t>(h.TimeStamp.QuadPart);
    const EventIdMap& ids = providers_.ids;

    switch (h.ProviderId.Data1) {
    case 0xCA11C036: { // DXGI
        if (!IsEqualGUID(h.ProviderId, kDxgiGuid)) return;
        if (id == ids.dxgiPresentStart || id == ids.dxgiMpoStart) {
            if (!PidMatches(pid)) return;
            PendingPresent& slot = dxgiPending_[PendingSlot(tid)];
            if (slot.tid == tid) slot.tid = 0; // 끝 이벤트를 못 받은 이전 Present 는 버린다
            uint32_t flags = 0;
            ReadAt(rec, PointerSize(rec), &flags);
            if (flags & kDxgiPresentTest) return; // 점검용 Present는 프레임이 아니다
            // 같은 스레드가 Present 직전에 남긴 Intel-PresentMon 프레임 종류 (실제/생성 프레임)
            uint8_t frameType = FrameTypeTag::None;
            PendingFrameType& ft = frameTypePending_[PendingSlot(tid)];
            if (ft.tid == tid) {
                frameType = ft.type;
                ft.tid = 0;
            }
            if (flags & kDxgiPresentDoNotWait) {
                sawDoNotWait_.store(true, std::memory_order_release);
                if (presentStop_.load(std::memory_order_acquire)) {
                    // 실패할 수 있는 Present: 끝 이벤트에서 성공을 확인하고 센다
                    slot.tid = tid;
                    slot.qpc = ts;
                    slot.frameType = frameType;
                    return;
                }
            }
            Push(ts, pid, FrameKind::Dxgi, frameType);
        } else if (id == ids.dxgiPresentStop || id == ids.dxgiMpoStop) {
            PendingPresent& slot = dxgiPending_[PendingSlot(tid)];
            if (slot.tid != tid) return;
            slot.tid = 0;
            int32_t hr = 0;
            ReadAt(rec, 0, &hr);
            if (hr < 0) return; // DXGI_ERROR_WAS_STILL_DRAWING 등 실패한 Present 제외
            Push(slot.qpc, pid, FrameKind::Dxgi, slot.frameType);
        }
        return;
    }
    case 0x22FB2CD6: // Microsoft-Windows-Kernel-Process
        if (IsEqualGUID(h.ProviderId, kKprocGuid)) HandleKernelProcess(rec);
        return;
    case 0x0D216F06: // NVIDIA PCL (Reflex 지연 마커)
        if (IsEqualGUID(h.ProviderId, kPclGuid) && PidMatches(pid)) HandlePcl(rec);
        return;
    case 0xECAA4712: { // Intel-PresentMon
        if (!IsEqualGUID(h.ProviderId, kIpmGuid) || !PidMatches(pid)) return;
        if (id == kIpmFrameType) {
            uint8_t type = 0;
            if (!ReadAt(rec, 4, &type)) return;
            frameTypes_.store(frameTypes_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
            PendingFrameType& ft = frameTypePending_[PendingSlot(tid)];
            ft.tid = tid;
            ft.type = type;
        } else if (id == kIpmAppPresentStart) {
            markers_.store(markers_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
            Push(ts, pid, FrameKind::AppMarker, 0, MarkerOrigin::IntelAppPresent);
        }
        return;
    }
    case 0x783ACA0A: { // D3D9
        if (!IsEqualGUID(h.ProviderId, kD3d9Guid)) return;
        if (id == ids.d3d9PresentStart) {
            if (!PidMatches(pid)) return;
            PendingPresent& slot = d3d9Pending_[PendingSlot(tid)];
            if (slot.tid == tid) slot.tid = 0;
            uint32_t flags = 0;
            ReadAt(rec, PointerSize(rec), &flags); // Present_Start: pSwapchain, Flags
            if (flags & kD3d9PresentDoNotWait) {
                sawDoNotWait_.store(true, std::memory_order_release);
                if (presentStop_.load(std::memory_order_acquire)) {
                    slot.tid = tid;
                    slot.qpc = ts;
                    return;
                }
            }
            Push(ts, pid, FrameKind::D3d9);
        } else if (id == ids.d3d9PresentStop) {
            PendingPresent& slot = d3d9Pending_[PendingSlot(tid)];
            if (slot.tid != tid) return;
            slot.tid = 0;
            int32_t hr = 0;
            ReadAt(rec, 0, &hr);
            if (hr < 0) return; // D3DERR_WASSTILLDRAWING 등
            Push(slot.qpc, pid, FrameKind::D3d9);
        }
        return;
    }
    case 0x802EC45A: { // DxgKrnl
        if (!IsEqualGUID(h.ProviderId, kDxgkGuid)) return;
        FrameKind kind;
        if (id == ids.dxgkPresent) kind = FrameKind::DxgkPresent;
        else if (id == ids.dxgkFlip) kind = FrameKind::DxgkFlip;
        else if (id == ids.dxgkBlit) kind = FrameKind::DxgkBlit;
        else if (id == ids.dxgkFlipMpo) kind = FrameKind::DxgkFlipMpo;
        else return;
        // DXGI/D3D9 소스로 잠긴 뒤에는 커널 이벤트가 필요 없다 (링 버퍼 트래픽·CPU 절감)
        if (!acceptKernel_.load(std::memory_order_relaxed)) return;
        if (!PidMatches(pid)) return;
        Push(ts, pid, kind);
        return;
    }
    case 0x9E9BBA3C: { // Dwm-Core (dwm.exe 에서만 발행)
        if (!IsEqualGUID(h.ProviderId, kDwmGuid)) return;
        if (id != ids.dwmSchedulePresent) return;
        if (!acceptDwm_.load(std::memory_order_relaxed)) return;
        // 페이로드: tCurrent, tPresent, cRefreshCurrent, cRefreshPresent (UINT64 ×4).
        // 목표 VBlank 카운터로 출력(모니터)별 스트림을 나누고, 대상 모니터 스트림만 센다.
        uint64_t targetRefresh = 0;
        ReadAt(rec, 24, &targetRefresh);
        switch (dwmFilter_.Process(ts, targetRefresh, dwmTargetHz_.load(std::memory_order_relaxed))) {
        case DwmStreamFilter::Result::Accept:
            Push(ts, pid, FrameKind::Dwm);
            break;
        case DwmStreamFilter::Result::Duplicate:
            dwmDuplicates_.store(dwmDuplicates_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
            break;
        case DwmStreamFilter::Result::OtherOutput:
            dwmOtherOutput_.store(dwmOtherOutput_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
            break;
        default:
            break;
        }
        return;
    }
    default:
        return;
    }
}

void EtwCollector::HandleKernelProcess(const EVENT_RECORD* rec) noexcept {
    const USHORT id = rec->EventHeader.EventDescriptor.Id;
    if (id == kKprocStart || id == kKprocStop) {
        // 페이로드 첫 필드 = ProcessID. PID 재사용에 대비해 시작·종료 모두 DLL 기록을 지운다
        uint32_t pid = 0;
        if (!ReadAt(rec, 0, &pid) || pid == 0) return;
        TechClear(pid);
        ForgetPreexisting(pid); // 감시 전부터 있던 그 프로세스는 끝났다 (시작 = 옛 프로세스가 끝나고 PID 재사용)
        if (id == kKprocStart) {
            started_[startedNext_].store(pid, std::memory_order_release);
            startedNext_ = (startedNext_ + 1) % kStartedSlots;
        }
        return;
    }
    if (id != kKprocImageLoad && id != kKprocImageUnload) return;
    // ImageLoad/Unload: ImageBase(ptr) ImageSize(ptr) ProcessID(u32) ImageCheckSum(u32) TimeDateStamp(u32)
    //                   DefaultBase(ptr) ImageName(wstring)
    const size_t ps = PointerSize(rec);
    uint32_t pid = 0;
    if (!ReadAt(rec, 2 * ps, &pid) || pid == 0) return;
    const size_t nameOff = 3 * ps + 12;
    if (rec->UserData == nullptr || nameOff >= rec->UserDataLength) return;
    wchar_t path[512];
    const size_t chars = std::min<size_t>((rec->UserDataLength - nameOff) / sizeof(wchar_t), std::size(path));
    std::memcpy(path, static_cast<const BYTE*>(rec->UserData) + nameOff, chars * sizeof(wchar_t));
    const uint32_t bit = KnownDllBit(path, chars);
    if (bit) TechUpdate(pid, bit, id == kKprocImageLoad);
}

void EtwCollector::HandlePcl(const EVENT_RECORD* rec) noexcept {
    // TraceLogging: 이벤트 이름·필드 배치가 확장 데이터(메타데이터)에 실려 온다
    for (USHORT i = 0; i < rec->ExtendedDataCount; ++i) {
        const EVENT_HEADER_EXTENDED_DATA_ITEM& x = rec->ExtendedData[i];
        if (x.ExtType != EVENT_HEADER_EXT_TYPE_EVENT_SCHEMA_TL) continue;
        PclMarker m;
        if (!ParsePclMarker(reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(x.DataPtr)), x.DataSize,
                            static_cast<const uint8_t*>(rec->UserData), rec->UserDataLength, &m))
            return;
        if (m.marker != kPclPresentStart) return;
        const uint32_t pid = rec->EventHeader.ProcessId;
        if (m.hasFrameId) {
            if (pid == pclLastPid_ && m.frameId == pclLastFrameId_) return; // 같은 프레임 중복 보고
            pclLastPid_ = pid;
            pclLastFrameId_ = m.frameId;
        }
        markers_.store(markers_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        Push(static_cast<uint64_t>(rec->EventHeader.TimeStamp.QuadPart), pid, FrameKind::AppMarker, 0,
             MarkerOrigin::ReflexPcl);
        return;
    }
}

void EtwCollector::TechUpdate(uint32_t pid, uint32_t bit, bool set) noexcept {
    size_t freeSlot = kTechSlots;
    for (size_t i = 0; i < kTechSlots; ++i) {
        const uint64_t v = techSlots_[i].load(std::memory_order_relaxed);
        const uint32_t p = static_cast<uint32_t>(v >> 32);
        if (p == pid) {
            const uint32_t mask = set ? (static_cast<uint32_t>(v) | bit) : (static_cast<uint32_t>(v) & ~bit);
            techSlots_[i].store(mask ? ((static_cast<uint64_t>(pid) << 32) | mask) : 0, std::memory_order_release);
            return;
        }
        if (p == 0 && freeSlot == kTechSlots) freeSlot = i;
    }
    if (set && freeSlot < kTechSlots)
        techSlots_[freeSlot].store((static_cast<uint64_t>(pid) << 32) | bit, std::memory_order_release);
}

void EtwCollector::TechClear(uint32_t pid) noexcept {
    for (auto& slot : techSlots_)
        if (static_cast<uint32_t>(slot.load(std::memory_order_relaxed) >> 32) == pid)
            slot.store(0, std::memory_order_release);
}

} // namespace lfc
