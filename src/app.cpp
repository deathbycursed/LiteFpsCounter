#include "app.h"

#include "autostart.h"
#include "console.h"

#include <objbase.h>
#include <psapi.h>
#include <shellapi.h>

#include <algorithm>
#include <cwchar>

namespace lfc {

namespace {

constexpr const wchar_t* kMainClass = kMainWindowClass;
constexpr UINT_PTR kTimerEditorWatch = 6; // 편집기가 열려 있는 동안 비정상 종료 감지
constexpr const wchar_t* kInstanceMutex = L"Global\\LiteFpsCounter_SingleInstance";

constexpr UINT WM_APP_TRAY = WM_APP + 1;
constexpr UINT WM_APP_ACTIVATE = WM_APP + 2; // 두 번째 실행 → 기존 인스턴스에 알림
constexpr UINT_PTR kTimerTick = 1;
constexpr UINT_PTR kTimerDrain = 2;
constexpr UINT_PTR kTimerExit = 3;
constexpr UINT_PTR kTimerTrim = 4;
constexpr UINT_PTR kTimerReload = 5;
constexpr UINT kReloadDelayMs = 250;  // 설정 파일 저장 후 다시 읽기까지 대기
constexpr UINT kTrimDelayMs = 3000;  // 시작·대상 변경·설정 창 닫힘 후 일시적 할당을 정리할 시점
constexpr UINT kDrainDelayMs = 30;   // Flush 후 Consumer 스레드가 버퍼를 비울 시간
constexpr double kIdleSec = 1.5;     // 4.2 유휴 판정
constexpr double kRescanSec = 2.0;   // 소스 미확정 시 프로세스 트리 재스캔 주기
constexpr double kPclProbeSec = 5.0;    // 먼저 실행된 게임: Reflex 마커로 프레임 생성을 확인하는 시간
constexpr double kPclReprobeSec = 60.0; // 프레임 생성이 없었으면 이만큼 쉬었다가 다시 확인
constexpr UINT kTrayId = 1;

enum HotkeyId : int { kHkToggle = 1, kHkCorner = 2, kHkMode = 3, kHkReset = 4 };

enum MenuId : UINT {
    kMenuToggle = 40001,
    kMenuCorner0 = 40010, // +0..3
    kMenuShowFps = 40020,
    kMenuShowMs,
    kMenuShowLow1,
    kMenuShowLow01,
    kMenuShowTech,
    kMenuShowBase,
    kMenuLayout0 = 40030, // +0..2
    kMenuReset = 40040,
    kMenuSettings,
    kMenuExit,
    kMenuAutoStart,
    kMenuEditConfig,
};

App* g_app = nullptr;
HANDLE g_shutdownEvent = nullptr;

void ForegroundThunk(HWND hwnd) {
    if (g_app) g_app->OnForeground(hwnd);
}
void TargetWindowThunk(DWORD event, HWND hwnd) {
    if (g_app) g_app->OnTargetWindow(event, hwnd);
}

BOOL WINAPI ConsoleCtrlHandler(DWORD type) {
    if (g_app) g_app->RequestQuit();
    if (type == CTRL_CLOSE_EVENT || type == CTRL_LOGOFF_EVENT || type == CTRL_SHUTDOWN_EVENT) {
        // 콘솔 창이 닫히면 프로세스가 곧 종료되므로 ETW 세션 정리를 기다린다
        if (!g_shutdownEvent || WaitForSingleObject(g_shutdownEvent, 4000) != WAIT_OBJECT_0)
            EtwCollector::StopSessionByName();
    }
    return TRUE;
}

// 켜짐: 노란 F / 꺼짐: 회색 F
HICON CreateTrayIconImage(bool on) {
    const int size = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForSystem());
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP color = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!color) {
        DeleteDC(dc);
        return LoadIconW(nullptr, IDI_APPLICATION);
    }
    HGDIOBJ old = SelectObject(dc, color);
    RECT rc{0, 0, size, size};
    HBRUSH bg = CreateSolidBrush(RGB(24, 24, 24));
    FillRect(dc, &rc, bg);
    DeleteObject(bg);
    HFONT font = CreateFontW(-(size * 15 / 16), 0, 0, 0, FW_HEAVY, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
                             CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, on ? RGB(255, 255, 0) : RGB(110, 110, 110));
    DrawTextW(dc, L"F", 1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, oldFont);
    DeleteObject(font);
    GdiFlush();
    auto* px = static_cast<uint32_t*>(bits);
    for (int i = 0; i < size * size; ++i) px[i] |= 0xFF000000u; // 불투명
    SelectObject(dc, old);
    DeleteDC(dc);

    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO ii{TRUE, 0, 0, mask, color};
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(mask);
    DeleteObject(color);
    return icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
}

std::wstring Pad3(bool valid, int v) {
    wchar_t b[16];
    if (valid) swprintf_s(b, L"%3d", v);
    else swprintf_s(b, L"%3s", L"--");
    return b;
}


} // namespace

