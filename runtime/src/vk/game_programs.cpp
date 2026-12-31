// SPDX-License-Identifier: MPL-2.0
// Which graphics programs the game's own files hold, and which of them its models use, with what vertex layout and draw state.
// The places of the programs in a shader archive are from Color-Splash-NX (tools/switch/cs_shaders.py, MPL-2.0).
#include "game_programs.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <unordered_map>

#ifndef O_BINARY
#define O_BINARY 0
#endif

namespace game_programs {
namespace {
using Bytes = std::vector<uint8_t>;
constexpr size_t kMaxFile = 64u << 20;

struct Reader {
    const Bytes& b;
    uint32_t byte(size_t at) const { return at < b.size() ? b[at] : 0; }
    uint32_t half(size_t at) const { return at + 2 <= b.size() ? (uint32_t)b[at] << 8 | b[at + 1] : 0; }
    uint32_t word(size_t at) const { return at + 4 <= b.size() ? (uint32_t)b[at] << 24 | b[at + 1] << 16 | b[at + 2] << 8 | b[at + 3] : 0; }
    size_t follow(size_t at) const {
        const int32_t by = (int32_t)word(at);
        const int64_t to = (int64_t)at + by;
        return by && to > 0 && to < (int64_t)b.size() ? (size_t)to : 0;
    }
    std::string text(size_t at) const {
        at = follow(at);
        if (!at) return {};
        const void* end = memchr(&b[at], 0, std::min<size_t>(b.size() - at, 128));
        return end ? std::string((const char*)&b[at], (const uint8_t*)end - &b[at]) : std::string();
    }
};
// name -> place, in the order of the file
std::vector<std::pair<std::string, size_t>> entries(const Reader& r, size_t dict) {
    std::vector<std::pair<std::string, size_t>> out;
    if (!dict) return out;
    const uint32_t n = r.word(dict + 4);
    if (n > 20000) return out;
    for (uint32_t i = 1; i <= n; i++) out.push_back({r.text(dict + 8 + i * 16 + 8), dict + 8 + i * 16 + 12});
    return out;
}

struct File {
    int fd;
    explicit File(const std::string& path) : fd(open(path.c_str(), O_RDONLY | O_BINARY)) {}
    ~File() { if (fd >= 0) close(fd); }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    size_t read(uint64_t at, uint8_t* to, size_t n) const {
        if (fd < 0 || lseek(fd, (off_t)at, SEEK_SET) < 0) return 0;
        size_t got = 0;
        while (got < n) {
            const auto k = ::read(fd, to + got, (unsigned)(n - got));
            if (k <= 0) break;
            got += (size_t)k;
        }
        return got;
    }
    uint64_t size() const {
        struct stat st;
        return fd >= 0 && !fstat(fd, &st) ? (uint64_t)st.st_size : 0;
    }
};

// Unpacks only as much of an LZ11 stream as is asked for, reading the file in small pieces
class Unpacker {
public:
    Unpacker(const File& file, uint64_t at, uint64_t end, uint64_t& read) : file_(file), at_(at), end_(end), read_(read) {
        if (next() != 0x11) return;
        size_ = next() | next() << 8 | next() << 16;
        if (!size_) size_ = next() | next() << 8 | next() << 16 | (uint32_t)next() << 24;
        ok_ = size_ <= 512u << 20;
    }
    size_t size() const { return size_; }
    bool until(size_t n) {
        n = std::min(n, size_);
        while (ok_ && out.size() < n) {
            if (!bits_--) flags_ = next(), bits_ = 7;
            const bool copy = flags_ & 0x80;
            flags_ <<= 1;
            if (!copy) { out.push_back((uint8_t)next()); continue; }
            const uint32_t a = next(), top = a >> 4;
            uint32_t length, back;
            if (top == 0) {
                const uint32_t b = next(), c = next();
                length = ((a & 15) << 4 | b >> 4) + 0x11, back = (b & 15) << 8 | c;
            } else if (top == 1) {
                const uint32_t b = next(), c = next(), d = next();
                length = ((a & 15) << 12 | b << 4 | c >> 4) + 0x111, back = (c & 15) << 8 | d;
            } else {
                length = top + 1, back = (a & 15) << 8 | next();
            }
            if (++back > out.size()) ok_ = false;
            else {
                const size_t from = out.size() - back;
                out.resize(out.size() + length);
                for (size_t i = 0; i < length; i++) out[from + back + i] = out[from + i];
            }
        }
        return ok_;
    }
    Bytes out;

private:
    uint32_t next() {
        if (place_ == have_) {
            have_ = ok_ && at_ < end_ ? file_.read(at_, piece_, (size_t)std::min<uint64_t>(sizeof piece_, end_ - at_)) : 0;
            at_ += have_, read_ += have_, place_ = 0;
            if (!have_) { ok_ = false; return 0; }
        }
        return piece_[place_++];
    }
    const File& file_;
    uint64_t at_, end_;
    uint64_t& read_;
    uint8_t piece_[16384];
    size_t place_ = 0, have_ = 0, size_ = 0;
    uint32_t flags_ = 0, bits_ = 0;
    bool ok_ = true;
};

struct Option {
    std::string name;
    std::vector<std::string> choices;
    uint32_t usual = 0, word = 0, shift = 0, mask = 0;
};
struct Family {
    std::vector<Option> options, live;                   // chosen by the material; by the game while it draws
    std::vector<std::string> attributes;
    uint32_t words = 0, fixedWords = 0;
    std::map<std::vector<uint32_t>, uint32_t> programs;
    uint32_t id = 0;
};

std::vector<Option> options(const Reader& r, size_t dict) {
    std::vector<Option> out;
    for (auto& [name, slot] : entries(r, dict)) {
        const size_t o = r.follow(slot);
        Option k;
        k.name = name;
        k.usual = r.byte(o + 1), k.word = r.byte(o + 5), k.shift = r.byte(o + 7) & 31, k.mask = r.word(o + 8);
        for (auto& [choice, unused] : entries(r, r.follow(o + 16))) k.choices.push_back(choice);
        out.push_back(std::move(k));
    }
    return out;
}

void add_registers(const Reader& r, size_t at, size_t size, std::vector<std::pair<uint16_t, uint32_t>>& out) {
    constexpr uint32_t kSetContextReg = 0x69;
    for (size_t p = at, end = at + size; p + 4 <= end;) {
        const uint32_t head = r.word(p), n = (head >> 16 & 0x3FFF) + 1;
        if (head >> 30 != 3) { p += 4; continue; }
        if ((head >> 8 & 0xFF) == kSetContextReg && p + 4 + n * 4 <= end)
            for (uint32_t i = 1; i < n; i++)
                if (const uint32_t reg = r.word(p + 4) + i - 1; reg < 0x2000) out.push_back({(uint16_t)(0xA000 + reg), r.word(p + 4 + i * 4)});
        p += 4 + n * 4;
    }
}

struct Files {
    Found& found;
    std::map<std::string, Family> families;
    std::map<std::string, uint32_t> layouts;
    std::map<std::vector<uint32_t>, uint32_t> states;
    std::map<std::vector<uint32_t>, uint32_t> uses;
    std::map<Bytes, uint32_t> stages;
    uint32_t familyCount = 0;

