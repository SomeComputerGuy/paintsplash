#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <set>
#include <thread>

#include "button_pictures.h"
#include "letters.h"
#include "no_destroy.h"
#include "runtime.h"
#include "vk.h"

namespace gfx {
namespace {
struct Part {  // of a sheet, in texels of the game's size
    uint32_t layer;
    int x, y, width, height;
    std::vector<uint8_t> small, large;
};
struct Change {
    std::vector<Part> parts;
    std::atomic<bool> made{false};
};
}

struct LetterSheet {
    Image img;
    Image plain;  // a picture with the player's buttons at the game's own size: shown at that size and until img is ready
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0, layers = 1;
    int planes = 1;
    std::vector<uint8_t> small, large;
    std::atomic<bool> made{false};
    bool failed = false;
    uint32_t rows = 0;               // of a picture, already in img
    uint64_t rowsFrame = ~0ull;
    uint64_t look = 0;               // whose buttons it shows, change included (button_pictures.h)
    std::vector<const button_pictures::Spot*> spots;
    std::vector<Part> game;          // a picture as the game has it where its buttons are, enlarged
    std::shared_ptr<Change> change;  // a font's new signs, not shown yet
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

using Clock = std::chrono::steady_clock;

struct Signs {
    Signs(const button_pictures::Look& l) : look(l) {}
    const button_pictures::Look look;
    std::unique_ptr<button_pictures::Signs> all;
    std::atomic<bool> ready{false};
};

struct Buttons {
    std::shared_ptr<Signs> now, next;          // now: null for the game's own buttons
    std::vector<std::shared_ptr<Signs>> kept;  // the looks used last
    std::vector<button_pictures::Cell> cells;  // the button signs of all fonts seen so far
    Clock::time_point asked;
    uint64_t look() const { return now ? now->look.key : 0; }
};
constexpr size_t kKept = 2;
constexpr uint64_t kSweep = 60, kUnseen = 300;
constexpr uint32_t kUploaded = 2u << 20;  // bytes of a large picture in one frame
using button_pictures::kLarge;
Buttons& buttons() {
    static NoDestroy<Buttons> b;
    return b.value;
}

NoDestroy<std::map<uint64_t, LetterSheet>> g_sheets;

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

void decode_colour(LetterSheet& s) {
    const uint32_t w = s.width, h = s.height, blocks = (w + 3) / 4, wide = 16 * blocks;
    std::vector<uint8_t> rows((size_t)wide * 4), small((size_t)4 * w * h);
    for (uint32_t y = 0; y < h; y++) {
        if (y % 4 == 0) convert_row(Convert::BC3, &s.small[(size_t)y * wide / 4], rows.data(), blocks, wide);
        memcpy(&small[(size_t)4 * y * w], &rows[(size_t)(y % 4) * wide], 4 * w);
    }
    s.small = std::move(small);
}

void make_colour(LetterSheet& s) {
    const uint32_t w = s.width, h = s.height;
    decode_colour(s);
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

using button_pictures::Area;

std::vector<uint8_t> cut(const std::vector<uint8_t>& from, uint32_t width, const Area& a, int scale) {
    const size_t row = (size_t)a.width * scale * 4;
    std::vector<uint8_t> out(row * a.height * scale);
    for (int y = 0; y < a.height * scale; y++) memcpy(&out[y * row], &from[((size_t)(a.y * scale + y) * width * scale + a.x * scale) * 4], row);
    return out;
}

void make_buttons(LetterSheet& s) {
    s.large = letters::three_times(s.small.data(), (int)s.width, (int)s.height);
    for (const Area& a : button_pictures::areas(s.spots)) s.game.push_back({0, a.x, a.y, a.width, a.height, {}, cut(s.large, s.width, a, kLarge)});
    s.made = true;
}

void copy_level(Image& to, uint32_t level, const uint8_t* data, size_t bytes, const VkOffset3D& at, const VkExtent3D& size, uint32_t layer, uint32_t layers) {
    const Upload u = upload(data, bytes, 16);
    VkBufferImageCopy c{};
    c.bufferOffset = u.offset;
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, layer, layers};
    c.imageOffset = at;
    c.imageExtent = size;
    vkCmdCopyBufferToImage(command_buffer(), u.buf, to.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
}

void copy_all(LetterSheet& s, Image& to, uint32_t level, const std::vector<uint8_t>& data) {
    copy_level(to, level, data.data(), data.size(), {}, {to.width >> level, to.height >> level, 1}, 0, s.layers);
}

void copy_part(Image& to, const Part& p) {
    copy_level(to, 0, p.large.data(), p.large.size(), {2 * p.x, 2 * p.y, 0}, {2u * p.width, 2u * p.height, 1}, p.layer, 1);
    copy_level(to, 1, p.small.data(), p.small.size(), {p.x, p.y, 0}, {(uint32_t)p.width, (uint32_t)p.height, 1}, p.layer, 1);
}

bool create(LetterSheet& s, Image& img, uint32_t scale, uint32_t levels) {
    if (!create_image(img, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, s.format, scale * s.width, scale * s.height, 1, s.layers, levels,
                      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, false, false, false))
        return false;
    prepare(img, Use::COPY_DST);
    return true;
}

void paint_parts(LetterSheet& s) {
    const button_pictures::Signs& signs = *buttons().now->all;
    prepare(s.img, Use::COPY_DST);
    for (Part p : s.game) {
        const Area a{p.x, p.y, p.width, p.height};
        button_pictures::paint(s.spots, signs, p.large.data(), a, kLarge);
        copy_level(s.img, 0, p.large.data(), p.large.size(), {kLarge * p.x, kLarge * p.y, 0}, {(uint32_t)(kLarge * p.width), (uint32_t)(kLarge * p.height), 1}, 0, 1);
    }
}

void paint_plain(LetterSheet& s) {
    std::vector<uint8_t> all = s.small;
    button_pictures::paint(s.spots, *buttons().now->all, all.data(), {0, 0, (int)s.width, (int)s.height}, 1);
    if (s.plain.image) prepare(s.plain, Use::COPY_DST);
    if (s.plain.image || create(s, s.plain, 1, 1)) copy_all(s, s.plain, 0, all);
}

bool show(LetterSheet& s) {
    if (!create(s, s.img, 2, 2)) return false;
    copy_all(s, s.img, 0, s.large);
    copy_all(s, s.img, 1, s.small);
    std::vector<uint8_t>().swap(s.large);
    std::vector<uint8_t>().swap(s.small);
    return true;
}

// the large picture once all of it is there, else the one at the game's own size
Image* shown_picture(LetterSheet& s) {
    Image* const plain = s.plain.image ? &s.plain : nullptr;
    if (resolution_scale() <= 1 || s.failed || !s.made) return plain;
    const uint32_t high = kLarge * s.height;
    if (s.rows < high && s.rowsFrame != R.frame) {
        if (!s.img.image && (s.failed = !create(s, s.img, kLarge, 1))) return plain;
        prepare(s.img, Use::COPY_DST);
        const size_t row = (size_t)kLarge * s.width * 4;
        const uint32_t rows = std::min(high - s.rows, (uint32_t)(kUploaded / row));
        copy_level(s.img, 0, &s.large[s.rows * row], rows * row, {0, (int32_t)s.rows, 0}, {kLarge * s.width, rows, 1}, 0, 1);
        s.rows += rows;
        s.rowsFrame = R.frame;
        if (s.rows == high) {
            std::vector<uint8_t>().swap(s.large);
            if (buttons().now) paint_parts(s);
        }
    }
    return s.rows < high ? plain : &s.img;
}

void look_again(Surface* s) {
    s->contentHash = 0;
    s->dirty = true;
    s->lastCheckedFrame = ~0ull;
}

// frees the pictures not shown any more
void sweep() {
    std::set<const LetterSheet*> used;
    for (auto& [address, s] : R.surfaces) {
        if (!s->buttons || !s->letters) continue;
        if (!s->letters->spots.empty() && (s->evicted || R.frame - s->lastSampledFrame > kUnseen)) {
            s->letters = nullptr;
            look_again(s.get());
        } else {
            used.insert(s->letters);
        }
    }
    std::vector<Image> old;
    for (auto it = g_sheets.value.begin(); it != g_sheets.value.end();) {
        LetterSheet& s = it->second;
        const bool drop = !s.spots.empty() && s.made && !used.count(&s);
        if (drop && s.plain.image) old.push_back(s.plain);
        if (drop && s.img.image) old.push_back(s.img);
        it = drop ? g_sheets.value.erase(it) : std::next(it);
    }
    if (old.empty()) return;
    retire_images(old);
    next_write_seq();
}

Part block_part(const button_pictures::Box& b) {
    const int x = b.x / 4 * 4, y = b.y / 4 * 4;
    return {(uint32_t)b.layer, x, y, (b.x + b.width + 3) / 4 * 4 - x, (b.y + b.height + 3) / 4 * 4 - y, {}, {}};
}

// the texels of a font around one sign, in and out of the game's blocks
void unpack(const std::vector<uint8_t>& blocks, const Surface* s, const Part& p, uint8_t* to, size_t pitch) {
    const int w = (int)s->width, h = (int)s->height, row = w / 4 * 8;
    for (int y = 0; y < p.height; y += 4) convert_row(Convert::BC4U, &blocks[((size_t)p.layer * h + p.y + y) / 4 * row + p.x / 4 * 8], to + y * pitch, p.width / 4, (uint32_t)pitch);
}

void change_signs(LetterSheet& sheet, const Surface* s, const std::vector<uint8_t>& data, bool blocks) {
    constexpr int kMargin = 12;
    const int w = (int)s->width, h = (int)s->height;
    const bool packed = s->fmt.hostCompressed;
    std::vector<Part> around;
    sheet.change = std::make_shared<Change>();
    for (const button_pictures::Box& b : button_pictures::boxes(button_pictures::font(s->addr - 0x2000), h)) {
        const Part p = block_part(b);
        Part a{p.layer, std::max(0, p.x - kMargin), std::max(0, p.y - kMargin), 0, 0, {}, {}};
        a.width = std::min(w, p.x + p.width + kMargin) - a.x, a.height = std::min(h, p.y + p.height + kMargin) - a.y;
        a.small.resize((size_t)a.width * a.height);
        if (blocks) unpack(data, s, a, a.small.data(), a.width);
        for (int y = 0; !blocks && y < a.height; y++) memcpy(&a.small[(size_t)y * a.width], &data[((size_t)a.layer * h + a.y + y) * w + a.x], a.width);
        sheet.change->parts.push_back(p);
        around.push_back(std::move(a));
    }
    std::thread([change = sheet.change, around = std::move(around), packed] {
        for (size_t i = 0; i < around.size(); i++) {
            const Part& a = around[i];
            Part& p = change->parts[i];
            std::vector<uint8_t> big(4 * a.small.size());
            letters::enlarge(a.small.data(), a.width, a.height, big.data(), true);
            const auto cut = [&](const std::vector<uint8_t>& from, int scale) {
                std::vector<uint8_t> out((size_t)p.width * p.height * scale * scale);
                for (int y = 0; y < p.height * scale; y++) memcpy(&out[(size_t)y * p.width * scale], &from[(size_t)((p.y - a.y) * scale + y) * a.width * scale + (p.x - a.x) * scale], p.width * scale);
                return packed ? letters::packed(&out, 1, p.width * scale, p.height * scale) : out;
            };
            p.small = cut(a.small, 1);
            p.large = cut(big, 2);
        }
        change->made = true;
    }).detach();
}
}

bool paint_buttons(const Surface* s, std::vector<uint8_t>& data, bool blocks) {
    if (s->mips != 1) return false;
    if (s->format == kBC3Srgb) return button_pictures::sized(s->width, s->height) && !button_pictures::spots(s->width, s->height, picture_hash(mem::ptr(s->addr), s->dataSize)).empty();
    if (s->format != kBC4 || !font_sheets(s)) return false;
    const button_pictures::Font font = button_pictures::font(s->addr - 0x2000);
    if (!font.buttons) return false;
    const int w = (int)s->width, h = (int)s->height, row = w / 4 * 8;
    std::unique_ptr<uint8_t[]> decoded;
    if (blocks) {
        decoded.reset(new uint8_t[(size_t)w * h * s->slices]);
        for (const button_pictures::Box& b : button_pictures::boxes(font, h)) {
            const Part p = block_part(b);
            unpack(data, s, p, &decoded[((size_t)p.layer * h + p.y) * w + p.x], w);
        }
    }
    Buttons& now = buttons();
    for (const button_pictures::Box& b : button_pictures::paint(font, now.now ? now.now->all.get() : nullptr, blocks ? decoded.get() : data.data(), w, h, now.cells)) {
        if (!blocks) continue;
        const Part p = block_part(b);
        std::vector<uint8_t> part((size_t)p.width * p.height);
        for (int y = 0; y < p.height; y++) memcpy(&part[(size_t)y * p.width], &decoded[((size_t)p.layer * h + p.y + y) * w + p.x], p.width);
        const std::vector<uint8_t> packed = letters::packed(&part, 1, p.width, p.height);
        for (int y = 0; y < p.height / 4; y++) memcpy(&data[((size_t)p.layer * h / 4 + p.y / 4 + y) * row + p.x / 4 * 8], &packed[(size_t)y * p.width * 2], p.width * 2);
    }
    return true;
}

// The new buttons appear when all their signs are painted; until then the old ones stay
void follow_controller() {
    Buttons& b = buttons();
    if (R.frame % kSweep == 0) sweep();
    const uint64_t wanted = button_pictures::key();
    if (wanted == b.look()) {
        b.next = nullptr;
        return;
    }
    if (wanted && (!b.next || b.next->look.key != wanted)) {
        b.asked = Clock::now();
        const auto known = std::find_if(b.kept.begin(), b.kept.end(), [&](const auto& k) { return k->look.key == wanted; });
        if (known != b.kept.end()) {
            b.next = *known;
        } else {
            const button_pictures::Look look = button_pictures::look();
            if (look.key != wanted) return;
            b.next = std::make_shared<Signs>(look);
            std::thread([signs = b.next, cells = b.cells] {
                signs->all = std::make_unique<button_pictures::Signs>(signs->look, cells);
                signs->ready.store(true, std::memory_order_release);
            }).detach();
        }
    }
    if (wanted && !b.next->ready.load(std::memory_order_acquire)) return;
    b.now = wanted ? std::move(b.next) : nullptr;
    b.next = nullptr;
    if (b.now) {
        std::erase(b.kept, b.now);
        b.kept.push_back(b.now);
        if (b.kept.size() > kKept) b.kept.erase(b.kept.begin());
        LOG("[gfx] button pictures: style %d, painted after %.1f ms", (int)b.now->look.style, std::chrono::duration<double, std::milli>(Clock::now() - b.asked).count());
    }
    for (auto& [address, s] : R.surfaces) {
        if (s->buttons) look_again(s.get());
    }
    next_write_seq();
}

LetterSheet* letter_sheet(const Surface* s, const std::vector<uint8_t>& data, bool blocks) {
    const uint64_t look = s->buttons ? buttons().look() : 0;
    if (s->buttons && s->format == kBC3Srgb) {
        if (!look) return nullptr;
        const uint64_t hash = picture_hash(mem::ptr(s->addr), s->dataSize);
        const auto spots = button_pictures::spots(s->width, s->height, hash);
        if (!button_pictures::changes(spots, buttons().now->look)) return nullptr;
        const auto [it, isNew] = g_sheets.value.try_emplace(hash);
        LetterSheet& sheet = it->second;
        if (isNew) {
            sheet.spots = spots;
            sheet.format = VK_FORMAT_R8G8B8A8_SRGB;
            sheet.width = s->width;
            sheet.height = s->height;
            sheet.planes = kColour;
            sheet.small = stored_blocks(s, s->addr);
            decode_colour(sheet);
        }
        if (std::exchange(sheet.look, look) != look) {
            paint_plain(sheet);
            if (sheet.rows == kLarge * sheet.height) paint_parts(sheet);
        }
        if (isNew) std::thread([&sheet] { make_buttons(sheet); }).detach();
        return &sheet;
    }
    uint64_t own = s->contentHash;
    const Pictures* set = picture(s, own);
    if (!set && !font_sheets(s)) return nullptr;
    std::map<uint64_t, LetterSheet>& sheets = g_sheets.value;
    std::vector<LetterSheet*> fresh;
    const auto add = [&](uint64_t hash, uint32_t addr) {
        const auto [it, isNew] = sheets.try_emplace(hash);
        LetterSheet& sheet = it->second;
        if (!isNew) return &sheet;
        const bool colour = s->format == kBC3Srgb;
        sheet.format = colour ? VK_FORMAT_R8G8B8A8_SRGB : s->fmt.format;
        sheet.width = s->width;
        sheet.height = s->height;
        sheet.layers = s->slices;
        sheet.planes = colour ? kColour : s->format == kBC4 ? 1 : 2;
        sheet.small = set ? stored_blocks(s, addr) : data;
        sheet.look = look;
        fresh.push_back(&sheet);
        return &sheet;
    };
    LetterSheet* sheet = add(own, s->addr);
    if (std::exchange(sheet->look, look) != look) change_signs(*sheet, s, data, blocks);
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
    if (!sheet) return nullptr;
    if (!sheet->spots.empty()) return shown_picture(*sheet);
    if (sheet->failed) return nullptr;
    if (!sheet->img.image) {
        if (!sheet->made || (sheet->change && !sheet->change->made)) return nullptr;
        if ((sheet->failed = !show(*sheet))) return nullptr;
    }
    if (sheet->change && sheet->change->made) {
        prepare(sheet->img, Use::COPY_DST);
        for (const Part& p : sheet->change->parts) copy_part(sheet->img, p);
        sheet->change = nullptr;
    }
    return &sheet->img;
}
}
