#pragma once
#include "common.h"
#include "config.h"
#include "etw_collector.h"
#include "metrics.h"
#include "overlay.h"
#include "source_selector.h"
#include "target_tracker.h"

#include <memory>
#include <string>
#include <vector>

namespace lfc {

struct AppOptions {
    bool cli = false;          // 콘솔에 매 갱신 주기 진단 상태 출력
    std::wstring logPath;      // 진단 출력을 파일로도 기록
    uint32_t exitAfterSec = 0; // 진단: N초 후 정상 종료
    uint32_t targetPid = 0;    // 진단: 포그라운드 대신 이 PID 의 창을 측정 대상으로 고정
    bool quietStart = false;   // --autostart: 로그온 자동 실행 시 시작 알림 생략
    bool Status() const { return cli || !logPath.empty(); }
};

// 메인 UI 및 오버레이 스레드 (Win32 메시지 루프).
// 트레이, RegisterHotKey, 타이머, 포그라운드 추적, 통계 계산, 오버레이 갱신을 모두 이 스레드에서 처리한다.
class App {
public:
    int Run(HINSTANCE inst, const AppOptions& opt);

    // WinEvent 훅 콜백 (메인 스레드에서 호출됨)
    void OnForeground(HWND hwnd);
    void OnTargetWindow(DWORD event, HWND hwnd);

    void RequestQuit();

private:
    static LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    bool Init(std::wstring* error);
    void Shutdown();

    // 측정 파이프라인
    void OnTick();
    void OnDrain();
    void StartTickTimer();
    void SetMeasuring(bool on); // 오버레이 꺼짐 = Provider·타이머 모두 정지
    void SetTarget(const TargetInfo& t);
    void ResetStats();

    // 오버레이
    void UpdateOverlayText();
    void UpdateOverlayVisibility();

    // 설정 / 단축키 / 트레이
    void ApplyConfig(const Config& c, bool save);
    void SaveConfigFile();
    void ReloadConfigFromFile(); // 설정 파일이 외부에서 저장되면 다시 읽어 적용
    void OpenConfigFile();       // 메모장으로 설정 파일 열기
    void RegisterHotkeys(bool notifyFailures);
    void UnregisterHotkeys();
    void OnHotkey(int id);
    void OnCommand(UINT id);
    void AddTrayIcon();
    void RemoveTrayIcon();
    void UpdateTray(); // 아이콘(켜짐/꺼짐) + 툴팁
    void ToggleAutoStart();
    void ShowTrayMenu();
    void ShowBalloon(const wchar_t* title, const std::wstring& text, bool warning);
    void LaunchEditor();      // 별도 실행 파일 LiteFpsConfig.exe 실행
    void EndEditorSession();  // 편집기 닫힘 → 단축키 다시 등록

    void PrintStatus(uint64_t nowQpc);
    bool EnsureCom();
    void ScheduleTrim();
    void UpdateDwmTargetHz();

    HINSTANCE inst_ = nullptr;
    HWND wnd_ = nullptr;
    AppOptions opt_;
    HANDLE instanceMutex_ = nullptr;
    bool comInit_ = false;
    bool shutdownDone_ = false;

    Config cfg_;
    std::wstring cfgPath_;
    uint64_t cfgWriteTime_ = 0; // 마지막으로 읽거나 쓴 설정 파일 수정 시각

    std::unique_ptr<EtwCollector> etw_;
    std::unique_ptr<MetricsEngine> metrics_;
    SourceSelector selector_;
    TargetTracker tracker_;
    Overlay overlay_;

    TargetInfo target_;
    std::vector<uint32_t> targetPidsSorted_;
    bool foregroundIgnored_ = false;
    bool measuring_ = false;
    bool targetMinimized_ = false;
    int treeRescansLeft_ = 0;
    uint64_t nextRescanQpc_ = 0;

    // 드레인 버퍼 (시작 시 1회 할당)
    std::vector<FrameEvent> chunk_; // 드레인 청크 (제자리 필터링)
    std::vector<FrameEvent> held_;  // 재정렬 대기 (Flush 시점 이후 이벤트)
    size_t heldCount_ = 0;
    uint64_t flushQpc_ = 0;
    uint64_t outOfOrder_ = 0;

    MetricsSnapshot snap_;
    bool idle_ = true;

    HICON trayIconOn_ = nullptr;
    HICON trayIconOff_ = nullptr;
    UINT taskbarCreatedMsg_ = 0;
    bool trayAdded_ = false;
    HWND editorWnd_ = nullptr; // 열려 있는 설정 편집기 (단축키 일시 해제 중)
    bool hotkeyOk_[4] = {};
};

} // namespace lfc