// ---------------------------------------------------------------------------
// 수명 주기
// ---------------------------------------------------------------------------
int App::Run(HINSTANCE inst, const AppOptions& opt) {
    inst_ = inst;
    opt_ = opt;
    g_app = this;
    g_shutdownEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    if (opt_.cli) {
        ConsoleOpen();
        SetConsoleCtrlHandler(&ConsoleCtrlHandler, TRUE);
    }
    if (!opt_.logPath.empty()) ConsoleOpenLog(opt_.logPath);

    std::wstring error;
    if (!Init(&error)) {
        if (opt_.Status() && !error.empty()) ConsoleWrite(L"[오류] " + error + L"\n");
        if (!error.empty()) MessageBoxW(nullptr, error.c_str(), kAppName, MB_ICONERROR | MB_OK | MB_TOPMOST);
        Shutdown();
        if (opt_.cli && !error.empty()) ConsoleWaitKey();
        ConsoleClose();
        return error.empty() ? 0 : 1; // 오류 없이 실패 = 이미 실행 중인 인스턴스에 넘김
    }

    // 메시지 루프 + 설정 파일 변경 알림 (폴링 없이 파일이 저장될 때만 깨어남)
    const size_t slash = cfgPath_.find_last_of(L'\\');
    const std::wstring cfgDir = slash == std::wstring::npos ? std::wstring(L".") : cfgPath_.substr(0, slash);
    HANDLE change = FindFirstChangeNotificationW(cfgDir.c_str(), FALSE,
                                                 FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME);
    const DWORD handleCount = change != INVALID_HANDLE_VALUE ? 1 : 0;
    for (bool quit = false; !quit;) {
        const DWORD r = MsgWaitForMultipleObjectsEx(handleCount, &change, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (handleCount && r == WAIT_OBJECT_0) {
            FindNextChangeNotification(change);
            // 편집기는 여러 번에 나눠 쓰므로 잠깐 기다렸다가 한 번만 다시 읽는다
            if (wnd_) SetTimer(wnd_, kTimerReload, kReloadDelayMs, nullptr);
            continue;
        }
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                quit = true;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (handleCount) FindCloseChangeNotification(change);
    Shutdown();
    if (opt_.Status()) ConsoleWrite(L"정상 종료: ETW 세션 중지 완료\n");
    ConsoleClose();
    return 0;
}

void App::RequestQuit() {
    if (wnd_) PostMessageW(wnd_, WM_CLOSE, 0, 0);
}

bool App::Init(std::wstring* error) {
    // 단일 인스턴스: 두 인스턴스가 같은 ETW 세션명을 두고 서로 정리하는 것을 막는다
    instanceMutex_ = CreateMutexW(nullptr, TRUE, kInstanceMutex);
    if (instanceMutex_ && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(instanceMutex_);
        instanceMutex_ = nullptr;
        // 이미 실행 중: 오류 창 대신 기존 인스턴스가 오버레이를 켜고 알림을 띄우게 한다
        if (HWND other = FindWindowW(kMainClass, nullptr)) {
            PostMessageW(other, WM_APP_ACTIVATE, 0, 0);
            error->clear();
        } else {
            *error = L"LiteFpsCounter 가 이미 실행 중입니다. 시스템 트레이를 확인하세요.";
        }
        return false;
    }

    // COM 은 설정 창(작업 스케줄러)을 열 때만 초기화한다 (상주 메모리 절감)
    cfgPath_ = ResolveConfigPath();
    cfg_ = LoadConfig(cfgPath_);
    // 파일이 없거나 예전 형식이면 항목별 설명이 달린 파일로 다시 쓴다
    if (ConfigNeedsRewrite(cfgPath_)) SaveConfig(cfgPath_, cfg_);
    cfgWriteTime_ = ConfigWriteTime(cfgPath_);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &App::MainWndProc;
    wc.hInstance = inst_;
    wc.lpszClassName = kMainClass;
    if (!RegisterClassExW(&wc)) {
        *error = L"메인 창 클래스를 등록할 수 없습니다.";
        return false;
    }
    wnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, kMainClass, kAppName, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst_, this);
    if (!wnd_) {
        *error = L"메인 창을 만들 수 없습니다.";
        return false;
    }

    // 관리자 권한 프로세스: UIPI 로 막히는 셸 메시지를 명시적으로 허용
    taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");
    ChangeWindowMessageFilterEx(wnd_, taskbarCreatedMsg_, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(wnd_, WM_APP_TRAY, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(wnd_, WM_APP_ACTIVATE, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(wnd_, kMsgEditorHotkeys, MSGFLT_ALLOW, nullptr); // 일반 권한 편집기 → 관리자 트레이 앱

    if (!overlay_.Create(inst_)) {
        *error = L"오버레이 창을 만들 수 없습니다.";
        return false;
    }
    overlay_.ApplyConfig(cfg_);

    metrics_ = std::make_unique<MetricsEngine>(QpcFrequency());
    chunk_.resize(1024);                         // 16 KB
    held_.resize(EtwCollector::kRingCapacity);   // 64 KB

    etw_ = std::make_unique<EtwCollector>();
    etw_->SetPerCpuBuffers(opt_.perCpuBuffers);
    if (!etw_->Start(error)) {
#ifdef LFC_DEV_ALLOW_NO_ETW
        // 개발용 빌드: 관리자 권한 없이 UI/오버레이 동작만 확인
        if (opt_.Status()) ConsoleWrite(L"[개발 빌드] ETW 없이 계속: " + *error + L"\n");
        error->clear();
#else
        return false;
#endif
    }

    if (opt_.Status()) {
        ConsoleWrite(L"LiteFpsCounter CLI 진단 모드 — Ctrl+C 로 종료\n");
        ConsoleWrite(L"설정 파일: " + cfgPath_ + L"\n");
        ConsoleWrite(DescribeProviders(etw_->Providers()));
        ConsoleWrite(etw_->EnableLog());
    }

    if (!tracker_.Install(&ForegroundThunk, &TargetWindowThunk)) {
        *error = L"포그라운드 창 추적(SetWinEventHook)을 시작할 수 없습니다.";
        return false;
    }

    trayIconOn_ = CreateTrayIconImage(true);
    trayIconOff_ = CreateTrayIconImage(false);
    AddTrayIcon();
    if (!opt_.quietStart) {
        // 트레이 전용 앱이라 실행됐는지 알기 어려우므로 시작 시 한 번 알린다 (자동 실행 시 생략)
        ShowBalloon(L"LiteFpsCounter 실행 중",
                    L"트레이 아이콘 클릭: 오버레이 켜기/끄기\n우클릭: 메뉴 · " + HotkeyToString(cfg_.hkToggle) +
                        L": 표시/숨김",
                    false);
    }
    RegisterHotkeys(true);

    // UI 스레드는 효율 QoS(EcoQoS): 하이브리드 CPU 에서 E 코어로 보내 게임의 P 코어를 비켜 준다.
    // ETW 수신 스레드는 기본 QoS 유지 (전달 지연 → 순서 역전 위험 방지)
    THREAD_POWER_THROTTLING_STATE eco{};
    eco.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
    eco.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
    eco.StateMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
    SetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &eco, sizeof(eco));

    // 오버레이가 꺼진 상태로 시작하면 측정도 멈춘 상태로 시작
    measuring_ = true;
    if (cfg_.overlayVisible) {
        StartTickTimer();
    } else {
        measuring_ = false;
        etw_->DisableAll();
    }
    if (opt_.exitAfterSec > 0) SetTimer(wnd_, kTimerExit, opt_.exitAfterSec * 1000u, nullptr);
    OnForeground(GetForegroundWindow());
    ScheduleTrim();

    if (opt_.Status()) {
        FILETIME created{}, unused1{}, unused2{}, unused3{}, now{};
        GetProcessTimes(GetCurrentProcess(), &created, &unused1, &unused2, &unused3);
        GetSystemTimePreciseAsFileTime(&now);
        const auto toU64 = [](const FILETIME& f) { return (static_cast<uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
        wchar_t line[96];
        swprintf_s(line, L"시작 완료: 프로세스 생성 후 %.1f ms\n", (toU64(now) - toU64(created)) / 10000.0);
        ConsoleWrite(line);
    }
    return true;
}

bool App::EnsureCom() {
    if (comInit_) return true;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return false;
    comInit_ = true;
    CoInitializeSecurity(nullptr, -1, nullptr, nullptr, RPC_C_AUTHN_LEVEL_PKT_PRIVACY, RPC_C_IMP_LEVEL_IMPERSONATE,
                         nullptr, 0, nullptr);
    return true;
}

void App::ScheduleTrim() {
    if (wnd_) SetTimer(wnd_, kTimerTrim, kTrimDelayMs, nullptr);
}

void App::UpdateDwmTargetHz() {
    if (!etw_ || !target_.valid) return;
    // 다중 모니터(주사율 상이)에서 DWM 폴백이 다른 모니터의 합성까지 세지 않도록 대상 모니터 주사율 전달
    HMONITOR mon = MonitorFromWindow(target_.hwnd, MONITOR_DEFAULTTONEAREST);
    // EnumDisplaySettings 는 드라이버까지 조회해 느리다: 모니터가 바뀔 때만 다시 읽는다 (해상도·주사율 변경 시
    // WM_DISPLAYCHANGE 에서 캐시를 버린다)
    if (mon == hzMonitor_) return;
    hzMonitor_ = mon;
    uint32_t hz = 0;
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (GetMonitorInfoW(mon, &mi) && EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) &&
        dm.dmDisplayFrequency > 1)
        hz = dm.dmDisplayFrequency;
    etw_->SetDwmTargetHz(hz);
}

void App::Shutdown() {
    if (shutdownDone_) return;
    shutdownDone_ = true;
    if (wnd_) {
        KillTimer(wnd_, kTimerTick);
        KillTimer(wnd_, kTimerDrain);
    }
    tracker_.Uninstall();
    UnregisterHotkeys();
    RemoveTrayIcon();
    overlay_.Destroy();
    if (etw_) etw_->Stop(); // 4.1 정상 종료 시 반드시 세션 중지
    for (HICON* icon : {&trayIconOn_, &trayIconOff_}) {
        if (*icon) {
            DestroyIcon(*icon);
            *icon = nullptr;
        }
    }
    if (wnd_ && IsWindow(wnd_)) DestroyWindow(wnd_);
    wnd_ = nullptr;
    if (comInit_) {
        CoUninitialize();
        comInit_ = false;
    }
    if (instanceMutex_) {
        ReleaseMutex(instanceMutex_);
        CloseHandle(instanceMutex_);
        instanceMutex_ = nullptr;
    }
    if (g_shutdownEvent) SetEvent(g_shutdownEvent);
}

LRESULT CALLBACK App::MainWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    }
    auto* self = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && self->wnd_ == hwnd) return self->HandleMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT App::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == taskbarCreatedMsg_ && taskbarCreatedMsg_ != 0) {
        // 탐색기 재시작 시 트레이 아이콘 복구
        trayAdded_ = false;
        AddTrayIcon();
        return 0;
    }
    switch (msg) {
    case WM_TIMER:
        if (wp == kTimerTick) OnTick();
        else if (wp == kTimerDrain) OnDrain();
        else if (wp == kTimerExit) RequestQuit();
        else if (wp == kTimerEditorWatch) {
            if (!editorWnd_ || !IsWindow(editorWnd_)) EndEditorSession(); // 편집기가 알림 없이 종료됨
        } else if (wp == kTimerReload) {
            KillTimer(wnd_, kTimerReload);
            ReloadConfigFromFile();
        } else if (wp == kTimerTrim) {
            // TDH 매니페스트 조회·프로세스 스냅샷·설정 창 등 일시적 할당이 남긴 페이지를 반납.
            // 이후 매 주기 실제로 쓰는 페이지만 다시 Working Set 에 올라온다.
            KillTimer(wnd_, kTimerTrim);
            HeapCompact(GetProcessHeap(), 0);
            SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
        }
        return 0;
    case WM_HOTKEY:
        OnHotkey(static_cast<int>(wp));
        return 0;
    case WM_APP_TRAY:
        // NOTIFYICON_VERSION_4: 좌클릭 = NIN_SELECT, 우클릭 = WM_CONTEXTMENU (WM_RBUTTONUP 도 함께 오므로 무시)
        switch (LOWORD(lp)) {
        case NIN_SELECT:
        case NIN_KEYSELECT:
            OnCommand(kMenuToggle); // 클릭 한 번으로 오버레이 켜기/끄기
            break;
        case WM_CONTEXTMENU:
            ShowTrayMenu();
            break;
        default:
            break;
        }
        return 0;
    case kMsgEditorHotkeys:
        // 설정 편집기가 열리면 전역 단축키를 잠시 해제해 단축키 입력 칸이 조합키를 받게 하고, 닫히면 다시 등록
        if (wp) {
            editorWnd_ = reinterpret_cast<HWND>(lp);
            UnregisterHotkeys();
            SetTimer(wnd_, kTimerEditorWatch, 1000, nullptr);
        } else {
            EndEditorSession();
        }
        if (opt_.Status()) ConsoleWrite(wp ? L">> 설정 편집기 열림: 단축키 일시 해제\n" : L">> 설정 편집기 닫힘: 단축키 다시 등록\n");
        return 0;
    case WM_APP_ACTIVATE: {
        // 이미 실행 중일 때 다시 실행됨: 오버레이를 켜고 위치를 알려 준다
        if (!cfg_.overlayVisible) OnCommand(kMenuToggle);
        ShowBalloon(L"LiteFpsCounter 는 이미 실행 중입니다", L"트레이 아이콘 클릭: 켜기/끄기 · 우클릭: 메뉴", false);
        if (opt_.Status()) ConsoleWrite(L">> 다시 실행됨: 기존 인스턴스가 오버레이를 켜고 알림 표시\n");
        return 0;
    }
    case WM_COMMAND:
        OnCommand(LOWORD(wp));
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        if (target_.valid) {
            if (msg == WM_DISPLAYCHANGE) {
                hzMonitor_ = nullptr; // 주사율이 바뀌었을 수 있다
                UpdateDwmTargetHz();
            }
            overlay_.UpdatePlacement(target_.hwnd);
        }
        return 0;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wp) {
            // 로그오프/종료: 메시지 루프가 더 돌지 않을 수 있으므로 즉시 ETW 세션 정리
            if (etw_) etw_->Stop();
        }
        return 0;
    case WM_CLOSE:
        // 창이 살아 있을 때 트레이 아이콘·단축키를 먼저 정리
        KillTimer(wnd_, kTimerTick);
        KillTimer(wnd_, kTimerDrain);
        UnregisterHotkeys();
        RemoveTrayIcon();
        DestroyWindow(wnd_);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(wnd_, msg, wp, lp);
    }
}

