#include "etw_collector.h"

#include <tdh.h>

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

constexpr UCHAR kOpInfo = 0;   // win:Info
constexpr UCHAR kOpStart = 1;  // win:Start
constexpr UCHAR kOpStop = 2;   // win:Stop

constexpr uint32_t kDxgiPresentTest = 0x00000001; // DXGI_PRESENT_TEST: 화면에 표시되지 않는 점검용 Present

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

    auto plan = [](ProviderPlan& p, const wchar_t* name, const GUID& g, ULONGLONG kw, std::initializer_list<USHORT> list) {
        p.name = name;
        p.guid = g;
        p.level = TRACE_LEVEL_INFORMATION;
        p.anyKeyword = kw;
        p.eventIds.assign(list.begin(), list.end());
        p.resolvedFromManifest = false;
    };
    plan(rp.dxgi, L"Microsoft-Windows-DXGI", kDxgiGuid, 0x8000000000000002ull, {42, 43, 55, 56});
    plan(rp.d3d9, L"Microsoft-Windows-D3D9", kD3d9Guid, 0x8000000000000002ull, {1, 2});
    // Base | Present (Performance 채널 키워드 제외)
    plan(rp.dxgk, L"Microsoft-Windows-DxgKrnl", kDxgkGuid, 0x0000000008000001ull, {184, 168, 166, 252});
    plan(rp.dwm, L"Microsoft-Windows-Dwm-Core", kDwmGuid, 0x8000000000000080ull, {15});
    return rp;
}

std::wstring DescribeProviders(const ResolvedProviders& rp) {
    std::wstring s;
    wchar_t line[512];
    for (const ProviderPlan* p : {&rp.dxgi, &rp.d3d9, &rp.dxgk, &rp.dwm}) {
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
    for (int attempt = 0; attempt < 2; ++attempt) {
        PrepareProps(propsBuf_);
        auto* p = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(propsBuf_.data());
        p->BufferSize = 8;       // KB. 저빈도 이벤트만 받으므로 작은 버퍼로 커널·Consumer 메모리 절감
        p->MinimumBuffers = 4;   // (ETW 가 CPU 수에 맞춰 자동 상향)
        p->MaximumBuffers = 64;
        p->FlushTimer = 1;       // 초. 추가로 매 갱신 주기마다 명시적으로 Flush 한다.
        st = StartTraceW(&session_, kSessionName, p);
        if (st == ERROR_ALREADY_EXISTS) {
            StopSessionByName();
            continue;
        }
        break;
    }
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
    for (int i = 0; i < kProviderCount; ++i) {
        enabled_[i] = EnableProvider(Plan(i), nullptr, 0, true);
        if (enabled_[i]) ++enabled;
    }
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
    default: return providers_.dwm;
    }
}

