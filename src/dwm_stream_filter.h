#pragma once
#include <cstdint>

namespace lfc {

// Dwm-Core SCHEDULE_PRESENT 이벤트를 출력(모니터)별 스트림으로 나눈다.
//
// 주사율이 다른 모니터가 여럿이면 DWM 은 출력마다 따로 합성하고, 각 출력의 VBlank 카운터
// (cRefreshPresent)는 서로 다른 속도로 증가한다. 이 필터는 카운터 연속성으로 이벤트를 스트림에
// 배정하고, 카운터 증가 속도로 스트림의 주사율을 추정한 뒤, 대상 창이 있는 모니터 주사율에 가장 가까운
// 스트림의 이벤트만 통과시킨다. 같은 VBlank 를 목표로 한 재스케줄(중복)도 제거한다.
// ETW 콜백에서 호출되므로 동적 할당·락이 없다.
class DwmStreamFilter {
public:
    enum class Result { Accept, Duplicate, OtherOutput, Learning };
    static constexpr int kMaxStreams = 4;
    static constexpr double kLearnSec = 0.25; // 주사율 추정에 필요한 최소 관측 구간

    void SetFrequency(uint64_t qpcFrequency) { freq_ = qpcFrequency ? qpcFrequency : 10'000'000; }
    void Reset();

    // desiredHz = 대상 모니터 주사율 (0 이면 모든 출력 허용)
    Result Process(uint64_t qpc, uint64_t targetRefresh, uint32_t desiredHz);

    int StreamCount() const;
    double StreamHz(int i) const { return streams_[i].used ? streams_[i].hz : 0.0; }

private:
    struct Stream {
        bool used;
        uint64_t baseRefresh, baseQpc;
        uint64_t lastRefresh, lastQpc;
        double hz;
    };
    int Assign(uint64_t qpc, uint64_t refresh, bool* duplicate);

    Stream streams_[kMaxStreams]{};
    uint64_t freq_ = 10'000'000;
};

} // namespace lfc
