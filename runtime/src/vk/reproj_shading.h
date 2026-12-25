#pragma once

constexpr int kReal = 3;
constexpr int kCell = 32, kRows = 80;

struct Shadows {
    float clip[2][4][4], world[3][4], lens[4], dark[4], way[4], box[2][4], cell[4][4], atlas[4];
    uint32_t kept[kRows][4], held[2][32];
    struct { float at[4][3][4], middle[4][4], how[4][4]; } spots[RP_SPOTS];
};

struct Shading {
    moving::Shades now;
    std::vector<uint8_t> seen[2];
    std::vector<VkRect2D> areas, spots;
    Grid kept, cells[2];
    VkRect2D all{};
    float time[4] = {};
    bool shown[4] = {}, on = false;
    int box[2][4] = {}, at[4][2][2] = {};
    uint32_t held[2][32] = {};
    uint32_t w = 0, h = 0;
};

struct Look {
    float to[3][4];
};

Look look_of(const scene_camera::View& v) {
    Look l{};
    for (int k = 0; k < 3; k++) l.to[k][0] = v.axes[3 * k] * v.tanX, l.to[k][1] = v.axes[3 * k + 1] * v.tanY, l.to[k][2] = -v.axes[3 * k + 2], l.to[k][3] = v.eye[k];
    return l;
}

void through(const Look& l, const float row[4], float out[4]) {
    for (int c = 0; c < 4; c++) {
        out[c] = c == 3 ? row[3] : 0;
        for (int k = 0; k < 3; k++) out[c] += row[k] * l.to[k][c];
    }
}

float between(float a, float b, float t) { return a + (b - a) * t; }

moving::Spot spot_at(const std::array<moving::Spot, 3>& s, float time) {
    const moving::Spot &a = s[0], &b = s[time < 0 ? 2 : 1];
    moving::Spot r = a;
    const float t = std::abs(time);
    for (int i = 0; i < 3; i++) {
        r.middle[i] = between(a.middle[i], b.middle[i], t);
        const float turned = std::inner_product(a.at[i], a.at[i] + 3, b.at[i], 0.0f) < 0 ? -1.0f : 1.0f;
        for (int k = 0; k < 4; k++) r.at[i][k] = between(a.at[i][k], turned * b.at[i][k], t);
    }
    r.open = between(a.open, b.open, t), r.up = between(a.up, b.up, t);
    return r;
}

struct Points {
    std::vector<std::array<float, 3>> at;
    void add(const moving::Box& b, const float along[3], float fall) {
        for (int corner = 0; corner < 8; corner++) {
            std::array<float, 3> p;
            for (int i = 0; i < 3; i++) p[i] = corner >> i & 1 ? b.high[i] : b.low[i];
            at.push_back(p);
            if (fall == 0) continue;
            for (int i = 0; i < 3; i++) p[i] += along[i] * fall;
            at.push_back(p);
        }
    }
    void add(const moving::Spot& s) {
        for (int corner = 0; corner < 8; corner++) {
            std::array<float, 3> p;
            for (int k = 0; k < 3; k++) {
                p[k] = s.box[k][3];
                for (int i = 0; i < 3; i++) p[k] += s.box[k][i] * (corner >> i & 1 ? 0.5f : -0.5f);
            }
            at.push_back(p);
        }
    }
};

VkRect2D rect_from(const float low[2], const float high[2], uint32_t w, uint32_t h) {
    const float most[2] = {(float)w, (float)h};
    int from[2], to[2];
    for (int i = 0; i < 2; i++) from[i] = (int)std::clamp(std::floor(low[i]), 0.0f, most[i]), to[i] = (int)std::clamp(std::ceil(high[i]), 0.0f, most[i]);
    return {{from[0], from[1]}, {(uint32_t)std::max(to[0] - from[0], 0), (uint32_t)std::max(to[1] - from[1], 0)}};
}

bool seen_at(const Points& points, const scene_camera::View& v, uint32_t w, uint32_t h, std::vector<std::array<float, 2>>& out) {
    std::vector<std::array<float, 3>> front, behind;
    for (auto& p : points.at) {
        std::array<float, 3> c{};
        for (int j = 0; j < 3; j++)
            for (int k = 0; k < 3; k++) c[j] += v.axes[3 * k + j] * (p[k] - v.eye[k]);
        c[2] = -c[2];
        (c[2] < v.znear ? behind : front).push_back(c);
    }
    const size_t count = front.size();
    for (size_t n = 0; n < count; n++)
        for (auto& b : behind) {
            const float t = (front[n][2] - v.znear) / (front[n][2] - b[2]);
            front.push_back({between(front[n][0], b[0], t), between(front[n][1], b[1], t), v.znear});
        }
    for (auto& c : front) out.push_back({(c[0] / (c[2] * v.tanX) * 0.5f + 0.5f) * (float)w, (0.5f - c[1] / (c[2] * v.tanY) * 0.5f) * (float)h});
    return !out.empty();
}

