#pragma once
#include "common.h"

#include <string>
#include <vector>

namespace lfc {

struct TargetInfo {
    HWND hwnd = nullptr;        // 오버레이 배치 기준 창 (UWP는 ApplicationFrameWindow)
    uint32_t pid = 0;           // 실제 렌더링 프로세스 PID (UWP는 CoreWindow 소유 PID)
    uint32_t windowPid = 0;     // hwnd 소유 PID (창 이벤트 구독 범위)
    std::wstring exeName;
    std::vector<uint32_t> pids; // pid + 자식 프로세스 트리 (브라우저 GPU 프로세스 등)
    bool valid = false;
};

enum class ForegroundKind {
    Target,   // 측정 대상
    Ignored,  // 시스템 창 / 자체 프로세스 → 오버레이 일시 숨김
    None,
};

// 4.2 포그라운드 대상 추적기.
// 대상 프로세스에 핸들을 열거나 메모리에 접근하지 않는다.
// (창 → PID 조회와 Toolhelp 프로세스 스냅샷만 사용, WinEvent 훅은 모두 out-of-context)
class TargetTracker {
public:
    using ForegroundCallback = void (*)(HWND hwnd);
    using TargetWindowCallback = void (*)(DWORD event, HWND hwnd);

    bool Install(ForegroundCallback onForeground, TargetWindowCallback onTargetWindow);
    void Uninstall();

    // 포그라운드 창을 평가해 측정 대상인지 판단한다.
    // current: 지금 측정 중인 대상. 같은 프로세스의 창이면 프로세스 스냅샷 없이 current 를 그대로 돌려준다.
    ForegroundKind Evaluate(HWND fg, TargetInfo* out, const TargetInfo* current) const;
    // 진단용: 지정 PID 의 가장 큰 보이는 최상위 창을 대상으로 평가한다.
    ForegroundKind EvaluatePid(uint32_t pid, TargetInfo* out) const;
    // 대상 프로세스 트리를 다시 스캔한다 (늦게 생성된 자식 프로세스 대응)
    static void RefreshProcessTree(TargetInfo* info);

    // 대상 창 프로세스의 이동/크기 조절 시작·끝, 최소화 이벤트만 구독한다.
    void WatchTargetWindow(uint32_t windowPid);
    // 사용자가 창을 끄는 동안에만 EVENT_OBJECT_LOCATIONCHANGE 를 구독한다
    // (상시 구독 시 커서·캐럿 이벤트로 불필요한 깨우기가 생기므로).
    void SetLiveMove(bool active);

private:
    static void CALLBACK WinEventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG idObject, LONG idChild,
                                      DWORD thread, DWORD time);

    HWINEVENTHOOK fgHook_ = nullptr;
    HWINEVENTHOOK sysHook_ = nullptr;
    HWINEVENTHOOK locHook_ = nullptr;
    uint32_t watchedPid_ = 0;
};

} // namespace lfc
