#include "savestate.h"
#include "full_state_stream.h"
#include "state_save_mark.h"

#ifdef __APPLE__
#include <mach-o/ldsyms.h>
#include <mach-o/loader.h>
#elif !defined(_WIN32)
#include <elf.h>
#include <dlfcn.h>
#include <link.h>
#endif
#include <fcntl.h>
#ifndef _WIN32
#include <sys/mman.h>
#endif
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <cstddef>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "audio_out.h"
#include "fast_scene.h"
#include "kept_saves.h"
#include "packs.h"
#include "platform.h"
#include "runtime.h"

#include "hle/os_time.h"
#include "gx2/gx2_cmd.h"
#include "mem_writes.h"
#include "state_id.h"
#include "release.h"
#include "no_destroy.h"

// module sections
bool threads_ss_save(ss::Writer& w, std::string& why);
bool threads_ss_validate(ss::Reader r, std::string& why);
bool threads_ss_check(ss::Reader r, std::string& why);
bool threads_ss_rebuild_needed();
void threads_ss_retire();
void threads_ss_load(ss::Reader& r);
void threads_ss_rebuild();
void threads_ss_targets(ss::Reader r);
void mem_ss_save(ss::Writer& w);
bool mem_ss_validate(ss::Reader r, std::string& why);
bool mem_ss_check(ss::Reader r, std::string& why);
void fs_ss_save(ss::Writer& w);
void fs_ss_load(ss::Reader& r);
bool fs_save_write_holds(std::chrono::steady_clock::time_point now);
void ax_ss_save(ss::Writer& w);
bool ax_ss_check(ss::Reader r, std::string& why);
bool ax_running();
void ax_ss_load(ss::Reader& r);
void gx2_ss_drain();
void gx2_ss_save(ss::Writer& w);
bool gx2_ss_validate(ss::Reader r, std::string& why);
bool gx2_ss_check(ss::Reader r, std::string& why);
void gx2_ss_load(ss::Reader& r);
void gx2_ss_save_surfaces(ss::Writer& w);
void gx2_ss_load_surfaces(ss::FileReader& r);
void boss_ss_save(ss::Writer& w);
void boss_ss_load(ss::Reader& r);
void axfx_ss_save(ss::Writer& w);
void axfx_ss_load(ss::Reader r);
void h264_ss_save(ss::Writer& w);
void h264_ss_load(ss::Reader r);
void mic_ss_save(ss::Writer& w);
void mic_ss_load(ss::Reader r);
namespace gfx {
bool picture_wanted();
uint64_t frame_count();
void cache_progress(uint64_t out[4]);
void request_tv_dump(const std::string& path, int frames_ahead);
void request_tv_picture(std::function<void(std::vector<uint8_t>)> take);
int pictures_pending();
}
namespace dispatch { std::vector<std::pair<uint32_t, std::string>> host_functions(); }
PpcFunc dynload_resolve(const std::string& key);
void dynload_place(uint32_t addr, const std::string& key);

namespace ss {
namespace {

constexpr uint32_t kChunk = 0x10000;

enum : uint32_t {
    kSecThreads = 'THRD',
    kSecHeaps = 'HEAP',
    kSecFiles = 'FILE',
    kSecAudio = 'AX  ',
    kSecGx2 = 'GX2 ',
    kSecAllocs = 'RALC',
    kSecDispatch = 'DSPT',
    kSecMemory = 'MEM ',
    kSecOsTime = 'OSTB',  // the calendar clock's bias (hle/os_time.h); absent in older states
    kSecBoss = 'BOSS',
    kSecAxfx = 'AXFX',
    kSecMovie = 'H264',
    kSecMic = 'MIC ',
    kSecPacks = 'PACK',
    kSecSurfaces = 'SURF',
    kSecSaveOf = 'SAOF',  // the save the game that ran belongs to: not the one on the disk after a state of another game
};

struct Region { uint32_t base, size; };

std::vector<Region> regions() {
    uint32_t top = (mem::runtime_top() + kChunk - 1) & ~(kChunk - 1);
    std::vector<Region> r = {{mem::kMem2Start, mem::kMem2End - mem::kMem2Start},
                             {mem::kRuntimeStart, top - mem::kRuntimeStart},
                             {mem::kFixedStart, mem::kFixedSize},
                             {mem::kFgBucket, mem::kFgBucketSize},
                             {mem::kMem1, mem::kMem1Size}};
    // the code caves hold the patches' variables (packs.h)
    uint32_t cave = (packs::cave_end() + kChunk - 1) & ~(kChunk - 1);
    if (cave > packs::kCodeCave) r.push_back({packs::kCodeCave, cave - packs::kCodeCave});
    return r;
}

struct ChunkRef {
    uint64_t at = 0;
};

class LoadResult {
    struct State {
        std::mutex mutex;
        std::function<void(bool, const std::string&)> callback;
        bool completed = false;
        explicit State(std::function<void(bool, const std::string&)> cb) : callback(std::move(cb)) {}
    };
    std::shared_ptr<State> state_;

public:
    LoadResult() = default;
    explicit LoadResult(std::function<void(bool, const std::string&)> cb) {
        if (cb) state_ = std::make_shared<State>(std::move(cb));
    }
    bool complete(bool ok, const std::string& why) const noexcept {
        if (!state_) return false;
        std::function<void(bool, const std::string&)> cb;
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            if (state_->completed) return false;
            state_->completed = true;
            cb = std::move(state_->callback);
        }
        try {
            if (cb) cb(ok, why);
        } catch (...) {
        }
        return true;
    }
};

bool check_file_section(Reader r, std::string& why) {
    auto fail = [&] {
        why = "corrupt file section";
        return false;
    };
    const uint32_t next = r.u32();
    if (!r.ok || !next) return fail();
    std::unordered_set<uint32_t> handles;
    auto handle = [&] {
        const uint32_t h = r.u32();
        return r.ok && h && h < next && handles.insert(h).second;
    };
    auto str = [&](uint32_t limit, bool required = false) {
        const uint32_t n = r.u32();
        if (!r.ok || (required && !n) || n > limit || size_t(r.e - r.p) < n || memchr(r.p, 0, n)) return false;
        return r.bytes(nullptr, n);
    };

    uint32_t count = r.u32();
    if (!r.ok || count > 65536 || uint64_t(count) * 21 > uint64_t(r.e - r.p)) return fail();
    for (uint32_t i = 0; i < count; ++i) {
        if (!handle() || !str(1u << 20) || !str(16, true) ||
            r.u64() > uint64_t(std::numeric_limits<int64_t>::max()) || !r.ok)
            return fail();
    }

    count = r.u32();
    if (!r.ok || count > 65536 || uint64_t(count) * 12 > uint64_t(r.e - r.p)) return fail();
    for (uint32_t i = 0; i < count; ++i) {
        if (!handle() || !str(1u << 20) || r.u32() > 1000000 || !r.ok) return fail();
    }

    count = r.u32();
    if (!r.ok || count > 65536 || uint64_t(count) * 12 > uint64_t(r.e - r.p)) return fail();
    std::unordered_set<uint32_t> clients;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t cl = r.u32();
        if (!r.ok || !cl || !clients.insert(cl).second || r.u32() > 1 || !str(1u << 20) || !r.ok) return fail();
    }

    if (r.ok && !r.at_end() && r.u32() > 1) return fail();
    return r.ok && r.at_end() ? true : fail();
}

struct Snapshot {
    LoadResult load_result;
    FullStateHeader h{};
    std::unique_ptr<FullStateFile> file;
    std::map<uint32_t, std::vector<uint8_t>> sections;
    uint64_t surfaces = 0, surfaces_end = 0;
    std::unordered_map<uint32_t, ChunkRef> chunks;
    std::vector<Region> regs;
    int slot = 0;
    bool keep = false;  // the moment before is still to be saved
    std::chrono::steady_clock::time_point audio_wait{};

    Snapshot() = default;
    Snapshot(const Snapshot&) = delete;
    Snapshot& operator=(const Snapshot&) = delete;

