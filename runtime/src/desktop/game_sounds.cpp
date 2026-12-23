#include "game_sounds.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace desktop::game_sounds {
namespace {

constexpr int kNoItem = -1, kMaxSeconds = 10, kPage = 1 << 16;

class Archive {
public:
    explicit Archive(const std::string& path) : file_(path, std::ios::binary | std::ios::ate), size_(file_ ? (int64_t)file_.tellg() : 0) {}

    int64_t size() const { return size_; }
    int u8(int64_t at) {
        if (at < 0 || at >= size_) throw std::runtime_error("outside the file");
        std::vector<char>& page = pages_[at / kPage];
        if (page.empty()) {
            page.resize(kPage);
            file_.clear();
            file_.seekg(at / kPage * kPage);
            file_.read(page.data(), kPage);
        }
        return (uint8_t)page[at % kPage];
    }
    int u16(int64_t at) { return u8(at) << 8 | u8(at + 1); }
    int s16(int64_t at) { return (int16_t)u16(at); }
    int s32(int64_t at) { return (int32_t)((uint32_t)u16(at) << 16 | (uint32_t)u16(at + 2)); }
    int offset(int64_t at) { return s32(at + 4); }
    int count(int64_t at, int each) {
        const int n = s32(at);
        if (n < 0 || n > (size_ - at - 4) / each) throw std::runtime_error("bad count");
        return n;
    }
    int64_t entry(int64_t table, int i) {
        if (i < 0 || i >= count(table, 8)) throw std::runtime_error("bad number");
        return table + s32(table + 4 + 8 * (int64_t)i + 4);
    }
    int64_t section(int64_t file, int i) { return file + s32(file + 24 + 12 * i) + 8; }
    bool same(int64_t at, std::string_view text) {
        for (size_t i = 0; i < text.size(); i++)
            if (u8(at + (int64_t)i) != (uint8_t)text[i]) return false;
        return true;
    }

private:
    std::ifstream file_;
    int64_t size_;
    std::map<int64_t, std::vector<char>> pages_;
};

Wave decode(Archive& a, int64_t file) {
    const int64_t info = a.section(file, 0), data = a.section(file, 1), channels = info + 0x14;
    Wave w;
    w.rate = a.s32(info + 4);
    const int frames = a.s32(info + 12);
    w.channels = std::min(2, a.count(channels, 8));
    if (a.u8(info) != 2 || !w.channels || w.rate <= 0 || frames < 0 || frames > (int64_t)kMaxSeconds * w.rate) throw std::runtime_error("bad wave");
    w.samples.resize((size_t)frames * w.channels);
    for (int c = 0; c < w.channels; c++) {
        const int64_t channel = a.entry(channels, c), adpcm = channel + a.offset(channel + 8);
        int64_t from = data + a.offset(channel);
        int last = a.s16(adpcm + 34), before = a.s16(adpcm + 36);
        for (int done = 0; done < frames; from += 8) {
            const int head = a.u8(from), scale = 1 << (head & 15), way = head >> 4 & 7, first = a.s16(adpcm + 4 * way), second = a.s16(adpcm + 4 * way + 2);
            for (int k = 0; k < 14 && done < frames; k++, done++) {
                const int b = a.u8(from + 1 + k / 2);
                int nibble = k % 2 ? b & 15 : b >> 4;
                if (nibble >= 8) nibble -= 16;
                const int v = std::clamp((int)(((int64_t)nibble * scale * 2048 + 1024 + (int64_t)first * last + (int64_t)second * before) >> 11), -32768, 32767);
                w.samples[(size_t)done * w.channels + c] = (int16_t)v;
                before = std::exchange(last, v);
            }
        }
    }
    return w;
}

}  // namespace

std::vector<Wave> load(const std::string& archive, const std::vector<std::string>& names) {
    Archive a(archive);
    const int64_t text = a.section(0, 0), info = a.section(0, 1), data = a.section(0, 2);
    const int64_t strings = text + a.offset(text), tree = text + a.offset(text + 8);
    const int64_t sounds = info + a.offset(info), banks = info + a.offset(info + 24), files = info + a.offset(info + 48);
    std::vector<int> items(a.count(strings, 12), kNoItem);
    for (int i = 0, n = a.count(tree + 4, 20); i < n; i++) {
        const int64_t node = tree + 8 + 20 * (int64_t)i;
        const int at = a.s32(node + 12);
        if ((a.u16(node) & 1) && at >= 0 && at < (int)items.size()) items[at] = a.s32(node + 16);
    }
    const auto file = [&](int id) {
        const int64_t entry = a.entry(files, id), place = entry + a.offset(entry);
        if (a.offset(place) == -1) throw std::runtime_error("missing file");
        return data + a.offset(place);
    };
    std::vector<Wave> waves;
    for (const std::string& name : names) {
        int item = kNoItem;
        for (size_t i = 0; i < items.size() && item == kNoItem; i++) {
            const int64_t entry = strings + 4 + 12 * (int64_t)i;
            if (a.s32(entry + 8) - 1 == (int)name.size() && a.same(strings + a.s32(entry + 4), name)) item = items[i];
        }
        if (item == kNoItem) throw std::runtime_error(name + " missing");
        const int64_t sound = a.entry(sounds, item & 0xFFFFFF);
        if (a.u16(sound + 12) != 0x2202) throw std::runtime_error(name + " is not a wave");
        const int index = a.s32(sound + a.offset(sound + 12));
        const int64_t set = a.section(file(a.s32(sound)), 0), ids = set + a.offset(set), entry = a.entry(set + a.offset(set + 8), index);
        const int64_t wave = ids + 4 + 8 * (int64_t)a.s32(a.entry(entry + a.offset(entry + 16), 0));
        const int64_t bank = file(a.s32(a.entry(banks, a.s32(wave) & 0xFFFFFF)));
        waves.push_back(decode(a, a.section(bank, 1) + a.s32(a.section(bank, 0) + 4 + 12 * (int64_t)a.s32(wave + 4) + 4)));
        waves.back().volume = (float)a.u8(sound + 8) / 127;
    }
    return waves;
}

}  // namespace desktop::game_sounds
