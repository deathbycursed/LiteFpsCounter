#include "target_tracker.h"

#include <tlhelp32.h>

#include <algorithm>

namespace lfc {

namespace {

TargetTracker::ForegroundCallback g_onForeground = nullptr;
TargetTracker::TargetWindowCallback g_onTargetWindow = nullptr;

// 측정 제외 창 클래스: 작업표시줄/바탕화면/Alt-Tab/메뉴 등
constexpr const wchar_t* kIgnoredClasses[] = {
    L"Shell_TrayWnd",
    L"Shell_SecondaryTrayWnd",
    L"Progman",
    L"WorkerW",
    L"NotifyIconOverflowWindow",
    L"TopLevelWindowForOverflowXamlIsland",
    L"XamlExplorerHostIslandWindow",
    L"MultitaskingViewFrame",
    L"ForegroundStaging",
    L"TaskListThumbnailWnd",
    L"#32768", // 팝업 메뉴
};

// 측정 제외 프로세스: 시작 메뉴/검색/셸 호스트 등
constexpr const wchar_t* kIgnoredExes[] = {
    L"StartMenuExperienceHost.exe",
    L"SearchHost.exe",
    L"SearchApp.exe",
    L"SearchUI.exe",
    L"ShellExperienceHost.exe",
    L"ShellHost.exe",
    L"LockApp.exe",
    L"TextInputHost.exe",
};

// 프로세스 스냅샷. 실행 파일 이름은 한 문자열 풀에 이어 붙여 둔다
// (항목마다 MAX_PATH 배열을 두면 프로세스 500개에 270 KB → 이 방식은 약 25 KB).
struct ProcEntry {
    uint32_t pid;
    uint32_t ppid;
    uint32_t nameOff; // ProcList::names 안 위치 (NUL 로 끝남)
};

struct ProcList {
    std::vector<ProcEntry> procs;
    std::wstring names;
    const wchar_t* Name(const ProcEntry& e) const { return names.c_str() + e.nameOff; }
};

bool Snapshot(ProcList* out, bool withNames) {
    out->procs.clear();
    out->names.clear();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    out->procs.reserve(512);
    if (withNames) out->names.reserve(512 * 20);
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            ProcEntry e{pe.th32ProcessID, pe.th32ParentProcessID, 0};
            if (withNames) {
                e.nameOff = static_cast<uint32_t>(out->names.size());
                out->names.append(pe.szExeFile);
                out->names.push_back(L'\0');
            }
            out->procs.push_back(e);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    if (!withNames) out->names.assign(1, L'\0'); // Name() 은 빈 문자열
    return true;
}

const ProcEntry* FindProc(const ProcList& list, uint32_t pid) {
    for (const auto& p : list.procs)
        if (p.pid == pid) return &p;
    return nullptr;
}

void BuildTree(const ProcList& list, uint32_t root, std::vector<uint32_t>* out) {
    constexpr size_t kMax = 128;
    out->clear();
    out->push_back(root);
    for (size_t i = 0; i < out->size() && out->size() < kMax; ++i) {
        const uint32_t parent = (*out)[i];
        for (const auto& p : list.procs) {
            if (p.ppid != parent || p.pid == parent || p.pid == 0) continue;
            if (std::find(out->begin(), out->end(), p.pid) != out->end()) continue;
            out->push_back(p.pid);
            if (out->size() >= kMax) break;
        }
    }
}

struct CoreWindowSearch {
    DWORD hostPid;
    DWORD foundPid;
};

BOOL CALLBACK FindCoreWindow(HWND child, LPARAM lp) {
    auto* s = reinterpret_cast<CoreWindowSearch*>(lp);
    wchar_t cls[64];
    if (GetClassNameW(child, cls, static_cast<int>(std::size(cls))) && wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0) {
        DWORD pid = 0;
        GetWindowThreadProcessId(child, &pid);
        if (pid != 0 && pid != s->hostPid) {
            s->foundPid = pid;
            return FALSE;
        }
    }
    return TRUE;
}

} // namespace

bool TargetTracker::Install(ForegroundCallback onForeground, TargetWindowCallback onTargetWindow) {
    g_onForeground = onForeground;
    g_onTargetWindow = onTargetWindow;
    // 폴링 없이 포그라운드 전환 시에만 통지 (WINEVENT_OUTOFCONTEXT: DLL 주입 없음)
    fgHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, &TargetTracker::WinEventProc,
                              0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    return fgHook_ != nullptr;
}

void TargetTracker::Uninstall() {
    SetLiveMove(false);
    WatchTargetWindow(0);
    if (fgHook_) {
        UnhookWinEvent(fgHook_);
        fgHook_ = nullptr;
    }
}

void TargetTracker::WatchTargetWindow(uint32_t windowPid) {
    if (windowPid == watchedPid_ && (sysHook_ || windowPid == 0)) return;
    SetLiveMove(false);
    if (sysHook_) {
        UnhookWinEvent(sysHook_);
        sysHook_ = nullptr;
    }
    watchedPid_ = windowPid;
    if (windowPid == 0) return;
    // EVENT_SYSTEM_MOVESIZESTART(0x0A) ~ EVENT_SYSTEM_MINIMIZEEND(0x17), 대상 프로세스로 범위 제한
    sysHook_ = SetWinEventHook(EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr,
                               &TargetTracker::WinEventProc, windowPid, 0, WINEVENT_OUTOFCONTEXT);
}

void TargetTracker::SetLiveMove(bool active) {
    if (active) {
        if (locHook_ || watchedPid_ == 0) return;
        locHook_ = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
                                   &TargetTracker::WinEventProc, watchedPid_, 0, WINEVENT_OUTOFCONTEXT);
    } else if (locHook_) {
        UnhookWinEvent(locHook_);
        locHook_ = nullptr;
    }
}