    std::string pack_key() const {
        const Reader r = section(kSecPacks);
        return std::string((const char*)r.p, size_t(r.e - r.p));
    }
    Reader section(uint32_t tag) const {
        auto it = sections.find(tag);
        if (it == sections.end()) return Reader(nullptr, 0);
        return Reader(it->second.data(), it->second.size());
    }
};

NoDestroy<std::mutex> g_mu_store;
std::mutex& g_mu = g_mu_store.value;
std::mutex g_io;  // one slot file operation at a time
LastResult g_result;
std::atomic<int> g_save_req{0};
int g_done_slot = 0;
std::function<void(bool, const std::string&)> g_done;
std::shared_ptr<Snapshot> g_load_ready;   // checked, waiting for the frame boundary
std::atomic<bool> g_loading{false};       // a slot file is being read
NoDestroy<std::condition_variable> g_hold_cv_store;
std::condition_variable& g_hold_cv = g_hold_cv_store.value;
std::atomic<int> g_hold{0};               // start_hold_state()
std::atomic<int> g_pause{0};
std::atomic<bool> g_left{false};
std::atomic<bool> g_paused{false};
std::atomic<int> g_writes{0};             // saves still being compressed / written (writes_pending)
std::atomic<int> g_leaving{0};
std::atomic<Result> g_leave_outcome{Result::None};
constexpr const char *kNoMemory = "too little free memory", *kWriteFailed = "write failed";
int g_attempts = 0;
std::atomic<bool> g_save_quiet{false};    // the pending save is an auto save (no message, no retries)
std::atomic<int> g_auto_minutes{0};       // auto save interval, 0 off
double g_auto_played = 0;                 // seconds played since the last auto save (game thread)
std::atomic<int> g_auto_done{-1};
double g_auto_retry = -1;
const Snapshot* g_check = nullptr;        // snapshot whose memory snap_ld32 reads
bool g_check_failed = false;
uint64_t g_check_serial = 0;              // bumped with each g_check (snap_ld32's unpacked chunk)

void message(Result r, int slot, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
void message(Result r, int slot, const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    LOG("[savestate] %s", buf);
    std::lock_guard<std::mutex> lk(g_mu);
    g_result = {r, slot, g_result.serial + 1};
}

std::function<void(bool, const std::string&)> take_done(int slot) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_done_slot != slot) return {};
    g_done_slot = 0;
    return std::move(g_done);
}
void report_done(int slot, bool ok, const std::string& why) {
    if (auto d = take_done(slot)) try { d(ok, why); } catch (...) {}
}

void make_dirs(const std::string& d) {
    for (size_t i = 1; i <= d.size(); i++)
        if (i == d.size() || d[i] == '/') mkdir(d.substr(0, i).c_str(), 0777);  // umask decides (group-writable, #70)
}

// slots 1..5 (slotN), then the auto slots (autoN), the last session (last), the shortcut's (quick) and the moment before it loaded (before)
std::string slot_file(int slot) {
    return slot == kBeforeSlot ? "before" : slot == kQuickSlot ? "quick" : slot == kLastSlot ? "last" : slot > kSlots ? "auto" + std::to_string(slot - kSlots) : "slot" + std::to_string(slot);
}

// What a save that was cut off (a crash, no power) has left behind. A picture without its tmp: the state is in its place already.
void tidy_slots(const std::string& dir) {
    for (int slot = 1; slot <= kAllSlots; slot++) {
        const std::string file = dir + "/" + slot_file(slot);
        unlink((file + ".png.part").c_str());
        if (access((file + ".tmp").c_str(), F_OK) != 0) rename((file + ".png.tmp").c_str(), (file + ".png").c_str());
        unlink((file + ".png.tmp").c_str());
        unlink((file + ".tmp").c_str());
    }
}

std::string state_dir() {
    static const std::string dir = [] {
        std::string d;
        if (const char* e = getenv("PAINTSPLASH_STATE_DIR")) d = e;
        else d = config::save_dir.substr(0, config::save_dir.find_last_of('/')) + "/states";  // next to save/
        make_dirs(d);
        tidy_slots(d);
        return d;
    }();
    return dir;
}
std::string slot_path(int slot, const char* ext = "bin") { return state_dir() + "/" + slot_file(slot) + "." + ext; }
// "slot 3" / "auto slot 1" (Cap: at the start of a message)
std::string slot_label(int slot, bool cap = false) {
    std::string s = slot == kBeforeSlot ? "slot before the last load"
                    : slot == kQuickSlot ? "shortcut slot"
                    : slot == kLastSlot ? "last session slot"
                    : slot > kSlots   ? "auto slot " + std::to_string(slot - kSlots)
                                      : "slot " + std::to_string(slot);
    if (cap) s[0] = (char)toupper(s[0]);
    return s;
}

void build_uuid(uint8_t out[16]) {
    memset(out, 0, 16);
#ifdef __APPLE__
    const auto* h = (const mach_header_64*)&_mh_execute_header;
    const uint8_t* p = (const uint8_t*)(h + 1);
    for (uint32_t i = 0; i < h->ncmds; i++) {
        const auto* lc = (const load_command*)p;
        if (lc->cmd == LC_UUID) { memcpy(out, ((const uuid_command*)lc)->uuid, 16); return; }
        p += lc->cmdsize;
    }
#elif defined(_WIN32)
    platform::image_id(out);
#else
    // the GNU build id of the image containing this function
    dl_iterate_phdr(
        [](dl_phdr_info* info, size_t, void* data) -> int {
            uintptr_t self = (uintptr_t)&build_uuid;
            bool mine = false;
            for (int i = 0; i < info->dlpi_phnum; i++) {
                const auto& ph = info->dlpi_phdr[i];
                uintptr_t a = info->dlpi_addr + ph.p_vaddr;
                if (ph.p_type == PT_LOAD && self >= a && self < a + ph.p_memsz) mine = true;
            }
            if (!mine) return 0;
            for (int i = 0; i < info->dlpi_phnum; i++) {
                const auto& ph = info->dlpi_phdr[i];
                if (ph.p_type != PT_NOTE) continue;
                const uint8_t* p = (const uint8_t*)(info->dlpi_addr + ph.p_vaddr);
                const uint8_t* end = p + ph.p_memsz;
                while (p + sizeof(ElfW(Nhdr)) <= end) {
                    const auto* n = (const ElfW(Nhdr)*)p;
                    const uint8_t* desc = p + sizeof *n + ((n->n_namesz + 3) & ~3u);
                    if (n->n_type == NT_GNU_BUILD_ID) {
                        memcpy(data, desc, std::min<size_t>(16, n->n_descsz));
                        return 1;
                    }
                    p = desc + ((n->n_descsz + 3) & ~3u);
                }
            }
            return 1;
        },
        out);
#endif
}

// Whether any page of [p, p + n) was ever written: untouched pages are zero and are skipped without
// reading them (reading would map them). Not mincore(): it calls a page that was swapped out "not
// resident", and in the background Android moves much of the game's memory to zram, so states taken
// then lost most of their memory (a "Last session" state of 60 MB instead of 580). /proc/self/pagemap
// tells present and swapped pages apart from untouched ones (bits 63 and 62).
bool ever_touched(const void* p, size_t n) {
#ifdef __APPLE__
    std::vector<char> vec(n / getpagesize() + 1);
    if (mincore((void*)p, n, vec.data()) != 0) return true;
    for (size_t i = 0; i < n / (size_t)getpagesize(); i++)
        if (vec[i]) return true;
    return false;  // (macOS: compressed pages count as resident)
#elif defined(_WIN32)
    return platform::ever_touched(p, n);
#else
    static const int fd = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return true;  // unknown: read it
    const size_t ps = getpagesize(), pages = n / ps;
    uint64_t e[64];
    if (pages > 64) return true;
    off_t at = (off_t)((uintptr_t)p / ps * 8);
    if (pread(fd, e, pages * 8, at) != (ssize_t)(pages * 8)) return true;
    for (size_t i = 0; i < pages; i++)
        if (e[i] & (3ull << 62)) return true;  // present or swapped
    return false;
#endif
}

