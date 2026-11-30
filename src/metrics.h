#pragma once
#include <cstddef>
#include <cstdint>

namespace lfc {

struct MetricsSnapshot {
    bool hasData = false;      // 1초 창에 프레임타임이 1개 이상
    int fps = 0;               // 실시간 FPS (정수 반올림)
    double avgMs = 0.0;        // 평균 프레임타임 (ms)
    bool low1Valid = false;    // 최소 샘플 가드 통과 여부
    int low1 = 0;              // 1% Low FPS
    bool low01Valid = false;
    int low01 = 0;             // 0.1% Low FPS
    uint32_t windowFrames = 0; // 1초 창 프레임 수
    uint32_t lowSamples = 0;   // Low 계산에 사용된 프레임타임 수
};

// 4.3 통계 계산 엔진.
// 프레임 QPC 타임스탬프를 받아 프레임타임 링(최대 2,048개)을 유지하고,
// 최신 프레임 기준 1초 / 10초 창에서 지표를 계산한다. 동적 할당 없음.
class MetricsEngine {
public:
    static constexpr size_t kCapacity = 2048;     // 1%/0.1% Low 최대 프레임 수
    static constexpr double kFpsWindowSec = 1.0;  // 실시간 FPS·평균 프레임타임 창
    static constexpr double kLowWindowSec = 10.0; // Low 통계 창
    static constexpr double kGapSec = 1.5;        // 이 이상 벌어진 간격은 유휴 구간으로 보고 끊는다
    static constexpr size_t kMinSamples1 = 20;    // 1% Low 최소 샘플
    static constexpr size_t kMinSamples01 = 100;  // 0.1% Low 최소 샘플

    explicit MetricsEngine(uint64_t qpcFrequency);

    void Reset();
    // 프레임 타임스탬프 추가. 이전 프레임보다 과거/동일이면 무시하고 false.
    bool AddFrame(uint64_t qpc);
    MetricsSnapshot Compute();

    bool HasLastFrame() const { return haveLast_; }
    uint64_t LastFrameQpc() const { return lastQpc_; }
    size_t SampleCount() const { return count_; }

private:
    struct Sample {
        uint64_t endQpc; // 이 프레임타임이 끝난 시점 (= 프레임 i의 타임스탬프)
        float ms;        // Δt_i
    };

    uint64_t freq_;
    double msPerTick_;
    uint64_t gapTicks_;
    Sample samples_[kCapacity];
    size_t head_ = 0;  // 다음 쓰기 위치
    size_t count_ = 0;
    uint64_t lastQpc_ = 0;
    bool haveLast_ = false;
    float scratch_[kCapacity];
};

} // namespace lfc
