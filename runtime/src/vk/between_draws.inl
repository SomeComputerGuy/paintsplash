namespace between {
namespace {
constexpr uint32_t kSeen = 1, kUnseenPictures = 10, kLate = 6;
constexpr uint32_t kRowsAt = 776, kCountAt = 100, kValuesAt = 800, kValues = 3, kMaterial = 9, kAge = 32, kMostDraws = 1500, kSmall = 0x10000;

uint32_t index_size(uint32_t type) { return type == 1 || type == 9 ? 4 : 2; }

struct Source {
    uint32_t emitter = 0, rows = 0, count = 0;
};
std::mutex g_sources_mutex;
std::unordered_map<uint32_t, Source> g_sources;

struct Held {
    KeptImage kept;
    VkImageViewType type = VK_IMAGE_VIEW_TYPE_2D;
    uint32_t words[7]{};
    bool holds(const Image* img, uint64_t frame) { return kept_in(kept, frame) == img; }
};

struct Stage {
    Shader* sh = nullptr;
    int count = 0;
    VkDescriptorImageInfo images[LATTE_NUM_MAX_TEX_UNITS];
    Image* sampled[LATTE_NUM_MAX_TEX_UNITS];
    Surface* surf[LATTE_NUM_MAX_TEX_UNITS];
    VkImage image[LATTE_NUM_MAX_TEX_UNITS];
    uint64_t seq[LATTE_NUM_MAX_TEX_UNITS];
    Held* held[LATTE_NUM_MAX_TEX_UNITS];
    uint32_t vars = 0, blocks = 0;
    moving::Block block[LATTE_NUM_MAX_UNIFORM_BUFFERS];
    uint8_t slot[LATTE_NUM_MAX_UNIFORM_BUFFERS]{};
    moving::Block other;
};

struct Again {
    struct Vertices { uint32_t slot, addr, size, stride, at; };
    LatteFetchShader* fs = nullptr;
    Pipeline* pipe = nullptr;
    PassFormats formats;
    uint32_t prim = 0, count = 0, indexType = 0, indexAddr = 0, baseVertex = 0, instances = 0, vertexBuffers = 0;
    VkViewport view{};
    VkRect2D inside{};
    float bias[3]{}, blend[4]{}, line = 1;
    uint32_t stencil[6]{};
    uint32_t indexAt = ~0u;
    uint64_t mesh = 0, gen = 0;
    Vertices vertices[8];
    Stage stage[2];
    int rowsIn = -1, light = -1;
    uint32_t rows = 0;
    Source source;
    bool moves[2]{}, deepens = false, added = false, counted = false;
};

moving::Held g_now, g_before;
std::vector<Again> g_solid, g_over, g_full;
FlatTable<uint32_t> g_kept;
struct Draws {
    uint64_t mesh;
    uint32_t at, next;
};
struct Material { uint32_t at = 0, last = 0; bool still = false, rewritten = false; };
struct Materials {
    FlatTable<Material> at;
    std::vector<Draws> uses;
    static uint64_t key(uint32_t addr, uint32_t size) { return (uint64_t)addr << 32 | size; }
    const Draws* find(uint64_t mesh, uint32_t addr, uint32_t size) {
        const Material* m = at.find(key(addr, size));
        for (uint32_t n = m ? m->last : 0; n; n = uses[n - 1].next)
            if (uses[n - 1].mesh == mesh) return &uses[n - 1];
        return nullptr;
    }
};
Materials g_materials, g_materials_before;
std::unordered_map<uint64_t, bool> g_still;
std::unordered_set<uint64_t> g_spoiled, g_scrolling;
std::unordered_set<uint32_t> g_rewritten;
struct Shot {
    Surface* s = nullptr;
    uint64_t frame = ~0ull;
};
Shot g_shots[6];
Held g_held[6];
KeptImage g_l0, g_l1, g_d0;
Image g_depth, g_solid_now, g_solid_then, g_side[7], g_mist[2][2];
Curve g_curve;
Surface *g_light = nullptr, *g_scene_depth = nullptr, *g_tail = nullptr;
uint64_t g_depth_kept = ~0ull, g_solid_drawn = ~0ull, g_mist_drawn = ~0ull;
Image* g_mist_now = nullptr;
uint64_t g_opened = ~0ull, g_closed = ~0ull, g_curved = ~0ull, g_lit = ~0ull, g_epoch = 0;
bool g_broken = false, g_mist_ends = false;
std::unordered_map<uint64_t, uint32_t> g_unseen;
uint32_t g_unseen_pictures = 0;
uint64_t g_unseen_last = 0;
bool g_counting = false;
std::shared_ptr<uint64_t> g_pixels;

uint64_t owner_of(const Again& a) { return a.source.emitter ? a.source.emitter : a.mesh; }

void saw(uint64_t frame, uint64_t pixels, const std::vector<std::pair<uint64_t, uint32_t>>& drawn) {
    if (pixels || frame != g_unseen_last + 1) g_unseen.clear(), g_unseen_pictures = 0;
    g_unseen_last = frame;
    if (pixels) return;
    g_unseen_pictures++;
    for (const auto& [owner, rows] : drawn) g_unseen[owner] = std::max(g_unseen[owner], rows);
}

bool unseen(uint64_t frame) {
    return g_unseen_pictures >= kUnseenPictures && g_unseen_last + kLate >= frame && std::all_of(g_over.begin(), g_over.end(), [](const Again& a) {
        if (!a.moves[0] && !a.moves[1]) return true;
        const auto it = g_unseen.find(owner_of(a));
        return a.counted && it != g_unseen.end() && a.source.count <= it->second;
    });
}

void count_pixels(bool on) {
    if (on == g_counting) return;
    g_counting = on;
    if (on) occlusion_begin(kSeen);
    else if (!occlusion_end(kSeen, [sum = g_pixels](uint64_t pixels) { *sum += pixels; })) *g_pixels += 1;
}

void start() {
    if (g_now.frame == R.frame) return;
    std::swap(g_now, g_before);
    g_now.begin(R.frame);
    g_kept.clear();
    std::swap(g_materials, g_materials_before);
    g_materials.at.clear();
    g_materials.uses.clear();
    g_solid.clear();
    g_over.clear();
    g_full.clear();
    g_broken = false;
    g_epoch = g_set_cache_epoch;
}

uint32_t keep_shared(uint32_t addr, uint32_t size) {
    const uint64_t key = (uint64_t)addr << 32 | size;
    bool fresh;
    uint32_t& at = g_kept.put(key, fresh);
    const uint8_t* from = shadow_blocks::read(addr, size);
    if (fresh || std::memcmp(g_now.bytes.data() + at, from, size)) at = g_now.keep(from, size);
    return at;
}

bool uses(const Shader* sh, uint32_t i) {
    if (sh->dec->resourceMapping.uniformBuffersBindingPoint[i] >= 0) return true;
    for (auto& g : sh->dec->list_remappedUniformEntries_bufferGroups)
        if (g.kcacheBankIdOffset / 28 == i) return true;
    return false;
}

struct Where { uint32_t addr = 0, size = 0; };
Where block_of(const uint32_t* regs, int stage, uint32_t i) {
    const uint32_t at = (stage ? mmSQ_PS_UNIFORM_BLOCK_START : mmSQ_VTX_UNIFORM_BLOCK_START) + i * 7;
    const Where w{regs[at], regs[at + 1] + 1};
    return !w.addr || !w.size || w.size > 0x10000 || w.addr + (uint64_t)w.size > 0x100000000ull ? Where{} : w;
}

uint64_t slot_key(uint64_t mesh, int stage, uint32_t i) { return mesh + i + 32 * stage; }

bool still(const moving::Block& b) {
    for (uint32_t addr : {b.addr - b.size, b.addr + b.size})
        if (const Material* m = g_materials_before.at.find(Materials::key(addr, b.size)); m && (m->rewritten || std::memcmp(g_before.bytes.data() + m->at, g_now.bytes.data() + b.at, b.size))) return false;
    return true;
}

moving::Block material_before(uint64_t mesh, const moving::Block& b) {
    if (g_materials_before.find(mesh, b.addr, b.size)) return {};
    const Draws* found[2];
    for (int k = 0; k < 2; k++) {
        const uint32_t at = k ? b.addr + b.size : b.addr - b.size;
        found[k] = g_materials_before.find(mesh, at, b.size);
        if (found[k] && g_materials.find(mesh, at, b.size)) found[k] = nullptr;
    }
    if (!found[0] == !found[1]) return {};
    return found[0] ? moving::Block{b.addr - b.size, b.size, found[0]->at} : moving::Block{b.addr + b.size, b.size, found[1]->at};
}

moving::Block material(const uint32_t* regs, const Shader* sh, int stage, uint64_t mesh, bool open, bool& changed) {
    if (!uses(sh, kMaterial)) return {};
    const Where w = block_of(regs, stage, kMaterial);
    if (!w.addr) return {};
    moving::Block b{w.addr, (w.size + 255) & ~255u, 0};
    bool fresh;
    Material& m = g_materials.at.put(Materials::key(b.addr, b.size), fresh);
    b.at = m.at;
    if (fresh || std::memcmp(g_now.bytes.data() + m.at, mem::ptr(b.addr), b.size)) {
        m.at = b.at = g_now.keep(mem::ptr(b.addr), b.size);
        m.rewritten = !fresh;
        m.still = still(b);
    }
    const uint64_t key = slot_key(mesh, stage, kMaterial);
    g_materials.uses.push_back({key, b.at, m.last});
    m.last = (uint32_t)g_materials.uses.size();
    if (m.still && !open) return {};
    const moving::Block other = material_before(key, b);
    changed |= other.addr && std::memcmp(g_now.bytes.data() + b.at, g_before.bytes.data() + other.at, b.size);
    return other;
}

bool record(const uint32_t* regs, const Prepared& P, Again& a) {
    static const std::vector<uint8_t> none;
    a.gen = memw::now();
    for (uint32_t k = 0; k < a.vertexBuffers; k++)
        if ((int)k != a.rowsIn && a.vertices[k].size <= kSmall && a.vertices[k].addr + (uint64_t)a.vertices[k].size <= 0x100000000ull) a.vertices[k].at = keep_shared(a.vertices[k].addr, a.vertices[k].size);
    if (const uint32_t bytes = a.count * index_size(a.indexType); a.indexAddr && bytes <= kSmall && a.indexAddr + (uint64_t)bytes <= 0x100000000ull) a.indexAt = keep_shared(a.indexAddr, bytes);
    for (int s = 0; s < 2; s++) {
        Stage& t = a.stage[s];
        const StageTextures& tex = s ? P.ptex : P.vtex;
        t.sh = s ? P.ps : P.vs;
        t.count = tex.count;
        for (int i = 0; i < tex.count; i++) {
            t.images[i] = {tex.sampler[i], tex.view[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            t.sampled[i] = tex.sampled[i];
            t.surf[i] = tex.surf[i];
            t.image[i] = tex.sampled[i] ? tex.sampled[i]->image : VK_NULL_HANDLE;
            t.seq[i] = tex.surf[i] ? tex.surf[i]->writeSeq : 0;
            const auto held = std::find_if(std::begin(g_held), std::end(g_held), [&](Held& h) { return tex.sampled[i] && h.holds(tex.sampled[i], R.frame) && texture_view(tex.surf[i], *tex.sampled[i], h.type, h.words) == tex.view[i]; });
            t.held[i] = held == std::end(g_held) ? nullptr : held;
        }
        const auto& rm = t.sh->dec->resourceMapping;
        for (uint32_t i = 0; i < LATTE_NUM_MAX_UNIFORM_BUFFERS; i++) {
            const bool bound = rm.uniformBuffersBindingPoint[i] >= 0, mixed = i == kMaterial || (i == kValues && !s && a.source.emitter);
            if (!bound && !(mixed && uses(t.sh, i))) continue;
            const Where w = block_of(regs, s, i);
            if (!w.addr) {
                if (bound) return false;
                continue;
            }
            uint32_t size = bound ? t.sh->blockRange[i] : w.size;
            if (bound && w.size > 16 && w.size < size) size = std::min(size, std::bit_ceil(std::max(w.size, 256u)));
            if (w.addr + (uint64_t)size > 0x100000000ull) return false;
            t.slot[t.blocks] = (uint8_t)i;
            t.block[t.blocks++] = {w.addr, size, keep_shared(w.addr, size)};
        }
        const std::vector<uint8_t>& vars = rm.uniformVarsBufferBindingPoint >= 0 ? g_last_vars[s][g_last_vars_cur[s]].data : none;
        if (rm.uniformVarsBufferBindingPoint >= 0) {
            if (vars.size() < t.sh->varsRange) return false;
            t.vars = g_now.keep(vars.data(), t.sh->varsRange);
        }
    }
    return true;
}

void state_of(const uint32_t* regs, const Prepared& P, Again& a) {
    for (int i = 0; i < 8; i++)
        if (P.colors[i]) a.formats.color[i] = (uint32_t)P.colors[i]->img.format;
    if (P.depth) {
        a.formats.depth = (uint32_t)P.depth->img.format;
        a.formats.stencil = P.depth->fmt.stencil;
    }
    a.inside = {{(int32_t)P.sx, (int32_t)P.sy}, {P.ex - P.sx, P.ey - P.sy}};
    std::memcpy(a.bias, g_ds.bias, sizeof a.bias);
    std::memcpy(a.blend, g_ds.blend, sizeof a.blend);
    std::memcpy(a.stencil, g_ds.stencil, sizeof a.stencil);
    a.line = g_ds.lineWidth;
    a.deepens = (P.depthControl & 6) == 6;
}

bool place_stays(const uint32_t* regs, const Shader* vs, LatteFetchShader* fs) {
    if (!uses(vs, kMaterial)) return true;
    const uint64_t key = hash_bytes(&vs->mod, sizeof vs->mod);
    if (auto it = g_still.find(key); it != g_still.end()) return it->second;
    static uint64_t last = ~0ull;
    if (last == R.frame) return false;
    last = R.frame;
    std::vector<std::string> names{"uf_blockVS9"};
    for (auto& g : vs->dec->list_remappedUniformEntries_bufferGroups)
        if (g.kcacheBankIdOffset / 28 == kMaterial)
            for (auto& e : g.entries) names.push_back("uf_remappedVS[" + std::to_string(e.mappedIndexOffset / 16) + "]");
    const std::string src = moving::source_again(regs, vs, fs);
    return g_still[key] = !src.empty() && place_free_of(src, names);
}
}

void drawn_from(const uint32_t* registers, uint32_t values) {
    auto fits = [&](uint32_t q) { return q >= mem::kMem2Start && q < mem::kMem2End - 0x1000 && !(q & 3) && ld32(q + kValuesAt) == values; };
    uint32_t q = 0;
    const uint32_t stack = registers[1];
    for (int r = 14; r < 32 && !q; r++)
        if (fits(registers[r])) q = registers[r];
    for (uint32_t k = 2; k < 40 && !q && !(stack & 3); k++)
        if (const uint32_t v = ld32(stack + 4 * k); fits(v)) q = v;
    std::lock_guard<std::mutex> lk(g_sources_mutex);
    if (g_sources.size() > 8192) g_sources.clear();
    if (q) g_sources[values] = {q, ld32(q + kRowsAt), ld32(q + kCountAt)};
    else g_sources.erase(values);
}

static Image& light_now() {
    for (const CopySwap& c : g_copy_swaps)
        if (c.target == &g_light->img) return *c.copy;
    for (auto [s, copy] : g_feedback_swaps)
        if (s == g_light) return copy->img;
    return g_light->img;
}

static int read_of(const StageTextures& tex, const Surface* s) {
    for (int i = 0; s && i < tex.count; i++)
        if (tex.surf[i] && (tex.surf[i] == s || tex.surf[i] == s->feedbackCopy)) return i;
    return -1;
}

static void release(Surface*& s) {
    if (!s) return;
    retire_image(s->img);
    delete s;
    s = nullptr;
}

static bool hold(const uint32_t* regs, const Shader* ps, Surface* const* colors, Surface* depth, StageTextures& tex, int but) {
    for (int i = 0; i < tex.count; i++) {
        Surface* s = tex.surf[i];
        if (i == but || !s || !s->gpuWritten) continue;
        Surface* owner = depth && depth->feedbackCopy == s ? depth : nullptr;
        for (int c = 0; c < 8; c++)
            if (colors[c] && colors[c]->feedbackCopy == s) owner = colors[c];
        if (!owner && s != g_depth_copy.from && !g_rewritten.count(s->addr)) continue;
        const int unit = ps->dec->resourceMapping.getRelativeTextureUnitFromRelativeBindingPoint(i);
        const VkImageViewType type = shader_view_type(ps->dec->textureUnitDim[unit]);
        const uint32_t* words = &regs[REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS + unit * 7];
        if (!owner) {
            Held* free = nullptr;
            const bool held = std::any_of(std::begin(g_held), std::end(g_held), [&](Held& h) {
                if (!kept_in(h.kept, R.frame)) free = &h;
                return h.holds(&s->img, R.frame) && h.type == type && !std::memcmp(h.words, words, sizeof h.words);
            });
            if (held) continue;
            if (!free) return false;
            free->type = type;
            std::memcpy(free->words, words, sizeof free->words);
            keep_later(free->kept, s->img, "read by see-through things");
            continue;
        }
        Shot* free = nullptr;
        bool mine = false;
        for (Shot& k : g_shots) {
            mine |= k.s == s;
            if (k.frame != R.frame && (!free || (k.s && interchangeable(k.s->img, s->img)))) free = &k;
        }
        if (mine) continue;
        if (!free) return false;
        if (free->s && !interchangeable(free->s->img, s->img)) release(free->s);
        std::swap(owner->feedbackCopy, free->s);
        free->frame = R.frame;
        const VkImageView view = texture_view(free->s, free->s->img, type, words);
        if (!view) return false;
        tex.view[i] = view, tex.surf[i] = free->s, tex.sampled[i] = &free->s->img;
    }
    return true;
}

static uint64_t mesh_of(const uint32_t* regs, const LatteFetchShader* fs, uint32_t indexAddr, uint32_t count) {
    const uint64_t mesh = ((uint64_t)indexAddr << 32 | count) * 0x9E3779B97F4A7C15ull;
    return fs->bufferGroups.empty() ? mesh : (mesh ^ regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + fs->bufferGroups[0].attributeBufferIndex * 7]) * 0x9E3779B97F4A7C15ull;
}

static bool may_move(const uint32_t* regs, const Shader* vs, uint64_t mesh) {
    if (g_scrolling.count(mesh)) return true;
    if (!uses(vs, kValues)) return false;
    const Where w = block_of(regs, 0, kValues);
    std::lock_guard<std::mutex> lk(g_sources_mutex);
    return w.addr && g_sources.count(w.addr);
}

static void open() {
    start();
    g_opened = R.frame;
    keep_later(g_l0, light_now(), "light before");
    count_pixels(false);
    g_pixels = std::make_shared<uint64_t>(0);
}

static void before_depth_changes(bool main, uint32_t depthControl) {
    if (g_opened != R.frame || g_depth_kept == R.frame || !main || (depthControl & 6) != 6) return;
    g_depth_kept = R.frame;
    keep_later(g_d0, g_scene_depth->img, "depth before");
}

static void close() {
    g_closed = R.frame;
    g_tail = g_light;
    keep_later(g_l1, light_now(), "light after");
    std::vector<std::pair<uint64_t, uint32_t>> drawn;
    for (const Again& a : g_over)
        if (a.counted) drawn.emplace_back(owner_of(a), a.source.count);
    count_pixels(false);
    on_complete([frame = R.frame, sum = g_pixels, drawn = std::move(drawn)] { saw(frame, *sum, drawn); });
}

static bool looks_at_mesh(const uint32_t* regs, const Surface* depth) {
    return rp::enabled() && depth && depth->addr == R.mainDepthAddr && (g_opened == R.frame || (regs[REGADDR::CB_COLOR_CONTROL] >> 8 & 1));
}

static void watch(const uint32_t* regs, const Shader* vs, const Shader* ps, Surface* const* colors, Surface* depth, uint32_t depthControl, StageTextures& ptex, const LatteFetchShader* fs, uint32_t indexAddr, uint32_t count) {
    if (!rp::enabled() || low_memory() || !rp::affordable()) return;
    const bool main = depth && depth->addr == R.mainDepthAddr;
    const bool blended = regs[REGADDR::CB_COLOR_CONTROL] >> 8 & 1;
    if (main && !blended && g_opened != R.frame && (depthControl & 6) == 6 && colors[0] && colors[1] && colors[2] && colors[3]) {
        start();
        g_light = colors[0];
        g_scene_depth = depth;
        g_lit = R.frame;
        return;
    }
    if (g_lit != R.frame) return;
    before_depth_changes(main, depthControl);
    if (ps->effect == game_effects::TONE_CURVE) {
        const Where w = block_of(regs, 1, kMaterial);
        if (!w.addr || g_curved == R.frame) return;
        std::memcpy(&g_curve, mem::ptr(w.addr), sizeof g_curve);
        g_curved = R.frame;
        if (g_opened != R.frame) {
            if (g_solid.empty()) return;
            open();
        }
        if (g_closed != R.frame) close();
        g_mist_ends = !g_full.empty() && read_of(ptex, g_tail) >= 0;
        return;
    }
    if (const int at = read_of(ptex, g_closed == R.frame ? g_tail : g_light); !main && at >= 0 && g_curved != R.frame && colors[0] && colors[0]->img.width == g_light->img.width &&
        colors[0]->img.height == g_light->img.height && colors[0]->img.format == g_light->img.format && !g_spoiled.count(ps->key)) {
        if (g_opened != R.frame) open();
        if (g_closed != R.frame) close();
        hold(regs, ps, colors, depth, ptex, at);
        return;
    }
    if (colors[0] != g_light || g_closed == R.frame || g_curved == R.frame) return;
    const auto always = [&](int at) { return (depthControl >> at & 7) == 7; };
    const bool unmarked = !(depthControl & 1) || (always(8) && (!(depthControl & 0x80) || always(20)));
    bool over = main && unmarked && (depthControl & 2) && (g_opened == R.frame || (blended && may_move(regs, vs, mesh_of(regs, fs, indexAddr, count)))) &&
                      colors[0]->img.width == depth->img.width && colors[0]->img.height == depth->img.height && !g_spoiled.count(ps->key) && hold(regs, ps, colors, depth, ptex, -1);
    if (g_opened == R.frame) {
        if (!over) close();
    } else if (over) {
        open();
        before_depth_changes(main, depthControl);
    }
    if (over) count_pixels(may_move(regs, vs, mesh_of(regs, fs, indexAddr, count)));
}

static void note(const uint32_t* regs, const Prepared& P, uint32_t prim, uint32_t count, uint32_t indexType, uint32_t indexAddr, uint32_t baseVertex, uint32_t instances,
                 const VkViewport& view) {
    if (g_lit != R.frame || g_curved == R.frame) return;
    if (g_opened == R.frame && g_closed != R.frame && P.colors[0] == g_light && (prim == 0x11 || (P.depth != g_scene_depth && read_of(P.ptex, g_light) < 0))) {
        g_broken = true;
    }
    if (prim == 0x11) return;
    if ((!P.depth || !(P.depthControl & 3)) && g_closed == R.frame && P.colors[0] && P.colors[0]->img.format == g_light->img.format && P.w == g_light->img.width && P.h == g_light->img.height && g_full.size() < 4) {
        Again a;
        a.light = read_of(P.ptex, g_tail);
        a.added = regs[REGADDR::CB_COLOR_CONTROL] >> 8 & 1;
        if (a.light < 0) return;
        if (a.added && P.colors[0] != g_light) {
            g_broken = true;
            return;
        }
        a.mesh = P.ps->key * 0x9E3779B97F4A7C15ull;
        a.fs = P.fs, a.pipe = P.pipe;
        a.prim = prim, a.count = count, a.indexType = indexType, a.indexAddr = indexAddr, a.baseVertex = baseVertex, a.instances = instances;
        a.view = view;
        for (auto& g : P.fs->bufferGroups) {
            const uint32_t slot = (uint32_t)g.attributeBufferIndex, at = mmSQ_VTX_ATTRIBUTE_BLOCK_START + slot * 7;
            if (regs[at] && a.vertexBuffers < std::size(a.vertices)) a.vertices[a.vertexBuffers++] = {slot, regs[at], regs[at + 1] + 1, 0, ~0u};
        }
        state_of(regs, P, a);
        for (int s = 0; s < 2; s++) {
            bool changed = false;
            a.stage[s].other = material(regs, s ? P.ps : P.vs, s, a.mesh, true, changed);
        }
        if (!record(regs, P, a)) return;
        g_tail = P.colors[0];
        g_full.push_back(a);
        return;
    }
    if (P.depth != g_scene_depth || P.colors[0] != g_light) return;
    const bool open = g_opened == R.frame && g_closed != R.frame;
    const bool solid = !open && g_opened != R.frame && !(regs[REGADDR::CB_COLOR_CONTROL] >> 8 & 1) && (P.depthControl & 6) == 6 && P.colors[1] && P.colors[0]->img.format == VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    const bool later = !open && !solid && g_opened != R.frame && (P.depthControl & 2) && (regs[REGADDR::CB_COLOR_CONTROL] >> 8 & 1);
    if (!open && !solid && !later) return;
    const uint64_t mesh = mesh_of(regs, P.fs, indexAddr, count);
    moving::Block others[2];
    bool changed = false;
    for (int s = 0; s < 2; s++) others[s] = material(regs, s ? P.ps : P.vs, s, mesh, open, changed);
    if (later && changed) {
        if (g_scrolling.size() > 1000) g_scrolling.clear();
        g_scrolling.insert(mesh);
    }
    if (later) return;
    if (solid && (!changed || !place_stays(regs, P.vs, P.fs))) return;
    std::vector<Again>& list = solid ? g_solid : g_over;
    if (list.size() >= kMostDraws) {
        g_broken = true;
        return;
    }
    Again a;
    a.mesh = mesh;
    a.fs = P.fs, a.pipe = P.pipe;
    a.prim = prim, a.count = count, a.indexType = indexType, a.indexAddr = indexAddr, a.baseVertex = baseVertex, a.instances = instances;
    a.view = view;
    if (const Where w = block_of(regs, 0, kValues); open && w.addr && uses(P.vs, kValues)) {
        std::lock_guard<std::mutex> lk(g_sources_mutex);
        if (auto it = g_sources.find(w.addr); it != g_sources.end()) a.source = it->second;
    }
    for (auto& g : P.fs->bufferGroups) {
        const uint32_t slot = (uint32_t)g.attributeBufferIndex, at = mmSQ_VTX_ATTRIBUTE_BLOCK_START + slot * 7;
        if (!regs[at] || a.vertexBuffers == std::size(a.vertices)) continue;
        a.vertices[a.vertexBuffers] = {slot, regs[at], regs[at + 1] + 1, (regs[at + 2] >> 11) & 0xFFFF, ~0u};
        const uint32_t all = a.source.count * kRow;
        if (a.source.emitter && !g.wide && a.vertices[a.vertexBuffers].stride == kRow && regs[at] >= a.source.rows && regs[at] + a.vertices[a.vertexBuffers].size <= a.source.rows + all && all < 0x100000) {
            a.rowsIn = (int)a.vertexBuffers;
            bool fresh;
            moving::Kept& kept = g_now.put(a.source.emitter, 0, fresh);
            if (fresh) kept.at = g_now.keep(mem::ptr(a.source.rows), all), kept.size = all;
            a.rows = kept.at + regs[at] - a.source.rows;
        }
        a.vertexBuffers++;
    }
    state_of(regs, P, a);
    if (!record(regs, P, a)) {
        if (open) g_broken = true;
        return;
    }
    for (int s = 0; s < 2; s++) a.stage[s].other = others[s];
    if (a.source.emitter)
        for (uint32_t k = 0; k < a.stage[0].blocks; k++) {
            if (a.stage[0].slot[k] != kValues) continue;
            bool fresh;
            moving::Kept& kept = g_now.put(a.source.emitter, ~0u, fresh);
            kept.at = a.stage[0].block[k].at, kept.size = a.stage[0].block[k].size;
        }
    a.counted = open && g_counting;
    list.push_back(a);
}

namespace {
struct Mixed {
    bool on = false;
    std::vector<uint8_t> rows, block[2];
    int at[2] = {-1, -1};
};

bool mix(const Again& a, float time, Mixed& m) {
    m.on = false;
    m.at[0] = m.at[1] = -1;
    m.rows.clear();
    const float part = std::abs(time);
    if (a.source.emitter) {
        const uint8_t *rows = nullptr, *values = nullptr;
        uint32_t size = 0;
        if (time < 0) {
            const moving::Kept *r = g_before.find(a.source.emitter, 0), *v = g_before.find(a.source.emitter, ~0u);
            if (r) rows = g_before.bytes.data() + r->at, size = r->size;
            if (v) values = g_before.bytes.data() + v->at;
        } else {
            const uint32_t at = ld32(a.source.emitter + kRowsAt), count = ld32(a.source.emitter + kCountAt), block = ld32(a.source.emitter + kValuesAt);
            if (at >= mem::kMem2Start && at != a.source.rows && count && count < 0x4000 && at < mem::kMem2End - count * kRow) rows = mem::ptr(at), size = count * kRow;
            if (block >= mem::kMem2Start && block < mem::kMem2End - 0x1000) values = mem::ptr(block);
        }
        if (!values || (a.rowsIn >= 0 && !rows)) return false;
        for (uint32_t k = 0; k < a.stage[0].blocks; k++) {
            if (a.stage[0].slot[k] != kValues) continue;
            const moving::Block& b = a.stage[0].block[k];
            const uint8_t* now = g_now.bytes.data() + b.at;
            float from, to;
            std::memcpy(&from, now + kAge, 4);
            std::memcpy(&to, values + kAge, 4);
            const float step = time < 0 ? from - to : to - from;
            if (!(step > 0 && step <= 8)) return false;
            m.block[0].resize(b.size);
            m.at[0] = (int)k;
            m.on = mix_plain(now, values, b.size, part, m.block[0].data());
        }
        if (a.rowsIn < 0) return m.on;
        const uint32_t own = a.vertices[a.rowsIn].size;
        m.rows.resize(own);
        const Rows found = mix_rows(g_now.bytes.data() + a.rows, own, rows, size, part, m.rows.data());
        m.on |= found.moved != 0;
        return m.on && found.known;
    }
    for (int s = 0; s < 2; s++)
        for (uint32_t k = 0; k < a.stage[s].blocks; k++) {
            if (a.stage[s].slot[k] != kMaterial || !a.stage[s].other.addr) continue;
            const moving::Block& b = a.stage[s].block[k];
            const moving::Block& other = a.stage[s].other;
            if (other.size < b.size) return false;
            m.block[s].resize(b.size);
            const Change c = mix_block(g_before.bytes.data() + other.at, g_now.bytes.data() + b.at, mem::ptr(other.addr), b.size, time, m.block[s].data());
            if (c == UNSURE) return false;
            m.at[s] = (int)k;
            m.on |= c == EVEN;
        }
    return m.on;
}

void bind(VkCommandBuffer cmd, const Again& a, int s, const Mixed* m) {
    const Stage& t = a.stage[s];
    Shader* sh = t.sh;
    if (!sh->dsl || sh->bindings.empty()) return;
    auto& rm = sh->dec->resourceMapping;
    const bool dyn = sh->dynamicUbos;
    const VkDeviceSize align = std::max<VkDeviceSize>(R.props.limits.minUniformBufferOffsetAlignment, 16);
    const VkDescriptorType uboType = dyn ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    VkDescriptorSet set = alloc_descriptor_set(sh->dsl);
    VkWriteDescriptorSet w[LATTE_NUM_MAX_TEX_UNITS + LATTE_NUM_MAX_UNIFORM_BUFFERS + 1];
    VkDescriptorBufferInfo infos[LATTE_NUM_MAX_UNIFORM_BUFFERS + 1];
    std::pair<uint32_t, uint32_t> offsets[LATTE_NUM_MAX_UNIFORM_BUFFERS + 1];
    uint32_t n = 0, nb = 0;
    VkDescriptorImageInfo images[LATTE_NUM_MAX_TEX_UNITS];
    for (int i = 0; i < t.count; i++) {
        images[i] = t.images[i];
        if (t.sampled[i] && t.sampled[i]->use == Use::DEPTH_READ) images[i].imageLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_STENCIL_ATTACHMENT_OPTIMAL;
        w[n++] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, (uint32_t)(rm.getTextureBaseBindingPoint() + i), 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &images[i], nullptr, nullptr};
    }
    auto buffer = [&](uint32_t binding, const uint8_t* from, uint32_t size) {
        const Upload u = upload(from, size, align);
        infos[nb] = {u.buf, dyn ? 0 : u.offset, size};
        offsets[nb] = {binding, (uint32_t)u.offset};
        w[n++] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, binding, 0, 1, uboType, nullptr, &infos[nb], nullptr};
        nb++;
    };
    const uint8_t* kept = g_now.bytes.data();
    if (rm.uniformVarsBufferBindingPoint >= 0) {
        std::vector<uint8_t> vars(kept + t.vars, kept + t.vars + sh->varsRange);
        const int at = sh->dec->uniform.loc_remapped;
        if (m && m->at[s] >= 0 && at >= 0)
            for (auto& g : sh->dec->list_remappedUniformEntries_bufferGroups) {
                if (g.kcacheBankIdOffset / 28 != t.slot[m->at[s]]) continue;
                for (auto& e : g.entries)
                    if (e.indexOffset + 16u <= m->block[s].size() && at + e.mappedIndexOffset + 16u <= vars.size()) std::memcpy(vars.data() + at + e.mappedIndexOffset, m->block[s].data() + e.indexOffset, 16);
            }
        buffer((uint32_t)rm.uniformVarsBufferBindingPoint, vars.data(), sh->varsRange);
    }
    for (uint32_t k = 0; k < t.blocks; k++)
        if (const int at = rm.uniformBuffersBindingPoint[t.slot[k]]; at >= 0) buffer((uint32_t)at, m && m->at[s] == (int)k ? m->block[s].data() : kept + t.block[k].at, t.block[k].size);
    vkUpdateDescriptorSets(R.device, n, w, 0, nullptr);
    std::sort(offsets, offsets + nb);
    uint32_t order[LATTE_NUM_MAX_UNIFORM_BUFFERS + 1];
    for (uint32_t k = 0; k < nb; k++) order[k] = offsets[k].second;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, a.pipe->layout, s, 1, &set, dyn ? nb : 0, order);
}