    uint32_t stage(Stage&& s) {
        const auto [it, isNew] = stages.emplace(s.code, (uint32_t)found.stages.size());
        if (isNew) found.stages.push_back(std::move(s));
        return it->second;
    }

    void archive(const std::string& name, const Bytes& bytes) {
        const Reader r{bytes};
        if (r.word(0) != 0x46534841) return;
        for (auto& [model, slot] : entries(r, r.follow(0x2C))) {
            const size_t m = r.follow(slot), keys = r.follow(m + 0x5C), list = r.follow(m + 0x58);
            if (!m || !list) continue;
            Family f;
            f.id = familyCount++;
            f.fixedWords = r.byte(m), f.words = r.byte(m) + r.byte(m + 1);
            f.options = options(r, r.follow(m + 0x30)), f.live = options(r, r.follow(m + 0x38));
            for (auto& [attribute, unused] : entries(r, r.follow(m + 0x40))) f.attributes.push_back(attribute);
            if (f.words > 16) continue;
            const Option* bones = nullptr;
            for (const Option& o : f.live) if (o.name == "skinning") bones = &o;
            for (uint32_t i = 0, n = r.half(m + 6); i < n; i++) {
                const size_t p = list + i * 0x4C, vs = r.follow(p + 0x34), ps = r.follow(p + 0x40);
                if (!vs || !ps) continue;
                std::vector<uint32_t> key;
                for (uint32_t w = 0; w < f.words; w++) key.push_back(keys ? r.word(keys + (i * f.words + w) * 4) : 0);
                Program made;
                made.family = f.id;
                if (bones && bones->word < f.words) {
                    made.bones = (key[bones->word] & bones->mask) >> bones->shift;
                    auto rest = key;
                    rest[bones->word] &= ~bones->mask;
                    for (uint32_t w : rest) made.options = made.options * 0x01000193u ^ w ^ w >> 13;
                } else {
                    for (uint32_t w : key) made.options = made.options * 0x01000193u ^ w ^ w >> 13;
                }
                bool whole = true;
                auto take = [&](size_t at) {
                    Stage made;
                    const size_t size = r.word(at + 8), from = r.follow(at + 16), head = r.follow(at + 20), headSize = r.word(at + 12);
                    if (!size || !from || size > bytes.size() - from || !head || headSize > bytes.size() - head) { whole = false; return 0u; }
                    made.code.assign(bytes.begin() + from, bytes.begin() + from + size);
                    add_registers(r, head, headSize, made.regs);
                    return stage(std::move(made));
                };
                made.vs = take(vs), made.ps = take(ps);
                if (!whole) continue;
                f.programs.emplace(key, (uint32_t)found.programs.size());
                found.programs.push_back(std::move(made));
            }
            families[name + "/" + model] = std::move(f);
        }
    }