// ---------------------------------------------------------------------------
// 포그라운드 대상 추적
// ---------------------------------------------------------------------------
void App::OnForeground(HWND hwnd) {
    ++foregroundEvents_;
    TargetInfo t;
    const ForegroundKind kind =
        opt_.targetPid ? tracker_.EvaluatePid(opt_.targetPid, &t) : tracker_.Evaluate(hwnd, &t, &target_);
    if (kind != ForegroundKind::Target) {
        // 시스템 창 / 자체 프로세스: 측정 대상은 유지하고 오버레이만 일시 숨김
        foregroundIgnored_ = true;
        UpdateOverlayVisibility();
        return;
    }
    foregroundIgnored_ = false;

    if (target_.valid && t.pid == target_.pid) {
        // 같은 프로세스로 복귀 (PID 불변 → 통계 유지)
        target_.hwnd = t.hwnd;
        target_.windowPid = t.windowPid;
        tracker_.WatchTargetWindow(t.windowPid);
        targetMinimized_ = IsIconic(t.hwnd) != FALSE;
        UpdateDwmTargetHz();
        overlay_.UpdatePlacement(target_.hwnd);
        UpdateOverlayVisibility();
        return;
    }
    SetTarget(t);
}

void App::SetTarget(const TargetInfo& t) {
    target_ = t;
    targetPidsSorted_ = t.pids;
    std::sort(targetPidsSorted_.begin(), targetPidsSorted_.end());
    etw_->SetTargetPids(t.pids.data(), t.pids.size());
    etw_->SetAcceptDwm(true);
    etw_->SetAcceptKernel(true);
    // 측정 중일 때만 Provider 재구성 (오버레이를 꺼 둔 동안은 Provider 가 모두 꺼져 있다)
    const bool pidFiltered = measuring_ && etw_->ConfigureTarget(t.pids.data(), t.pids.size());
    UpdateDwmTargetHz();

    // 4.3 자동 리셋: 대상 PID 변경 시 모든 통계 버퍼 초기화
    selector_.Reset(t.pid);
    metrics_->Reset();
    heldCount_ = 0;
    snap_ = MetricsSnapshot{};
    idle_ = true;

    // 프레임 생성 / 업스케일러: 생성 전 집계 버퍼는 프레임 생성 게임에서 다시 필요할 때 할당
    baseMetrics_.reset();
    std::vector<FrameEvent>().swap(heldBase_);
    ResetFrameGen();
    targetObserved_ = etw_->StartedAfterImageWatch(t.pid);
    tech_ = etw_->TechForPids(targetPidsSorted_.data(), targetPidsSorted_.size());
    pclProbeUntil_ = pclNextProbe_ = 0; // 먼저 실행된 게임이면 바로 Reflex 확인 시작
    UpdateFrameGenProviders();

    tracker_.WatchTargetWindow(t.windowPid);
    targetMinimized_ = IsIconic(t.hwnd) != FALSE;
    treeRescansLeft_ = 3;
    nextRescanQpc_ = QpcNow() + static_cast<uint64_t>(kRescanSec * QpcFrequency());

    UpdateOverlayText();
    overlay_.UpdatePlacement(target_.hwnd);
    UpdateOverlayVisibility();
    UpdateTray();
    ScheduleTrim();

    if (opt_.Status()) {
        wchar_t line[512];
        RECT orc{};
        GetWindowRect(overlay_.Hwnd(), &orc);
        swprintf_s(line,
                   L"\n>> 대상 변경: %s (PID %u, 창 PID %u, 트리 %zu개 프로세스, Provider PID 필터 %s) overlay=%s "
                   L"@%ld,%ld %ldx%ld | DLL 감시 %s, 기술=0x%X\n",
                   t.exeName.c_str(), t.pid, t.windowPid, t.pids.size(), pidFiltered ? L"적용" : L"미적용",
                   overlay_.Visible() ? L"표시" : L"숨김", orc.left, orc.top, orc.right - orc.left,
                   orc.bottom - orc.top, targetObserved_ ? L"시작부터" : L"도중부터(일부 DLL 모름)", tech_);
        ConsoleWrite(line);
    }
}