void again(VkCommandBuffer cmd, const Again& a, const Mixed* m) {
    DrawIndices indices;
    if (!draw_indices(a.prim, a.count, a.indexType, a.indexAddr, indices)) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, a.pipe->pipeline);
    vkCmdSetViewport(cmd, 0, 1, &a.view);
    vkCmdSetScissor(cmd, 0, 1, &a.inside);
    vkCmdSetDepthBias(cmd, a.bias[0], a.bias[1], a.bias[2]);
    vkCmdSetBlendConstants(cmd, a.blend);
    vkCmdSetLineWidth(cmd, a.line);
    vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_BIT, a.stencil[0]);
    vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_BACK_BIT, a.stencil[1]);
    vkCmdSetStencilCompareMask(cmd, VK_STENCIL_FACE_FRONT_BIT, a.stencil[2]);
    vkCmdSetStencilWriteMask(cmd, VK_STENCIL_FACE_FRONT_BIT, a.stencil[3]);
    vkCmdSetStencilCompareMask(cmd, VK_STENCIL_FACE_BACK_BIT, a.stencil[4]);
    vkCmdSetStencilWriteMask(cmd, VK_STENCIL_FACE_BACK_BIT, a.stencil[5]);
    for (uint32_t k = 0; k < a.vertexBuffers; k++) {
        const LatteParsedFetchShaderBufferGroup* group = nullptr;
        for (auto& g : a.fs->bufferGroups)
            if ((uint32_t)g.attributeBufferIndex == a.vertices[k].slot) group = &g;
        auto upload_swapped = [&](const void* src, uint32_t size) -> Upload {
            if (group && group->swapped) {
                Upload u = upload_alloc(size, 16);
                group->swapped->copy_and_apply((const uint8_t*)src, size, (uint8_t*)u.ptr);
                return u;
            }
            return upload(src, size, 16);
        };
        const Upload u = (int)k == a.rowsIn ? upload_swapped(m ? m->rows.data() : g_now.bytes.data() + a.rows, a.vertices[k].size)
                         : a.vertices[k].at != ~0u && !(group && group->wide) ? upload_swapped(g_now.bytes.data() + a.vertices[k].at, a.vertices[k].size)
                         : group && group->wide ? wide_vertex_buffer(*group->wide, a.vertices[k].addr, a.vertices[k].size, a.stage[0].sh->spareBones)
                         : vertex_buffer(a.vertices[k].addr, a.vertices[k].size, group ? group->swapped : nullptr);
        vkCmdBindVertexBuffers(cmd, a.vertices[k].slot, 1, &u.buf, &u.offset);
    }
    for (int s = 0; s < 2; s++) bind(cmd, a, s, m);
    if (indices.n) {
        vkCmdBindIndexBuffer(cmd, indices.u.buf, 0, indices.indexType);
        vkCmdDrawIndexed(cmd, indices.n, a.instances, (uint32_t)(indices.u.offset / indices.elem), (int32_t)a.baseVertex, 0);
    } else {
        vkCmdDraw(cmd, a.count, a.instances, a.baseVertex, 0);
    }
}