void CALLBACK TargetTracker::WinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD,
                                          DWORD) {
    if (event == EVENT_SYSTEM_FOREGROUND) {
        if (g_onForeground) g_onForeground(hwnd);
        return;
    }
    if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || hwnd == nullptr) return;
    switch (event) {
    case EVENT_OBJECT_LOCATIONCHANGE:
    case EVENT_SYSTEM_MOVESIZESTART:
    case EVENT_SYSTEM_MOVESIZEEND:
    case EVENT_SYSTEM_MINIMIZESTART:
    case EVENT_SYSTEM_MINIMIZEEND:
        if (g_onTargetWindow) g_onTargetWindow(event, hwnd);
        break;
    default:
        break;
    }
}

ForegroundKind TargetTracker::Evaluate(HWND fg, TargetInfo* out, const TargetInfo* current) const {
    *out = TargetInfo{};
    if (!fg || !IsWindow(fg)) return ForegroundKind::None;
    HWND root = GetAncestor(fg, GA_ROOT);
    if (!root) root = fg;

    DWORD windowPid = 0;
    GetWindowThreadProcessId(root, &windowPid);
    if (windowPid == 0) return ForegroundKind::None;
    if (windowPid == GetCurrentProcessId()) return ForegroundKind::Ignored;

    wchar_t cls[128] = {};
    GetClassNameW(root, cls, static_cast<int>(std::size(cls)));
    for (const wchar_t* c : kIgnoredClasses)
        if (wcscmp(cls, c) == 0) return ForegroundKind::Ignored;

    // 같은 프로세스의 창으로 돌아옴 (Alt+Tab 복귀 등): 이미 대상으로 판정한 프로세스이므로 스냅샷 생략.
    // UWP 는 여러 앱이 ApplicationFrameHost 하나를 같이 쓰므로(창 PID ≠ 렌더링 PID) 제외한다.
    if (current && current->valid && current->windowPid == windowPid && current->pid == windowPid) {
        *out = *current;
        out->hwnd = root;
        return ForegroundKind::Target;
    }

    ProcList procs;
    Snapshot(&procs, true);
    const ProcEntry* wp = FindProc(procs, windowPid);
    const wchar_t* windowExe = wp ? procs.Name(*wp) : L"";
    for (const wchar_t* e : kIgnoredExes)
        if (_wcsicmp(windowExe, e) == 0) return ForegroundKind::Ignored;

    uint32_t renderPid = windowPid;
    // UWP / Store 앱: ApplicationFrameHost 아래 실제 렌더링 CoreWindow 의 PID 를 찾는다
    if (_wcsicmp(windowExe, L"ApplicationFrameHost.exe") == 0) {
        CoreWindowSearch s{windowPid, 0};
        EnumChildWindows(root, &FindCoreWindow, reinterpret_cast<LPARAM>(&s));
        if (s.foundPid != 0) renderPid = s.foundPid;
    }
    const ProcEntry* rp = FindProc(procs, renderPid);
    if (rp) {
        for (const wchar_t* e : kIgnoredExes)
            if (_wcsicmp(procs.Name(*rp), e) == 0) return ForegroundKind::Ignored;
    }

    out->hwnd = root;
    out->windowPid = windowPid;
    out->pid = renderPid;
    out->exeName = rp ? procs.Name(*rp) : (wp ? windowExe : L"?");
    BuildTree(procs, renderPid, &out->pids);
    out->valid = true;
    return ForegroundKind::Target;
}

namespace {
struct MainWindowSearch {
    DWORD pid;
    HWND best;
    long long bestArea;
};

BOOL CALLBACK FindMainWindow(HWND hwnd, LPARAM lp) {
    auto* s = reinterpret_cast<MainWindowSearch*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != s->pid || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
    if (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
    // 콘솔 앱의 콘솔 창(conhost / ConPTY)은 앱 PID 로 보고되지만 렌더링 창이 아니다
    wchar_t cls[64] = {};
    GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls)));
    if (wcscmp(cls, L"ConsoleWindowClass") == 0 || wcscmp(cls, L"PseudoConsoleWindow") == 0) return TRUE;
    RECT r{};
    GetWindowRect(hwnd, &r);
    const long long area = static_cast<long long>(r.right - r.left) * (r.bottom - r.top);
    if (area > s->bestArea) {
        s->bestArea = area;
        s->best = hwnd;
    }
    return TRUE;
}
} // namespace

ForegroundKind TargetTracker::EvaluatePid(uint32_t pid, TargetInfo* out) const {
    MainWindowSearch s{pid, nullptr, -1};
    EnumWindows(&FindMainWindow, reinterpret_cast<LPARAM>(&s));
    if (!s.best) {
        *out = TargetInfo{};
        return ForegroundKind::None;
    }
    return Evaluate(s.best, out, nullptr);
}

void TargetTracker::RefreshProcessTree(TargetInfo* info) {
    if (!info->valid) return;
    ProcList procs;
    if (!Snapshot(&procs, false)) return; // 트리에는 이름이 필요 없다
    BuildTree(procs, info->pid, &info->pids);
}

} // namespace lfc
