// SPDX-License-Identifier: MPL-2.0
// Part of vk_draw.cpp. The game draws whatever it has never drawn before with a pipeline that the driver must compile first, and the picture stands still
// meanwhile. The first real draw of a kind (one family of programs into one kind of target) gives the registers; the other programs of that kind which the
// game's models use (game_programs.h) are then compiled in the background, into the driver's cache only.
#pragma once
#include "../build_info.h"
#include "game_programs.h"
#include <numeric>

namespace gfx::first_visit {
namespace {
struct Sight {
    std::vector<uint32_t> regs;                          // kSavedRegs, one range after the other
    std::vector<uint8_t> fetch;
    PipelineState st;
    uint64_t vs = 0, ps = 0;
    uint32_t units = 0;                                  // the pixel program's textures
};
struct Job {
    std::shared_ptr<const Sight> sight;
    uint32_t program = 0;
    int layout = -1, state = -1;                         // -1: as in the draw seen
    bool alphaTest = false;                              // of the state too, not only which sides are drawn
    uint64_t id = 0;
};
struct Building {
    Shader *vs = nullptr, *ps = nullptr;
    LatteFetchShader* fs = nullptr;
    PipelineState st;
    uint64_t fsKey = 0, id = 0, content = 0, made = 0;   // made: its key in g_pipelines
    uint32_t strides[16] = {};
};
struct Known {
    game_programs::Found found;
    std::vector<uint64_t> hashes;                        // of found.stages, as program_hash
    std::unordered_map<uint64_t, std::vector<uint32_t>> pairs;
    std::vector<std::vector<uint32_t>> uses;             // by family
    std::vector<uint32_t> layouts;                       // the most common first, enough for most models
};
std::atomic<Known*> g_known{nullptr};
bool g_on = false;
std::vector<std::shared_ptr<const Sight>> g_sights;      // seen before the files were read
std::unordered_set<uint64_t> g_seen;
enum { kModels, kShadows, kRanks };                      // in this order: the likeliest first
std::deque<Job> g_jobs[kRanks];
std::vector<Building> g_building;
size_t g_made = 0, g_ready = 0;
uint64_t g_lastNew = 0;                                  // the picture in which the game last drew something new

uint64_t pair_key(uint64_t vs, uint64_t ps) { return vs * 0x9E3779B97F4A7C15ull ^ ps; }

void read_files(std::string file) {
    platform::LowPriority low;
    const std::string content = config::game_dir + "/content";
    uint64_t key = 1;
    for (const char* part : {"/shaders", "/arc", "/Graphics", "/shaders/basic.bfsha.lz"}) {
        struct stat st = {};
        stat((content + part).c_str(), &st);
        const uint64_t v[] = {(uint64_t)st.st_mtime, (uint64_t)st.st_size};
        key = hash_bytes(v, sizeof v, key);
    }
    auto k = std::make_unique<Known>();
    const double t0 = now_ms();
    const bool kept = game_programs::load(file, key, k->found);
    if (!kept) {
        if (!game_programs::read(content, k->found)) return;
        game_programs::save(file, key, k->found);
    }
    for (const auto& s : k->found.stages) k->hashes.push_back(hash_bytes(s.code.data(), s.code.size()));
    uint32_t families = 0;
    for (uint32_t i = 0; i < k->found.programs.size(); i++) {
        const auto& p = k->found.programs[i];
        k->pairs[pair_key(k->hashes[p.vs], k->hashes[p.ps])].push_back(i);
        families = std::max(families, p.family + 1);
    }
    k->uses.resize(families);
    for (uint32_t i = 0; i < k->found.uses.size(); i++)
        if (const uint32_t p = k->found.uses[i].program; p != ~0u) k->uses[k->found.programs[p].family].push_back(i);
    std::vector<uint32_t> models(k->found.layouts.size());
    for (const auto& u : k->found.uses) models[u.layout] += u.models;
    for (uint32_t i = 0; i < models.size(); i++) k->layouts.push_back(i);
    std::stable_sort(k->layouts.begin(), k->layouts.end(), [&](uint32_t a, uint32_t b) { return models[a] > models[b]; });
    constexpr double kMostModels = 0.9;                  // the rest is four fifths of the layouts, each for one or two models
    double left = kMostModels * std::accumulate(models.begin(), models.end(), 0.0);
    k->layouts.erase(std::find_if(k->layouts.begin(), k->layouts.end(), [&](uint32_t l) { return (left -= models[l]) < 0; }), k->layouts.end());
    LOG("[gfx] the game's programs: %zu pairs, %zu uses by its models (%s, %.1f s)", k->found.programs.size(), k->found.uses.size(),
        kept ? "kept" : "read from its files", (now_ms() - t0) / 1000);
    g_known.store(k.release(), std::memory_order_release);
}

uint32_t saved_reg(const Sight& s, uint32_t reg) {
    size_t at = 0;
    for (auto [first, end] : kSavedRegs) {
        if (reg >= first && reg < end) return s.regs[at + reg - first];
        at += end - first;
    }
    return 0;
}

void queue(const Known& k, const std::shared_ptr<const Sight>& s) {
    const auto pair = k.pairs.find(pair_key(s->vs, s->ps));
    if (pair == k.pairs.end()) return;
    const auto& f = k.found;
    const uint32_t family = f.programs[pair->second[0]].family;
    const uint32_t depth = saved_reg(*s, REGADDR::DB_DEPTH_CONTROL), colour = saved_reg(*s, REGADDR::CB_COLOR_CONTROL),
                   blend = saved_reg(*s, REGADDR::CB_BLEND0_CONTROL), alpha = saved_reg(*s, REGADDR::SX_ALPHA_TEST_CONTROL);
    PipelineState kind = s->st;
    if (!k.uses[family].empty()) kind.cull = kind.frontCCW = 0;  // (each material says which sides it draws)
    std::set<uint32_t> options;
    if (k.uses[family].empty())
        for (uint32_t p : pair->second) options.insert(f.programs[p].options);
    uint64_t seen = hash_bytes(&kind, sizeof kind, family ^ (sun_map_scale() != 1.0f ? 0x53554Eull : 0));
    for (uint32_t o : options) seen = hash_bytes(&o, sizeof o, seen);
    if (!g_seen.insert(seen).second) return;

    std::unordered_set<uint64_t> mine;
    auto add = [&](int rank, uint32_t program, int layout, int state, bool alphaTest) {
        const auto& p = f.programs[program];
        uint64_t id = hash_bytes(&k.hashes[p.vs], 8, seen ^ (fast_shaders() ? 0x46ull : 0));
        id = hash_bytes(&k.hashes[p.ps], 8, id);
        if (layout >= 0) {                               // also what the program does not read: it is part of the pipeline all the same
            const auto& l = f.layouts[layout];
            id = hash_bytes(l.fetch.data(), l.fetch.size(), id);
            id = hash_bytes(l.strides.data(), l.strides.size() * 2, id);
        }
        if (state >= 0) {
            const uint32_t v[] = {f.states[state].polygon, alphaTest ? f.states[state].alphaTest : 0, alphaTest};
            id = hash_bytes(v, sizeof v, id);
        }
        static const uint64_t version = hash_bytes(build::version(), strlen(build::version()));
        id = hash_bytes(&version, sizeof version, id);
        if (!mine.insert(id).second) return;
        if (pipeline_cached(id)) g_ready++;
        else g_jobs[rank].push_back({s, program, layout, state, alphaTest, id});
    };
    if (!k.uses[family].empty()) {
        // the materials' own state first; then the others too, as the game changes it in some passes and to fade a model
        auto same = [&](const game_programs::State& m) { return m.depth == depth && m.colour == colour && m.blend == blend; };
        const bool ownAlpha = std::any_of(k.uses[family].begin(), k.uses[family].end(), [&](uint32_t u) {
            const auto& m = f.states[f.uses[u].state];
            return same(m) && m.alphaTest == alpha;
        });
        for (bool own : {true, false})
            for (uint32_t u : k.uses[family])
                if (const auto& use = f.uses[u]; same(f.states[use.state]) == own)
                    add(own ? kModels : kShadows, use.program, (int)use.layout, (int)use.state, own && ownAlpha);
    } else if (std::any_of(f.programs.begin(), f.programs.end(), [&](const auto& p) { return p.family == family && p.bones; })) {
        // shadows: models of every kind with the same few programs
        for (uint32_t i = 0; i < f.programs.size(); i++)
            if (const auto& p = f.programs[i]; p.family == family && options.count(p.options))
                for (uint32_t l : k.layouts)
                    if (f.layouts[l].bones == p.bones) add(kShadows, i, (int)l, -1, false);
    }
}

bool translate(const Known& k, const Job& job, Building& b) {
    static std::vector<uint32_t> regs(0x10000);
    const auto& f = k.found;
    const auto& p = f.programs[job.program];
    const Sight& s = *job.sight;
    size_t at = 0;
    for (auto [first, end] : kSavedRegs) {
        std::copy(s.regs.begin() + at, s.regs.begin() + at + (end - first), regs.begin() + first);
        at += end - first;
    }
    uint32_t* const units = &regs[REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS];
    constexpr uint32_t kMaterialUnits = 8;
    for (uint32_t t = 0; t < kMaterialUnits; t++)
        if (!(s.units >> t & 1))
            for (uint32_t from = 0; from < kMaterialUnits; from++)
                if ((s.units >> from & 1) && LatteDecompiler_isFixedPointTexture(&units[from * 7])) {
                    std::copy(&units[from * 7], &units[from * 7 + 7], &units[t * 7]);
                    break;
                }
    for (const auto* stage : {&f.stages[p.vs], &f.stages[p.ps]})
        for (auto [r, v] : stage->regs) {
            if (r == mmSQ_VTX_SEMANTIC_CLEAR)
                for (int i = 0; i < 32; i++)
                    if (v >> i & 1) regs[mmSQ_VTX_SEMANTIC_0 + i] = 0xFF;
            regs[r] = v;
        }
    b.st = s.st;
    if (job.state >= 0) {
        const auto& m = f.states[job.state];
        regs[REGADDR::PA_SU_SC_MODE_CNTL] = m.polygon;
        if (job.alphaTest) regs[REGADDR::SX_ALPHA_TEST_CONTROL] = m.alphaTest;
        b.st.cull = m.polygon & 3;
        b.st.frontCCW = !(m.polygon >> 2 & 1);
    }
    std::vector<uint8_t> fetch;
    if (job.layout >= 0) {
        const auto& l = f.layouts[job.layout];
        fetch = l.fetch;
        for (size_t i = 0; i < l.strides.size(); i++) {
            uint32_t& w = regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + i * 7 + 2];
            w = (w & ~(0xFFFFu << 11)) | (uint32_t)l.strides[i] << 11;
        }
        regs[mmSQ_PGM_START_FS + 1] = (uint32_t)fetch.size() >> 3;
    } else {
        fetch = s.fetch;
        if (fetch.empty()) return false;
    }
    const auto &vs = f.stages[p.vs].code, &ps = f.stages[p.ps].code;
    regs[mmSQ_PGM_START_VS + 1] = (uint32_t)vs.size() >> 3;
    regs[mmSQ_PGM_START_PS + 1] = (uint32_t)ps.size() >> 3;
    const size_t deferred = g_deferred_modules.size();
    g_first_visits = g_cache_replaying = g_defer_compiles = true;
    const ReplaySetup v = replay_setup(regs.data(), true, vs.data(), (uint32_t)vs.size(), fetch.data(), (uint32_t)fetch.size(), false, 0);
    if (v.ok) b.vs = get_shader_uncached(regs.data(), true, v.fs, v.fsKey);
    if (b.vs && shader_state(b.vs) != CS_FAILED && b.vs->mod) {
        replay_setup(regs.data(), false, ps.data(), (uint32_t)ps.size(), nullptr, 0, false, 0);
        b.ps = get_shader_uncached(regs.data(), false, nullptr, 0, ps_link(regs.data(), b.vs));
    }
    g_first_visits = g_cache_replaying = g_defer_compiles = false;
    g_deferred_modules.resize(deferred);                 // started here, when their turn comes
    if (!b.ps || shader_state(b.ps) == CS_FAILED || !b.ps->mod) return false;
    b.fs = v.fs, b.fsKey = v.fsKey, b.id = job.id;
    for (int i = 0; i < 16; i++) b.strides[i] = regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + i * 7 + 2];
    PipelineDesc d;
    add_vertex_input(d, regs.data(), b.vs, b.fs);
    const uint64_t modules[] = {b.vs->mod->hash, pixel_module(b.ps, b.st)->hash};
    b.content = hash_bytes(modules, sizeof modules, hash_bytes(&b.st, sizeof b.st));
    b.content = hash_bytes(d.attribs.data(), d.attribs.size() * sizeof d.attribs[0], b.content);
    b.content = hash_bytes(d.bindings.data(), d.bindings.size() * sizeof d.bindings[0], b.content);
    return true;
}