bool intact(std::vector<Again>& list) {
    bool fine = true;
    auto same = [&](const Again& a, uint32_t addr, uint32_t size, uint32_t at) {
        return at != ~0u ? !std::memcmp(g_now.bytes.data() + at, mem::ptr(addr), size) : !g_track_writes || memw::unchanged_since(addr, size, a.gen);
    };
    for (Again& a : list) {
        for (uint32_t k = 0; k < a.vertexBuffers && fine; k++) {
            if ((int)k == a.rowsIn) continue;
            const auto wide = [&](auto& g) { return g.wide && (uint32_t)g.attributeBufferIndex == a.vertices[k].slot; };
            if (a.vertices[k].at == ~0u || std::any_of(a.fs->bufferGroups.begin(), a.fs->bufferGroups.end(), wide)) fine = same(a, a.vertices[k].addr, a.vertices[k].size, a.vertices[k].at);
        }
        if (fine && a.indexAddr) fine = same(a, a.indexAddr, a.count * index_size(a.indexType), a.indexAt);
        fine = fine && a.pipe->status.load(std::memory_order_acquire) == CS_READY && a.pipe->pipeline;
        for (Stage& t : a.stage)
            for (int i = 0; i < t.count; i++) {
                if (&t == &a.stage[1] && i == a.light) continue;
                if (t.held[i]) {
                    Image* at = kept_in(t.held[i]->kept, g_now.frame);
                    if (at && at->image != t.image[i]) t.images[i].imageView = texture_view(t.surf[i], *at, t.held[i]->type, t.held[i]->words), t.image[i] = at->image;
                    t.sampled[i] = at;
                    fine = fine && at && t.images[i].imageView;
                    continue;
                }
                if (t.surf[i] && t.surf[i]->gpuWritten && t.surf[i]->writeSeq != t.seq[i]) {
                    if (g_spoiled.size() > 1000) g_spoiled.clear();
                    if (&t == &a.stage[1] && t.surf[i]->addr && !g_rewritten.count(t.surf[i]->addr)) g_rewritten.insert(t.surf[i]->addr);
                    else g_spoiled.insert(a.stage[1].sh->key);
                    fine = false;
                }
                fine = fine && (!t.sampled[i] || t.sampled[i]->image == t.image[i]);
            }
    }
    return fine;
}