std::vector<std::array<float, 2>> hull_of(std::vector<std::array<float, 2>>& at) {
    std::sort(at.begin(), at.end());
    std::vector<std::array<float, 2>> out;
    for (int side = 0; side < 2; side++) {
        const size_t first = out.size();
        for (auto& p : at) {
            while (out.size() >= first + 2) {
                const auto &a = out[out.size() - 2], &b = out.back();
                if ((double)(b[0] - a[0]) * (p[1] - a[1]) - (double)(b[1] - a[1]) * (p[0] - a[0]) > 0) break;
                out.pop_back();
            }
            out.push_back(p);
        }
        out.pop_back();
        std::reverse(at.begin(), at.end());
    }
    if (out.empty()) out.push_back(at[0]);
    return out;
}

VkRect2D area_of(const Points& points, const scene_camera::View& v, uint32_t w, uint32_t h, float edge) {
    std::vector<std::array<float, 2>> at;
    if (!seen_at(points, v, w, h, at)) return {};
    float low[2] = {1e9f, 1e9f}, high[2] = {-1e9f, -1e9f};
    for (auto& p : at)
        for (int i = 0; i < 2; i++) low[i] = std::min(low[i], p[i] - edge), high[i] = std::max(high[i], p[i] + edge);
    return rect_from(low, high, w, h);
}

bool fits(uint32_t w, uint32_t h) { return w <= 128 * kCell && h <= kRows * kCell; }

bool add_cells(Grid& grid, const Points& points, const scene_camera::View& v, uint32_t w, uint32_t h, float edge) {
    std::vector<std::array<float, 2>> at;
    if (!seen_at(points, v, w, h, at)) return false;
    at = hull_of(at);
    float low = 1e9f, high = -1e9f;
    for (auto& p : at) low = std::min(low, p[1]), high = std::max(high, p[1]);
    const float rows = (float)((h + kCell - 1) / kCell), columns = (float)((w + kCell - 1) / kCell);
    const int first = (int)std::clamp(std::floor((low - edge) / kCell), 0.0f, rows), last = (int)std::clamp(std::ceil((high + edge) / kCell), 0.0f, rows);
    bool any = false;
    for (int row = first; row < last; row++) {
        const float top = std::clamp((float)(row * kCell) - edge, low, high), bottom = std::clamp((float)(row * kCell + kCell) + edge, low, high);
        float left = 1e9f, right = -1e9f;
        for (size_t n = 0; n < at.size(); n++) {
            const auto &one = at[n], &two = at[(n + 1) % at.size()], &a = one[1] < two[1] ? one : two, &b = one[1] < two[1] ? two : one;
            if (b[1] < top || a[1] > bottom) continue;
            const float tall = b[1] - a[1];
            for (float y : {std::max(a[1], top), std::min(b[1], bottom)}) {
                const float x = tall > 1e-3f ? a[0] + (b[0] - a[0]) * (y - a[1]) / tall : a[0];
                left = std::min(left, x), right = std::max(right, x);
            }
            if (tall <= 1e-3f) left = std::min(left, b[0]), right = std::max(right, b[0]);
        }
        const int from = (int)std::clamp(std::floor((left - edge) / kCell), 0.0f, columns), to = (int)std::clamp(std::ceil((right + edge) / kCell), 0.0f, columns);
        for (int x = from; x < to; x++) grid.at[row][x / 32] |= 1u << (x % 32), any = true;
    }
    return any;
}

void add_cells(Grid& grid, const moving::Cast& cast, const float along[3], const scene_camera::View& v, uint32_t w, uint32_t h, float edge) {
    for (const moving::Piece& part : cast) {
        Points points;
        points.add(part.box, along, part.fall);
        add_cells(grid, points, v, w, h, edge);
    }
}