void App::OnTargetWindow(DWORD event, HWND hwnd) {
    if (!target_.valid || hwnd != target_.hwnd) return;
    switch (event) {
    case EVENT_SYSTEM_MOVESIZESTART:
        tracker_.SetLiveMove(true);
        break;
    case EVENT_SYSTEM_MOVESIZEEND:
        tracker_.SetLiveMove(false);
        UpdateDwmTargetHz(); // 다른 모니터로 옮겨졌을 수 있음
        overlay_.UpdatePlacement(hwnd);
        break;
    case EVENT_OBJECT_LOCATIONCHANGE:
        overlay_.UpdatePlacement(hwnd);
        break;
    case EVENT_SYSTEM_MINIMIZESTART:
        targetMinimized_ = true;
        UpdateOverlayVisibility();
        break;
    case EVENT_SYSTEM_MINIMIZEEND:
        targetMinimized_ = false;
        overlay_.UpdatePlacement(hwnd);
        UpdateOverlayVisibility();
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// 측정 파이프라인: Tick(Flush) → 30ms 후 Drain → 소스 선택 → 재정렬 → 통계 → 오버레이
// ---------------------------------------------------------------------------
void App::OnTick() {
    if (!etw_ || !etw_->Running() || !measuring_) return;
    flushQpc_ = QpcNow();
    etw_->Flush();
    // 드레인 시점은 늦어져도 무방하므로 타이머 병합 허용 (깨우기 절감)
    SetCoalescableTimer(wnd_, kTimerDrain, kDrainDelayMs, nullptr, 15);
}

void App::StartTickTimer() {
    // 갱신 주기의 10% 까지 다른 타이머와 병합 허용 (시스템 전체 깨우기 절감)
    SetCoalescableTimer(wnd_, kTimerTick, static_cast<UINT>(cfg_.refreshMs), nullptr,
                        static_cast<ULONG>(cfg_.refreshMs / 10));
}

void App::SetMeasuring(bool on) {
    if (on == measuring_ || !etw_) return;
    measuring_ = on;
    if (!on) {
        // 오버레이를 끄면 측정도 멈춘다: Provider 를 모두 꺼서 이벤트 생성·전달·타이머 깨우기가 0
        KillTimer(wnd_, kTimerTick);
        KillTimer(wnd_, kTimerDrain);
        etw_->DisableAll();
        while (etw_->Drain(chunk_.data(), chunk_.size()) > 0) {
        }
        snap_ = MetricsSnapshot{};
        idle_ = true;
    } else {
        StartTickTimer();
        if (target_.valid) {
            const TargetInfo t = target_;
            SetTarget(t); // Provider 재구성 + 통계 초기화
        } else {
            etw_->SetFrameGenProviders(false, false);
            etw_->ConfigureTarget(nullptr, 0);
        }
    }
    if (opt_.Status()) ConsoleWrite(on ? L">> 측정 재개\n" : L">> 측정 일시정지 (Provider 모두 끔)\n");
}

void App::OnDrain() {
    KillTimer(wnd_, kTimerDrain);
    if (!etw_) return;
    const uint64_t now = QpcNow();
    const uint64_t freq = QpcFrequency();
    if (!target_.valid) {
        // 대상 없음: 쌓인 이벤트만 버린다
        while (etw_->Drain(chunk_.data(), chunk_.size()) > 0) {
        }
    } else {
        // 고정 크기(1,024개) 청크로 드레인 → 대형 중간 버퍼 없이 처리
        for (;;) {
            const size_t n = etw_->Drain(chunk_.data(), chunk_.size());
            if (n == 0) break;

            // 1) 대상 프로세스 트리 + DWM 이벤트만 남긴다 (이전 대상의 잔여 이벤트 제거).
            //    생성 전 프레임 마커(Reflex 등)는 표시 소스 선택과 별개로 따로 모은다.
            size_t m = 0;
            for (size_t i = 0; i < n; ++i) {
                const FrameEvent& e = chunk_[i];
                const bool inTarget = std::binary_search(targetPidsSorted_.begin(), targetPidsSorted_.end(), e.pid);
                if (e.kind == FrameKind::AppMarker) {
                    if (inTarget) OnBaseMarker(e, now);
                    continue;
                }
                if (e.kind == FrameKind::Dwm || inTarget) chunk_[m++] = e;
            }

            // 2) Primary 소스 선택
            if (selector_.Evaluate(chunk_.data(), m, now, freq, metrics_->HasLastFrame(), metrics_->LastFrameQpc())) {
                metrics_->Reset();
                heldCount_ = 0;
                ResetFrameGen();
                etw_->SetAcceptDwm(!selector_.EverLockedApp());
                etw_->SetAcceptKernel(selector_.Tier() >= 1); // DXGI/D3D9 로 잠기면 커널 이벤트 불필요
                etw_->TrimProviders(selector_.Tier());          // 불필요한 Provider 는 아예 끈다
                // 프로세스가 많아 PID 필터 없이 켰던 대상(브라우저 등)은 잠긴 PID 로 필터를 건다
                const bool narrowed = selector_.Tier() == 0 &&
                                      etw_->NarrowTargetFilter(selector_.Pid(), target_.pids.data(), target_.pids.size());
                if (opt_.Status()) {
                    wchar_t line[256];
                    swprintf_s(line, L">> 소스 잠금: %s @ PID %u (활성 Provider %d개%s)\n", KindName(selector_.Kind()),
                               selector_.Pid(), etw_->EnabledCount(), narrowed ? L", Provider PID 필터 적용" : L"");
                    ConsoleWrite(line);
                }
            }

            // 3) 잠긴 소스 이벤트만 재정렬 버퍼로 (ETW 실시간 전달은 CPU 버퍼 단위라 시간순이 보장되지 않음)
            for (size_t j = 0; j < m; ++j) {
                if (!selector_.Matches(chunk_[j])) continue;
                OnShownFrame(chunk_[j], now); // 실제/생성 프레임 꼬리표가 있으면 생성 전 집계에도 반영
                if (heldCount_ < held_.size()) held_[heldCount_++] = chunk_[j];
            }
        }
        // 대상이 DO_NOT_WAIT Present(실패할 수 있음)를 쓰면 Present 끝 이벤트도 받아 성공한 것만 센다
        if (etw_->UpdatePresentStop() && opt_.Status())
            ConsoleWrite(L">> 대상이 DO_NOT_WAIT Present 사용: Present 끝 이벤트(성공 여부) 구독 시작\n");

        std::sort(held_.begin(), held_.begin() + static_cast<ptrdiff_t>(heldCount_),
                  [](const FrameEvent& a, const FrameEvent& b) { return a.qpc < b.qpc; });

        // 4) Flush 시점 이전 이벤트는 모두 도착했으므로 확정 반영, 이후 이벤트는 다음 주기로 보류
        const bool overflow = heldCount_ >= held_.size() / 2;
        size_t k = 0;
        for (; k < heldCount_; ++k) {
            if (!overflow && held_[k].qpc > flushQpc_) break;
            if (!metrics_->AddFrame(held_[k].qpc)) ++outOfOrder_;
        }
        if (k > 0) {
            std::copy(held_.begin() + static_cast<ptrdiff_t>(k), held_.begin() + static_cast<ptrdiff_t>(heldCount_),
                      held_.begin());
            heldCount_ -= k;
        }

        // 5) 소스가 아직 없으면 늦게 생성된 자식 프로세스(예: 브라우저 GPU 프로세스)를 위해 트리 재스캔
        if (!selector_.EverLockedApp() && treeRescansLeft_ > 0 && now >= nextRescanQpc_) {
            --treeRescansLeft_;
            nextRescanQpc_ = now + static_cast<uint64_t>(kRescanSec * freq);
            std::vector<uint32_t> before = targetPidsSorted_;
            TargetTracker::RefreshProcessTree(&target_);
            targetPidsSorted_ = target_.pids;
            std::sort(targetPidsSorted_.begin(), targetPidsSorted_.end());
            if (targetPidsSorted_ != before) {
                etw_->SetTargetPids(target_.pids.data(), target_.pids.size());
                etw_->ConfigureTarget(target_.pids.data(), target_.pids.size()); // Provider PID 필터 갱신
            }
        }

        // 6) 통계 및 유휴 판정
        snap_ = metrics_->Compute();
        const bool recent = metrics_->HasLastFrame() && now >= metrics_->LastFrameQpc() &&
                            static_cast<double>(now - metrics_->LastFrameQpc()) <= kIdleSec * static_cast<double>(freq);
        idle_ = !snap_.hasData || !recent;

        // 7) 업스케일러·프레임 생성: 불러온 DLL, 생성 전 FPS, 배율
        tech_ = etw_->TechForPids(targetPidsSorted_.data(), targetPidsSorted_.size());
        // 게임 창이 먼저 뜨고 ProcessStart 이벤트는 다음 Flush 에 도착하므로, 확인될 때까지 매 주기 다시 본다
        if (!targetObserved_) targetObserved_ = etw_->StartedAfterImageWatch(target_.pid);
        UpdateFrameGen(now, freq);
        UpdateFrameGenProviders(); // DLSS 프레임 생성 DLL 을 나중에 불러오면 그때 Reflex 마커 구독

        UpdateOverlayText();
        UpdateOverlayVisibility();
        if (overlay_.Visible()) overlay_.UpdatePlacement(target_.hwnd); // 프로그램적 창 이동/해상도 변경 대응
    }

    if (opt_.Status()) PrintStatus(now);
}

void App::ResetStats() {
    metrics_->Reset();
    heldCount_ = 0;
    snap_ = MetricsSnapshot{};
    idle_ = true;
    ResetFrameGen();
    UpdateOverlayText();
    UpdateOverlayVisibility();
}

// ---------------------------------------------------------------------------
// 프레임 생성 전 FPS / 배율
//   꼬리표(Intel-PresentMon PresentFrameType): Present 마다 실제/생성 구분 → 실제 프레임만 센다 (가장 정확)
//   마커(NVIDIA Reflex PCL PRESENT_START, Intel AppPresentStart): 게임이 실제 프레임마다 남김 (DLSS FG)
// ---------------------------------------------------------------------------
void App::ResetBaseStream() {
    if (baseMetrics_) baseMetrics_->Reset();
    heldBaseCount_ = 0;
    baseSnap_ = MetricsSnapshot{};
}

void App::ResetFrameGen() {
    baseSource_ = BaseSource::None;
    markerOrigin_ = 0;
    fgTag_ = 0;
    lastTagQpc_ = lastMarkerQpc_ = 0;
    fg_ = FrameGenState{};
    ResetBaseStream();
}

void App::PushBase(const FrameEvent& e) {
    if (!baseMetrics_) {
        baseMetrics_ = std::make_unique<MetricsEngine>(QpcFrequency()); // 40 KB, 프레임 생성 게임에서만
        heldBase_.resize(1024);
    }
    if (heldBaseCount_ < heldBase_.size()) heldBase_[heldBaseCount_++] = e;
}

void App::OnShownFrame(const FrameEvent& e, uint64_t now) {
    if (e.frameType == FrameTypeTag::None) {
        if (baseSource_ == BaseSource::FrameType) PushBase(e); // 꼬리표 없는 Present = 실제 프레임
        return;
    }
    lastTagQpc_ = now;
    const bool generated = FrameTypeTag::IsGenerated(e.frameType);
    if (generated) fgTag_ = e.frameType;
    if (baseSource_ != BaseSource::FrameType) {
        baseSource_ = BaseSource::FrameType; // 꼬리표가 마커보다 정확하므로 바로 갈아탄다
        markerOrigin_ = 0;
        ResetBaseStream();
    }
    if (!generated) PushBase(e);
}

void App::OnBaseMarker(const FrameEvent& e, uint64_t now) {
    if (selector_.Locked() && e.pid != selector_.Pid()) return; // 화면 프레임을 내는 프로세스의 마커만
    if (baseSource_ == BaseSource::FrameType) return;           // 꼬리표가 있으면 그쪽을 쓴다
    if (e.origin != markerOrigin_) {
        // 출처가 둘이면(Reflex + Intel AppPresent) 한쪽만 센다. Reflex 우선
        if (markerOrigin_ == MarkerOrigin::ReflexPcl) return;
        if (markerOrigin_ != 0 && e.origin != MarkerOrigin::ReflexPcl) return;
        markerOrigin_ = e.origin;
        ResetBaseStream();
    }
    lastMarkerQpc_ = now;
    baseSource_ = BaseSource::Marker;
    PushBase(e);
}

void App::UpdateFrameGen(uint64_t now, uint64_t freq) {
    // 꼬리표·마커가 2초 이상 끊기면 (프레임 생성 끔, 메뉴 등) 생성 전 집계를 내려놓는다
    const uint64_t expire = 2 * freq;
    if (baseSource_ == BaseSource::FrameType && now - lastTagQpc_ > expire) {
        baseSource_ = BaseSource::None;
        fgTag_ = 0;
        ResetBaseStream();
    } else if (baseSource_ == BaseSource::Marker && now - lastMarkerQpc_ > expire) {
        baseSource_ = BaseSource::None;
        markerOrigin_ = 0;
        ResetBaseStream();
    }

    if (baseMetrics_ && heldBaseCount_ > 0) {
        std::sort(heldBase_.begin(), heldBase_.begin() + static_cast<ptrdiff_t>(heldBaseCount_),
                  [](const FrameEvent& a, const FrameEvent& b) { return a.qpc < b.qpc; });
        const bool overflow = heldBaseCount_ >= heldBase_.size() / 2;
        size_t k = 0;
        for (; k < heldBaseCount_; ++k) {
            if (!overflow && heldBase_[k].qpc > flushQpc_) break;
            baseMetrics_->AddFrame(heldBase_[k].qpc);
        }
        if (k > 0) {
            std::copy(heldBase_.begin() + static_cast<ptrdiff_t>(k),
                      heldBase_.begin() + static_cast<ptrdiff_t>(heldBaseCount_), heldBase_.begin());
            heldBaseCount_ -= k;
        }
    }

    baseSnap_ = baseMetrics_ && baseSource_ != BaseSource::None ? baseMetrics_->Compute() : MetricsSnapshot{};
    const bool baseRecent = baseMetrics_ && baseMetrics_->HasLastFrame() && now >= baseMetrics_->LastFrameQpc() &&
                            static_cast<double>(now - baseMetrics_->LastFrameQpc()) <= kIdleSec * static_cast<double>(freq);
    if (!idle_ && baseRecent && baseSnap_.hasData && snap_.avgMs > 0.0 && baseSnap_.avgMs > 0.0)
        fg_ = EvaluateFrameGen(1000.0 / snap_.avgMs, 1000.0 / baseSnap_.avgMs, fg_);
    else
        fg_ = FrameGenState{};
}

void App::UpdateFrameGenProviders() {
    if (!etw_ || !measuring_) return;
    // 생성 전 FPS·기술 이름을 볼 수 있는 설정일 때만 구독 (컴팩트 모드는 기술 이름을 그리지 않는다)
    const bool want = target_.valid && (cfg_.showBaseFps || (cfg_.showTech && !cfg_.compact));
    // Reflex 마커는 프레임마다 여러 개(게임 안에서 기록됨)라 이벤트가 많다. 받는 경우:
    //  - DLSS 프레임 생성 DLL 을 불러온 게임
    //  - 이 앱보다 먼저 실행돼 어떤 DLL 을 불러왔는지 모르는 게임: 잠깐(kPclProbeSec) 받아 보고
    //    Reflex 로 프레임 생성이 확인되면 계속, 아니면 끄고 kPclReprobeSec 뒤에 다시 확인
    bool pcl = false;
    if (want && (tech_ & Tech::DlssFG) != 0) {
        pcl = true;
    } else if (want && !targetObserved_) {
        const uint64_t now = QpcNow(), freq = QpcFrequency();
        const bool reflexFg = fg_.active && baseSource_ == BaseSource::Marker && markerOrigin_ == MarkerOrigin::ReflexPcl;
        if (reflexFg) pclProbeUntil_ = now + static_cast<uint64_t>(kPclProbeSec * freq); // 쓰는 동안은 계속 받는다
        if (now >= pclProbeUntil_ && now >= pclNextProbe_) {
            pclProbeUntil_ = now + static_cast<uint64_t>(kPclProbeSec * freq);
            pclNextProbe_ = pclProbeUntil_ + static_cast<uint64_t>(kPclReprobeSec * freq);
        }
        pcl = now < pclProbeUntil_;
    }
    etw_->SetFrameGenProviders(want, pcl);
}

void App::PrintStatus(uint64_t nowQpc) {
    (void)nowQpc;
    const EtwCollector::Stats st = etw_->GetStats();
    SYSTEMTIME tm;
    GetLocalTime(&tm);
    PROCESS_MEMORY_COUNTERS pmc{};
    pmc.cb = sizeof(pmc);
    K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc));
    RECT orc{};
    if (overlay_.Hwnd()) GetWindowRect(overlay_.Hwnd(), &orc);
    wchar_t line[640];
    const std::wstring src = selector_.Locked() ? std::wstring(KindName(selector_.Kind())) : std::wstring(L"(없음)");
    swprintf_s(line,
               L"[%02u:%02u:%02u] %-20.20s src=%-16s | FPS %s  %5.1f ms  1%% %s  0.1%% %s | n=%u low=%u %s| "
               L"cb=%llu push=%llu drop=%llu dwmdup=%llu dwmother=%llu lost=%lu/%lu ooo=%llu | ov=%s@%ld,%ld ws=%.2fMB",
               tm.wHour, tm.wMinute, tm.wSecond, target_.valid ? target_.exeName.c_str() : L"-", src.c_str(),
               Pad3(snap_.hasData, snap_.fps).c_str(), snap_.hasData ? snap_.avgMs : 0.0,
               Pad3(snap_.low1Valid, snap_.low1).c_str(), Pad3(snap_.low01Valid, snap_.low01).c_str(),
               snap_.windowFrames, snap_.lowSamples, idle_ ? L"IDLE " : L"", st.callbacks, st.pushed, st.dropped,
               st.dwmDuplicates, st.dwmOtherOutput, st.etwEventsLost, st.etwBuffersLost, outOfOrder_,
               overlay_.Visible() ? (IsWindowVisible(overlay_.Hwnd()) ? L"on" : L"ON?") : L"off", orc.left, orc.top,
               pmc.WorkingSetSize / (1024.0 * 1024.0));
    std::wstring out = line;
    // 프레임 생성: 생성 전 소스(tag = 프레임 종류 꼬리표, pcl = Reflex, ipm = Intel AppPresent)
    const wchar_t* bsrc = baseSource_ == BaseSource::FrameType ? L"tag"
                          : baseSource_ == BaseSource::Marker  ? (markerOrigin_ == MarkerOrigin::ReflexPcl ? L"pcl" : L"ipm")
                                                               : L"-";
    // 메인 스레드 CPU (직전 줄 이후 사이클, K 단위)와 포그라운드 이벤트 수: 일시적 부하 원인 추적용
    ULONG64 cyc = 0;
    QueryThreadCycleTime(GetCurrentThread(), &cyc);
    const ULONG64 dCyc = cyc - lastStatusCycles_;
    lastStatusCycles_ = cyc;
    swprintf_s(line,
               L" | base=%s %s 1%%=%s fg=%s%d tech='%s' mk=%llu ft=%llu obs=%d pcl=%d pre=%zu stop=%d prov=%d pf=%zu buf=%lu%s | ui=%lluK fgev=%u\n",
               bsrc, Pad3(baseSnap_.hasData, baseSnap_.fps).c_str(), Pad3(baseSnap_.low1Valid, baseSnap_.low1).c_str(),
               fg_.active ? L"x" : L"-", fg_.active ? fg_.multiplier : 0, TechLabel(tech_, fgTag_, fg_).c_str(),
               st.markers, st.frameTypes, targetObserved_ ? 1 : 0, etw_->PclEnabled() ? 1 : 0,
               etw_->PreexistingCount(), etw_->PresentStopEnabled() ? 1 : 0, etw_->EnabledCount(),
               etw_->ProviderPidFilterCount(), st.etwBuffers, etw_->SharedBuffers() ? L"" : L"(코어별)", dCyc / 1000,
               foregroundEvents_);
    out += line;
    ConsoleWrite(out);
}

