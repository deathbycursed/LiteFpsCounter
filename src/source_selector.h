#pragma once
#include "common.h"

#include <cstddef>

namespace lfc {

// 4.1 중복 집계 방지: 대상(프로세스 트리)별로 단일 Primary 소스 (PID, 이벤트 종류)만 집계한다.
//   1) DXGI / D3D9 Present가 관측되면 그 런타임 Present Start를 기준 소스로 잠금
//   2) 런타임 이벤트 없이 DxgKrnl Present/Flip만 관측되면 DxgKrnl 이벤트 사용 (Vulkan/OpenGL 등)
//   3) 위 이벤트가 전혀 없으면 Dwm-Core 합성 프레임으로 폴백
// 잠금 후에는 더 높은 Tier가 나타날 때만 승격하며, 잠긴 소스가 3초 이상 멈춘 경우에만
// 같은 Tier의 다른 소스로 교체한다. 앱 소스(Tier 0/1)를 한 번이라도 잡은 대상은 DWM으로 되돌아가지 않는다.
class SourceSelector {
public:
    static constexpr uint32_t kMinEventsToLock = 2;
    static constexpr double kStaleSec = 3.0;

    void Reset(uint32_t foregroundPid);

    // 대상 PID 집합으로 이미 걸러진 배치를 평가한다. 잠금이 바뀌면 true (호출자는 통계를 리셋).
    bool Evaluate(const FrameEvent* events, size_t count, uint64_t nowQpc, uint64_t qpcFrequency,
                  bool haveLastFrame, uint64_t lastFrameQpc);

    bool Matches(const FrameEvent& e) const { return locked_ && e.pid == pid_ && e.kind == kind_; }
    bool Locked() const { return locked_; }
    uint32_t Pid() const { return pid_; }
    FrameKind Kind() const { return kind_; }
    int Tier() const { return locked_ ? KindTier(kind_) : 3; }
    bool EverLockedApp() const { return everLockedApp_; }

private:
    void Lock(uint32_t pid, FrameKind kind, uint64_t nowQpc);

    uint32_t foregroundPid_ = 0;
    bool locked_ = false;
    uint32_t pid_ = 0;
    FrameKind kind_ = FrameKind::Count;
    uint64_t lockQpc_ = 0;
    bool everLockedApp_ = false;
};

} // namespace lfc