bool chunk_zero(const uint8_t* p) {
    const uint64_t* q = (const uint64_t*)p;
    for (size_t i = 0; i < kChunk / 8; i++)
        if (q[i]) return false;
    return true;
}

uint64_t game_id() {
    static const uint64_t id = gameid::state_id(config::game_dir);
    return id;
}


// ---------------------------------------------------------------- memory
void restore_memory(const Snapshot& s) {
    for (auto& g : s.regs) {
        for (uint32_t off = 0; off < g.size; off += kChunk) {
            uint32_t a = g.base + off;
            uint8_t* p = mem::ptr(a);
            if (s.chunks.count(a)) continue;
            if (!ever_touched(p, kChunk)) continue;  // zero already
#ifdef __APPLE__
            const uint64_t* q = (const uint64_t*)p;
            for (size_t i = 0; i < kChunk / 8; i++)
                if (q[i]) { memset(p, 0, kChunk); break; }
#elif defined(_WIN32)
            platform::give_back(p, kChunk);
#else
            madvise(p, kChunk, MADV_DONTNEED);  // zero, and its memory given back
#endif
        }
    }
    // the saved chunks, unpacked on every core from the file straight into guest memory (read_slot checked them)
    std::vector<std::pair<uint64_t, uint32_t>> list;
    list.reserve(s.chunks.size());
    for (auto& [addr, c] : s.chunks) list.push_back({c.at, addr});
    if (list.empty()) return;
    std::sort(list.begin(), list.end());
    const uint32_t end = uint32_t((list.back().first + kChunk - 1) / kStreamBlock) + 1;
    std::atomic<uint32_t> next{uint32_t(list.front().first / kStreamBlock)};
    std::atomic<bool> bad{false};
    auto put = [&](uint64_t at, const uint8_t* raw, size_t size) {
        auto it = std::partition_point(list.begin(), list.end(), [&](auto& c) { return c.first + kChunk <= at; });
        for (; it != list.end() && it->first < at + size; ++it) {
            const uint64_t from = std::max(at, it->first), to = std::min(at + size, it->first + kChunk);
            memcpy(mem::ptr(it->second) + (from - it->first), raw + (from - at), size_t(to - from));
        }
    };
    on_cores([&] {
        std::vector<uint8_t> in, raw;
        for (uint32_t b; !bad && (b = next.fetch_add(kBlockRun)) < end;)
            if (!s.file->blocks(b, std::min(b + kBlockRun, end), in, raw, put)) bad = true;
    });
    if (bad) fatal("save state: the file can no longer be read");
}

FILE* open_tmp_slot(int slot) {
    FILE* f = fopen(slot_path(slot, "tmp").c_str(), "wb");
    if (!f) {
        make_dirs(state_dir());
        f = fopen(slot_path(slot, "tmp").c_str(), "wb");
    }
    return f;
}

// The picture of a state that is being saved: made by the renderer while the state is written
struct SlotPicture {
    std::mutex mu;
    std::condition_variable cv;
    bool made = false, late = false;
    std::vector<uint8_t> png;
};
std::shared_ptr<SlotPicture> g_late_picture[kAllSlots + 1];  // of the state in this slot, still to come (g_io)

bool write_picture(const std::string& path, const std::vector<uint8_t>& png) {
    if (png.empty()) return false;
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(png.data(), 1, png.size(), f) == png.size() && fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok = fclose(f) == 0 && ok;
    if (!ok) unlink(path.c_str());
    return ok;
}

std::shared_ptr<SlotPicture> request_picture(int slot) {
    auto p = std::make_shared<SlotPicture>();
    gfx::request_tv_picture([p, slot](std::vector<uint8_t> png) {
        {
            std::lock_guard<std::mutex> lk(p->mu);
            p->made = true;
            if (!p->late) {
                p->png = std::move(png);
                p->cv.notify_all();
                return;
            }
        }
        std::lock_guard<std::mutex> io(g_io);
        if (g_late_picture[slot] != p) return;
        g_late_picture[slot].reset();
        const std::string part = slot_path(slot, "png.part");
        if (write_picture(part, png) && rename(part.c_str(), slot_path(slot, "png").c_str()) != 0) unlink(part.c_str());
    });
    return p;
}

// The state and its picture take their places one right after the other: until then the slot keeps the old pair.
// png.tmp is whole before tmp goes, and goes before tmp when the state failed (tidy_slots).
// The last session's state does not wait for its picture: the app may be ended at any moment.
bool commit_tmp_slot(int slot, bool ok, const std::shared_ptr<SlotPicture>& picture) {
    const std::string tmp = slot_path(slot, "tmp"), png = slot_path(slot, "png");
    const bool state_first = slot == kLastSlot;
    const std::string png_tmp = slot_path(slot, state_first ? "png.part" : "png.tmp");
    bool pictured = false, late = false;
    // never a new state beside an old picture
    const auto place = [&] {
        if (!pictured) unlink(png.c_str());
        return rename(tmp.c_str(), slot_path(slot).c_str()) == 0;
    };
    if (ok && state_first) ok = place();
    if (ok) {
        std::unique_lock<std::mutex> lk(picture->mu);
        late = picture->late = !picture->cv.wait_for(lk, std::chrono::seconds(2), [&] { return picture->made; });
        pictured = !late && write_picture(png_tmp, picture->png);
        lk.unlock();
        if (!state_first) ok = place();
    }
    if (!ok) {
        unlink(png_tmp.c_str());
        unlink(tmp.c_str());
        return false;
    }
    if (!pictured || rename(png_tmp.c_str(), png.c_str()) != 0) unlink(png.c_str());
    g_late_picture[slot] = late ? picture : nullptr;
    return true;
}

bool regions_whitelisted(const std::vector<Region>& regs) {
    static const Region allowed[] = {
        {mem::kMem2Start, mem::kMem2End - mem::kMem2Start},
        {mem::kRuntimeStart, mem::kHostStart - mem::kRuntimeStart},
        {mem::kFixedStart, mem::kFixedSize},
        {mem::kFgBucket, mem::kFgBucketSize},
        {mem::kMem1, mem::kMem1Size}, {packs::kCodeCave, packs::kCodeCaveEnd - packs::kCodeCave}, {0x58000000, 0x00500000},
    };
    if (regs.empty() || regs.size() > 64) return false;
    for (size_t i = 0; i < regs.size(); i++) {
        const Region& g = regs[i];
        if ((g.base & (kChunk - 1)) || (g.size & (kChunk - 1)) || !g.size) return false;
        if (uint64_t(g.base) + g.size > 0x100000000ull) return false;
        bool inside = false;
        for (const Region& a : allowed)
            if (g.base >= a.base && uint64_t(g.base) + g.size <= uint64_t(a.base) + a.size) inside = true;
        if (!inside) return false;
        for (size_t j = 0; j < i; j++)
            if (uint64_t(g.base) < uint64_t(regs[j].base) + regs[j].size && uint64_t(regs[j].base) < uint64_t(g.base) + g.size) return false;
    }
    return true;
}


// ---------------------------------------------------------------- slot files


bool read_header(FILE* f, FullStateHeader& h, std::string& why) {
    if (!read_full_state_header(f, h, why)) return false;
    if (build_kind(h.reserved)) { why = "saved by another build kind"; return false; }
    if (!full_state_version_supported(h.version)) { why = "saved by another version"; return false; }
    if (!memchr(h.area, 0, sizeof h.area)) { why = "invalid state area"; return false; }
    if (h.cpu_size != sizeof(Cpu)) { why = "saved by an incompatible build"; return false; }
    if (h.game_id != game_id()) { why = "saved with another edition or version of the game"; return false; }
    return true;
}

