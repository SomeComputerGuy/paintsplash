#pragma once
#include <zlib.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace title_picture {
enum Kind : uint32_t { kOpening, kFirst, kLive };

struct Shape {
    uint32_t magic = 0x31545350, game = 0, format = 0, width = 0, height = 0;
    float view[3] = {};
    bool operator==(const Shape& o) const { return !memcmp(this, &o, sizeof *this); }
};

struct Picture {
    Shape shape;
    std::vector<uint8_t> pixels;
};

inline std::vector<uint8_t> pack(const Picture& p) {
    const uint64_t size = p.pixels.size();
    uLongf packed = compressBound(size);
    std::vector<uint8_t> out(sizeof(Shape) + 8 + packed);
    memcpy(out.data(), &p.shape, sizeof(Shape));
    memcpy(out.data() + sizeof(Shape), &size, 8);
    if (compress2(out.data() + sizeof(Shape) + 8, &packed, p.pixels.data(), size, 1) != Z_OK) return {};
    out.resize(sizeof(Shape) + 8 + packed);
    return out;
}

inline bool unpack(const std::vector<uint8_t>& file, Picture& p) {
    constexpr uint64_t kMost = 256u << 20;
    uint64_t size = 0;
    if (file.size() <= sizeof(Shape) + 8) return false;
    memcpy(&p.shape, file.data(), sizeof(Shape));
    memcpy(&size, file.data() + sizeof(Shape), 8);
    if (p.shape.magic != Shape{}.magic || !size || size > kMost) return false;
    p.pixels.resize(size);
    uLongf got = size;
    return uncompress(p.pixels.data(), &got, file.data() + sizeof(Shape) + 8, file.size() - sizeof(Shape) - 8) == Z_OK && got == size;
}

class Reveal {
public:
    float step(bool whole, bool still, uint64_t frame) {
        if (frame > last_ + 1) light_ = 0;
        last_ = frame;
        light_ = !whole ? 0 : still ? 1 : std::min(1.0f, light_ + 0.1f);
        return light_;
    }

private:
    float light_ = 0;
    uint64_t last_ = 0;
};
}
