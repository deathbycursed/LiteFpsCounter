#include "source_selector.h"

namespace lfc {

void SourceSelector::Reset(uint32_t foregroundPid) {
    foregroundPid_ = foregroundPid;
    locked_ = false;
    pid_ = 0;
    kind_ = FrameKind::Count;
    lockQpc_ = 0;
    everLockedApp_ = false;
}

void SourceSelector::Lock(uint32_t pid, FrameKind kind, uint64_t nowQpc) {
    locked_ = true;
    pid_ = pid;
    kind_ = kind;
    lockQpc_ = nowQpc;
    if (KindTier(kind) <= 1) everLockedApp_ = true;
}

bool SourceSelector::Evaluate(const FrameEvent* events, size_t count, uint64_t nowQpc, uint64_t qpcFrequency,
                              bool haveLastFrame, uint64_t lastFrameQpc) {
    if (count == 0) return false;

    struct Candidate {
        uint32_t pid;
        FrameKind kind;
        uint32_t count;
    };
    constexpr size_t kMaxCandidates = 32;
    Candidate cands[kMaxCandidates];
    size_t nc = 0;

    for (size_t i = 0; i < count; ++i) {
        const FrameEvent& e = events[i];
        size_t k = 0;
        for (; k < nc; ++k)
            if (cands[k].pid == e.pid && cands[k].kind == e.kind) break;
        if (k == nc) {
            if (nc == kMaxCandidates) continue;
            cands[nc++] = Candidate{e.pid, e.kind, 0};
        }
        ++cands[k].count;
    }

    // 정렬 키: Tier → 포그라운드 PID 우선 → 같은 Tier 내 종류 우선순위 → 이벤트 수
    const Candidate* best = nullptr;
    auto better = [&](const Candidate& a, const Candidate& b) {
        const int ta = KindTier(a.kind), tb = KindTier(b.kind);
        if (ta != tb) return ta < tb;
        const int fa = a.pid == foregroundPid_ ? 0 : 1, fb = b.pid == foregroundPid_ ? 0 : 1;
        if (fa != fb) return fa < fb;
        const int pa = KindPriority(a.kind), pb = KindPriority(b.kind);
        if (pa != pb) return pa < pb;
        return a.count > b.count;
    };
    for (size_t k = 0; k < nc; ++k) {
        const Candidate& c = cands[k];
        if (c.count < kMinEventsToLock) continue;
        if (KindTier(c.kind) > 2) continue; // AppMarker 등 표시 프레임이 아닌 이벤트
        if (c.kind == FrameKind::Dwm && everLockedApp_) continue;
        if (!best || better(c, *best)) best = &c;
    }
    if (!best) return false;

    if (!locked_) {
        Lock(best->pid, best->kind, nowQpc);
        return true;
    }
    if (best->pid == pid_ && best->kind == kind_) return false;

    const int bestTier = KindTier(best->kind);
    if (bestTier < Tier()) { // 승격 (예: DWM 폴백 → DXGI)
        Lock(best->pid, best->kind, nowQpc);
        return true;
    }

    const uint64_t lastActivity = haveLastFrame && lastFrameQpc > lockQpc_ ? lastFrameQpc : lockQpc_;
    const bool stale = nowQpc > lastActivity &&
                       static_cast<double>(nowQpc - lastActivity) > kStaleSec * static_cast<double>(qpcFrequency);
    if (stale && bestTier <= Tier()) {
        Lock(best->pid, best->kind, nowQpc);
        return true;
    }
    return false;
}

} // namespace lfc
