// SPDX-License-Identifier: MPL-2.0
// Part of vk_draw.cpp. The game draws whatever it has never drawn before with a pipeline that the driver must compile first, and the picture stands still
// meanwhile. The first real draw of a kind (one family of programs into one kind of target) gives the registers. The other programs of that kind which the
// models of the room just opened use (game_programs.h), and then those of the rest of its level, are compiled in the background, into a cache of the driver
// only. Only where new pipelines take long (vk_slow_pipelines.h). PAINTSPLASH_PREPARE_EFFECTS=0: off.
#pragma once
#include "../build_info.h"
#include "game_programs.h"

namespace gfx::first_visit {
namespace {
struct Sight {
    std::vector<std::pair<uint32_t, uint32_t>> regs;     // of kSavedRegs, those that are not 0
    PipelineState st;
    uint64_t vs = 0, ps = 0;
    uint32_t units = 0;                                  // the pixel program's textures
    uint32_t family = 0;
    uint64_t kind = 0;
};
struct Job {
    std::shared_ptr<const Sight> sight;
    uint32_t program = 0;
    uint32_t layout = 0, state = 0;
    uint64_t id = 0;
};
struct Building {
    Shader *vs = nullptr, *ps = nullptr;
    LatteFetchShader* fs = nullptr;
    PipelineState st;
    int rank = 0;
    uint64_t fsKey = 0, id = 0, content = 0, made = 0;   // made: its key in g_pipelines
    uint32_t strides[16] = {};
};
struct Known {
    game_programs::Found found;
    std::vector<uint64_t> hashes;                        // of found.stages, as program_hash
    std::unordered_map<uint64_t, std::vector<uint32_t>> pairs;
    std::vector<std::vector<uint32_t>> uses;             // by family
    std::unordered_map<std::string, uint32_t> places;    // by file
};
std::atomic<Known*> g_known{nullptr};
std::atomic<bool> g_on{false}, g_off{false};
std::vector<std::shared_ptr<Sight>> g_sights;            // seen before the files were read
std::vector<std::shared_ptr<const Sight>> g_kinds;
std::unordered_set<uint64_t> g_seen, g_queued;
enum { kRoom, kAnywhere, kLevel, kRanks };                // in this order
const char* const kRankNames[kRanks] = {"the room", "everywhere", "the rest of the level"};
std::deque<Job> g_jobs[kRanks];
std::deque<std::pair<size_t, int>> g_todo;               // kinds whose jobs for a rank are not in g_jobs yet
std::vector<uint32_t> g_asked[kRanks];                   // uses
std::mutex g_opened_m;
std::vector<std::string> g_opened;                       // files the game opened since the last look
std::vector<Building> g_building;
size_t g_made = 0, g_ready = 0;
std::unordered_map<uint64_t, int> g_waiting;             // made in this session and not drawn yet: the rank
size_t g_madeOf[kRanks], g_drawnOf[kRanks], g_drawnOlder;
std::atomic<bool> g_resting{true};                       // between two portions
std::atomic<size_t> g_bytes{0};                          // of the driver's cache

// what a portion needed goes back to the system before the next one starts
void rest() {
    g_resting = true;
    std::thread([] {
        platform::LowPriority low;
        g_bytes = prepared_pipeline_bytes();
        platform::trim_heap();
        g_resting = false;
    }).detach();
}
uint64_t g_lastNew = 0;                                  // the picture in which the game last drew something new
uint64_t g_opening = 0;                                  // ... in which it opened a room
std::string g_file;                                      // what read_files keeps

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
    for (uint32_t i = 0; i < k->found.places.size(); i++) k->places[k->found.places[i].file] = i;
    LOG("[gfx] the game's programs: %zu pairs, %zu uses by its models (%s, %.1f MB read, %.1f s)", k->found.programs.size(), k->found.uses.size(),
        kept ? "kept" : "from its files", k->found.bytesRead / 1048576.0, (now_ms() - t0) / 1000);
    g_known.store(k.release(), std::memory_order_release);
}

// what waits is for the place the game is in, and for the programs of the settings of now
void ask_again() {
    for (auto& q : g_jobs) q.clear();
    std::erase_if(g_building, [](const Building& b) { return !b.made; });
    g_queued.clear();
    g_todo.clear();
    for (int rank = 0; rank < kRanks; rank++)
        for (size_t i = 0; i < g_kinds.size(); i++) g_todo.push_back({i, rank});
}

// "arc/Fld_R1_RollGround_map.lzarc": the room RollGround of the level R1. Its first file names the room; the others follow within a second, the battles later
void look_at_opened(const Known& k) {
    static std::string level, room;
    static std::set<uint32_t> all;                       // places of no level
    std::vector<std::string> opened;
    {
        std::lock_guard lk(g_opened_m);
        opened.swap(g_opened);
    }
    bool moved = false, changed = false;
    for (const std::string& file : opened) {
        constexpr std::string_view kField = "arc/Fld_";
        if (file.starts_with(kField)) {
            const size_t a = file.find_first_of("_.", kField.size()), b = a == std::string::npos || file[a] == '.' ? a : file.find_first_of("_.", a + 1);
            const std::string l = file.substr(0, a), r = b == a ? std::string() : file.substr(0, b);
            if (l != level) level = l, room = r, moved = true;
            else if (!r.empty() && r != room) room = r, moved = true;
        } else if (const auto it = k.places.find(file); it != k.places.end()) {
            changed |= all.insert(it->second).second;
        }
    }
    if (!moved && !changed) return;
    if (moved) g_opening = R.frame;
    std::set<uint32_t> before;
    auto ask = [&](int rank, auto&& wanted) {
        g_asked[rank].clear();
        for (uint32_t i = 0; i < k.found.places.size(); i++)
            if (wanted(i))
                for (uint32_t u : k.found.places[i].uses)
                    if (before.insert(u).second) g_asked[rank].push_back(u);
    };
    auto of = [&](uint32_t i, const std::string& name, const char* then) {
        const std::string& file = k.found.places[i].file;
        return !name.empty() && file.size() > name.size() && file.starts_with(name) && strchr(then, file[name.size()]);
    };
    ask(kRoom, [&](uint32_t i) { return of(i, room, "_.") || of(i, level, "."); });
    ask(kAnywhere, [&](uint32_t i) { return all.count(i) != 0; });
    ask(kLevel, [&](uint32_t i) { return of(i, level, "_"); });
    ask_again();
}

void add_kind(const Known& k, const std::shared_ptr<Sight>& s) {
    const auto pair = k.pairs.find(pair_key(s->vs, s->ps));
    if (pair == k.pairs.end()) return;
    const auto& programs = k.found.programs;
    s->family = programs[pair->second[0]].family;
    PipelineState kind = s->st;
    if (k.uses[s->family].empty()) return;               // (shadows too: about one in 90 of those made was drawn, and the driver makes them quickly)
    kind.cull = kind.frontCCW = 0;                       // each material says which sides it draws
    s->kind = hash_bytes(&kind, sizeof kind, s->family);
    if (!g_seen.insert(s->kind).second) return;
    g_kinds.push_back(s);
    for (int rank = 0; rank < kRanks; rank++) g_todo.push_back({g_kinds.size() - 1, rank});
}

// The game takes a material's depth and stencil tests as they are, and its blending as on or off: a draw of another kind never uses it
bool fits(const Sight& s, const game_programs::State& m) {
    constexpr uint32_t kTests = 0x776;                   // DB_DEPTH_CONTROL: Z_ENABLE, Z_WRITE_ENABLE, ZFUNC, STENCILFUNC
    constexpr uint32_t kBlends = 0xFF00;                 // CB_COLOR_CONTROL: TARGET_BLEND_ENABLE
    return !((s.st.depthControl ^ m.depth) & kTests) && !(s.st.colorControl & kBlends) == !(m.colour & kBlends);
}

void queue(const Known& k, const std::shared_ptr<const Sight>& s, int rank) {
    const auto& f = k.found;
    for (uint32_t u : g_asked[rank]) {
        const auto& use = f.uses[u];
        if (use.program == ~0u || f.programs[use.program].family != s->family || !fits(*s, f.states[use.state])) continue;
        const auto& p = f.programs[use.program];
        const auto& l = f.layouts[use.layout];           // also what the program does not read: it is part of the pipeline all the same
        const uint64_t setting = (sun_map_scale() != 1.0f ? 0x53554Eull : 0) ^ (fast_shaders() ? 0x46ull : 0);
        static const uint64_t version = hash_bytes(build::version(), strlen(build::version()));
        const uint64_t parts[] = {k.hashes[p.vs], k.hashes[p.ps], f.states[use.state].polygon, setting, version};
        uint64_t id = hash_bytes(parts, sizeof parts, s->kind);
        id = hash_bytes(l.fetch.data(), l.fetch.size(), id);
        id = hash_bytes(l.strides.data(), l.strides.size() * 2, id);
        if (!g_queued.insert(id).second) continue;
        if (pipeline_cached(id)) g_ready++;
        else g_jobs[rank].push_back({s, use.program, use.layout, use.state, id});
    }
}

bool translate(const Known& k, const Job& job, Building& b) {
    const compile_journal::Guessed guessed(true);
    static std::vector<uint32_t> regs(0x10000);
    const auto& f = k.found;
    const auto& p = f.programs[job.program];
    const Sight& s = *job.sight;
    for (auto [first, end] : kSavedRegs) std::fill(regs.begin() + first, regs.begin() + end, 0);
    for (auto [reg, value] : s.regs) regs[reg] = value;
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
    const uint32_t polygon = f.states[job.state].polygon;
    regs[REGADDR::PA_SU_SC_MODE_CNTL] = polygon;
    b.st.cull = polygon & 3;
    b.st.frontCCW = !(polygon >> 2 & 1);
    const auto& l = f.layouts[job.layout];
    for (size_t i = 0; i < l.strides.size(); i++) {
        uint32_t& w = regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + i * 7 + 2];
        w = (w & ~(0xFFFFu << 11)) | (uint32_t)l.strides[i] << 11;
    }
    regs[mmSQ_PGM_START_FS + 1] = (uint32_t)l.fetch.size() >> 3;
    const auto &vs = f.stages[p.vs].code, &ps = f.stages[p.ps].code;
    regs[mmSQ_PGM_START_VS + 1] = (uint32_t)vs.size() >> 3;
    regs[mmSQ_PGM_START_PS + 1] = (uint32_t)ps.size() >> 3;
    const size_t deferred = g_deferred_modules.size();
    g_first_visits = g_cache_replaying = g_defer_compiles = true;
    const ReplaySetup v = replay_setup(regs.data(), true, vs.data(), (uint32_t)vs.size(), l.fetch.data(), (uint32_t)l.fetch.size(), false, 0);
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
bool go_on(Building& b, std::vector<uint32_t>& regs, bool start) {
    if (b.made) {
        const auto it = g_pipelines.find(b.made);
        if (it == g_pipelines.end()) return true;
        const int state = it->second->status.load(std::memory_order_acquire);
        if (state == CS_PENDING) return false;
        if (state == CS_READY) note_cached_pipeline(b.id, true), note_cached_pipeline(b.content, true), g_made++, g_madeOf[b.rank]++;
        if (it->second->unrecorded) {                    // not drawn meanwhile: the driver's cache has it
            if (state == CS_READY) g_waiting[it->second->lasting] = b.rank;
            drop_pipeline(it->second);
            g_pipelines.erase(it);
            g_pipe_hot.clear();
        }
        return true;
    }
    if (!start) return false;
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
        if (!b.made) note_cached_pipeline(b.id, true), g_ready++;  // the game has drawn it already
    }
    g_first_visits = g_cache_replaying = false;
    return ready && !b.made;
}
}  // namespace

