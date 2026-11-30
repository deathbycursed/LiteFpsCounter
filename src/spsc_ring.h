#pragma once
#include <atomic>
#include <cstddef>

namespace lfc {

#pragma warning(push)
#pragma warning(disable : 4324) // false sharing 방지용 alignas 패딩은 의도된 것

// 고정 크기 SPSC(Single-Producer Single-Consumer) 락프리 링 버퍼.
// - Producer: ETW 콜백 스레드 (Push)
// - Consumer: 메인 UI 스레드 (PopMany)
// 동적 할당·뮤텍스 없음. N은 2의 거듭제곱이어야 한다.
template <typename T, size_t N>
class SpscRing {
    static_assert(N >= 2 && (N & (N - 1)) == 0, "N must be a power of two");

public:
    // Producer 전용. 가득 차면 false (호출자가 드롭 카운트).
    bool Push(const T& v) noexcept {
        const size_t h = head_.load(std::memory_order_relaxed);
        const size_t t = tail_.load(std::memory_order_acquire);
        if (h - t >= N) return false;
        buf_[h & (N - 1)] = v;
        head_.store(h + 1, std::memory_order_release);
        return true;
    }

    // Consumer 전용. 최대 max개를 out으로 꺼내고 개수를 반환.
    size_t PopMany(T* out, size_t max) noexcept {
        const size_t t = tail_.load(std::memory_order_relaxed);
        const size_t h = head_.load(std::memory_order_acquire);
        size_t n = h - t;
        if (n > max) n = max;
        for (size_t i = 0; i < n; ++i) out[i] = buf_[(t + i) & (N - 1)];
        tail_.store(t + n, std::memory_order_release);
        return n;
    }

    // Consumer 전용.
    void Clear() noexcept {
        tail_.store(head_.load(std::memory_order_acquire), std::memory_order_release);
    }

    static constexpr size_t Capacity() noexcept { return N; }

private:
    alignas(64) std::atomic<size_t> head_{0};
    alignas(64) std::atomic<size_t> tail_{0};
    alignas(64) T buf_[N];
};

#pragma warning(pop)

} // namespace lfc