bool same_packs(FILE* f, const FullStateHeader& h) {
    if (fseek(f, long(h.header_size), SEEK_SET) != 0) return true;
    FullStateBlockReader br(f, h);
    std::vector<uint8_t> skip(kStreamBlock);
    uint32_t tag = 0;
    uint64_t n = 0;
    while (br.read(&tag, 4) && br.read(&n, 8) && tag != kSecMemory) {
        if (tag == kSecPacks) {
            const std::string now = packs::state_key();
            std::string key(now.size(), 0);
            return n == now.size() && br.read(key.data(), key.size()) && key == now;
        }
        for (size_t m; n; n -= m)
            if (!br.read(skip.data(), m = size_t(std::min<uint64_t>(n, skip.size())))) return true;
    }
    return true;
}

std::shared_ptr<Snapshot> read_slot(int slot, std::string& why) {
    FILE* f = fopen(slot_path(slot).c_str(), "rb");
    if (!f) { why = "empty"; return nullptr; }
    auto s = std::make_shared<Snapshot>();
    s->slot = slot;
    s->file = std::make_unique<FullStateFile>(f);
    if (!read_header(f, s->h, why) || !check_full_state_size(f, s->h, why)) return nullptr;
    FullStateBlockReader br(f, s->h);
    struct Ref { uint32_t addr; uint64_t at; };
    std::vector<Ref> refs;
    bool ok = true;
    bool mem = false;
    while (ok && !mem) {
        uint32_t tag = 0;
        uint64_t n = 0;
        ok = br.read(&tag, 4) && br.read(&n, 8);
        if (!ok) break;
        if (tag == kSecMemory) {
            mem = true;
            uint64_t left = n;
            auto take = [&](void* out, size_t m) { if (m > left) return false; left -= m; return br.read(out, m); };
            uint32_t nr = 0;
            ok = take(&nr, 4) && nr <= 64;
            std::vector<Region> regs;
            for (uint32_t i = 0; ok && i < nr; i++) {
                Region g{};
                uint32_t present = 0;
                ok = take(&g.base, 4) && take(&g.size, 4) && take(&present, 4);
                if (!ok) break;
                regs.push_back(g);
                if (!regions_whitelisted(regs) || present > g.size / kChunk) { ok = false; break; }
                for (uint32_t k2 = 0; ok && k2 < present; k2++) {
                    uint32_t idx = 0;
                    ok = take(&idx, 4) && idx < g.size / kChunk;
                    if (!ok) break;
                    refs.push_back({g.base + idx * kChunk, br.at()});
                    ok = take(nullptr, kChunk);
                }
            }
            ok = ok && left == 0 && regions_whitelisted(regs);
            if (ok) s->regs = regs;
        } else if (n > s->h.raw_size - br.at()) {
            ok = false;
        } else if (tag == kSecSurfaces) {
            ok = !s->surfaces_end;
            s->surfaces = br.at();
            s->surfaces_end = br.at() + n;
            ok = ok && br.read(nullptr, n);
        } else {
            auto [it, added] = s->sections.try_emplace(tag, n);
            ok = added && br.read(it->second.data(), n);
        }
    }
    if (ok) ok = mem && br.finish(why);
    if (!ok && why.empty()) why = "file is corrupt";
    if (ok && (!s->sections.count(kSecFiles) || !s->sections.count(kSecPacks))) { ok = false; why = "incomplete state"; }
    if (ok && !check_file_section(s->section(kSecFiles), why)) ok = false;
    if (ok && s->pack_key() != packs::state_key()) { ok = false; why = "saved with another CPU wait fix setting"; }
    if (!ok) return nullptr;
    s->file->checked(s->h, br.block_starts());
    s->chunks.reserve(refs.size());
    for (auto& r : refs) {
        if (!s->chunks.emplace(r.addr, ChunkRef{r.at}).second) { why = "file is corrupt"; return nullptr; }
    }
    why.clear();
    return s;
}

// ---------------------------------------------------------------- save / load at the frame boundary
void save_allocs(Writer& w) {
    auto log = mem::runtime_alloc_log();
    w.u32(mem::runtime_top());
    w.u32((uint32_t)log.size());
    for (auto& a : log) w.pod(a);
}

bool check_allocs(Reader r, std::string& why) {
    uint32_t top = r.u32();
    (void)top;
    uint32_t n = r.u32();
    auto cur = mem::runtime_alloc_log();
    for (uint32_t i = 0; i < n && r.ok; i++) {
        mem::AllocRec a = r.pod<mem::AllocRec>();
        if (i >= cur.size()) break;  // allocated later in the saved session: beyond our top
        const mem::AllocRec& b = cur[i];
        // (the allocating code address, a.tag, changes with every rebuild: only logged)
        if (a.tag != b.tag && i < 4) LOG("[savestate] runtime object #%u allocated by different code (rebuilt?)", i);
        if (a.addr != b.addr || a.size != b.size) {
            char buf[160];
            snprintf(buf, sizeof buf, "runtime objects are laid out differently (#%u: %08X+%X vs %08X+%X)", i, a.addr, a.size, b.addr,
                     b.size);
            why = buf;
            return false;
        }
    }
    return r.ok;
}

void save_dispatch(Writer& w) {
    auto v = dispatch::host_functions();
    w.u32((uint32_t)v.size());
    for (auto& [a, n] : v) {
        w.u32(a);
        w.str(n);
    }
}

// the host functions of the state: at the same addresses, or found by name and put there on loading
std::vector<std::pair<uint32_t, std::string>> g_dispatch_moves;
bool check_dispatch(Reader r, std::string& why) {
    std::unordered_map<uint32_t, std::string> cur;
    for (auto& [a, n] : dispatch::host_functions()) cur[a] = n;
    g_dispatch_moves.clear();
    uint32_t n = r.u32();
    for (uint32_t i = 0; i < n && r.ok; i++) {
        uint32_t a = r.u32();
        std::string name = r.str();
        if (a >= packs::kImports && a < packs::kCodeCave) continue;
        auto it = cur.find(a);
        if (it != cur.end() && it->second == name) continue;
        if (!dispatch::host_by_name(name) && !dynload_resolve(name)) {
            why = "host function " + name + " is not known";
            return false;
        }
        g_dispatch_moves.push_back({a, name});
    }
    return r.ok;
}

void load_dispatch() {
    for (auto& [a, name] : g_dispatch_moves) {
        PpcFunc fn = dispatch::host_by_name(name);
        if (!fn) fn = dynload_resolve(name);
        dispatch::place_host(a, fn, name);
        dynload_place(a, name);
    }
    if (!g_dispatch_moves.empty()) LOG("[savestate] %zu host functions put at the state's addresses", g_dispatch_moves.size());
    g_dispatch_moves.clear();
}


void finish_save(int slot, bool quiet, FILE* f, bool ok, const std::shared_ptr<SlotPicture>& picture, std::function<void(bool, const std::string&)> done) {
    struct Done { ~Done() { g_writes--; } } guard;
    auto t1 = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> io(g_io);
        ok = ok && fflush(f) == 0 && fsync(fileno(f)) == 0;
        ok = fclose(f) == 0 && ok;
        ok = commit_tmp_slot(slot, ok, picture);
    }
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
    struct stat st{};
    stat(slot_path(slot).c_str(), &st);
    LOG("[savestate] %s: %s (%.1f MB on disk, %.0f ms)", slot_label(slot).c_str(), ok ? "written" : "WRITE FAILED", st.st_size / 1048576.0, ms);
    if (done) try { done(ok, ok ? "" : kWriteFailed); } catch (...) {}
    if (quiet && ok) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_result = {ok ? Result::Saved : Result::NotWritten, slot, g_result.serial + 1};
}

std::atomic<int> g_headroom_mb{-1};
int min_headroom_mb() {
    static const int v = getenv("PAINTSPLASH_STATE_MIN_HEADROOM_MB") ? atoi(getenv("PAINTSPLASH_STATE_MIN_HEADROOM_MB")) : 96;
    return v;
}

// true when done (saved or failed for good); false to retry on the next frame. An auto save (quiet)
// gives the game threads less time to reach their waits and doesn't retry: it comes again later.
uint64_t last_order() {
    uint64_t last = 0;
    for (int slot = 1; slot <= kAllSlots; slot++) {
        FILE* f = fopen(slot_path(slot).c_str(), "rb");
        if (!f) continue;
        FullStateHeader h{};
        std::string why;
        if (read_header(f, h, why)) last = std::max(last, read_save_mark(f, h).order);
        fclose(f);
    }
    return last;
}