bool EtwCollector::EnableProvider(const ProviderPlan& plan, const uint32_t* pids, size_t pidCount, bool log) {
    // EVENT_FILTER_TYPE_EVENT_ID: 필요한 이벤트 ID만 세션으로 전달 (Windows 8.1+)
    const size_t count = std::min<size_t>(plan.eventIds.size(), MAX_EVENT_FILTER_EVENT_ID_COUNT);
    BYTE idBuf[offsetof(EVENT_FILTER_EVENT_ID, Events) + sizeof(USHORT) * MAX_EVENT_FILTER_EVENT_ID_COUNT]{};
    auto* f = reinterpret_cast<EVENT_FILTER_EVENT_ID*>(idBuf);
    f->FilterIn = TRUE;
    f->Count = static_cast<USHORT>(count);
    for (size_t i = 0; i < count; ++i) f->Events[i] = plan.eventIds[i];

    // EVENT_FILTER_TYPE_PID: 사용자 모드 Provider 는 대상 프로세스 안에서 걸러져, 다른 프로세스
    // (백그라운드 게임·브라우저 등)의 이벤트가 아예 기록·전달되지 않는다 (최대 8개 PID).
    ULONG pidBuf[MAX_EVENT_FILTER_PID_COUNT]{};
    const size_t npid = std::min<size_t>(pidCount, MAX_EVENT_FILTER_PID_COUNT);
    for (size_t i = 0; i < npid; ++i) pidBuf[i] = pids[i];

    EVENT_FILTER_DESCRIPTOR fd[2]{};
    fd[0].Ptr = reinterpret_cast<ULONGLONG>(idBuf);
    fd[0].Size = static_cast<ULONG>(offsetof(EVENT_FILTER_EVENT_ID, Events) + sizeof(USHORT) * std::max<size_t>(count, 1));
    fd[0].Type = EVENT_FILTER_TYPE_EVENT_ID;
    fd[1].Ptr = reinterpret_cast<ULONGLONG>(pidBuf);
    fd[1].Size = static_cast<ULONG>(sizeof(ULONG) * npid);
    fd[1].Type = EVENT_FILTER_TYPE_PID;

    GUID g = plan.guid;
    auto enable = [&](ULONG filters) {
        ENABLE_TRACE_PARAMETERS params{};
        params.Version = ENABLE_TRACE_PARAMETERS_VERSION_2;
        params.EnableFilterDesc = filters ? fd : nullptr;
        params.FilterDescCount = filters;
        return EnableTraceEx2(session_, &g, EVENT_CONTROL_CODE_ENABLE_PROVIDER, plan.level, plan.anyKeyword, 0, 0,
                              &params);
    };
    const wchar_t* mode = L"event-id + pid filter";
    bool pidUsed = npid > 0;
    ULONG st = pidUsed ? enable(2) : ERROR_INVALID_PARAMETER;
    if (st != ERROR_SUCCESS) {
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

bool EtwCollector::ConfigureTarget(const uint32_t* pids, size_t count) {
    if (session_ == 0) return false;
    // PID 가 8개를 넘으면(브라우저 등) Provider 측 필터를 쓰지 않고 콜백에서 거른다
    const bool usePidFilter = count > 0 && count <= MAX_EVENT_FILTER_PID_COUNT;
    bool pidFiltered = usePidFilter;
    for (int i : {kDxgi, kD3d9}) {
        DisableProvider(i); // 필터 교체를 확실히 하기 위해 끄고 다시 켠다
        enabled_[i] = EnableProvider(Plan(i), usePidFilter ? pids : nullptr, usePidFilter ? count : 0, false);
        pidFiltered = pidFiltered && lastPidFiltered_;
    }
    for (int i : {kDxgk, kDwm})
        if (!enabled_[i]) enabled_[i] = EnableProvider(Plan(i), nullptr, 0, false);
    return pidFiltered;
}

void EtwCollector::TrimProviders(int lockedTier) {
    // 런타임 Present(DXGI/D3D9)로 잠기면 커널·DWM 이벤트가 필요 없고, DxgKrnl 로 잠기면 DWM 이 필요 없다.
    // (더 높은 Tier 로의 승격을 위해 DXGI/D3D9 는 계속 켜 둔다)
    if (lockedTier <= 0) DisableProvider(kDxgk);
    if (lockedTier <= 1) DisableProvider(kDwm);
}

void EtwCollector::DisableAll() {
    for (int i = 0; i < kProviderCount; ++i) DisableProvider(i);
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
    if (session_ != 0) {
        PrepareProps(propsBuf_);
        auto* p = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(propsBuf_.data());
        if (ControlTraceW(session_, nullptr, p, EVENT_TRACE_CONTROL_QUERY) == ERROR_SUCCESS) {
            s.etwEventsLost = p->EventsLost;
            s.etwBuffersLost = p->RealTimeBuffersLost;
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

void EtwCollector::Push(uint64_t qpc, uint32_t pid, FrameKind kind) noexcept {
    FrameEvent e{qpc, pid, kind, {}};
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
            uint32_t flags = 0;
            if (ReadAt(rec, PointerSize(rec), &flags) && (flags & kDxgiPresentTest)) {
                if (slot.tid == tid) slot.tid = 0; // 점검용 Present는 프레임이 아니다
                return;
            }
            slot.tid = tid;
            slot.qpc = ts;
        } else if (id == ids.dxgiPresentStop || id == ids.dxgiMpoStop) {
            PendingPresent& slot = dxgiPending_[PendingSlot(tid)];
            if (slot.tid != tid) return;
            slot.tid = 0;
            int32_t hr = 0;
            ReadAt(rec, 0, &hr);
            if (hr < 0) return; // DXGI_ERROR_WAS_STILL_DRAWING 등 실패한 Present 제외
            Push(slot.qpc, pid, FrameKind::Dxgi);
        }
        return;
    }
    case 0x783ACA0A: { // D3D9
        if (!IsEqualGUID(h.ProviderId, kD3d9Guid)) return;
        if (id == ids.d3d9PresentStart) {
            if (!PidMatches(pid)) return;
            PendingPresent& slot = d3d9Pending_[PendingSlot(tid)];
            slot.tid = tid;
            slot.qpc = ts;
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

} // namespace lfc