std::vector<VkRect2D> areas_of(const Grid& grid, uint32_t w, uint32_t h) {
    std::vector<VkRect2D> out;
    for (int row = 0; row < kRows; row++) {
        auto on = [&](int x) { return x < 128 && (grid.at[row][x / 32] >> (x % 32) & 1); };
        const int y = row * kCell;
        for (int x = 0; x < 128; x++) {
            if (!on(x)) continue;
            const int from = x * kCell;
            while (on(x)) x++;
            const uint32_t wide = std::min((uint32_t)(x * kCell), w) - (uint32_t)from, tall = std::min((uint32_t)(y + kCell), h) - (uint32_t)y;
            const auto above = std::find_if(out.begin(), out.end(), [&](const VkRect2D& r) { return r.offset.x == from && r.extent.width == wide && r.offset.y + (int)r.extent.height == y; });
            if (above != out.end()) above->extent.height += tall;
            else out.push_back({{from, y}, {wide, tall}});
        }
    }
    return out;
}

Grid rest_of(const Grid& grid, uint32_t w, uint32_t h) {
    Grid out;
    for (uint32_t y = 0; y * kCell < h; y++)
        for (uint32_t x = 0; x * kCell < w; x++) out.at[y][x / 32] |= ~grid.at[y][x / 32] & 1u << (x % 32);
    return out;
}

Grid around(const std::vector<moving::Box>& boxes, const scene_camera::View& v, uint32_t w, uint32_t h, float edge) {
    const float none[3] = {};
    Grid out;
    for (const moving::Box& b : boxes) {
        Points points;
        points.add(b, none, 0);
        add_cells(out, points, v, w, h, edge);
    }
    return out;
}

Grid both_of(const Grid& a, const Grid& b) {
    Grid out = a;
    for (int row = 0; row < kRows; row++)
        for (int k = 0; k < 4; k++) out.at[row][k] |= b.at[row][k];
    return out;
}

VkRect2D both_of(const VkRect2D& a, const VkRect2D& b) {
    const int x = std::min(a.offset.x, b.offset.x), y = std::min(a.offset.y, b.offset.y);
    return {{x, y}, {(uint32_t)(std::max(a.offset.x + (int)a.extent.width, b.offset.x + (int)b.extent.width) - x), (uint32_t)(std::max(a.offset.y + (int)a.extent.height, b.offset.y + (int)b.extent.height) - y)}};
}

VkRect2D part_of(const VkRect2D& r, uint32_t by) {
    const uint32_t x = (uint32_t)r.offset.x / by, y = (uint32_t)r.offset.y / by;
    return {{(int)x, (int)y}, {((uint32_t)r.offset.x + r.extent.width + by - 1) / by - x, ((uint32_t)r.offset.y + r.extent.height + by - 1) / by - y}};
}

VkRect2D bounds_of(const std::vector<VkRect2D>& areas) {
    VkRect2D all{};
    for (const VkRect2D& r : areas) all = all.extent.width ? both_of(all, r) : r;
    return all;
}

VkRect2D shared_of(const VkRect2D& a, const VkRect2D& b) {
    const int x = std::max(a.offset.x, b.offset.x), y = std::max(a.offset.y, b.offset.y);
    const int w = std::min(a.offset.x + (int)a.extent.width, b.offset.x + (int)b.extent.width) - x, h = std::min(a.offset.y + (int)a.extent.height, b.offset.y + (int)b.extent.height) - y;
    return w > 0 && h > 0 ? VkRect2D{{x, y}, {(uint32_t)w, (uint32_t)h}} : VkRect2D{};
}

