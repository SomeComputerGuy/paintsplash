// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstdint>
#include <unordered_map>

namespace gfx {
struct BgTargetDrawHistory {
    bool valid = false;
    bool first_frame = false;
    uint64_t last_frame = 0;
    bool must_wait(uint64_t frame) const {
        if (!valid) return true;
        if (frame == last_frame) return first_frame;
        return frame < last_frame || frame - last_frame != 1;
    }
    void drawn(uint64_t frame) {
        first_frame = must_wait(frame);
        last_frame = frame;
        valid = true;
    }
};
struct BgTargetFacts {
    bool redrawn = false;
    bool regular = false;
    bool readBack = false;
    bool peeked = false;
    bool copiedOccasionally = false;
};
enum BgVerdict : uint8_t { kBgSkippable, kBgOff, kBgFirstFrame, kBgReadBack, kBgCopied, kBgVerdicts };
inline BgVerdict bg_classify(const BgTargetFacts* colors, int colorCount, const BgTargetFacts* depth) {
    auto check = [](const BgTargetFacts& t) {
        if (t.readBack || t.peeked) return kBgReadBack;
        if (t.copiedOccasionally) return kBgCopied;
        if (!t.redrawn && !t.regular) return kBgFirstFrame;
        return kBgSkippable;
    };
    for (int i = 0; i < colorCount; i++)
        if (BgVerdict v = check(colors[i]); v != kBgSkippable) return v;
    if (depth)
        if (BgVerdict v = check(*depth); v != kBgSkippable) return v;
    return kBgSkippable;
}
inline constexpr uint64_t kBgQuietFrames = 120;
inline constexpr uint64_t kBgRegularFrames = 3;
class BgTracker {
public:
    void drawn(uint32_t addr, uint64_t frame) {
        Use& u = use_[addr];
        const bool continues = u.history.valid && (u.history.last_frame == frame || u.history.last_frame + 1 == frame);
        if (!continues) u.drawRunStart = frame;
        u.history.drawn(frame);
        if (u.drawRunStart != kNever && frame - u.drawRunStart + 1 >= kBgRegularFrames) u.regular = true;
    }
    void copied(uint32_t addr, uint64_t frame) {
        Use& u = use_[addr];
        if (u.copied != frame) {
            if (u.copied == kNever || u.copied + 1 != frame) u.copyRunStart = frame;
            u.copied = frame;
        }
    }
    void left_out(uint32_t addr, uint64_t frame) { use_[addr].leftOut = frame; }
    void forget() {
        for (auto it = use_.begin(); it != use_.end();) {
            if (!it->second.regular) { it = use_.erase(it); continue; }
            it->second = Use{};
            it->second.regular = true;
            ++it;
        }
    }
    bool left_out_in(uint32_t addr, uint64_t frame) const {
        auto it = use_.find(addr);
        return it != use_.end() && it->second.leftOut == frame;
    }
    void read_back(uint32_t addr, uint64_t frame) { use_[addr].readBack = frame; }
    void peeked(uint32_t addr, uint64_t frame) { use_[addr].peeked = frame; }
    BgTargetFacts facts(uint32_t addr, uint64_t frame) const {
        BgTargetFacts f;
        auto it = use_.find(addr);
        if (it == use_.end()) return f;
        const Use& u = it->second;
        auto within = [frame](uint64_t at) { return at != kNever && at <= frame && frame - at <= kBgQuietFrames; };
        f.redrawn = !u.history.must_wait(frame);
        f.readBack = within(u.readBack);
        f.peeked = within(u.peeked);
        f.regular = u.regular;
        const bool everyFrame = u.copied != kNever && u.copied <= frame && frame - u.copied <= 1 && u.copyRunStart != kNever &&
                                u.copyRunStart < u.copied;
        f.copiedOccasionally = within(u.copied) && !everyFrame;
        return f;
    }

private:
    static constexpr uint64_t kNever = ~uint64_t{0};
    struct Use {
        BgTargetDrawHistory history;
        uint64_t readBack = kNever, peeked = kNever, leftOut = kNever;
        uint64_t copied = kNever, copyRunStart = kNever;
        uint64_t drawRunStart = kNever;
        bool regular = false;
    };
    std::unordered_map<uint32_t, Use> use_;
};
inline BgTracker& bg_tracker() {
    static BgTracker t;
    return t;
}
}