bool needs_pixels(const Building& b) {
    const auto& c = b.st.pass.color;
    return std::any_of(c, c + 8, [](uint32_t f) { return f != 0; }) || !b.st.pass.depth || b.ps->discards || b.ps->writesDepth;
}

// one that is being built: true when nothing is left to do for it
bool go_on(Building& b, std::vector<uint32_t>& regs) {
    if (b.made) {
        const auto it = g_pipelines.find(b.made);
        if (it == g_pipelines.end()) return true;
        const int state = it->second->status.load(std::memory_order_acquire);
        if (state == CS_PENDING) return false;
        if (state == CS_READY) note_cached_pipeline(b.id), note_cached_pipeline(b.content), g_made++;
        if (it->second->unrecorded) {                    // not drawn meanwhile: the driver's cache has it
            drop_pipeline(it->second);
            g_pipelines.erase(it);
            g_pipe_hot.clear();
        }
        return true;
    }
    Module* parts[] = {b.vs->mod, needs_pixels(b) ? pixel_module(b.ps, b.st) : nullptr};
    bool ready = true;
    g_first_visits = g_cache_replaying = true;
    for (Module* m : parts) {
        if (!m) continue;
        start_module(m);
        ready = ready && m->state.load(std::memory_order_acquire) != CS_PENDING;
    }
    if (ready) {
        g_building_ahead = true;
        g_made_pipeline = 0;
        for (int i = 0; i < 16; i++) regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + i * 7 + 2] = b.strides[i];
        get_pipeline(regs.data(), b.vs, b.ps, b.fs, b.fsKey, b.st);
        g_building_ahead = false;
        b.made = g_made_pipeline;
    }
    g_first_visits = g_cache_replaying = false;
    return ready && !b.made;
}
}  // namespace