// kept: how it went, told by the caller instead of a message
bool do_save(int slot, bool quiet, Result* kept = nullptr) {
    auto fail = [&](Result r, const std::string& why, const std::string& more = "") {
        if (kept) *kept = r;
        if (quiet || kept || r == Result::None) LOG("[savestate] %s: not saved (%s%s)", slot_label(slot).c_str(), why.c_str(), more.c_str());
        else message(r, slot, "%s: not saved (%s%s)", slot_label(slot, true).c_str(), why.c_str(), more.c_str());
        report_done(slot, false, why);
        return true;
    };
    if (fs_save_write_holds(std::chrono::steady_clock::now()) || g_writes.load()) return false;
    std::unique_lock<std::mutex> io(g_io, std::try_to_lock);
    if (!io) return false;
    std::string busy, why;
    const int headroom = g_headroom_mb.load();
    if (headroom >= 0 && headroom < min_headroom_mb())
        return fail(Result::NoMemory, kNoMemory, ": " + std::to_string(headroom) + " MB above the low-memory line, needs " + std::to_string(min_headroom_mb()));
    auto t0 = std::chrono::steady_clock::now();
    auto ms_since = [](std::chrono::steady_clock::time_point t) {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
    };
    bool parked = quiet ? threads::quiesce(40, busy, 1, 10) : threads::quiesce(250, busy, 1, 30);
    if (!parked) {
        threads::thaw();
        if (!quiet && ++g_attempts < 30) return false;
        return fail(Result::NotSaved, "game busy", ":" + busy);
    }
    struct ThawGuard { bool active = true; ~ThawGuard() { if (active) threads::thaw(); } } thaw;
    if (fs_save_write_holds(std::chrono::steady_clock::now())) return false;
    double tQuiesce = ms_since(t0);
    auto t = std::chrono::steady_clock::now();
    gx2_ss_drain();
    double tDrain = ms_since(t);
    t = std::chrono::steady_clock::now();
    Writer threads_w;
    if (!threads_ss_save(threads_w, why)) {
        threads::thaw(); thaw.active = false;
        if (!quiet && ++g_attempts < 30) return false;
        return fail(Result::NotSaved, why);
    }
    const auto picture = request_picture(slot);
    gx2_ss_drain();
    std::vector<std::pair<uint32_t, Writer>> sections;
    auto put_section = [&](uint32_t tag, Writer& sec) { sections.emplace_back(tag, std::move(sec)); };
    Writer w;
    static uint64_t order = last_order();
    w.pod(SaveMark{save_key(config::save_dir), ++order});
    put_section(kSecSaveMark, w);
    w = Writer();
    w.u64(kept_saves::playing(config::save_dir));
    put_section(kSecSaveOf, w);
    put_section(kSecThreads, threads_w);
    w = Writer();
    mem_ss_save(w);
    put_section(kSecHeaps, w);
    w = Writer();
    fs_ss_save(w);
    put_section(kSecFiles, w);
    w = Writer();
    ax_ss_save(w);
    put_section(kSecAudio, w);
    w = Writer();
    gx2_ss_save(w);
    put_section(kSecGx2, w);
    w = Writer();
    gx2_ss_save_surfaces(w);
    put_section(kSecSurfaces, w);
    w = Writer();
    boss_ss_save(w);
    put_section(kSecBoss, w);
    w = Writer();
    save_allocs(w);
    put_section(kSecAllocs, w);
    w = Writer();
    save_dispatch(w);
    put_section(kSecDispatch, w);
    w = Writer();
    w.u64((uint64_t)os_time::bias());
    put_section(kSecOsTime, w);
    w = Writer();
    axfx_ss_save(w);
    put_section(kSecAxfx, w);
    w = Writer();
    h264_ss_save(w);
    put_section(kSecMovie, w);
    w = Writer();
    mic_ss_save(w);
    put_section(kSecMic, w);
    w = Writer();
    const std::string packKey = packs::state_key();
    w.bytes(packKey.data(), packKey.size());
    put_section(kSecPacks, w);
    double tSections = ms_since(t);
    t = std::chrono::steady_clock::now();
    std::vector<Region> regs = regions();
    FullStateHeader h{};
    memcpy(h.magic, kPsMagic, 8);
    h.version = kStreamVersion;
    h.header_size = sizeof h;
    h.created = (uint64_t)time(nullptr);
    build_uuid(h.build);
    h.game_id = game_id();
    h.cpu_size = sizeof(Cpu);
    h.controller = 1;
    h.reserved = 0;
    std::vector<Piece> pieces;
    std::deque<std::array<uint32_t, 3>> heads;
    auto head = [&](uint32_t x, uint32_t y, uint32_t z, size_t size) -> std::array<uint32_t, 3>& {
        heads.push_back({x, y, z});
        pieces.push_back({heads.back().data(), size});
        return heads.back();
    };
    for (auto& [tag, sec] : sections) {
        head(tag, (uint32_t)sec.b.size(), 0, 12);
        pieces.push_back({sec.b.data(), sec.b.size()});
    }
    auto& memory = head(kSecMemory, 4, 0, 12);
    head((uint32_t)regs.size(), 0, 0, 4);
    for (auto& g : regs) {
        auto& region = head(g.base, g.size, 0, 12);
        for (uint32_t off = 0; off < g.size; off += kChunk) {
            uint8_t* p = mem::ptr(g.base + off);
            if (!ever_touched(p, kChunk)) continue;
            if (chunk_zero(p)) continue;
            head(off / kChunk, 0, 0, 4);
            pieces.push_back({p, kChunk});
            region[2]++;
        }
        memory[1] += 12 + region[2] * (4 + kChunk);
    }
    double tMemory = ms_since(t);
    t = std::chrono::steady_clock::now();
    g_writes++;
    FILE* f = open_tmp_slot(slot);
    const bool ok = f && write_full_state(f, h, pieces, slot == kBeforeSlot ? kFastPacking : kPacking);
    double tWrite = ms_since(t);
    threads::thaw(); thaw.active = false;
    LOG("[savestate] %s: game stopped %.1f ms (threads parked %.1f, renderer drained %.1f, sections %.1f, memory planned %.1f, packed %.1f)",
        slot_label(slot).c_str(), ms_since(t0), tQuiesce, tDrain, tSections, tMemory, tWrite);
    const bool cancelled = slot != kBeforeSlot && !g_save_req.load();
    if (!f || cancelled || (kept && !ok)) {
        if (f) fclose(f);
        commit_tmp_slot(slot, false, picture);
        g_writes--;
        return cancelled ? fail(Result::None, "cancelled") : fail(Result::NotWritten, kWriteFailed);
    }
    io.unlock();
    auto done = take_done(slot);
    if (kept) {
        *kept = Result::Saved;
        quiet = true;
    }
    try {
        std::thread(finish_save, slot, quiet, f, ok, picture, done).detach();
    } catch (const std::system_error&) {
        finish_save(slot, quiet, f, ok, picture, done);
    }
    return true;
}