static void start(const std::string& dir) {
    if (g_on || config::game_dir.empty()) return;
    if (const char* e = getenv("PAINTSPLASH_PREPARE_EFFECTS"); e && !strcmp(e, "0")) {
        g_off = true;
        return;
    }
    if (compile_journal::guessed_crashed()) {
        LOG("[gfx] effects are not made ahead: the graphics driver crashed doing that");
        g_off = true;
        return;
    }
    g_file = dir + "/programs.bin";
    g_on = true;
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
    for (auto [first, end] : kSavedRegs)
        for (uint32_t reg = first; reg < end; reg++)
            if (regs[reg]) s->regs.push_back({reg, regs[reg]});
    for (uint32_t i = 0; i < ps->dec->textureUnitListCount; i++) s->units |= 1u << ps->dec->textureUnitList[i];
    if (k) add_kind(*k, s);
    else g_sights.push_back(std::move(s));
}

// a pipeline of the prepared ones has its first draw
static void drawn(uint64_t lasting) {
    if (const auto it = g_waiting.find(lasting); it != g_waiting.end()) {
        g_drawnOf[it->second]++;
        g_waiting.erase(it);
    } else {
        g_drawnOlder++;
    }
}
static void report() {
    if (!g_known) return;
    std::string line;
    size_t waiting = 0;
    for (int i = 0; i < kRanks; i++) {
        char part[96];
        snprintf(part, sizeof part, "%s: %zu, drawn since %zu; ", kRankNames[i], g_madeOf[i], g_drawnOf[i]);
        line += part;
        waiting += g_jobs[i].size();
    }
    LOG("[gfx] effects made ahead for %sof earlier sessions drawn %zu; %zu kinds, %zu waiting, %.1f MB", line.c_str(), g_drawnOlder, g_kinds.size(), waiting, g_bytes / 1048576.0);
}