bool side(Image& img, uint32_t w, uint32_t h, VkFormat format, VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT) {
    if (img.image && (img.width != w || img.height != h || img.format != format)) {
        retire_image(img);
        img = Image{};
    }
    return img.image || create_image(img, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, format, w, h, 1, 1, 1, usage | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, false, false, false);
}

void read_all(const std::vector<Again>& list, const Image* attached = nullptr) {
    for (const Again& a : list)
        for (int s = 0; s < 2; s++)
            for (int i = 0; i < a.stage[s].count; i++)
                if (a.stage[s].sampled[i] && a.stage[s].sampled[i] != attached && !(s && i == a.light)) prepare_read(*a.stage[s].sampled[i], s ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_VERTEX_SHADER_BIT);
}

Image& depth_then() { return g_depth_kept == g_now.frame ? *kept_in(g_d0, g_now.frame) : rp::scene_depth(); }

bool own_depth(const Image& like) {
    if (g_depth.image && g_depth.width == like.width && g_depth.height == like.height && g_depth.format == like.format) return true;
    if (g_depth.image) retire_image(g_depth);
    g_depth = Image{};
    return create_image(g_depth, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, like.format, like.width, like.height, 1, 1, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, false, true, (like.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0);
}

bool deepened(const std::vector<Again>& list) {
    return std::any_of(list.begin(), list.end(), [](const Again& a) { return a.deepens; });
}

bool reads(const Again& a, const Image* depth) {
    const Stage& t = a.stage[1];
    return std::find(t.sampled, t.sampled + t.count, depth) != t.sampled + t.count;
}

uint32_t as_was(const std::vector<Again>& list) { return g_store_none && !deepened(list) ? kDepthAsWas : 0; }

VkRenderPass begin(VkCommandBuffer cmd, const PassFormats& f, Image& first, Image* depth, const VkClearValue* bare, uint32_t how, bool readDepth = false) {
    VkImageView views[9];
    VkClearValue clear[9]{};
    uint32_t n = 0;
    if (bare) clear[0] = *bare, how |= 1;
    for (int i = 0; i < 8; i++) {
        if (!f.color[i]) continue;
        Image& img = i ? g_side[i - 1] : first;
        if (i && !side(img, first.width, first.height, (VkFormat)f.color[i], VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT)) return VK_NULL_HANDLE;
        if (i) how |= 1u << i | kUnstored << i;
        prepare(img, Use::COLOR);
        views[n++] = attachment_view(img, 0);
    }
    if (depth) {
        prepare(*depth, readDepth ? Use::DEPTH_READ : Use::DEPTH);
        if (readDepth) how |= kDepthRead;
        clear[n].depthStencil = {1, 0};
        views[n++] = attachment_view(*depth, 0);
    }
    const VkRenderPass pass = get_render_pass(f, how);
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = pass;
    bi.framebuffer = get_framebuffer(pass, views, n, first.width, first.height);
    bi.renderArea = {{0, 0}, {first.width, first.height}};
    bi.clearValueCount = n;
    bi.pClearValues = clear;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    return pass;
}
}