bool do_load(const std::shared_ptr<Snapshot>& s, bool& ok_out) {
    ok_out = false;
    std::string busy, why;
    auto t0 = std::chrono::steady_clock::now();
    for (uint32_t tag : {kSecThreads, kSecHeaps, kSecFiles, kSecAudio, kSecGx2, kSecAllocs, kSecDispatch, kSecAxfx, kSecMovie})
        if (!s->sections.count(tag)) {
            message(Result::NotLoaded, s->slot, "%s: incomplete state", slot_label(s->slot, true).c_str());
            s->load_result.complete(false, "incomplete state");
            return true;
        }
    {
        bool valid = false;
        try {
            valid = gx2_ss_validate(s->section(kSecGx2), why) && mem_ss_validate(s->section(kSecHeaps), why) &&
                    threads_ss_validate(s->section(kSecThreads), why);
        } catch (const std::exception&) {
            valid = false;
        }
        if (!valid) {
            message(Result::NotLoaded, s->slot, "%s: invalid state metadata", slot_label(s->slot, true).c_str());
            s->load_result.complete(false, "invalid state metadata");
            return true;
        }
    }
    if (s->section(kSecAudio).u8() && !ax_running()) {
        auto now = std::chrono::steady_clock::now();
        if (s->audio_wait == std::chrono::steady_clock::time_point{}) {
            s->audio_wait = now;
            LOG("[savestate] %s: waiting for the game to start its audio", slot_label(s->slot).c_str());
        }
        if (now - s->audio_wait < std::chrono::seconds(60)) return false;
        message(Result::NotLoaded, s->slot, "%s: not loaded (the game did not start its audio in 60 s)", slot_label(s->slot, true).c_str());
        s->load_result.complete(false, "the game did not start its audio");
        return true;
    }
    threads_ss_targets(s->section(kSecThreads));
    // the first frames: threads park only where they were saved (the fast way); then anywhere (a
    // thread parked elsewhere gets its saved call chain rebuilt)
    if (!threads::quiesce(250, busy, g_attempts < 3 ? 2 : 1, 0)) {
        threads::thaw();
        if (++g_attempts < 30) return false;
        message(Result::NotLoaded, s->slot, "%s: not loaded (game busy:%s)", slot_label(s->slot, true).c_str(), busy.c_str());
        s->load_result.complete(false, "game busy: " + busy);
        return true;
    }
    struct ThawGuard { bool active = true; ~ThawGuard() { if (active) threads::thaw(); } } thaw;
    gx2_ss_drain();
    g_check = s.get();
    g_check_serial++;
    g_check_failed = !s->file->unchanged();
    bool ok = !g_check_failed && check_allocs(s->section(kSecAllocs), why) && check_dispatch(s->section(kSecDispatch), why) &&
              mem_ss_check(s->section(kSecHeaps), why) && ax_ss_check(s->section(kSecAudio), why) &&
              gx2_ss_check(s->section(kSecGx2), why);
    bool layout_ok = ok;
    ok = ok && threads_ss_check(s->section(kSecThreads), why);
    g_check = nullptr;
    if (g_check_failed) {
        ok = layout_ok = false;
        why = "the file has changed or can no longer be read";
    }
    bool slow = ok && threads_ss_rebuild_needed();
    if (slow && g_attempts < 3) {  // a few frames for the threads to get where they were saved
        threads::thaw(); thaw.active = false;
        if (++g_attempts == 1) LOG("[savestate] %s: waiting for the game threads (%s)", slot_label(s->slot).c_str(), why.c_str());
        return false;
    }
    if (!ok) {
        threads::thaw(); thaw.active = false;
        // threads at other waits right now may be where they were saved on a later frame
        if (layout_ok && ++g_attempts < 30) {
            if (g_attempts == 1) LOG("[savestate] %s: waiting for the game threads (%s)", slot_label(s->slot).c_str(), why.c_str());
            return false;
        }
        message(Result::NotLoaded, s->slot, "%s: cannot load here (%s)", slot_label(s->slot, true).c_str(), why.c_str());
        s->load_result.complete(false, why);
        return true;
    }
    if (!kept_saves::make_way(s->sections.count(kSecSaveOf) ? s->section(kSecSaveOf).u64() : 0)) {
        message(Result::NotLoaded, s->slot, "%s: not loaded (it is of another game, and the game save could not be put away)", slot_label(s->slot, true).c_str());
        s->load_result.complete(false, "the game save could not be put away");
        return true;
    }
    if (slow) {
        LOG("[savestate] %s: loading with rebuilt threads (%s)", slot_label(s->slot).c_str(), why.c_str());
        threads_ss_retire();  // before anything changes: they leave their host stacks
    }
    restore_memory(*s);
    mem_restored();
    load_dispatch();
    Reader r = s->section(kSecAllocs);
    {
        uint32_t top = r.u32(), n = r.u32();
        std::vector<mem::AllocRec> recs;
        for (uint32_t i = 0; i < n && r.ok; i++) {
            mem::AllocRec a = r.pod<mem::AllocRec>();
            if (r.ok) recs.push_back(a);
        }
        mem::adopt_runtime_objects(top, recs);
    }
    r = s->section(kSecFiles);
    fs_ss_load(r);
    r = s->section(kSecAudio);
    ax_ss_load(r);
    r = s->section(kSecGx2);
    gx2_ss_load(r);
    FileReader pictures{[&](uint64_t at, void* out, size_t n) { return s->file->read(at, out, n); }, s->surfaces, s->surfaces_end};
    gx2_ss_load_surfaces(pictures);
    r = s->section(kSecBoss);
    boss_ss_load(r);
    axfx_ss_load(s->section(kSecAxfx));
    h264_ss_load(s->section(kSecMovie));
    mic_ss_load(s->section(kSecMic));
    {  // the calendar clock continues from the state's (os_time::restored_bias)
        Reader t = s->section(kSecOsTime);
        const bool has = s->sections.count(kSecOsTime) != 0;
        const int64_t state_bias = has ? (int64_t)t.u64() : 0;
        os_time::set_bias(os_time::restored_bias(os_time::bias(), has && t.ok, state_bias));
    }
    memw::mark_all();  // guest memory replaced: the renderer copies everything again
    r = s->section(kSecThreads);
    threads_ss_load(r);  // last: wakes the parked threads (they continue after the thaw)
    threads_ss_rebuild();
    threads::thaw(); thaw.active = false;
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    message(Result::Loaded, s->slot, "Loaded %s", slot_label(s->slot).c_str());
    LOG("[savestate] %s: restored in %.1f ms", slot_label(s->slot).c_str(), ms);
    ok_out = true;
    s->load_result.complete(true, "");
    return true;
}

struct Timed { uint64_t frame; int slot; };
std::vector<Timed> parse_timed(const char* var) {
    std::vector<Timed> v;
    const char* e = getenv(var);
    unsigned long long f;
    int s, n;
    while (e && sscanf(e, "%llu:%d%n", &f, &s, &n) == 2) {
        v.push_back({f, s});
        e += n;
        if (*e != ',') break;
        e++;
    }
    return v;
}


// the auto slot to write next: an empty one, else the one saved longest ago
int older_auto_slot() {
    int best = kSlots + 1;
    time_t bestTime = 0;
    for (int slot = kSlots + 1; slot <= kSlots + kAutoSlots; slot++) {
        struct stat st{};
        if (stat(slot_path(slot).c_str(), &st) != 0) return slot;
        if (slot == kSlots + 1 || st.st_mtime < bestTime) best = slot, bestTime = st.st_mtime;
    }
    return best;
}

}  // namespace


uint32_t snap_ld32(uint32_t ea) {
    if (!g_check) return ld32(ea);
    uint32_t base = ea & ~(kChunk - 1);
    if (ea - base > kChunk - 4) {
        const uint32_t shift = (ea & 3u) * 8, lo = snap_ld32(ea & ~3u), hi = snap_ld32((ea & ~3u) + 4);
        return lo << shift | hi >> (32 - shift);
    }
    auto it = g_check->chunks.find(base);
    if (it == g_check->chunks.end()) {
        for (auto& g : g_check->regs)
            if (ea - g.base < g.size) return 0;
        return ld32(ea);  // not part of the snapshot (code, host-only memory)
    }
    // the chunk unpacked once while it's read (the checks read a few words from each of a few chunks)
    static uint64_t cachedSerial = 0;
    static uint32_t cachedBase = 0;
    static std::vector<uint8_t> buf(kChunk);
    if (cachedSerial != g_check_serial || cachedBase != base) {
        if (!g_check->file->read(it->second.at, buf.data(), kChunk)) {
            memset(buf.data(), 0, kChunk);
            g_check_failed = true;
        }
        cachedSerial = g_check_serial;
        cachedBase = base;
    }
    uint32_t v;
    memcpy(&v, buf.data() + (ea - base), 4);
    return __builtin_bswap32(v);
}

