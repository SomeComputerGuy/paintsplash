// SPDX-License-Identifier: MPL-2.0
#include "vk_spirv_cache.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <mutex>
#include <unordered_set>
#include <unistd.h>
#include <zlib.h>

#include "runtime.h"
#include "../platform.h"
#include "vk_background_checkpoint.h"
#include "vk_spirv_precision.h"

namespace gfx::spirv_cache {
std::vector<uint8_t> encode(const std::vector<std::vector<uint8_t>>& packed, const std::vector<uint32_t>& wordCounts,
                            const std::vector<Rec>& records, uint64_t fingerprint) {
    if (packed.size() > kMaxModules || records.size() > kMaxModules || wordCounts.size() != packed.size()) return {};
    size_t total = kHeaderBytes + 8 + records.size() * kRecordBytes;
    size_t distinctBytes = kHeaderBytes + 8 + records.size() * kRecordBytes;
    for (size_t i = 0; i < packed.size(); ++i) {
        if (wordCounts[i] <= 5 || wordCounts[i] > kMaxSpirvWords) return {};
        total += 8 + ((packed[i].size() + 3) & ~size_t(3));
        distinctBytes += size_t(wordCounts[i]) * 4;
        if (total > kMaxBytes || distinctBytes > kMaxBytes) return {};
    }
    for (const Rec& r : records) {
        if (r.module >= packed.size()) return {};
        const uint32_t sourceLength = r.sourceLength ? r.sourceLength : wordCounts[r.module] * 4;
        if (!sourceLength || sourceLength > kMaxSourceBytes) return {};
    }
    std::vector<uint8_t> file;
    file.resize(kHeaderBytes);
    put_le(file, packed.size(), 8);
    for (size_t i = 0; i < packed.size(); ++i) {
        put_le(file, wordCounts[i], 4);
        put_le(file, packed[i].size(), 4);
        file.insert(file.end(), packed[i].begin(), packed[i].end());
        while (file.size() % 4) file.push_back(0);
    }
    for (const Rec& r : records) {
        put_le(file, r.key, 8);
        put_le(file, r.vertex ? 1 : 0, 4);
        put_le(file, r.sourceLength ? r.sourceLength : wordCounts[r.module] * 4, 4);
        put_le(file, r.sourceLow, 8);
        put_le(file, r.sourceHigh, 8);
        put_le(file, r.used, 4);
        put_le(file, r.module, 4);
    }
    std::vector<uint8_t> header;
    header.insert(header.end(), kMagic, kMagic + 8);
    put_le(header, fingerprint, 8);
    put_le(header, file.size() - kHeaderBytes, 8);
    put_le(header, checksum(file.data() + kHeaderBytes, file.size() - kHeaderBytes), 8);
    put_le(header, records.size(), 8);
    memcpy(file.data(), header.data(), kHeaderBytes);
    return file;
}

bool parse(const std::vector<uint8_t>& file, uint64_t fingerprint, std::vector<Loc>& modules, std::vector<Rec>& records) {
    modules.clear();
    records.clear();
    if (file.size() < kHeaderBytes || file.size() > kMaxBytes) return false;
    if (memcmp(file.data(), kMagic, 8)) return false;
    size_t pos = 8;
    uint64_t stored = 0, length = 0, sum = 0, count = 0;
    if (!take_le(file, pos, stored, 8) || stored != fingerprint || !take_le(file, pos, length, 8) ||
        length != file.size() - kHeaderBytes || !take_le(file, pos, sum, 8) ||
        sum != checksum(file.data() + kHeaderBytes, file.size() - kHeaderBytes) || !take_le(file, pos, count, 8) ||
        count > kMaxModules)
        return false;
    uint64_t moduleCount = 0;
    if (!take_le(file, pos, moduleCount, 8) || moduleCount > kMaxModules) return false;
    size_t bytes = kHeaderBytes + 8;
    modules.reserve(size_t(moduleCount));
    for (uint64_t i = 0; i < moduleCount; ++i) {
        uint64_t words = 0, packed = 0;
        if (!take_le(file, pos, words, 4) || words < 5 || words > kMaxSpirvWords || !take_le(file, pos, packed, 4) ||
            !packed || packed > file.size() - pos)
            return false;
        bytes += size_t(words) * 4;
        if (bytes > kMaxBytes) return false;
        const size_t padded = (size_t(packed) + 3) & ~size_t(3);
        if (padded > file.size() - pos) return false;
        modules.push_back({pos, uint32_t(packed), uint32_t(words)});
        pos += padded;
    }
    records.reserve(size_t(count));
    std::unordered_set<uint64_t> seenKeys;
    bytes += size_t(count) * kRecordBytes;
    if (bytes > kMaxBytes) return false;
    for (uint64_t i = 0; i < count; ++i) {
        uint64_t key = 0, stage = 0, sourceLength = 0, low = 0, high = 0, usage = 0, module = 0;
        if (!take_le(file, pos, key, 8) || !take_le(file, pos, stage, 4) || stage > 1 ||
            !take_le(file, pos, sourceLength, 4) || !sourceLength || sourceLength > kMaxSourceBytes ||
            !take_le(file, pos, low, 8) || !take_le(file, pos, high, 8) || !take_le(file, pos, usage, 4) ||
            !take_le(file, pos, module, 4) || module >= modules.size() || !seenKeys.insert(key).second)
            return false;
        records.push_back({key, uint32_t(module), stage != 0, uint32_t(sourceLength), low, high, uint32_t(usage)});
    }
    return pos == file.size();
}
}