void plan_box(Shading& s, int m) {
    const float size = (float)s.now.map[m]->img.width, none[3] = {};
    std::vector<std::array<float, 4>> rects;
    float low[2] = {1e9f, 1e9f}, high[2] = {-1e9f, -1e9f};
    for (size_t n = 0; n < s.now.bodies[m].size(); n++) {
        if (!s.seen[m][n]) continue;
        for (const moving::Piece& part : s.now.bodies[m][n]) {
            Points points;
            points.add(part.box, none, 0);
            std::array<float, 4> rect{1e9f, 1e9f, -1e9f, -1e9f};
            for (auto& p : points.at) {
                float c[4];
                for (int r = 0; r < 4; r++) {
                    const float* row = s.now.clip[m][r];
                    c[r] = row[0] * p[0] + row[1] * p[1] + row[2] * p[2] + row[3];
                }
                if (c[3] < 1e-3f) {
                    rect = {0, 0, size, size};
                    break;
                }
                const float at[2] = {(0.5f + 0.5f * c[0] / c[3]) * size, (0.5f - 0.5f * c[1] / c[3]) * size};
                for (int i = 0; i < 2; i++) rect[i] = std::min(rect[i], at[i] - 4), rect[2 + i] = std::max(rect[2 + i], at[i] + 4);
            }
            for (int i = 0; i < 2; i++) low[i] = std::min(low[i], rect[i]), high[i] = std::max(high[i], rect[2 + i]);
            rects.push_back(rect);
        }
    }
    const VkRect2D r = rect_from(low, high, (uint32_t)size, (uint32_t)size);
    s.box[m][0] = r.offset.x, s.box[m][1] = r.offset.y, s.box[m][2] = r.offset.x + (int)r.extent.width, s.box[m][3] = r.offset.y + (int)r.extent.height;
    if (!r.extent.width || !r.extent.height) {
        s.now.casters[m] = 0;
        return;
    }
    for (auto& rect : rects) {
        int cell[4];
        for (int i = 0; i < 4; i++) cell[i] = (int)std::clamp(std::floor((rect[i] - (float)s.box[m][i % 2]) * 32 / (float)(s.box[m][2 + i % 2] - s.box[m][i % 2])), i < 2 ? 0.0f : -1.0f, i < 2 ? 32.0f : 31.0f);
        for (int y = cell[1]; y <= cell[3]; y++)
            for (int x = cell[0]; x <= cell[2]; x++) s.held[m][y] |= 1u << x;
    }
}

bool join(Grid& need, const Grid& more, const Grid& kept) {
    bool any = false;
    for (int row = 0; row < kRows; row++)
        for (int k = 0; k < 4; k++) {
            if (more.at[row][k] & ~kept.at[row][k]) return false;
            any = any || more.at[row][k];
        }
    for (int row = 0; row < kRows; row++)
        for (int k = 0; k < 4; k++) need.at[row][k] |= more.at[row][k];
    return any;
}

bool plan(Shading& s, const scene_camera::View& v, const Grid& kept) {
    const uint32_t w = S.scene.width, h = S.scene.height;
    const float edge = 6 * std::max(1.0f, (float)h / 720.0f);
    s.kept = kept;
    if (s.now.spots.size() > RP_SPOTS) s.now.spots.resize(RP_SPOTS);
    for (int m = 0; m < 2; m++) {
        if (!s.now.casters[m]) continue;
        for (const moving::Cast& c : s.now.bodies[m]) {
            Grid own;
            add_cells(own, c, s.now.sun, v, w, h, edge);
            s.seen[m].push_back(join(s.cells[0], own, kept));
        }
        plan_box(s, m);
    }
    std::erase_if(s.now.spots, [&](auto& spot) {
        Points points;
        for (auto& pose : spot) points.add(pose);
        Grid own;
        add_cells(own, points, v, w, h, edge);
        if (!join(s.cells[1], own, kept)) return true;
        s.spots.push_back(area_of(points, v, w, h, 1));
        return false;
    });
    Grid need = s.cells[0];
    join(need, s.cells[1], kept);
    s.areas = areas_of(need, w, h);
    s.all = bounds_of(s.areas);
    int x = 0, y = 0;
    for (int m = 0; m < 2; m++) {
        if (!s.now.casters[m]) continue;
        const int bw = s.box[m][2] - s.box[m][0], bh = s.box[m][3] - s.box[m][1];
        x = 0;
        for (int k = 0; k < 4; k++) {
            if (!s.shown[k]) continue;
            s.at[k][m][0] = x - s.box[m][0], s.at[k][m][1] = y - s.box[m][1];
            x += bw;
        }
        s.w = std::max(s.w, (uint32_t)x), y += bh;
    }
    s.h = (uint32_t)y;
    return !s.areas.empty();
}

