#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gfx {

constexpr uint32_t kPassDepth = 8;

struct ImagePass {
    uint64_t commands = 0;
    uint32_t pass = 0, attachment = 0, layer = 0;
};

template <typename Formats>
class PassStores {
public:
    struct Pass {
        size_t at;
        Formats formats;
        uint32_t loads, unstored;
    };

    uint32_t begin(uint64_t commands, size_t at, const Formats& formats, uint32_t loads) {
        if (commands != commands_) passes_.clear();
        commands_ = commands;
        passes_.push_back({at, formats, loads, 0});
        return (uint32_t)passes_.size() - 1;
    }

    const Pass* cleared_later(const ImagePass& last, uint64_t commands, uint32_t layer) {
        if (!commands || last.commands != commands || commands_ != commands || last.layer != layer) return nullptr;
        return drop(passes_[last.pass], 1u << last.attachment);
    }

private:
    static const Pass* drop(Pass& p, uint32_t attachments) {
        if ((p.unstored & attachments) == attachments) return nullptr;
        p.unstored |= attachments;
        return &p;
    }

    std::vector<Pass> passes_;
    uint64_t commands_ = 0;
};

}