namespace gfx {
namespace {
struct Pending {
    bool vertex = false;
    std::vector<uint32_t> words;
    uint64_t seq = 0;
};
std::mutex g_m;
std::unordered_map<uint64_t, spirv_cache::Rec> g_index;
std::vector<spirv_cache::Loc> g_mods;
std::unordered_map<uint64_t, Pending> g_pending;
int g_fd = -1;
std::string g_path;
uint64_t g_fp = 0;
std::atomic<bool> g_opened{false};
uint64_t g_seq = 0;
uint32_t g_session = 0;
bool g_old_marks = false;
BackgroundCheckpoint& spirv_saver();

bool read_file(const std::string& path, std::vector<uint8_t>& out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || (size_t)n > spirv_cache::kMaxBytes) {
        fclose(f);
        return false;
    }
    out.resize(size_t(n));
    bool ok = fread(out.data(), 1, size_t(n), f) == (size_t)n;
    fclose(f);
    return ok;
}

bool write_atomic(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size() && fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok = fclose(f) == 0 && ok;
    if (ok && rename(tmp.c_str(), path.c_str()) == 0) return true;
    remove(tmp.c_str());
    return false;
}

bool install_index(std::vector<spirv_cache::Loc>&& mods, std::vector<spirv_cache::Rec>&& records) {
    int fd = ::open(g_path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    std::lock_guard lk(g_m);
    if (g_fd >= 0) close(g_fd);
    g_fd = fd;
    g_mods = std::move(mods);
    g_index.clear();
    for (auto& r : records) g_index[r.key] = r;
    return true;
}

bool unpack_packed(const uint8_t* packed, size_t packedSize, uint32_t words, std::vector<uint32_t>& out) {
    out.resize(words);
    uLongf length = uLongf(words) * 4;
    return uncompress(reinterpret_cast<Bytef*>(out.data()), &length, packed, uLong(packedSize)) == Z_OK &&
           length == uLongf(words) * 4 && spirv_cache::spirv_valid(out);
}

void mark_used(spirv_cache::Rec& r) {
    g_old_marks |= r.used + spirv_cache::kKeepSessions / 2 <= g_session;
    r.used = g_session;
}

void save_work() {
    std::vector<std::pair<uint64_t, Pending>> fresh;
    std::vector<spirv_cache::Rec> held;
    std::vector<spirv_cache::Loc> heldMods;
    uint32_t session;
    {
        std::lock_guard lk(g_m);
        if (g_pending.empty() && !g_old_marks) return;
        g_old_marks = false;
        session = g_session;
        fresh.assign(g_pending.begin(), g_pending.end());
        heldMods = g_mods;
        for (auto& [k, r] : g_index)
            if (r.used + spirv_cache::kKeepSessions > session) held.push_back(r);
    }
    platform::LowPriority low;
    std::sort(held.begin(), held.end(), [](const auto& a, const auto& b) { return a.used > b.used; });
    std::sort(fresh.begin(), fresh.end(), [](const auto& a, const auto& b) { return a.second.seq < b.second.seq; });
    std::vector<std::vector<uint8_t>> packed;
    std::vector<uint32_t> wordCounts;
    std::vector<spirv_cache::Rec> records;
    std::unordered_map<uint64_t, uint32_t> byDigest;
    size_t accounted = spirv_cache::kHeaderBytes + 8;
    auto add = [&](spirv_cache::Rec r, std::vector<uint8_t>&& bytes, uint32_t words) {
        const uint64_t digest = spirv_cache::checksum(bytes.data(), bytes.size());
        const auto same = byDigest.find(digest);
        const bool found = same != byDigest.end() && packed[same->second] == bytes;
        const size_t cost = spirv_cache::kRecordBytes + (found ? 0 : size_t(words) * 4);
        if (records.size() >= spirv_cache::kMaxModules || cost > spirv_cache::kMaxBytes - accounted) return;
        accounted += cost;
        r.module = found ? same->second : uint32_t(packed.size());
        if (!found) {
            byDigest[digest] = r.module;
            packed.push_back(std::move(bytes));
            wordCounts.push_back(words);
        }
        records.push_back(r);
    };
    size_t next = 0;
    auto add_held = [&](uint32_t since) {
        for (; next < held.size() && held[next].used >= since; next++) {
            const spirv_cache::Loc& loc = heldMods[held[next].module];
            std::vector<uint8_t> bytes(loc.packed);
            if (pread(g_fd, bytes.data(), loc.packed, (off_t)loc.offset) != (ssize_t)loc.packed) return false;
            add(held[next], std::move(bytes), loc.words);
        }
        return true;
    };
    if (!add_held(session)) return;
    for (auto& [key, p] : fresh) {
        uLongf size = compressBound(uLong(p.words.size() * 4));
        std::vector<uint8_t> bytes(size);
        if (compress2(bytes.data(), &size, reinterpret_cast<const Bytef*>(p.words.data()), uLong(p.words.size() * 4), 1) != Z_OK) continue;
        bytes.resize(size);
        spirv_cache::Rec r{key, 0, p.vertex};
        r.used = session;
        add(r, std::move(bytes), uint32_t(p.words.size()));
    }
    if (!add_held(0)) return;
    std::vector<uint8_t> bytes = spirv_cache::encode(packed, wordCounts, records, g_fp);
    if (bytes.empty() || !write_atomic(g_path, bytes)) return;
    std::vector<spirv_cache::Loc> mods;
    uint64_t offset = spirv_cache::kHeaderBytes + 8;
    for (size_t i = 0; i < packed.size(); ++i) {
        mods.push_back({offset + 8, uint32_t(packed[i].size()), wordCounts[i]});
        offset = mods[i].offset + ((packed[i].size() + 3) & ~size_t(3));
    }
    low.end();
    if (!install_index(std::move(mods), std::move(records))) return;
    std::lock_guard lk(g_m);
    for (auto& [key, p] : fresh) g_pending.erase(key);
}
BackgroundCheckpoint& spirv_saver() {
    static BackgroundCheckpoint saver(save_work);
    return saver;
}
}
void spirv_cache_open(const std::string& dir, uint64_t fingerprint) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    g_fp = fingerprint;
    g_path = dir + "/spirv5.bin";
    g_opened.store(true, std::memory_order_release);
    std::vector<uint8_t> bytes;
    std::vector<spirv_cache::Loc> mods;
    std::vector<spirv_cache::Rec> records;
    if (read_file(g_path, bytes) && spirv_cache::parse(bytes, g_fp, mods, records)) {
        install_index(std::move(mods), std::move(records));
        if (!g_index.empty()) LOG("[gfx] SPIR-V cache: %zu modules in %s", g_index.size(), g_path.c_str());
    }
}