Found gather(uint64_t frame, int ways, bool steady) {
    Found f;
    if (!steady) g_unseen_pictures = 0;
    if (g_now.frame != frame || g_before.frame + 1 != frame || g_closed != frame || g_curved != frame || g_broken || g_epoch != g_set_cache_epoch) return f;
    if (!kept_in(g_l0, frame) || !kept_in(g_l1, frame) || (g_depth_kept == frame && !kept_in(g_d0, frame))) return f;
    if (!intact(g_over) || !intact(g_solid)) return f;
    if (!g_mist_ends || !intact(g_full)) g_full.clear();
    Mixed m;
    for (auto* list : {&g_solid, &g_over, &g_full})
        for (Again& a : *list)
            for (int way = 0; way < ways; way++) {
                a.moves[way] = mix(a, way ? -0.5f : 0.5f, m);
                (way ? f.back : f.ahead) |= a.moves[way];
            }
    const auto moving = [](const std::vector<Again>& list) { return std::any_of(list.begin(), list.end(), [](const Again& a) { return a.moves[0] || a.moves[1]; }); };
    if (!moving(g_solid) && !moving(g_full) && unseen(frame)) f = {};
    if (!g_over.empty() && !g_over[0].source.emitter && !g_over[0].moves[0] && !g_over[0].moves[1]) g_scrolling.erase(g_over[0].mesh);
    return f;
}

