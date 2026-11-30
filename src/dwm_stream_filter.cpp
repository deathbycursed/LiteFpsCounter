#include "dwm_stream_filter.h"

#include <cmath>

namespace lfc {

void DwmStreamFilter::Reset() {
    for (auto& s : streams_) s = Stream{};
}

int DwmStreamFilter::StreamCount() const {
    int n = 0;
    for (const auto& s : streams_) n += s.used ? 1 : 0;
    return n;
}

int DwmStreamFilter::Assign(uint64_t qpc, uint64_t refresh, bool* duplicate) {
    *duplicate = false;
    int best = -1;
    uint64_t bestDelta = UINT64_MAX;
    for (int i = 0; i < kMaxStreams; ++i) {
        Stream& s = streams_[i];
        if (!s.used) continue;
        if (refresh <= s.lastRefresh) {
            // 같은(또는 직전) VBlank 를 다시 목표로 한 재스케줄 → 중복
            if (s.lastRefresh - refresh <= 2) {
                *duplicate = true;
                if (qpc > s.lastQpc) s.lastQpc = qpc;
                return i;
            }
            continue;
        }
        const uint64_t delta = refresh - s.lastRefresh;
        const double elapsed = qpc > s.lastQpc ? static_cast<double>(qpc - s.lastQpc) / static_cast<double>(freq_) : 0.0;
        const double maxGrowth = elapsed * 1000.0 + 8.0; // 1000Hz 를 넘는 출력은 없다고 가정
        if (static_cast<double>(delta) <= maxGrowth && delta < bestDelta) {
            best = i;
            bestDelta = delta;
        }
    }
    if (best >= 0) {
        Stream& s = streams_[best];
        s.lastRefresh = refresh;
        s.lastQpc = qpc;
        const uint64_t span = qpc > s.baseQpc ? qpc - s.baseQpc : 0;
        if (static_cast<double>(span) >= kLearnSec * static_cast<double>(freq_))
            s.hz = static_cast<double>(refresh - s.baseRefresh) / (static_cast<double>(span) / static_cast<double>(freq_));
        return best;
    }
    // 새 스트림 (빈 슬롯, 없으면 가장 오래 조용한 스트림 교체)
    int slot = -1;
    for (int i = 0; i < kMaxStreams && slot < 0; ++i)
        if (!streams_[i].used) slot = i;
    if (slot < 0) {
        slot = 0;
        for (int i = 1; i < kMaxStreams; ++i)
            if (streams_[i].lastQpc < streams_[slot].lastQpc) slot = i;
    }
    streams_[slot] = Stream{true, refresh, qpc, refresh, qpc, 0.0};
    return slot;
}

DwmStreamFilter::Result DwmStreamFilter::Process(uint64_t qpc, uint64_t targetRefresh, uint32_t desiredHz) {
    if (targetRefresh == 0) return Result::Accept; // 분류 불가: 그대로 통과
    bool duplicate = false;
    const int idx = Assign(qpc, targetRefresh, &duplicate);
    if (duplicate) return Result::Duplicate;
    if (desiredHz == 0 || StreamCount() <= 1) return Result::Accept; // 단일 출력

    // 대상 모니터 주사율에 가장 가까운 (추정 완료된) 스트림
    int best = -1;
    double bestErr = 1e9;
    for (int i = 0; i < kMaxStreams; ++i) {
        if (!streams_[i].used || streams_[i].hz <= 0.0) continue;
        const double err = std::fabs(streams_[i].hz - desiredHz) / desiredHz;
        if (err < bestErr) {
            bestErr = err;
            best = i;
        }
    }
    if (best < 0) return Result::Learning;
    if (streams_[idx].hz <= 0.0) return Result::Learning;
    return idx == best ? Result::Accept : Result::OtherOutput;
}

} // namespace lfc