bool spirv_cache_read(uint64_t hash, std::vector<uint32_t>& out) {
    std::vector<uint8_t> packedBuf;
    uint32_t words = 0;
    {
        std::lock_guard lk(g_m);
        auto pit = g_pending.find(hash);
        if (pit != g_pending.end()) {
            out = pit->second.words;
            return true;
        }
        auto it = g_index.find(hash);
        if (it == g_index.end() || g_fd < 0) return false;
        mark_used(it->second);
        const auto& loc = g_mods[it->second.module];
        packedBuf.resize(loc.packed);
        words = loc.words;
        if (pread(g_fd, packedBuf.data(), loc.packed, (off_t)loc.offset) != (ssize_t)loc.packed) return false;
    }
    if (unpack_packed(packedBuf.data(), packedBuf.size(), words, out)) return true;
    std::lock_guard lk(g_m);
    g_index.erase(hash);
    return false;
}

bool spirv_cache_known(uint64_t hash) {
    std::lock_guard lk(g_m);
    const auto it = g_index.find(hash);
    if (it == g_index.end()) return g_pending.count(hash) != 0;
    mark_used(it->second);
    return true;
}

void spirv_cache_session(uint32_t session) {
    std::lock_guard lk(g_m);
    g_session = session;
    for (auto& [key, r] : g_index)
        if (!r.used) r.used = session;
}

void spirv_cache_store(uint64_t hash, bool vertex, const std::vector<uint32_t>& spirv) {
    if (!g_opened.load(std::memory_order_acquire)) return;
    if (!spirv_cache::spirv_valid(spirv)) return;
    std::lock_guard lk(g_m);
    if (g_index.count(hash) || g_pending.count(hash)) return;
    g_pending[hash] = {vertex, spirv, g_seq++};
}

void spirv_cache_request_save() {
    if (g_opened.load(std::memory_order_acquire)) spirv_saver().request();
}

void spirv_cache_save_and_wait() {
    if (!g_opened.load(std::memory_order_acquire)) return;
    spirv_saver().request();
    spirv_saver().wait_idle();
}

size_t spirv_cache_pending() {
    std::lock_guard lk(g_m);
    return g_pending.size() + g_old_marks;
}
}