bool draw_solids(VkCommandBuffer cmd, float time) {
    const int way = time < 0;
    if (std::none_of(g_solid.begin(), g_solid.end(), [&](const Again& a) { return a.moves[way]; })) return false;
    read_all(g_solid);
    Image *depth = &depth_then(), *light = kept_in(g_l0, g_now.frame);
    for (int then = g_solid_drawn == g_now.frame; then < 2; then++) {
        Image& to = then ? g_solid_then : g_solid_now;
        if (!side(to, light->width, light->height, light->format)) return false;
        const PassFormats* open = nullptr;
        Mixed m;
        for (const Again& a : g_solid) {
            if (!a.moves[way] && (then || !a.moves[!way])) continue;
            if (!open || std::memcmp(open, &a.formats, sizeof a.formats)) {
                if (open) vkCmdEndRenderPass(cmd);
                const VkClearValue bare{{{6e4f, 6e4f, 6e4f, 6e4f}}};
                if (!begin(cmd, a.formats, to, depth, open ? nullptr : &bare, as_was(g_solid))) return false;
                open = &a.formats;
            }
            if (then) mix(a, time, m);
            again(cmd, a, then ? &m : nullptr);
        }
        vkCmdEndRenderPass(cmd);
        prepare(to, Use::SAMPLED);
        if (!then) g_solid_drawn = g_now.frame;
    }
    return true;
}

