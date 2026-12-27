#include "game_check.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <thread>

#define XXH_STATIC_LINKING_ONLY
#include "common/xxhash.h"

namespace game_check {
namespace {

constexpr uint32_t kBuckets = 64;

struct Facts {
    uint64_t list;
    uint32_t sizes[kBuckets];
    uint64_t content[kBuckets];
};

#include "game_check_facts.inc"

constexpr size_t kNames = 20, kChunk = 1u << 20;

struct Item {
    std::string path;
    uint64_t size;
    bool packed;
    bool listed;
    uint64_t have = 0;
    uint32_t bucket = 0;
};

uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
uint32_t le32(const uint8_t* p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }

struct File {
    int fd;
    explicit File(const std::string& path) : fd(open(path.c_str(), O_RDONLY | O_CLOEXEC)) {}
    ~File() {
        if (fd >= 0) close(fd);
    }
    bool at(uint64_t offset, void* out, size_t n) const {
        auto* o = (uint8_t*)out;
        while (n > 0) {
            ssize_t r = pread(fd, o, n, (off_t)offset);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) return false;
            o += r, offset += (uint64_t)r, n -= (size_t)r;
        }
        return true;
    }
};

bool read_list(const std::string& gameDir, std::vector<Item>& items, uint64_t& hash) {
    File f(gameDir + "/content/fs.table");
    struct stat st{};
    if (f.fd < 0 || fstat(f.fd, &st) != 0 || st.st_size < 12 || st.st_size > (16 << 20)) return false;
    std::vector<uint8_t> d((size_t)st.st_size);
    if (!f.at(0, d.data(), d.size())) return false;
    hash = XXH64(d.data(), d.size(), 0);
    size_t p = 0;
    for (; p < d.size() && d[p]; p += d[p]) {
        size_t n = d[p];
        if (n < 12 || p + n > d.size() || d[p + n - 1] != 0) return false;
        std::string path((const char*)&d[p + 10], n - 11);
        if (path.compare(0, 13, "/vol/content/") != 0 || path.find("..") != std::string::npos || path.find('\0') != std::string::npos) return false;
        uint8_t kind = d[p + 1];
        if (kind == 2) continue;
        bool packed = kind == 4;
        items.push_back({path.substr(5) + (packed ? ".lz" : ""), packed ? 0 : be32(&d[p + 2]), packed, true});
    }
    return p < d.size() && !items.empty();
}

bool lz11_whole(const uint8_t* in, size_t size, size_t p, uint64_t n) {
    uint64_t out = 0;
    while (out < n) {
        if (p >= size) return false;
        uint8_t flags = in[p++];
        for (int i = 0; i < 8 && out < n; i++) {
            if (!(flags & (0x80 >> i))) {
                if (p >= size) return false;
                p++, out++;
                continue;
            }
            if (p >= size) return false;
            uint32_t a = in[p], kind = a >> 4, len, dist;
            size_t use = kind == 1 ? 4 : kind == 0 ? 3 : 2;
            if (use > size - p) return false;
            if (kind == 0) len = ((a & 15) << 4 | in[p + 1] >> 4) + 0x11;
            else if (kind == 1) len = ((a & 15) << 12 | in[p + 1] << 4 | in[p + 2] >> 4) + 0x111;
            else len = kind + 1;
            dist = ((in[p + use - 2] & 15) << 8 | in[p + use - 1]) + 1;
            if (dist > out) return false;
            p += use, out += len;
        }
    }
    return true;
}

bool packed_whole(const std::vector<uint8_t>& d) {
    if (d.size() < 8 || !le32(&d[4])) return false;
    if (d.size() >= 16 && d[8] == 0x13 && d[12] == 0x11) return lz11_whole(d.data(), d.size(), 16, le32(&d[4]));
    return d.size() - 8 >= le32(&d[4]);
}

bool archive_whole(const std::vector<uint8_t>& d) {
    if (d.size() < 12 || be32(&d[0]) != d.size()) return false;
    uint64_t count = be32(&d[8]);
    if (count * 0x94 > d.size() - 12) return false;
    for (uint64_t i = 0; i < count; i++) {
        const uint8_t* e = &d[12 + i * 0x94];
        uint64_t at = be32(e + 0x80), size = be32(e + 0x84);
        if (at > d.size() || size > d.size() - at) return false;
        const uint8_t* s = d.data() + at;
        if (size >= 8 && s[0] == 0x13 && s[4] == 0x11 && !lz11_whole(s, size, 8, be32(e + 0x90))) return false;
    }
    return true;
}

bool program_whole(const std::vector<uint8_t>& d) {
    if (d.size() < 0x34 || memcmp(d.data(), "\x7F" "ELF", 4) != 0) return false;
    uint64_t at = be32(&d[0x20]), each = (uint32_t)d[0x2E] << 8 | d[0x2F], count = (uint32_t)d[0x30] << 8 | d[0x31];
    if (each < 0x28 || at + each * count > d.size()) return false;
    for (uint64_t i = 0; i < count; i++) {
        const uint8_t* s = &d[at + i * each];
        if (be32(s + 4) != 8 && (uint64_t)be32(s + 0x10) + be32(s + 0x14) > d.size()) return false;
    }
    return true;
}

bool ends(const std::string& s, const char* end) {
    size_t n = strlen(end);
    return s.size() >= n && s.compare(s.size() - n, n, end) == 0;
}

bool whole(const Item& it, const std::vector<uint8_t>& d) {
    if (!d.empty() && !d[0] && !memcmp(d.data(), d.data() + 1, d.size() - 1)) return false;
    if (it.packed) return packed_whole(d);
    if (ends(it.path, ".lzarc")) return archive_whole(d);
    if (ends(it.path, ".rpx")) return program_whole(d);
    if (ends(it.path, ".xml")) return std::string(d.begin(), d.end()).find("</") != std::string::npos;
    if (d.size() >= 16 && d[0] == 'F' && d[4] == 0xFE && d[5] == 0xFF) return be32(&d[12]) <= d.size();
    return d.size() >= it.size;
}

void drop_cache(int fd) {
#ifdef POSIX_FADV_DONTNEED
    posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
#endif
}

template <class F>
bool load(const std::string& path, uint64_t size, std::vector<uint8_t>& d, F goes_on) {
    File f(path);
    if (f.fd < 0 || size > (1u << 30)) return false;
    d.resize((size_t)size);
    bool ok = true;
    for (uint64_t at = 0; ok && at < size;) {
        const size_t n = (size_t)std::min<uint64_t>(kChunk, size - at);
        ok = f.at(at, d.data() + at, n) && goes_on(n);
        at += n;
    }
    drop_cache(f.fd);
    return ok;
}

struct Sums {
    uint32_t sizes[kBuckets] = {};
    uint64_t content[kBuckets] = {};
};

struct Run {
    std::string dir;
    std::vector<Item> items;
    std::vector<uint8_t> state;
    uint64_t hash = 0;
    Sums sums;
    std::mutex mu;
    std::atomic<bool> stop{false};
    uint64_t done = 0, total = 0;