// ---------------------------------------------------------------------------
// 오버레이 텍스트 / 표시 상태
// ---------------------------------------------------------------------------
void App::UpdateOverlayText() {
    OverlayStats s;
    s.shown = snap_;
    s.idle = idle_;
    s.fg = fg_;
    s.base = baseSnap_;
    if (cfg_.showTech) s.tech = TechLabel(tech_, fgTag_, fg_);
    std::wstring l1, l2;
    FormatOverlayLines(cfg_, s, &l1, &l2); // 설정 편집기 미리보기와 같은 규칙
    overlay_.SetLines(l1, l2);
}

void App::UpdateOverlayVisibility() {
    const bool show = cfg_.overlayVisible && target_.valid && !foregroundIgnored_ && !targetMinimized_ &&
                      IsWindow(target_.hwnd) && !(idle_ && cfg_.idleMode == IdleMode::Hide);
    overlay_.SetVisible(show);
}

// ---------------------------------------------------------------------------
// 설정 / 단축키
// ---------------------------------------------------------------------------
void App::ApplyConfig(const Config& c, bool save) {
    const bool refreshChanged = c.refreshMs != cfg_.refreshMs;
    const bool visibleChanged = c.overlayVisible != cfg_.overlayVisible;
    cfg_ = c;
    cfg_.Clamp();
    overlay_.ApplyConfig(cfg_);
    UpdateOverlayText();
    if (target_.valid) overlay_.UpdatePlacement(target_.hwnd);
    UpdateOverlayVisibility();
    if (visibleChanged) {
        UpdateTray();                       // 트레이 아이콘 색으로 켜짐/꺼짐 표시
        SetMeasuring(cfg_.overlayVisible);  // 꺼짐 = 측정도 정지
    }
    if (refreshChanged && wnd_ && measuring_) StartTickTimer();
    UpdateFrameGenProviders(); // 생성 전 FPS·기술 이름 표시를 끄면 해당 이벤트 구독도 끈다
    if (save) SaveConfigFile();
}