uint32_t colors_of(const PassFormats& f) {
    uint32_t used = 0;
    for (int i = 0; i < 8; i++) used |= (f.color[i] != 0) << i;
    return used;
}

bool any_over() { return !g_over.empty(); }

void draw_over(VkCommandBuffer cmd, Image& light, float time, const std::function<void(VkRenderPass, uint32_t, Image*)>& ground) {
    if (g_over.empty()) return;
    Image *depth = &depth_then(), *from = nullptr;
    if (deepened(g_over)) {
        if (!own_depth(*depth)) return;
        from = std::exchange(depth, &g_depth);
        prepare(*from, Use::SAMPLED);
    }
    const bool readDepth = std::any_of(g_over.begin(), g_over.end(), [&](const Again& a) { return reads(a, depth); });
    read_all(g_over, depth);
    size_t last = g_over.size() - 1;
    while (last && !std::memcmp(&g_over[last - 1].formats, &g_over[last].formats, sizeof g_over[last].formats)) last--;
    const VkClearValue bare{};
    bool first = true;
    const PassFormats* open = nullptr;
    Mixed m;
    for (const Again& a : g_over) {
        if (!open || std::memcmp(open, &a.formats, sizeof a.formats)) {
            if (open) vkCmdEndRenderPass(cmd);
            open = nullptr;
            const uint32_t how = as_was(g_over) | (from && first ? kClearDepth | kClearStencil : 0) | (from && &a >= &g_over[last] ? kUnstored << kPassDepth : 0);
            const VkRenderPass pass = begin(cmd, a.formats, light, depth, first ? &bare : nullptr, how, readDepth);
            if (!pass) return;
            if (first) ground(pass, 8 - (uint32_t)std::countl_zero((uint8_t)colors_of(a.formats)), from);
            first = false;
            open = &a.formats;
        }
        again(cmd, a, a.moves[time < 0] && mix(a, time, m) ? &m : nullptr);
    }
    if (open) vkCmdEndRenderPass(cmd);
}

