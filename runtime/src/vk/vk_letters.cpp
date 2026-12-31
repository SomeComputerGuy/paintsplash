#include <algorithm>
#include <atomic>
#include <map>
#include <thread>

#include "letters.h"
#include "no_destroy.h"
#include "runtime.h"
#include "vk.h"

namespace gfx {
struct LetterSheet {
    Image img;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0, layers = 1;
    int planes = 1;
    std::vector<uint8_t> small, large;
    std::atomic<bool> made{false};
    bool failed = false;
};

namespace {
constexpr uint32_t kBC4 = 0x34, kBC5 = 0x35, kBC3Srgb = 0x433, kHead = 0x2000 - 0x34, kLargest = 1024;
constexpr int kColour = 4, kNeighbours = 11;

struct Pictures {
    uint32_t format, width, height;
    uint64_t hashes[20];
};

constexpr Pictures kPictures[] = {
    {kBC3Srgb, 104, 36, {0x241274d3919dfb4c, 0x4e85fa0b62470951, 0x518a46e2d4a98d1b, 0x40f0d7852d48e6ec, 0xe2e2b08300929294, 0x4034bf08e454b74d}},
    {kBC3Srgb, 32, 36, {0x7b3f9ac572a31767, 0x0b879b86f302fe35, 0x2608b230430a4ab0, 0xf4363b362a6bd690, 0x1c4df8d474925462, 0x60def3c6bbd65cf2, 0x409a132f8a7d41e0,
                       0xa102d0063b838cb2, 0xf30b69bb5f934e0f, 0xc059ad5a1cd17b55, 0x4ef96616d993c95d}},
    {kBC3Srgb, 98, 56, {0xbff9e84b6a9e50e0, 0xb3bb1beed1ecb249, 0xdfe602d620930cdb, 0x0e16b72cc73b6aa2, 0x0b605bd2ccdd716c, 0x12ede9431c56c5b2}},
    {kBC3Srgb, 56, 60, {0xf60f78e31ba35ea8, 0x44becf8213a24338, 0xf22681e17eab531b, 0xb2d746fe98a493d0, 0x0853886f938410ab, 0x30b2cae59f93a4bc, 0x2d41d480923ecb99,
                       0x0dcf0eee464f0b28, 0x4fb547e092750b1b, 0xf4590b7703b8d37e, 0x892b5bae03e13cd7, 0xc4603ea192d1ad61, 0x7709b52e6b6fa413, 0x77340aca0de5829e,
                       0x151d4f78682eb456, 0x4313daf045043e14, 0xdc0a30b66dfb1422, 0x29d57dc63eb5359b, 0xdd45f3866c5b2054, 0xa1f3ea95111db192}},
    {kBC3Srgb, 32, 44, {0xa33353154e8ff8b7}},
    {kBC3Srgb, 96, 64, {0x58970950ccbd2685}},
    {kBC3Srgb, 52, 56, {0x59a72e9f2e49d951, 0x68155bcfa47ec098, 0x270086cc9af2f915, 0x52d06857aba9a5bb, 0x0049a04ae76fdb3a, 0xea251da377a9cf95, 0x05701775b0c23a70,
                       0x5b67c96002e23062, 0xa960f3a880064080, 0x21822a430ee57132, 0x32c6f9d24d28984c}},
    {kBC5, 52, 56, {0x75a1ea2c45cc70af, 0x992c707751b518b1, 0x6e799b4ad31c7bc9, 0xe4dec79129ca4083, 0xf4537641dede7907, 0xa7735ee406927c10, 0x4e7706cbfe3178cd,
                       0x621c59e25c1ae325, 0x4b78d6a892684425, 0x4a997972962d3103}},
};

bool font_sheets(const Surface* s) {
    if ((s->format != kBC4 && s->format != kBC5) || s->mips != 1 || s->width > kLargest || s->height > kLargest || s->addr < 0x10000000 + kHead) return false;
    const uint32_t head = s->addr - kHead;
    return !memcmp(mem::ptr(head), "TGLP", 4) && ld32(head + 28) == s->addr && ld8(head + 10) == s->slices && ld16(head + 24) == s->width && ld16(head + 26) == s->height;
}

bool holds(const Pictures& p, uint64_t hash) { return hash && std::find(std::begin(p.hashes), std::end(p.hashes), hash) != std::end(p.hashes); }

const Pictures* picture(const Surface* s, uint64_t& hash) {
    if (s->mips != 1 || s->slices != 1) return nullptr;
    for (const Pictures& p : kPictures)
        if (p.format == s->format && p.width == s->width && p.height == s->height) {
            const uint64_t h = picture_hash(mem::ptr(s->addr), s->dataSize);
            if (!holds(p, h)) return nullptr;
            hash = h;
            return &p;
        }
    return nullptr;
}

void make_colour(LetterSheet& s) {
    const uint32_t w = s.width, h = s.height, blocks = (w + 3) / 4, wide = 16 * blocks;
    std::vector<uint8_t> rows((size_t)wide * 4), small((size_t)4 * w * h);
    for (uint32_t y = 0; y < h; y++) {
        if (y % 4 == 0) convert_row(Convert::BC3, &s.small[(size_t)y * wide / 4], rows.data(), blocks, wide);
        memcpy(&small[(size_t)4 * y * w], &rows[(size_t)(y % 4) * wide], 4 * w);
    }
    s.small = std::move(small);
    s.large.resize(4 * s.small.size());
    letters::enlarge_picture(s.small.data(), (int)w, (int)h, s.large.data());
    s.made = true;
}

void make(LetterSheet& s, bool blocksIn, bool blocksOut) {
    if (s.planes == kColour) return make_colour(s);
    const int w = (int)s.width, h = (int)s.height, planes = s.planes;
    const size_t texels = (size_t)w * h;
    std::vector<uint8_t> decoded;
    if (blocksIn) {
        decoded.resize(texels * planes * s.layers);
        const size_t row = (size_t)w / 4 * 8 * planes;
        for (size_t y = 0; y < (size_t)h / 4 * s.layers; y++)
            convert_row(planes == 1 ? Convert::BC4U : Convert::BC5U, &s.small[y * row], &decoded[y * 4 * w * planes], w / 4, w * planes);
        if (!blocksOut) s.small = decoded;
    }
    const std::vector<uint8_t>& from = blocksIn ? decoded : s.small;
    std::vector<uint8_t> plane(texels), big[2];
    for (uint32_t layer = 0; layer < s.layers; layer++) {
        for (int p = 0; p < planes; p++) {
            for (size_t i = 0; i < texels; i++) plane[i] = from[(layer * texels + i) * planes + p];
            big[p].resize(4 * texels);
            letters::enlarge(plane.data(), w, h, big[p].data(), true);
        }
        std::vector<uint8_t> out;
        if (blocksOut) {
            out = letters::packed(big, planes, 2 * w, 2 * h);
        } else {
            out.resize(4 * texels * planes);
            for (int p = 0; p < planes; p++)
                for (size_t i = 0; i < 4 * texels; i++) out[i * planes + p] = big[p][i];
        }
        s.large.insert(s.large.end(), out.begin(), out.end());
    }
    s.made = true;
}

bool show(LetterSheet& s) {
    if (!create_image(s.img, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, s.format, 2 * s.width, 2 * s.height, 1, s.layers, 2,
                      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, false, false, false))
        return false;
    prepare(s.img, Use::COPY_DST);
    for (uint32_t level = 0; level < 2; level++) {
        std::vector<uint8_t>& data = level ? s.small : s.large;
        const Upload u = upload(data.data(), data.size(), 16);
        VkBufferImageCopy c{};
        c.bufferOffset = u.offset;
        c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, s.layers};
        c.imageExtent = {2 * s.width >> level, 2 * s.height >> level, 1};
        vkCmdCopyBufferToImage(command_buffer(), u.buf, s.img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        std::vector<uint8_t>().swap(data);
    }
    return true;
}
}

LetterSheet* letter_sheet(const Surface* s, const std::vector<uint8_t>& data, bool blocks) {
    uint64_t own = s->contentHash;
    const Pictures* set = picture(s, own);
    if (!set && !font_sheets(s)) return nullptr;
    static NoDestroy<std::map<uint64_t, LetterSheet>> sheets;
    std::vector<LetterSheet*> fresh;
    const auto add = [&](uint64_t hash, uint32_t addr) {
        const auto [it, isNew] = sheets.value.try_emplace(hash);
        LetterSheet& sheet = it->second;
        if (!isNew) return &sheet;
        const bool colour = s->format == kBC3Srgb;
        sheet.format = colour ? VK_FORMAT_R8G8B8A8_SRGB : s->fmt.format;
        sheet.width = s->width;
        sheet.height = s->height;
        sheet.layers = s->slices;
        sheet.planes = colour ? kColour : s->format == kBC4 ? 1 : 2;
        sheet.small = set ? stored_blocks(s, addr) : data;
        fresh.push_back(&sheet);
        return &sheet;
    };
    LetterSheet* sheet = add(own, s->addr);
    if (fresh.empty()) return sheet;
    for (int k = -kNeighbours; set && k <= kNeighbours; k++) {
        const uint32_t addr = s->addr + (uint32_t)k * s->dataSize;
        if (addr < mem::kMem2Start || addr > mem::kMem2End - s->dataSize) continue;
        const uint64_t hash = picture_hash(mem::ptr(addr), s->dataSize);
        if (holds(*set, hash)) add(hash, addr);
    }
    std::thread([fresh, in = blocks || set, out = s->fmt.hostCompressed] {
        for (LetterSheet* one : fresh) make(*one, in, out);
    }).detach();
    return sheet;
}

Image* sharp_letters(LetterSheet* sheet) {
    if (!sheet || sheet->failed) return nullptr;
    if (!sheet->img.image && (!sheet->made || (sheet->failed = !show(*sheet)))) return nullptr;
    return &sheet->img;
}
}