// once per picture, when the pipelines this device knew already are made
static void step(int maxInFlight) {
    static size_t rested = 0;                            // of g_made
    static bool reading = false;
    if (!g_on || !g_slow_pipelines.on()) return;
    if (!std::exchange(reading, true)) {
        rest();
        std::thread(read_files, g_file).detach();
    }
    const Known* k = g_known.load(std::memory_order_acquire);
    if (!k || g_resting) return;
    static std::pair setting(sun_map_scale(), fast_shaders());
    if (const std::pair now(sun_map_scale(), fast_shaders()); now != std::exchange(setting, now)) ask_again();
    for (auto& s : std::exchange(g_sights, {})) add_kind(*k, s);
    look_at_opened(*k);
    auto next = [] { return std::find_if(std::begin(g_jobs), std::end(g_jobs), [](auto& q) { return !q.empty(); }); };
    if (g_todo.empty() && next() == std::end(g_jobs) && g_building.empty()) return;
    static std::vector<uint32_t> regs(0x10000);
    constexpr uint64_t kQuiet = 60;                      // a new place needs the processor and the driver for its own effects
    constexpr uint64_t kDark = 20;                       // the screen is dark for about half a second while a room loads
    const bool dark = g_opening && R.frame < g_opening + kDark;
    const bool quiet = dark || R.frame >= g_lastNew + kQuiet;
    if (!dark) maxInFlight = std::min(maxInFlight, 2);
    const double t0 = now_ms(), most = dark ? 6.0 : 1.0;
    auto time_left = [&] { return now_ms() - t0 < most; };
    while (!g_todo.empty() && time_left()) {
        queue(*k, g_kinds[g_todo.front().first], g_todo.front().second);
        g_todo.pop_front();
    }
    if (g_compiles_in_flight < maxInFlight)
        std::erase_if(g_building, [&](Building& b) { return g_compiles_in_flight < maxInFlight && time_left() && go_on(b, regs, quiet); });
    const int portion = low_memory() ? 16 : 64;
    const bool enough = g_made - rested >= (size_t)portion;
    constexpr int kLow = 128;                            // MB: below, the app calls memory low (checkMemory in MainActivity.java)
    auto memory_for_one = [&] {
        const int room = memory_room();
        return room < 0 || room >= kLow + 2 * portion;
    };
    if (g_bytes >= most_prepared_bytes()) {
        for (auto& q : g_jobs) q.clear();                // full until the next start (load_pipeline_cache)
    } else if (quiet && !enough && next() != std::end(g_jobs) && memory_for_one()) {
        constexpr size_t kAtOnce = 8;
        while (next() != std::end(g_jobs) && g_building.size() < kAtOnce && time_left()) {
            const auto queue = next();
            const Job job = std::move(queue->front());
            queue->pop_front();
            Building b;
            b.rank = int(queue - std::begin(g_jobs));
            if (translate(*k, job, b) && !pipeline_cached(b.content)) g_building.push_back(b);
            else note_cached_pipeline(job.id, true), g_ready++;
        }
    }
    if (!g_building.empty()) return;
    const bool all = g_todo.empty() && next() == std::end(g_jobs);
    if ((all || enough) && g_made != std::exchange(rested, g_made)) rest();
}
}  // namespace gfx::first_visit

void gfx::file_opened(const std::string& path) {
    using namespace first_visit;
    constexpr std::string_view kContent = "/content/";
    const size_t at = path.find(kContent);
    if (g_off || at == std::string::npos || !(path.ends_with(".lzarc") || path.ends_with(".lz"))) return;
    std::lock_guard lk(g_opened_m);
    constexpr size_t kMostOpened = 4000;                 // (nobody looks at them without the cache of programs)
    if (g_opened.size() < kMostOpened) g_opened.push_back(path.substr(at + kContent.size()));
}
