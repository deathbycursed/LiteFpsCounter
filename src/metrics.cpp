#include "metrics.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace lfc {

MetricsEngine::MetricsEngine(uint64_t qpcFrequency)
    : freq_(qpcFrequency ? qpcFrequency : 10'000'000),
      msPerTick_(1000.0 / static_cast<double>(freq_)),
      gapTicks_(static_cast<uint64_t>(kGapSec * static_cast<double>(freq_))) {
    Reset();
}

void MetricsEngine::Reset() {
    head_ = 0;
    count_ = 0;
    lastQpc_ = 0;
    haveLast_ = false;
}

bool MetricsEngine::AddFrame(uint64_t qpc) {
    if (!haveLast_) {
        lastQpc_ = qpc;
        haveLast_ = true;
        return true;
    }
    if (qpc <= lastQpc_) return false;
    const uint64_t delta = qpc - lastQpc_;
    lastQpc_ = qpc;
    if (delta >= gapTicks_) return true; // 유휴 후 재개: 간격 자체는 프레임타임으로 보지 않는다

    samples_[head_] = Sample{qpc, static_cast<float>(static_cast<double>(delta) * msPerTick_)};
    head_ = (head_ + 1) % kCapacity;
    if (count_ < kCapacity) ++count_;
    return true;
}

MetricsSnapshot MetricsEngine::Compute() {
    MetricsSnapshot s;
    if (count_ == 0) return s;

    const size_t newest = (head_ + kCapacity - 1) % kCapacity;
    const uint64_t latest = samples_[newest].endQpc;
    const uint64_t fpsWindow = static_cast<uint64_t>(kFpsWindowSec * static_cast<double>(freq_));
    const uint64_t lowWindow = static_cast<uint64_t>(kLowWindowSec * static_cast<double>(freq_));

    // 최신 → 과거 순회
    double sum1 = 0.0;
    uint32_t n1 = 0;
    size_t m = 0;
    double total = 0.0; // Low 창 전체 시간
    for (size_t k = 0; k < count_; ++k) {
        const Sample& smp = samples_[(newest + kCapacity - k) % kCapacity];
        const uint64_t age = latest - smp.endQpc;
        if (age < fpsWindow) {
            sum1 += smp.ms;
            ++n1;
        }
        if (age <= lowWindow) {
            scratch_[m++] = smp.ms;
            total += smp.ms;
        } else {
            break; // 이후는 모두 더 오래됨
        }
    }

    if (n1 > 0 && sum1 > 0.0) {
        s.hasData = true;
        s.windowFrames = n1;
        s.avgMs = sum1 / n1;
        s.fps = static_cast<int>(std::lround(n1 / (sum1 / 1000.0)));
    }

    s.lowSamples = static_cast<uint32_t>(m);
    if (m >= kMinSamples1) {
        // 느린 프레임 순(내림차순)으로 누적 시간이 전체의 상위 1% / 0.1%에 도달할 때까지의 평균.
        // 전체를 정렬할 필요는 없다: 가장 느린 j 개의 합은 항상 j × 평균 이상이므로, 가장 느린
        // ceil(1% × m) 개 안에서 반드시 전체 시간의 1% (0.1% 는 더 일찍) 에 도달한다.
        // 그 개수만 골라(nth_element, O(m)) 정렬한다. 2,048 프레임에서 전체 정렬 대비 약 1/15.
        const size_t top = std::min(m, (m + 99) / 100);
        std::nth_element(scratch_, scratch_ + (top - 1), scratch_ + m, std::greater<float>());
        std::sort(scratch_, scratch_ + top, std::greater<float>());

        auto lowFps = [&](double fraction) {
            const double threshold = total * fraction;
            double acc = 0.0;
            size_t k = 0;
            while (k < top) {
                acc += scratch_[k++];
                if (acc >= threshold) break;
            }
            const double avg = acc / static_cast<double>(k);
            return avg > 0.0 ? static_cast<int>(std::lround(1000.0 / avg)) : 0;
        };

        s.low1Valid = true;
        s.low1 = lowFps(0.01);
        if (m >= kMinSamples01) {
            s.low01Valid = true;
            s.low01 = lowFps(0.001);
        }
    }
    return s;
}

} // namespace lfc
