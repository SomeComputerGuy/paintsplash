#include "shadow_blocks.h"

#include <cstring>
#include <mutex>
#include <unordered_map>

#include "../runtime.h"

namespace shadow_blocks {
namespace {
constexpr uint32_t kMost = 256, kPictures = 60, kLargest = 4096;
struct Block {
    uint32_t addr, size;
};
struct Seen {
    uint32_t size, picture;
};
struct Given {
    uint32_t size;
    size_t at;
};
std::mutex g_mutex;
std::vector<Block> g_wanted;
std::unordered_map<uint32_t, Seen> g_seen;
std::unordered_map<uint32_t, Given> g_given;
std::vector<uint32_t> g_words;
uint32_t g_picture = 0;
bool g_changed = false;
}

std::vector<uint32_t> at_hand_over() {
    std::vector<uint32_t> words;
    std::lock_guard<std::mutex> lk(g_mutex);
    size_t n = 0;
    for (const Block& b : g_wanted) n += 2 + b.size / 4;
    words.resize(n);
    uint32_t* w = words.data();
    for (const Block& b : g_wanted) {
        *w++ = b.addr, *w++ = b.size;
        std::memcpy(w, mem::ptr(b.addr), b.size);
        w += b.size / 4;
    }
    return words;
}

void given(const uint32_t* words, uint32_t count) {
    g_words.assign(words, words + count);
    g_given.clear();
    for (size_t i = 0; i + 2 <= g_words.size(); i += 2 + g_words[i + 1] / 4) g_given[g_words[i]] = {g_words[i + 1], i + 2};
}

const uint8_t* read(uint32_t addr, uint32_t size) {
    const auto it = g_given.find(addr);
    return it != g_given.end() && size <= it->second.size ? (const uint8_t*)&g_words[it->second.at] : mem::ptr(addr);
}

const uint8_t* read_for_map(uint32_t addr, uint32_t size) {
    if (size && size <= kLargest && size % 4 == 0 && (g_seen.size() < kMost || g_seen.count(addr))) {
        const auto [it, fresh] = g_seen.try_emplace(addr, Seen{size, g_picture});
        if (fresh || it->second.size < size) it->second.size = size, g_changed = true;
        it->second.picture = g_picture;
    }
    return read(addr, size);
}

void picture_over() {
    g_given.clear();
    g_picture++;
    g_changed |= std::erase_if(g_seen, [](const auto& s) { return g_picture - s.second.picture > kPictures; }) > 0;
    if (!g_changed) return;
    g_changed = false;
    std::lock_guard<std::mutex> lk(g_mutex);
    g_wanted.clear();
    for (const auto& [addr, s] : g_seen) g_wanted.push_back({addr, s.size});
}
}