static void start(const std::string& dir) {
    if (g_on || config::game_dir.empty()) return;
    g_on = true;
    std::thread(read_files, dir + "/programs.bin").detach();
}

// the first draw of the game with a pipeline; made for it, or known from an earlier session (whose work goes on)
static void seen(const uint32_t* regs, const Shader* ps, const PipelineState& st, bool made) {
    if (!g_on || hud_cov_slot(st) || !ps->dec) return;
    if (made) g_lastNew = R.frame;
    constexpr size_t kMostWaiting = 160;
    const Known* k = g_known.load(std::memory_order_acquire);
    if (!k && g_sights.size() >= kMostWaiting) return;
    auto hash = [&](uint32_t start) { return program_hash(regs[start] << 8, regs[start + 1] << 3); };
    auto s = std::make_shared<Sight>();
    s->vs = hash(mmSQ_PGM_START_VS), s->ps = hash(mmSQ_PGM_START_PS), s->st = st;
    if (k && !k->pairs.count(pair_key(s->vs, s->ps))) return;
    for (auto [first, end] : kSavedRegs) s->regs.insert(s->regs.end(), regs + first, regs + end);
    const uint32_t from = regs[mmSQ_PGM_START_FS] << 8, size = fetch_shader_size(regs);
    if (from && size <= 0x1000) s->fetch.assign(mem::ptr(from), mem::ptr(from) + size);
    for (uint32_t i = 0; i < ps->dec->textureUnitListCount; i++) s->units |= 1u << ps->dec->textureUnitList[i];
    if (k) queue(*k, s);
    else g_sights.push_back(std::move(s));
}