    // the game's effects: pairs of programs one after the other
    void effects(const Bytes& bytes) {
        const Reader r{bytes};
        constexpr uint32_t kEnd = 1, kVertexHead = 3, kVertexCode = 5, kPixelHead = 6, kPixelCode = 7;
        static const uint8_t kMagic[] = {'G', 'f', 'x', '2'};
        for (auto at = bytes.begin(); (at = std::search(at, bytes.end(), kMagic, kMagic + 4)) != bytes.end();) {
            const size_t start = at - bytes.begin();
            at += 4;
            if (r.word(start + 4) != 32 || r.word(start + 8) > 10) continue;
            std::map<uint32_t, std::array<Stage, 2>> pairs;
            size_t p = start + 32;
            while (r.word(p) == 0x424C4B7B) {
                const size_t head = r.word(p + 4), type = r.word(p + 16), size = r.word(p + 20), index = r.word(p + 28), data = p + head;
                if (head < 32 || head > 256 || data + size > bytes.size()) break;
                auto& [vs, ps] = pairs[(uint32_t)index];
                if (type == kVertexHead && size >= 52 * 4) {
                    auto w = [&](size_t i) { return r.word(data + i * 4); };
                    vs.regs = {{0xA21A, w(0)}, {0xA2A1, w(1)}, {0xA1B1, w(2)}, {0xA207, w(14)}};
                    for (uint32_t i = 0; i < std::min(w(3), 10u); i++) vs.regs.push_back({(uint16_t)(0xA185 + i), w(4 + i)});
                    for (uint32_t i = 0; i < 32; i++) vs.regs.push_back({(uint16_t)(0xA0E0 + i), i < std::min(w(16), 32u) ? w(17 + i) : 0xFF});
                } else if (type == kPixelHead && size >= 41 * 4) {
                    auto w = [&](size_t i) { return r.word(data + i * 4); };
                    ps.regs = {{0xA214, w(0)}, {0xA1B3, w(2)}, {0xA1B4, w(3)}, {0xA08F, w(37)}, {0xA1E8, w(38)}, {0xA203, w(39)}, {0xA1B6, w(40)}};
                    for (uint32_t i = 0; i < std::min(w(4), 32u); i++) ps.regs.push_back({(uint16_t)(0xA191 + i), w(5 + i)});
                } else if (type == kVertexCode || type == kPixelCode) {
                    (type == kVertexCode ? vs : ps).code.assign(bytes.begin() + data, bytes.begin() + data + size);
                }
                p = data + size;
                if (type == kEnd) break;
            }
            for (auto& [index, k] : pairs)
                if (auto& [vs, ps] = k; !vs.code.empty() && !ps.code.empty() && !vs.regs.empty() && !ps.regs.empty())
                    found.programs.push_back({effectsFamily, 0, 0, stage(std::move(vs)), stage(std::move(ps))});
        }
    }
    uint32_t effectsFamily = 0;

