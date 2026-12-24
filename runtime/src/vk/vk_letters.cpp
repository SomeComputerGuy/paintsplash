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
constexpr uint32_t kBC4 = 0x34, kBC5 = 0x35, kHead = 0x2000 - 0x34, kLargest = 1024;

bool font_sheets(const Surface* s) {
    if ((s->format != kBC4 && s->format != kBC5) || s->mips != 1 || s->width > kLargest || s->height > kLargest || s->addr < 0x10000000 + kHead) return false;
    const uint32_t head = s->addr - kHead;
    return !memcmp(mem::ptr(head), "TGLP", 4) && ld32(head + 28) == s->addr && ld8(head + 10) == s->slices && ld16(head + 24) == s->width && ld16(head + 26) == s->height;
}

void make(LetterSheet& s, bool blocksIn, bool blocksOut) {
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
    if (!font_sheets(s)) return nullptr;
    static NoDestroy<std::map<uint64_t, LetterSheet>> sheets;
    const auto [it, fresh] = sheets.value.try_emplace(s->contentHash);
    LetterSheet& sheet = it->second;
    if (!fresh) return &sheet;
    sheet.format = s->fmt.format;
    sheet.width = s->width;
    sheet.height = s->height;
    sheet.layers = s->slices;
    sheet.planes = s->format == kBC4 ? 1 : 2;
    sheet.small = data;
    std::thread(make, std::ref(sheet), blocks, s->fmt.hostCompressed).detach();
    return &sheet;
}

Image* sharp_letters(LetterSheet* sheet) {
    if (!sheet || sheet->failed) return nullptr;
    if (!sheet->img.image && (!sheet->made || (sheet->failed = !show(*sheet)))) return nullptr;
    return &sheet->img;
}
}