Image& through_mist(VkCommandBuffer cmd, Image& light, float time) {
    const bool then = time != 0;
    Image *from = &light, *depth = &depth_then();
    if (g_full.empty()) return *from;
    if (!then && g_mist_drawn == g_now.frame) return *g_mist_now;
    const VkClearValue bare{};
    Mixed m;
    read_all(g_full, depth);
    for (size_t k = 0; k < g_full.size(); k++) {
        Again& a = g_full[k];
        const bool own = then && a.added && from != &light;
        Image& to = own ? light : g_mist[then][k & 1];
        if (!own && !a.added && !side(to, light.width, light.height, light.format)) return *from;
        if (a.added && !own && !rp::copy_into(to, light, VK_IMAGE_ASPECT_COLOR_BIT)) return *from;
        prepare_read(*from, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        if (!a.formats.depth && reads(a, depth)) prepare_read(*depth, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        const VkImageView view = make_view(*from, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
        on_complete([view] { vkDestroyImageView(R.device, view, nullptr); });
        a.stage[1].images[a.light].imageView = view;
        if (!begin(cmd, a.formats, to, a.formats.depth ? depth : nullptr, a.added ? nullptr : &bare, as_was(g_full), a.formats.depth && reads(a, depth))) return *from;
        again(cmd, a, then && a.moves[time < 0] && mix(a, time, m) ? &m : nullptr);
        vkCmdEndRenderPass(cmd);
        from = &to;
    }
    if (!then) g_mist_now = from, g_mist_drawn = g_now.frame;
    return *from;
}

void drop() {
    for (Shot& k : g_shots) {
        release(k.s);
        k = {};
    }
    for (KeptImage* k : {&g_l0, &g_l1, &g_d0}) forget(*k);
    for (Held& h : g_held) forget(h.kept);
    for (Image* img : {&g_depth, &g_solid_now, &g_solid_then}) {
        if (img->image) retire_image(*img);
        *img = Image{};
    }
    for (Image* img : {&g_mist[0][0], &g_mist[0][1], &g_mist[1][0], &g_mist[1][1]}) {
        if (img->image) retire_image(*img);
        *img = Image{};
    }
    for (Image& img : g_side) {
        if (img.image) retire_image(img);
        img = Image{};
    }
}

Pictures pictures() { return {kept_in(g_l0, g_now.frame), kept_in(g_l1, g_now.frame), &g_solid_now, &g_solid_then}; }
Curve curve() { return g_curve; }
}