    struct Format { uint8_t hw, kind, sign, parts, bytes, swap; };
    static const Format* format(uint32_t raw) {
        static const std::map<uint32_t, Format> known = {
            {0x000, {1, 0, 0, 1, 1, 0}}, {0x100, {1, 1, 0, 1, 1, 0}}, {0x200, {1, 0, 1, 1, 1, 0}}, {0x004, {7, 0, 0, 2, 2, 0}},
            {0x104, {7, 1, 0, 2, 2, 0}}, {0x204, {7, 0, 1, 2, 2, 0}}, {0x007, {15, 0, 0, 2, 4, 1}}, {0x107, {15, 1, 0, 2, 4, 1}},
            {0x207, {15, 0, 1, 2, 4, 1}}, {0x808, {16, 2, 0, 2, 4, 1}}, {0x00A, {26, 0, 0, 4, 4, 0}}, {0x10A, {26, 1, 0, 4, 4, 0}},
            {0x20A, {26, 0, 1, 4, 4, 0}}, {0x20B, {25, 0, 1, 4, 4, 2}}, {0x80D, {30, 2, 0, 2, 8, 2}}, {0x80F, {32, 2, 0, 4, 8, 1}},
            {0x811, {48, 2, 0, 3, 12, 2}}, {0x813, {35, 2, 0, 4, 16, 2}}};
        auto it = known.find(raw);
        return it == known.end() ? nullptr : &it->second;
    }
    // The vertex layout as the game writes it for the graphics chip
    static bool fetch_words(const std::vector<std::array<uint32_t, 4>>& attributes, Bytes& out) {
        std::vector<uint32_t> w;
        if (attributes.empty() || attributes.size() > 8) return false;
        w = {2, 0x01800000u | (uint32_t)(attributes.size() - 1) << 10, 0, 0x8A000000u};
        for (auto [location, buffer, offset, raw] : attributes) {
            const Format* f = format(raw);
            if (!f) return false;
            w.push_back(1u | (0xA0u + buffer) << 8 | (uint32_t)(f->bytes - 1) << 26);
            uint32_t b = location | (uint32_t)f->hw << 22 | (uint32_t)f->kind << 28 | (uint32_t)f->sign << 30;
            for (uint32_t i = 0; i < 4; i++) b |= (i < f->parts ? i : i == 3 ? 5u : 4u) << (9 + i * 3);
            w.push_back(b);
            w.push_back(offset | (uint32_t)f->swap << 16 | 1u << 19);
            w.push_back(0);
        }
        for (uint32_t x : w)
            for (int i = 0; i < 4; i++) out.push_back((uint8_t)(x >> (8 * i)));
        return true;
    }