Fit fit(const std::string& file) {
    FullStateHeader h{};
    FILE* f = fopen(file.c_str(), "rb");
    if (!f) return Fit::Damaged;
    const bool whole = fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, kPsMagic, 8);
    fclose(f);
    if (!whole) return Fit::Damaged;
    if (h.version != kStreamVersion) return h.version < kStreamVersion ? Fit::OlderApp : Fit::NewerApp;
    return h.game_id == game_id() ? Fit::Fits : Fit::OtherGame;
}

SlotInfo slot_info(int slot) {
    SlotInfo info;
    if (slot < 1 || slot > kAllSlots) return info;
    info.path = slot_path(slot);
    struct stat st{};
    if (stat(info.path.c_str(), &st) == 0) { info.bytes = (uint64_t)st.st_size; info.used = true; }
    FILE* f = fopen(info.path.c_str(), "rb");
    if (!f) return info;
    FullStateHeader h{};
    std::string why;
    info.used = true;
    info.compatible = read_header(f, h, why);
    if (info.compatible) {
        struct Seen { time_t time; uint64_t bytes, created; std::string packs; bool same; SaveMark mark; };
        static std::mutex mu;
        static std::map<int, Seen> seen;
        std::lock_guard<std::mutex> lk(mu);
        Seen& s = seen[slot];
        if (s.time != st.st_mtime || s.bytes != info.bytes || s.created != h.created || s.packs != packs::state_key())
            s = {st.st_mtime, info.bytes, h.created, packs::state_key(), same_packs(f, h), read_save_mark(f, h)};
        info.other_code = !s.same;
        info.compatible = s.same;
        info.save_key = s.mark.key;
        info.order = s.mark.order;
    }
    fclose(f);
    if (info.compatible || info.other_code || memcmp(h.magic, kPsMagic, 8) == 0) {
        time_t t = (time_t)h.created;
        struct tm tmv;
        localtime_r(&t, &tmv);
        char buf[64];
        strftime(buf, sizeof buf, "%b %d %H:%M:%S", &tmv);
        info.when = buf;
        info.created = (int64_t)h.created;
    }
    return info;
}

bool delete_state(int slot) {
    if (slot < 1 || slot > kAllSlots || g_loading.load()) return false;
    std::unique_lock<std::mutex> io(g_io, std::try_to_lock);
    if (!io || writes_pending()) return false;
    std::error_code e;
    if (!std::filesystem::remove(slot_path(slot), e) || e) return false;
    std::filesystem::remove(slot_path(slot, "png"), e);
    g_late_picture[slot].reset();
    LOG("[savestate] %s: deleted", slot_label(slot).c_str());
    return true;
}

void request_save(int slot, std::function<void(bool, const std::string&)> done) {
    if (slot < 1 || (slot > kSlots && slot != kQuickSlot)) {
        if (done) try { done(false, "invalid slot"); } catch (...) {}
        return;
    }
    std::function<void(bool, const std::string&)> old;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        old = std::move(g_done);
        g_done_slot = slot;
        g_done = std::move(done);
        g_save_quiet = false;
        g_save_req = slot;
        g_hold_cv.notify_all();
    }
    if (old) try { old(false, "another save came first"); } catch (...) {}
}

void request_load(int slot, std::function<void(bool, const std::string&)> done, bool keep) {
    LoadResult result(std::move(done));
    if (slot < 1 || slot > kAllSlots) {
        result.complete(false, "invalid slot");
        return;
    }
    if (g_loading.exchange(true)) {
        result.complete(false, "a load is already in progress");
        return;
    }
    try {
        std::thread([slot, result, keep] {
        try {
        auto t0 = std::chrono::steady_clock::now();
        std::string why;
        std::shared_ptr<Snapshot> s;
        {
            std::lock_guard<std::mutex> io(g_io);
            s = read_slot(slot, why);
        }
        if (!s) {
            message(Result::NotLoaded, slot, "%s: %s", slot_label(slot, true).c_str(), why.c_str());
            g_loading = false;
            result.complete(false, why);
            set_start_hold(false);
            return;
        }
        LOG("[savestate] slot %d: read %.1f MB (%zu memory chunks, version %u) in %.0f ms", slot,
            s->file->bytes() / 1048576.0, s->chunks.size(), s->h.version,
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        std::lock_guard<std::mutex> lk(g_mu);
        s->load_result = result;
        s->keep = keep;
        g_load_ready = s;
        g_hold_cv.notify_all();
        } catch (const std::exception&) {
            g_loading = false;
            result.complete(false, "invalid state data or insufficient memory");
            set_start_hold(false);
        }
        }).detach();
    } catch (const std::exception&) {
        g_loading = false;
        result.complete(false, "invalid state data or insufficient memory");
        set_start_hold(false);
    }
}

void set_start_hold(bool on) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_hold = on ? 1 : 0;
    g_hold_cv.notify_all();
}
int start_hold_state() { return g_hold.load(); }

void set_pause(int reason, bool on) {
    std::lock_guard<std::mutex> lk(g_mu);
    const int was = g_pause.load(), now = on ? was | reason : was & ~reason;
    g_pause = now;
    if (on) fast_scene::stop();
    if (!(now & kPauseBackground)) g_left = false;
    if (!was != !now || ((was ^ now) & kPauseBackground)) audio::set_paused(now != 0, (now & kPauseBackground) != 0);
    g_hold_cv.notify_all();
}
void look_again() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_hold_cv.notify_all();
}
bool paused() { return g_paused.load(); }
void wait_left(int ms) {
    std::unique_lock<std::mutex> lk(g_mu);
    if (!g_hold.load()) g_hold_cv.wait_for(lk, std::chrono::milliseconds(ms), [] { return g_left.load() || !(g_pause.load() & kPauseBackground); });
}
bool wait_while_paused() {
    std::unique_lock<std::mutex> lk(g_mu);
    if (!g_paused.load()) return false;
    g_hold_cv.wait(lk, [] { return !g_paused.load(); });
    return true;
}
int writes_pending() { return g_writes.load() + g_leaving.load() + gfx::pictures_pending(); }
void set_memory_headroom(int mb) { g_headroom_mb = mb; }

void set_auto_interval(int minutes) {
    g_auto_minutes = std::max(0, minutes);
    LOG("[savestate] auto save %s", minutes > 0 ? ("every " + std::to_string(minutes) + " min").c_str() : "off");
}
int auto_interval() { return g_auto_minutes.load(); }

Result leave_outcome() { return g_leave_outcome.load(); }