    bool advance(uint64_t n, const Progress& progress) {
        std::lock_guard<std::mutex> lk(mu);
        done += n;
        if (progress && !progress(std::min(done, total), total)) stop = true;
        return !stop;
    }

    template <class F>
    void each(const std::vector<size_t>& which, unsigned threads, F f) {
        std::atomic<size_t> next{0};
        auto work = [&] {
            std::vector<uint8_t> d;
            for (size_t k; !stop && (k = next++) < which.size();) f(which[k], d);
        };
        std::vector<std::thread> pool;
        for (unsigned t = 1; t < threads; t++) pool.emplace_back(work);
        work();
        for (auto& t : pool) t.join();
    }
};

uint64_t path_hash(const std::string& p) { return XXH64(p.data(), p.size(), 0); }

bool begin(Run& r) {
    bool list = read_list(r.dir, r.items, r.hash);
    if (!list) r.items.clear();
    for (const char* p : {"code/main.rpx", "code/cos.xml", "meta/meta.xml"}) r.items.push_back({p, 0, false, false});
    r.state.assign(r.items.size(), 0);
    for (size_t i = 0; i < r.items.size(); i++) {
        Item& it = r.items[i];
        uint64_t h = path_hash(it.path);
        it.bucket = (uint32_t)(h % kBuckets);
        struct stat st{};
        if (stat((r.dir + "/" + it.path).c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
            r.state[i] = 1;
            continue;
        }
        it.have = (uint64_t)st.st_size;
        r.sums.sizes[it.bucket] += (uint32_t)XXH64(&it.have, 8, h);
    }
    return list;
}

void read_all(Run& r, const Progress& progress) {
    std::vector<size_t> all;
    for (size_t i = 0; i < r.items.size(); i++)
        if (r.state[i] == 0) all.push_back(i), r.total += r.items[i].have;
    r.each(all, 2, [&](size_t i, std::vector<uint8_t>& d) {
        const Item& it = r.items[i];
        File f(r.dir + "/" + it.path);
        d.resize(kChunk);
        XXH64_state_t h;
        XXH64_reset(&h, path_hash(it.path));
        bool ok = f.fd >= 0;
        for (uint64_t at = 0; ok && at < it.have;) {
            size_t n = (size_t)std::min<uint64_t>(kChunk, it.have - at);
            ok = f.at(at, d.data(), n);
            if (ok) XXH64_update(&h, d.data(), n);
            at += n;
            if (!r.advance(n, progress)) return;
        }
        if (f.fd >= 0) drop_cache(f.fd);
        std::lock_guard<std::mutex> lk(r.mu);
        if (ok) r.sums.content[it.bucket] += XXH64_digest(&h);
        else r.state[i] = 2;
    });
}
}

Result check(const std::string& gameDir, bool read, const Progress& progress) {
    Result res;
    Run r;
    r.dir = gameDir;
    res.list = begin(r);
    const Facts* known = nullptr;
    for (const Facts& f : kFacts)
        if (res.list && f.list == r.hash) known = &f;
    res.known = known != nullptr;
    if (read) read_all(r, progress);

    const bool sums = read || std::count(r.state.begin(), r.state.end(), 1) == 0;
    std::vector<size_t> look;
    for (size_t i = 0; i < r.items.size(); i++) {
        const Item& it = r.items[i];
        if (r.state[i]) continue;
        bool differs = known ? sums && (r.sums.sizes[it.bucket] != known->sizes[it.bucket] || (read && r.sums.content[it.bucket] != known->content[it.bucket]))
                             : read || !it.listed || it.have == 0;
        if (differs || (it.listed && !it.packed && it.have != it.size)) look.push_back(i);
    }
    if (!r.stop) {
        for (size_t i : look) r.total += r.items[i].have;
        r.each(look, 2, [&](size_t i, std::vector<uint8_t>& d) {
            const Item& it = r.items[i];
            const bool got = load(r.dir + "/" + it.path, it.have, d, [&](uint64_t n) { return r.advance(n, progress); });
            if (r.stop) return;
            if (!got || !whole(it, d)) r.state[i] = 2;
            else if (it.listed && !it.packed && it.have != it.size) r.state[i] = 3;
        });
    }
    res.cancelled = r.stop;
    for (size_t i = 0; i < r.items.size(); i++) {
        res.listed += r.items[i].listed;
        res.missing += r.state[i] == 1;
        res.damaged += r.state[i] == 2;
        res.changed += r.state[i] == 3;
        if ((r.state[i] == 1 || r.state[i] == 2) && res.names.size() < kNames) res.names.push_back(r.items[i].path);
    }
    if (!res.list) res.names.push_back("content/fs.table");
    if (known) {
        res.same = memcmp(known->sizes, r.sums.sizes, sizeof known->sizes) == 0 &&
                   (!read || memcmp(known->content, r.sums.content, sizeof known->content) == 0);
    }
    res.ran = true;
    return res;
}
}