    void model(const Bytes& bytes) {
        const Reader r{bytes};
        std::set<std::vector<uint32_t>> here;
        for (auto& [name, slot] : entries(r, r.follow(0x20))) {
            const size_t m = r.follow(slot);
            if (r.word(m) != 0x464D444C) continue;
            const size_t vertices = r.follow(m + 0x10);
            std::map<uint32_t, size_t> materials;
            for (auto& [unused, at] : entries(r, r.follow(m + 0x18)))
                if (const size_t x = r.follow(at)) materials[r.half(x + 12)] = x;
            for (auto& [unused, at] : entries(r, r.follow(m + 0x14))) {
                const size_t shape = r.follow(at);
                auto found_material = materials.find(r.half(shape + 14));
                if (!shape || !vertices || found_material == materials.end()) continue;
                const size_t material = found_material->second, assign = r.follow(material + 0x24), state = r.follow(material + 0x20);
                const uint32_t bones = r.byte(shape + 0x16) + 1;  // as the game chooses "skinning": 1 for a shape without a bone in its points
                const size_t vertex = vertices + (size_t)r.half(shape + 0x12) * 0x20;
                auto fam = assign ? families.find(r.text(assign) + "/" + r.text(assign + 4)) : families.end();
                if (fam == families.end() || !state || r.word(vertex) != 0x46565458) continue;
                const Family& f = fam->second;

                std::map<std::string, std::string> chosen;
                for (auto& [option, value] : entries(r, r.follow(assign + 0x18))) chosen[option] = r.text(value);
                std::vector<uint32_t> key(f.words);
                auto put = [&](const Option& o, uint32_t choice) { if (o.word < f.words) key[o.word] |= choice << o.shift & o.mask; };
                for (const Option& o : f.options) {
                    const auto value = std::find(o.choices.begin(), o.choices.end(), chosen.count(o.name) ? chosen[o.name] : std::string());
                    put(o, value == o.choices.end() ? o.usual : (uint32_t)(value - o.choices.begin()));
                }
                auto with_bones = [&](uint32_t n) {
                    for (const Option& o : f.live) {
                        if (o.word < f.words) key[o.word] &= ~o.mask;
                        put(o, o.name == "skinning" && n < o.choices.size() ? n : o.usual);
                    }
                    return f.programs.find(key);
                };
                auto program = with_bones(bones);
                if (program == f.programs.end()) program = with_bones(0);  // some kinds have one program for all

                std::map<std::string, size_t> held;
                for (uint32_t i = 0, list = (uint32_t)r.follow(vertex + 0x10); i < r.byte(vertex + 4) && list; i++) held[r.text(list + i * 12)] = list + i * 12;
                std::vector<std::array<uint32_t, 4>> attributes;
                for (auto& [wanted, source] : entries(r, r.follow(assign + 0x10))) {
                    const auto place = std::find(f.attributes.begin(), f.attributes.end(), wanted);
                    const auto from = held.find(r.text(source));
                    if (place == f.attributes.end() || from == held.end()) continue;
                    attributes.push_back({(uint32_t)(place - f.attributes.begin()), r.byte(from->second + 4), r.half(from->second + 6), r.word(from->second + 8)});
                }
                std::sort(attributes.begin(), attributes.end());
                Layout layout;
                layout.bones = bones;
                if (!fetch_words(attributes, layout.fetch)) continue;
                const size_t buffers = r.follow(vertex + 0x18);
                for (uint32_t i = 0; i < std::min(r.byte(vertex + 5), 16u); i++) layout.strides.push_back((uint16_t)r.half(buffers + i * 0x18 + 12));
                std::string id((const char*)layout.fetch.data(), layout.fetch.size());
                id.append((const char*)layout.strides.data(), layout.strides.size() * 2);
                id += (char)bones;
                const uint32_t layoutId = layouts.emplace(id, (uint32_t)found.layouts.size()).first->second;
                if (layoutId == found.layouts.size()) found.layouts.push_back(std::move(layout));

                const std::vector<uint32_t> words = {r.word(state + 4), r.word(state + 8), r.word(state + 12), r.word(state + 20), r.word(state + 28)};
                const uint32_t stateId = states.emplace(words, (uint32_t)found.states.size()).first->second;
                if (stateId == found.states.size()) found.states.push_back({words[0], words[1], words[2], words[3], words[4]});
                here.insert({program == f.programs.end() ? ~0u : program->second, layoutId, stateId});
            }
        }
        for (auto& u : here) uses[u]++;
    }
};

bool ends(const std::string& s, const char* end) { return s.size() >= strlen(end) && !s.compare(s.size() - strlen(end), std::string::npos, end); }

void read_model(Files& files, const File& file, uint64_t at, uint64_t end) {
    Unpacker u(file, at, end, files.found.bytesRead);
    if (!u.until(0x30)) return;
    const Reader r{u.out};
    if (r.word(0) != 0x46524553) return;
    // names stand behind everything that describes the model, before its pictures and points
    const size_t names = 0x1C + (size_t)r.word(0x1C) + r.word(0x18);
    if (names < kMaxFile && u.until(names)) files.model(u.out);
}
}  // namespace

bool read(const std::string& content, const std::atomic<bool>& stop, Found& out) {
    Files files{out};
    std::error_code error;
    auto list = [&](const std::string& dir, const char* end) {
        std::vector<std::string> names;
        for (std::filesystem::recursive_directory_iterator it(dir, error), none; !error && it != none; it.increment(error))
            if (ends(it->path().string(), end)) names.push_back(it->path().string());
        std::sort(names.begin(), names.end());
        return names;
    };
    constexpr uint64_t kPackedAt = 12;                   // the game's own header before the packed data
    auto whole = [&](const std::string& path) {
        File f(path);
        Unpacker u(f, kPackedAt, f.size(), out.bytesRead);
        if (u.size() > kMaxFile || !u.until(u.size())) u.out.clear();
        return std::move(u.out);
    };
    for (const std::string& path : list(content + "/shaders", ".bfsha.lz")) {
        const std::string name = std::filesystem::path(path).filename().string();
        files.archive(name.substr(0, name.find('.')), whole(path));
    }
    if (files.families.empty()) return false;
    files.effectsFamily = files.familyCount++;
    std::set<std::string> seen;
    for (const std::string& path : list(content + "/Effect", ".ptcl.lz")) files.effects(whole(path));
    for (const std::string& path : list(content + "/arc", ".lzarc")) {
        if (stop) return false;
        File f(path);
        uint8_t head[12];
        if (f.read(0, head, 12) != 12) continue;
        const Bytes count(head + 8, head + 12);
        constexpr size_t kEntry = 148, kName = 128;
        const uint32_t n = Reader{count}.word(0);
        if (n > 20000) continue;
        Bytes table(n * kEntry);
        if (f.read(12, table.data(), table.size()) != table.size()) continue;
        const Reader r{table};
        for (uint32_t i = 0; i < n && !stop; i++) {
            const char* name = (const char*)&table[i * kEntry];
            const std::string file(name, strnlen(name, kName));
            const uint64_t at = r.word(i * kEntry + kName), size = r.word(i * kEntry + kName + 4);
            if (ends(file, ".bfres") && seen.insert(file + ":" + std::to_string(size)).second) read_model(files, f, at + 4, at + size);
        }
    }
    for (const std::string& path : list(content + "/Graphics", ".bfres.lz")) {
        if (stop) return false;
        const File f(path);
        const std::string name = path.substr(content.size() + 1, path.size() - content.size() - 1 - 3);
        if (seen.lower_bound(name + ":") != seen.end() && !seen.lower_bound(name + ":")->compare(0, name.size() + 1, name + ":")) continue;
        read_model(files, f, kPackedAt, f.size());
    }
    for (auto& [u, models] : files.uses) out.uses.push_back({u[0], u[1], u[2], models});
    std::stable_sort(out.uses.begin(), out.uses.end(), [](const Use& a, const Use& b) { return a.models > b.models; });
    return true;
}

namespace {
constexpr uint32_t kMagic = 0x47505331;
struct Out {
    Bytes b;
    void word(uint32_t v) { for (int i = 0; i < 4; i++) b.push_back((uint8_t)(v >> (8 * i))); }
    void bytes(const Bytes& v) { word((uint32_t)v.size()); b.insert(b.end(), v.begin(), v.end()); }
    void regs(const std::vector<std::pair<uint16_t, uint32_t>>& v) {
        word((uint32_t)v.size());
        for (auto [r, x] : v) word(r), word(x);
    }
};
struct In {
    const Bytes& b;
    size_t at = 0;
    bool ok = true;
    uint32_t word() {
        if (at + 4 > b.size()) { ok = false; return 0; }
        const uint32_t v = b[at] | b[at + 1] << 8 | b[at + 2] << 16 | (uint32_t)b[at + 3] << 24;
        at += 4;
        return v;
    }
    uint32_t count() {
        const uint32_t n = word();
        if (n > b.size() - at) { ok = false; return 0; }
        return n;
    }
    Bytes bytes() {
        const uint32_t n = count();
        Bytes v(b.begin() + at, b.begin() + at + n);
        at += n;
        return v;
    }
    std::vector<std::pair<uint16_t, uint32_t>> regs() {
        std::vector<std::pair<uint16_t, uint32_t>> v(count());
        for (auto& [r, x] : v) r = (uint16_t)word(), x = word();
        return v;
    }
};
uint64_t sum(const uint8_t* p, size_t n) {
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
}  // namespace

bool save(const std::string& path, uint64_t key, const Found& found) {
    Out o;
    o.word((uint32_t)found.stages.size());
    for (const Stage& s : found.stages) o.bytes(s.code), o.regs(s.regs);
    o.word((uint32_t)found.programs.size());
    for (const Program& p : found.programs) o.word(p.family), o.word(p.options), o.word(p.bones), o.word(p.vs), o.word(p.ps);
    o.word((uint32_t)found.layouts.size());
    for (const Layout& l : found.layouts) {
        o.bytes(l.fetch), o.word(l.bones), o.word((uint32_t)l.strides.size());
        for (uint16_t s : l.strides) o.word(s);
    }
    o.word((uint32_t)found.states.size());
    for (const State& s : found.states) o.word(s.polygon), o.word(s.depth), o.word(s.alphaTest), o.word(s.colour), o.word(s.blend);
    o.word((uint32_t)found.uses.size());
    for (const Use& u : found.uses) o.word(u.program), o.word(u.layout), o.word(u.state), o.word(u.models);
    Out head;
    const uint64_t check = sum(o.b.data(), o.b.size());
    for (uint32_t w : {kMagic, (uint32_t)key, (uint32_t)(key >> 32), (uint32_t)check, (uint32_t)(check >> 32)}) head.word(w);
    const std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(head.b.data(), 1, head.b.size(), f) == head.b.size() && fwrite(o.b.data(), 1, o.b.size(), f) == o.b.size();
    ok = fclose(f) == 0 && ok;
    if (ok && !rename(tmp.c_str(), path.c_str())) return true;
    remove(tmp.c_str());
    return false;
}

bool load(const std::string& path, uint64_t key, Found& out) {
    const File f(path);
    const uint64_t size = f.size();
    constexpr size_t kHead = 20;
    if (size < kHead || size > kMaxFile) return false;
    Bytes all((size_t)size);
    if (f.read(0, all.data(), all.size()) != all.size()) return false;
    In h{all};
    if (h.word() != kMagic || h.word() != (uint32_t)key || h.word() != (uint32_t)(key >> 32)) return false;
    const uint32_t low = h.word(), high = h.word();
    if (((uint64_t)high << 32 | low) != sum(all.data() + kHead, all.size() - kHead)) return false;
    out.stages.resize(h.count());
    for (Stage& s : out.stages) s.code = h.bytes(), s.regs = h.regs();
    out.programs.resize(h.count());
    for (Program& p : out.programs) p.family = h.word(), p.options = h.word(), p.bones = h.word(), p.vs = h.word(), p.ps = h.word();
    out.layouts.resize(h.count());
    for (Layout& l : out.layouts) {
        l.fetch = h.bytes(), l.bones = h.word(), l.strides.resize(h.count());
        for (uint16_t& s : l.strides) s = (uint16_t)h.word();
    }
    out.states.resize(h.count());
    for (State& s : out.states) s.polygon = h.word(), s.depth = h.word(), s.alphaTest = h.word(), s.colour = h.word(), s.blend = h.word();
    out.uses.resize(h.count());
    for (Use& u : out.uses) u.program = h.word(), u.layout = h.word(), u.state = h.word(), u.models = h.word();
    if (h.ok)
        for (const Program& p : out.programs) h.ok = h.ok && p.vs < out.stages.size() && p.ps < out.stages.size();
    if (h.ok)
        for (const Use& u : out.uses) h.ok = h.ok && (u.program == ~0u || u.program < out.programs.size()) && u.layout < out.layouts.size() && u.state < out.states.size();
    if (!h.ok) out = {};
    return h.ok;
}

}  // namespace game_programs