void save_on_leave() {
    if (g_hold.load()) {
        g_leave_outcome = Result::NotSaved;
        LOG("[savestate] leaving the app: NOT saved (the game has not started)");
        return;
    }
    g_leave_outcome = Result::None;
    g_leaving++;
    auto taken = std::make_shared<std::atomic<bool>>(false);
    std::thread([taken] {
        using clock = std::chrono::steady_clock;
        const auto t0 = clock::now();
        auto ms = [t0] { return std::chrono::duration<double, std::milli>(clock::now() - t0).count(); };
        struct Result { std::atomic<int> state{0}; std::string why; };
        std::string outcome;
        ss::Result kind = ss::Result::NotSaved;
        for (int attempt = 1; outcome.empty(); attempt++) {
            auto r = std::make_shared<Result>();
            std::function<void(bool, const std::string&)> old;
            bool queued = false;
            while (!queued && clock::now() - t0 < std::chrono::seconds(20)) {
                {
                    std::lock_guard<std::mutex> lk(g_mu);
                    if (!g_loading && !g_save_req.load()) {
                        old = std::move(g_done);
                        g_done_slot = kLastSlot;
                        g_done = [r](bool ok, const std::string& why) {
                            r->why = why;
                            r->state = ok ? 1 : 2;
                        };
                        g_save_quiet = true;
                        g_save_req = kLastSlot;
                        g_hold_cv.notify_all();
                        queued = true;
                    }
                }
                if (!queued) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            if (old) try { old(false, "another save came first"); } catch (...) {}
            if (!queued) {
                outcome = std::string("NOT saved (") + (g_loading ? "a state was still being loaded" : "another save was still being taken") + ")";
                break;
            }
            while (!r->state && (clock::now() - t0 < std::chrono::seconds(60) || g_writes.load())) {
                if (g_writes.load()) *taken = true;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            int slot = kLastSlot;
            if (!r->state && g_save_req.compare_exchange_strong(slot, 0)) outcome = "NOT saved (the game did not take it)";
            else if (!r->state) outcome = "still being written";
            else if (r->state == 1) outcome = "saved", kind = ss::Result::Saved;
            else if ((r->why != "game busy" && r->why != "another save came first") || attempt >= 20) {
                outcome = "NOT saved (" + r->why + ")";
                if (r->why == kNoMemory) kind = ss::Result::NoMemory;
                if (r->why == kWriteFailed) kind = ss::Result::NotWritten;
            }
        }
        *taken = true;
        g_leave_outcome = kind;
        LOG("[savestate] leaving the app: %s after %.0f ms", outcome.c_str(), ms());
        g_leaving--;
    }).detach();
    const auto t0 = std::chrono::steady_clock::now();
    while (!*taken && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(1))
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
}

LastResult last_result() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_result;
}

static unsigned g_load_count = 0;
unsigned load_count() { return g_load_count; }

static void take_requests();

static void stand_still() {
    std::string busy;
    if (!threads::quiesce(250, busy, 1, 30)) {
        threads::thaw();
        LOG("[pause] not yet (game busy:%s)", busy.c_str());
        return;
    }
    if (fs_save_write_holds(std::chrono::steady_clock::now())) {
        threads::thaw();
        return;
    }
    timebase::stand_still(true);
    g_paused = true;
    LOG("[pause] the game stands still");
    std::unique_lock<std::mutex> lk(g_mu);
    bool retry = false, left = false;
    auto leaves = [] { return !g_left.load() && (g_pause.load() & kPauseBackground); };
    while (g_pause.load()) {
        if (retry) g_hold_cv.wait_for(lk, std::chrono::milliseconds(20), [] { return !g_pause.load(); });
        else g_hold_cv.wait(lk, [&] { return !g_pause.load() || g_save_req.load() || g_load_ready || gfx::picture_wanted() || leaves() || (left && !g_left.load()); });
        if (leaves()) {
            lk.unlock();
            gx2::leave();
            mem_on_leave();
            left = true;
            lk.lock();
            g_left = (g_pause.load() & kPauseBackground) != 0;
            g_hold_cv.notify_all();
        }
        if (left && !g_left.load()) {
            left = false;
            gx2::come_back();
        }
        lk.unlock();
        if (g_pause.load() && gfx::picture_wanted()) gx2::show_again();
        take_requests();
        lk.lock();
        if (g_load_ready) break;
        retry = g_save_req.load() != 0 || gfx::picture_wanted();
    }
    if (left) gx2::come_back();
    g_paused = false;
    g_hold_cv.notify_all();
    lk.unlock();
    timebase::stand_still(false);
    threads::thaw();
    LOG("[pause] the game goes on");
}

void service(Cpu* c) {
    static const std::vector<Timed> save_at = parse_timed("PAINTSPLASH_STATE_SAVE_AT"), load_at = parse_timed("PAINTSPLASH_STATE_LOAD_AT");
    if (!save_at.empty() || !load_at.empty()) {
        static uint64_t last = 0;
        uint64_t f = gfx::frame_count();
        for (auto& t : save_at)
            if (t.frame > last && t.frame <= f) request_save(t.slot);
        for (auto& t : load_at)
            if (t.frame > last && t.frame <= f) request_load(t.slot);
        last = f;
    }
    // the app's picker at start: wait here (before the intro) for its choice, once the shader cache
    // replay is done (the game's first draw starts it, so it can't wait before that)
    if (g_hold.load()) {
        uint64_t p[4];
        gfx::cache_progress(p);
        if (p[0] == 2) {
            BlockingScope b;  // other threads keep their cores
            std::unique_lock<std::mutex> lk(g_mu);
            if (g_hold == 1 && !g_load_ready) {
                g_hold = 2;
                LOG("[savestate] the game waits at the start for the app's choice");
                // meanwhile the renderer warms its shader cache (there are no frames to do it in)
                while (!g_hold_cv.wait_for(lk, std::chrono::milliseconds(20), [] { return g_hold == 0 || g_load_ready; })) {
                    lk.unlock();
                    gx2::warm_while_held();
                    lk.lock();
                }
            }
        }
    }
    {
        static auto last = std::chrono::steady_clock::now();
        auto now = std::chrono::steady_clock::now();
        double dt = std::min(std::chrono::duration<double>(now - last).count(), 0.25);
        last = now;
        int minutes = g_auto_minutes.load();
        g_auto_played = minutes ? g_auto_played + dt : 0;
        if (int done = g_auto_done.exchange(-1); done == 0) g_auto_retry = g_auto_played + 15;
        else if (done > 0) { g_auto_played = 0; g_auto_retry = -1; }
        if (!minutes) g_auto_retry = -1;
        static const double scale = getenv("PAINTSPLASH_STATE_AUTO_SECONDS") ? 1.0 : 60.0;
        if (minutes && g_auto_played >= (g_auto_retry >= 0 ? g_auto_retry : minutes * scale) && !g_save_req && !g_loading) {
            g_auto_played = 0;
            g_auto_retry = -1;
            {
                int slot = older_auto_slot();
                std::function<void(bool, const std::string&)> old; { std::lock_guard<std::mutex> lk(g_mu); old = std::move(g_done); g_done_slot = slot;
                  g_done = [](bool ok, const std::string&) { g_auto_done = ok ? 1 : 0; }; g_save_quiet = true; g_save_req = slot; }
                if (old) try { old(false, "another save came first"); } catch (...) {}
            }
        }
    }
    bool load_waiting;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        load_waiting = g_load_ready != nullptr;
    }
    if (g_pause.load() && !load_waiting && !fs_save_write_holds(std::chrono::steady_clock::now())) stand_still();
    take_requests();
}

static void take_requests() {
    static const int dump = getenv("PAINTSPLASH_STATE_DUMP") ? atoi(getenv("PAINTSPLASH_STATE_DUMP")) : 0;
    if (int slot = g_save_req.load()) {
        if (do_save(slot, g_save_quiet)) {
            g_save_req.compare_exchange_strong(slot, 0);
            g_attempts = 0;
            for (int k = 1; k <= dump; k++)
                gfx::request_tv_dump("state_save" + std::to_string(slot) + "_" + std::to_string(k) + ".png", k);
        }
        return;
    }
    std::shared_ptr<Snapshot> s;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        s = g_load_ready;
    }
    const auto drop = [&] {
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_load_ready.reset();
        }
        g_loading = false;
        g_attempts = 0;
    };
    using clock = std::chrono::steady_clock;
    static clock::time_point last_keep;
    // pressed again at once: the play worth keeping is the one before the first press
    if (s && s->keep && clock::now() - last_keep < std::chrono::seconds(10) && slot_info(kBeforeSlot).used) s->keep = false;
    if (s && s->keep) {
        Result kept = Result::None;
        if (!do_save(kBeforeSlot, false, &kept)) return;
        g_attempts = 0;
        s->keep = false;
        if (kept == Result::Saved) last_keep = clock::now();
        else {
            constexpr int kUnkept = (int)Result::UnkeptNoMemory - (int)Result::NoMemory;
            message(Result((int)kept + kUnkept), s->slot, "%s: not loaded (the moment before could not be saved)", slot_label(s->slot, true).c_str());
            s->load_result.complete(false, "the moment before could not be saved");
            return drop();
        }
    }
    bool load_ok = false;
    if (s && do_load(s, load_ok)) {
        drop();
        if (load_ok) {
            g_load_count++;
            g_auto_played = 0;
            g_auto_retry = -1;
            for (int k = 1; k <= dump; k++)
                gfx::request_tv_dump("state_load" + std::to_string(s->slot) + "_" + std::to_string(k) + ".png", k);
        }
        set_start_hold(false);
    }
}

}  // namespace ss