// once per picture, when the pipelines this device knew already are made
static void step(int maxInFlight) {
    static size_t cleaned = 0;                           // of g_made
    const Known* k = g_known.load(std::memory_order_acquire);
    if (!k) return;
    for (auto& s : std::exchange(g_sights, {})) queue(*k, s);
    auto next = [] { return std::find_if(std::begin(g_jobs), std::end(g_jobs), [](auto& q) { return !q.empty(); }); };
    if (next() == std::end(g_jobs) && g_building.empty()) return;
    static std::vector<uint32_t> regs(0x10000);
    if (g_compiles_in_flight < maxInFlight)
        std::erase_if(g_building, [&](Building& b) { return g_compiles_in_flight < maxInFlight && go_on(b, regs); });
    constexpr uint64_t kQuiet = 60;                      // a new place needs the processor and the driver for its own effects
    const bool quiet = R.frame >= g_lastNew + kQuiet;
    constexpr size_t kAtOnce = 8;
    constexpr double kMostMs = 1.0;
    for (const double t0 = now_ms(); quiet && next() != std::end(g_jobs) && g_building.size() < kAtOnce && now_ms() - t0 < kMostMs;) {
        const Job job = std::move(next()->front());
        next()->pop_front();
        Building b;
        if (translate(*k, job, b) && !pipeline_cached(b.content)) g_building.push_back(b);
        else note_cached_pipeline(job.id), g_ready++;
    }
    if (next() == std::end(g_jobs) && g_building.empty()) {
        LOG("[gfx] effects made ahead by frame %llu: %zu, %zu ready before", (unsigned long long)R.frame, g_made, g_ready);
        request_cache_saves();
        if (g_made != std::exchange(cleaned, g_made))    // the shader compiler's freed memory, about 100 MB
            std::thread([] { platform::LowPriority low; platform::trim_heap(); }).detach();
    }
}
}  // namespace gfx::first_visit