Upload block_of(const Shading& s, const scene_camera::View& v) {
    static Shadows b;
    const Look l = look_of(v);
    std::memset(&b, 0, offsetof(Shadows, spots));
    for (int m = 0; m < 2; m++) {
        if (!s.now.casters[m]) {
            b.clip[m][3][3] = 1;
            continue;
        }
        float row[4][4];
        for (int r = 0; r < 4; r++) through(l, s.now.clip[m][r], row[r]);
        for (int c = 0; c < 4; c++) {
            b.clip[m][0][c] = 0.5f * (row[3][c] + row[0][c]);
            b.clip[m][1][c] = 0.5f * (row[3][c] - row[1][c]);
            b.clip[m][2][c] = 0.5f * (row[3][c] + row[2][c]);
            b.clip[m][3][c] = row[3][c];
            b.box[m][c] = (float)s.box[m][c];
        }
        b.atlas[2 + m] = (float)s.now.map[m]->img.width;
    }
    std::memcpy(b.world, l.to, sizeof b.world);
    b.lens[0] = 1 / v.znear, b.lens[1] = 1 / v.zfar - 1 / v.znear, b.lens[2] = s.now.reach[0], b.lens[3] = s.now.reach[1];
    std::copy_n(s.now.dark, 3, b.dark);
    std::copy_n(s.now.sun, 3, b.way);
    std::memcpy(b.kept, s.kept.at, sizeof b.kept);
    std::memcpy(b.held, s.held, sizeof b.held);
    b.atlas[0] = (float)s.spots.size();
    for (int k = 0; k < 4; k++) {
        for (int c = 0; c < 4; c++) b.cell[k][c] = s.shown[k] ? (float)s.at[k][c / 2][c % 2] : -1e6f;
        for (size_t n = 0; n < s.now.spots.size() && s.shown[k]; n++) {
            const moving::Spot p = spot_at(s.now.spots[n], s.time[k]);
            for (int r = 0; r < 3; r++) through(l, p.at[r], b.spots[n].at[k][r]);
            std::copy_n(p.middle, 3, b.spots[n].middle[k]);
            b.spots[n].how[k][0] = p.deep, b.spots[n].how[k][1] = p.open, b.spots[n].how[k][2] = p.up;
        }
    }
    return upload(&b, sizeof b, 256);
}