void App::SaveConfigFile() {
    SaveConfig(cfgPath_, cfg_);
    cfgWriteTime_ = ConfigWriteTime(cfgPath_); // 자기 저장으로 인한 변경 알림은 무시
}

void App::ReloadConfigFromFile() {
    const uint64_t t = ConfigWriteTime(cfgPath_);
    if (t == 0 || t == cfgWriteTime_) return;
    cfgWriteTime_ = t;
    Config c = LoadConfig(cfgPath_);
    c.autoStart = cfg_.autoStart; // 자동 실행 등록은 트레이 메뉴로만 바꾼다
    if (c == cfg_) return;
    const bool hotkeysChanged = c.hkToggle != cfg_.hkToggle || c.hkCorner != cfg_.hkCorner ||
                                c.hkMode != cfg_.hkMode || c.hkReset != cfg_.hkReset;
    ApplyConfig(c, false);
    if (hotkeysChanged && !editorWnd_) RegisterHotkeys(true); // 편집기가 열려 있으면 닫힐 때 등록
    if (opt_.Status()) ConsoleWrite(L">> 설정 파일 변경 감지: 다시 적용함\n");
}

void App::OpenConfigFile() {
    // 메모장으로 연다. 저장하면 변경 알림을 받아 바로 적용된다.
    if (ConfigNeedsRewrite(cfgPath_)) SaveConfigFile();
    const std::wstring arg = L"\"" + cfgPath_ + L"\"";
    ShellExecuteW(nullptr, L"open", L"notepad.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
}

void App::RegisterHotkeys(bool notifyFailures) {
    UnregisterHotkeys();
    const Hotkey* keys[4] = {&cfg_.hkToggle, &cfg_.hkCorner, &cfg_.hkMode, &cfg_.hkReset};
    std::wstring failed;
    for (int i = 0; i < 4; ++i) {
        hotkeyOk_[i] = false;
        if (!keys[i]->Enabled()) continue;
        // 4.5 RegisterHotKey 만 사용 (전역 저수준 키보드 후크 금지)
        hotkeyOk_[i] = RegisterHotKey(wnd_, i + 1, keys[i]->mods | MOD_NOREPEAT, keys[i]->vk) != FALSE;
        if (!hotkeyOk_[i]) {
            if (!failed.empty()) failed += L", ";
            failed += HotkeyToString(*keys[i]);
        }
    }
    if (notifyFailures && !failed.empty())
        ShowBalloon(L"단축키 등록 실패", failed + L"\n다른 프로그램이 이미 사용 중입니다. 설정에서 변경하세요.", true);
}

void App::UnregisterHotkeys() {
    if (!wnd_) return;
    for (int i = 0; i < 4; ++i) {
        if (hotkeyOk_[i]) UnregisterHotKey(wnd_, i + 1);
        hotkeyOk_[i] = false;
    }
}

void App::OnHotkey(int id) {
    Config c = cfg_;
    switch (id) {
    case kHkToggle:
        c.overlayVisible = !c.overlayVisible;
        break;
    case kHkCorner:
        c.corner = static_cast<Corner>((static_cast<int>(c.corner) + 1) % 4); // 좌상 → 우상 → 우하 → 좌하
        break;
    case kHkMode:
        c.compact = !c.compact;
        break;
    case kHkReset:
        ResetStats();
        return;
    default:
        return;
    }
    ApplyConfig(c, true);
}

void App::OnCommand(UINT id) {
    Config c = cfg_;
    if (id >= kMenuCorner0 && id < kMenuCorner0 + 4) {
        c.corner = static_cast<Corner>(id - kMenuCorner0);
        ApplyConfig(c, true);
        return;
    }
    if (id >= kMenuLayout0 && id < kMenuLayout0 + 3) {
        const int l = static_cast<int>(id - kMenuLayout0);
        c.compact = l == 0;
        if (l > 0) c.detailLines = l;
        ApplyConfig(c, true);
        return;
    }
    switch (id) {
    case kMenuToggle: c.overlayVisible = !c.overlayVisible; break;
    case kMenuShowFps: c.showFps = !c.showFps; break;
    case kMenuShowMs: c.showFrametime = !c.showFrametime; break;
    case kMenuShowLow1: c.showLow1 = !c.showLow1; break;
    case kMenuShowLow01: c.showLow01 = !c.showLow01; break;
    case kMenuShowTech: c.showTech = !c.showTech; break;
    case kMenuShowBase: c.showBaseFps = !c.showBaseFps; break;
    case kMenuReset: ResetStats(); return;
    case kMenuSettings: LaunchEditor(); return;
    case kMenuExit: RequestQuit(); return;
    case kMenuAutoStart: ToggleAutoStart(); return;
    case kMenuEditConfig: OpenConfigFile(); return;
    default: return;
    }
    ApplyConfig(c, true);
}

void App::ToggleAutoStart() {
    std::wstring err;
    const bool want = !cfg_.autoStart;
    if (!EnsureCom() || !AutoStartSet(want, &err)) {
        MessageBoxW(wnd_, err.empty() ? L"작업 스케줄러를 사용할 수 없습니다." : err.c_str(), kAppName,
                    MB_ICONWARNING | MB_OK | MB_TOPMOST);
    } else {
        cfg_.autoStart = want;
        SaveConfigFile();
    }
    ScheduleTrim(); // COM·작업 스케줄러 DLL 이 남긴 페이지 반납
}

void App::LaunchEditor() {
    // 설정 편집기는 별도 실행 파일 (LiteFpsConfig.exe, 같은 폴더)
    const std::wstring dir = ExecutableDir();
    const std::wstring editor = dir + L"\\" + kEditorExeName;
    if (GetFileAttributesW(editor.c_str()) != INVALID_FILE_ATTRIBUTES &&
        reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", editor.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL)) > 32)
        return;
    ShowBalloon(L"설정 편집기를 찾을 수 없습니다",
                std::wstring(kEditorExeName) + L" 를 LiteFpsCounter.exe 와 같은 폴더에 두세요.\n대신 설정 파일을 메모장으로 엽니다.",
                true);
    OpenConfigFile();
}

void App::EndEditorSession() {
    KillTimer(wnd_, kTimerEditorWatch);
    if (!editorWnd_) return;
    editorWnd_ = nullptr;
    RegisterHotkeys(true); // 편집기에서 바꾼 단축키가 있으면 그것으로 등록
}

// ---------------------------------------------------------------------------
// 시스템 트레이
// ---------------------------------------------------------------------------
void App::AddTrayIcon() {
    if (trayAdded_ || !wnd_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = wnd_;
    nid.uID = kTrayId;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = cfg_.overlayVisible ? trayIconOn_ : trayIconOff_;
    wcscpy_s(nid.szTip, kAppName);
    if (Shell_NotifyIconW(NIM_ADD, &nid)) {
        nid.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &nid);
        trayAdded_ = true;
        UpdateTray();
    }
}

void App::RemoveTrayIcon() {
    if (!trayAdded_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = wnd_;
    nid.uID = kTrayId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    trayAdded_ = false;
}

void App::UpdateTray() {
    if (!trayAdded_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = wnd_;
    nid.uID = kTrayId;
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.hIcon = cfg_.overlayVisible ? trayIconOn_ : trayIconOff_;
    const wchar_t* state = cfg_.overlayVisible ? L"켜짐" : L"꺼짐";
    if (target_.valid)
        swprintf_s(nid.szTip, L"%s: %s\n대상: %.40s\n클릭: 켜기/끄기 · 우클릭: 메뉴", kAppName, state,
                   target_.exeName.c_str());
    else
        swprintf_s(nid.szTip, L"%s: %s\n클릭: 켜기/끄기 · 우클릭: 메뉴", kAppName, state);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void App::ShowBalloon(const wchar_t* title, const std::wstring& text, bool warning) {
    if (!trayAdded_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = wnd_;
    nid.uID = kTrayId;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = (warning ? NIIF_WARNING : NIIF_INFO) | NIIF_RESPECT_QUIET_TIME;
    wcsncpy_s(nid.szInfoTitle, title, _TRUNCATE);
    wcsncpy_s(nid.szInfo, text.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void App::ShowTrayMenu() {
    auto withKey = [](const wchar_t* label, const Hotkey& hk) {
        std::wstring s = label;
        if (hk.Enabled()) s += L"\t" + HotkeyToString(hk);
        return s;
    };
    const UINT chk = MF_STRING | MF_CHECKED, unchk = MF_STRING | MF_UNCHECKED;

    HMENU menu = CreatePopupMenu();
    std::wstring status;
    if (target_.valid) {
        status = L"대상: " + target_.exeName;
        if (selector_.Locked()) status += std::wstring(L"  [") + KindName(selector_.Kind()) + L"]";
    } else {
        status = L"대상 없음";
    }
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, status.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, cfg_.overlayVisible ? chk : unchk, kMenuToggle, withKey(L"오버레이 표시", cfg_.hkToggle).c_str());

    HMENU pos = CreatePopupMenu();
    const wchar_t* corners[4] = {L"좌상단", L"우상단", L"우하단", L"좌하단"};
    for (UINT i = 0; i < 4; ++i) AppendMenuW(pos, MF_STRING, kMenuCorner0 + i, corners[i]);
    CheckMenuRadioItem(pos, kMenuCorner0, kMenuCorner0 + 3, kMenuCorner0 + static_cast<UINT>(cfg_.corner), MF_BYCOMMAND);
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(pos), withKey(L"위치", cfg_.hkCorner).c_str());

    HMENU items = CreatePopupMenu();
    AppendMenuW(items, cfg_.showFps ? chk : unchk, kMenuShowFps, L"FPS");
    AppendMenuW(items, cfg_.showFrametime ? chk : unchk, kMenuShowMs, L"프레임타임 (ms)");
    AppendMenuW(items, cfg_.showLow1 ? chk : unchk, kMenuShowLow1, L"1% Low");
    AppendMenuW(items, cfg_.showLow01 ? chk : unchk, kMenuShowLow01, L"0.1% Low");
    AppendMenuW(items, cfg_.showTech ? chk : unchk, kMenuShowTech, L"기술 이름 (DLSS / FSR / XeSS)");
    AppendMenuW(items, cfg_.showBaseFps ? chk : unchk, kMenuShowBase, L"프레임 생성 전 FPS");
    AppendMenuW(items, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(items, MF_STRING, kMenuLayout0 + 0, withKey(L"컴팩트 (FPS만)", cfg_.hkMode).c_str());
    AppendMenuW(items, MF_STRING, kMenuLayout0 + 1, L"상세 - 1줄");
    AppendMenuW(items, MF_STRING, kMenuLayout0 + 2, L"상세 - 2줄");
    const UINT layoutSel = cfg_.compact ? 0u : static_cast<UINT>(cfg_.detailLines);
    CheckMenuRadioItem(items, kMenuLayout0, kMenuLayout0 + 2, kMenuLayout0 + layoutSel, MF_BYCOMMAND);
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(items), L"표시 항목");

    AppendMenuW(menu, MF_STRING, kMenuReset, withKey(L"통계 리셋", cfg_.hkReset).c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, cfg_.autoStart ? chk : unchk, kMenuAutoStart, L"Windows 시작 시 자동 실행");
    AppendMenuW(menu, MF_STRING, kMenuSettings, L"설정 편집기 열기...");
    AppendMenuW(menu, MF_STRING, kMenuEditConfig, L"설정 파일 직접 열기 (메모장)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuExit, L"종료");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(wnd_); // 메뉴 밖 클릭 시 닫히도록 (알려진 Win32 요구사항)
    TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RIGHTALIGN | TPM_BOTTOMALIGN, pt.x, pt.y, wnd_, nullptr);
    PostMessageW(wnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

} // namespace lfc