VkRenderPass shade_pass(uint32_t colors, const VkFormat* formats) {
    VkAttachmentDescription a[2]{};
    VkAttachmentReference ref[2];
    const uint32_t count = std::max(colors, 1u);
    for (uint32_t i = 0; i < count; i++) {
        a[i].format = formats[i];
        a[i].samples = VK_SAMPLE_COUNT_1_BIT;
        a[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        a[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        a[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a[i].finalLayout = colors ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        ref[i] = {i, colors ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    }
    VkSubpassDescription sp{};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = colors;
    sp.pColorAttachments = ref;
    if (!colors) sp.pDepthStencilAttachment = ref;
    const VkPipelineStageFlags made = colors ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkAccessFlags write = colors ? VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT : VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, read = colors ? VK_ACCESS_COLOR_ATTACHMENT_READ_BIT : VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    const VkSubpassDependency deps[3] = {
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | made, made, write, write | read, 0},
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 0},
        {0, VK_SUBPASS_EXTERNAL, made, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | made, write, VK_ACCESS_SHADER_READ_BIT | read | write, 0}};
    VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rp.attachmentCount = count;
    rp.pAttachments = a;
    rp.subpassCount = 1;
    rp.pSubpasses = &sp;
    rp.dependencyCount = 3;
    rp.pDependencies = deps;
    VkRenderPass pass = VK_NULL_HANDLE;
    VK_CHECK(vkCreateRenderPass(R.device, &rp, nullptr, &pass));
    return pass;
}

void release_pair(Pair& p) {
    for (VkFramebuffer fb : {p.fb, p.first})
        if (fb) vkDestroyFramebuffer(R.device, fb, nullptr);
    for (int i = 0; i < 2; i++) {
        if (p.view[i]) vkDestroyImageView(R.device, p.view[i], nullptr);
        if (p.img[i].image) vmaDestroyImage(R.vma, p.img[i].image, p.img[i].alloc);
    }
    p = Pair{};
}

bool ensure_pair(Pair& p, uint32_t w, uint32_t h, const VkFormat* formats, bool depth, VkRenderPass pass, VkRenderPass alone = VK_NULL_HANDLE) {
    if (p.fb && p.width == w && p.height == h) return true;
    if (p.img[0].image) on_complete([old = p]() mutable { release_pair(old); });
    p = Pair{};
    const uint32_t count = depth ? 1 : 2;
    for (uint32_t i = 0; i < count; i++) {
        if (!create_image(p.img[i], VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, formats[i], w, h, 1, 1, 1,
                          VK_IMAGE_USAGE_SAMPLED_BIT | (depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT), false, depth, false))
            return false;
        p.view[i] = make_view(p.img[i], VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT);
    }
    VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fi.renderPass = pass;
    fi.attachmentCount = count;
    fi.pAttachments = p.view;
    fi.width = w, fi.height = h, fi.layers = 1;
    VK_CHECK(vkCreateFramebuffer(R.device, &fi, nullptr, &p.fb));
    if (alone) {
        fi.renderPass = alone;
        fi.attachmentCount = 1;
        VK_CHECK(vkCreateFramebuffer(R.device, &fi, nullptr, &p.first));
    }
    p.width = w, p.height = h;
    return true;
}

bool ensure_shading(const Shading& s, uint32_t w, uint32_t h) {
    auto whole = [](uint32_t n) { return std::max((n + 255) / 256 * 256, 256u); };
    if (s.w && !ensure_pair(S.maps, std::max(S.maps.width, whole(s.w)), std::max(S.maps.height, whole(s.h)), &kOrderFormat, true, S.castPass)) return false;
    return ensure_pair(S.lit, w, h, kLitFormats, false, S.litPass, S.coverPass) && ensure_pair(S.deep, w, h, kDeepFormats, false, S.deepPass);
}

void begin_in(VkCommandBuffer cmd, VkRenderPass pass, VkFramebuffer fb, const Pair& to, const VkRect2D& area, const VkClearValue clear[2]) {
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = pass;
    bi.framebuffer = fb;
    bi.renderArea = area;
    bi.clearValueCount = 2;
    bi.pClearValues = clear;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport vp{0, 0, (float)to.width, (float)to.height, 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &vp);
}

void draw_shading(VkCommandBuffer cmd, const Shading& s, const scene_camera::View& v, const Input (&maps)[2], const Input& depth, const Input& ids, const Input& nearer, const Input& scene, const Input& light, const Input& bare, const Input& normals, const Input& tiles) {
    const ProfName name("shadows");
    const Upload block = block_of(s, v);
    VkClearValue clear[2]{};
    const Input atlas = s.w ? Input{S.maps.view[0], S.nearest, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL} : depth;
    if (s.w) {
        clear[0].depthStencil.depth = 1;
        begin_in(cmd, S.castPass, S.maps.fb, S.maps, {{0, 0}, {s.w, s.h}}, clear);
        for (int m = 0; m < 2; m++) {
            if (!s.now.casters[m]) continue;
            const VkDescriptorSet set = inputs({maps[m]});
            for (int k = 0; k < 4; k++)
                if (s.shown[k]) moving::draw_casters(cmd, set, m, s.time[k] < 0 ? moving::BACK : moving::AHEAD, s.time[k], s.at[k][m], s.box[m], s.seen[m]);
        }
        vkCmdEndRenderPass(cmd);
    }
    Push p{};
    const VkDescriptorSet cast = inputs({depth, ids, nearer, normals, depth, depth, depth, atlas, depth, tiles}, &block, sizeof(Shadows));
    for (VkClearValue& c : clear) c.color = {{1, 1, 1, 1}};
    const VkRenderPass litPass = s.spots.empty() ? S.coverPass : S.litPass;
    begin_in(cmd, litPass, s.spots.empty() ? S.lit.first : S.lit.fb, S.lit, s.all, clear);
    if (s.w)
        for (const VkRect2D& r : areas_of(s.cells[0], S.lit.width, S.lit.height)) {
            vkCmdSetScissor(cmd, 0, 1, &r);
            cover(cmd, cast, {pipeline_for(kCover, litPass), &p});
        }
    for (size_t n = 0; n < s.spots.size(); n++) {
        const VkRect2D r = shared_of(s.spots[n], s.all);
        if (!r.extent.width) continue;
        vkCmdSetScissor(cmd, 0, 1, &r);
        p.v[0][0] = (float)n;
        cover(cmd, cast, {pipeline_for(kSpot, S.litPass), &p});
    }
    vkCmdEndRenderPass(cmd);
    const Input lit{S.lit.view[0], S.nearest, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, spots{S.lit.view[!s.spots.empty()], S.nearest, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorSet deep = inputs({depth, ids, nearer, normals, lit, scene, light, bare, spots, tiles}, &block, sizeof(Shadows));
    clear[1].color = {{0, 0, 0, 0}};
    p = {{{(float)s.all.offset.x, (float)s.all.offset.y, (float)(s.all.offset.x + (int)s.all.extent.width - 1), (float)(s.all.offset.y + (int)s.all.extent.height - 1)}}};
    begin_in(cmd, S.deepPass, S.deep.fb, S.deep, s.all, clear);
    for (const VkRect2D& r : s.areas) {
        vkCmdSetScissor(cmd, 0, 1, &r);
        cover(cmd, deep, {pipeline_for(kDeep, S.deepPass), &p});
    }
    vkCmdEndRenderPass(cmd);
}
