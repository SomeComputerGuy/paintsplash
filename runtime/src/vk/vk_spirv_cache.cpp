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

#include "../on_cores.h"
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
        put_le(file, 0, 4);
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
        modules.push_back({pos, uint32_t(packed), uint32_t(words), 0});
        pos += padded;
    }
    std::atomic<size_t> next{0};
    std::atomic<bool> good{true};
    on_cores([&] {
        for (size_t i; good && (i = next++) < modules.size();) {
            Loc& m = modules[i];
            std::vector<uint32_t> code(m.words);
            uLongf length = uLongf(m.words) * 4;
            if (uncompress(reinterpret_cast<Bytef*>(code.data()), &length, file.data() + m.offset, uLong(m.packed)) != Z_OK ||
                length != uLongf(m.words) * 4 || !spirv_valid(code))
                good = false;
            else
                m.digest = words_digest(code.data(), code.size());
        }
    });
    if (!good) return false;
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
        records.push_back({key, uint32_t(module), stage != 0, uint32_t(sourceLength), low, high});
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

void save_work() {
    std::vector<std::pair<uint64_t, Pending>> fresh;
    {
        std::lock_guard lk(g_m);
        fresh.reserve(g_pending.size());
        for (auto& [k, v] : g_pending) fresh.push_back({k, v});
    }
    if (fresh.empty()) return;
    platform::LowPriority low;
    std::vector<std::vector<uint8_t>> packed;
    std::vector<uint32_t> wordCounts;
    std::vector<spirv_cache::Rec> records;
    std::vector<spirv_cache::Loc> mods;
    std::unordered_map<uint64_t, uint32_t> byDigest;
    {
        std::lock_guard lk(g_m);
        mods = g_mods;
        for (auto& [k, r] : g_index) records.push_back(r);
    }
    for (size_t i = 0; i < mods.size(); ++i) {
        packed.emplace_back(mods[i].packed);
        if (pread(g_fd, packed.back().data(), mods[i].packed, (off_t)mods[i].offset) != (ssize_t)mods[i].packed) return;
        wordCounts.push_back(mods[i].words);
        byDigest.emplace(mods[i].digest, uint32_t(i));
    }
    std::unordered_set<uint64_t> haveKey;
    for (auto& r : records) haveKey.insert(r.key);
    std::sort(fresh.begin(), fresh.end(), [](const auto& a, const auto& b) { return a.second.seq < b.second.seq; });
    size_t accounted = spirv_cache::kHeaderBytes + 8 + records.size() * spirv_cache::kRecordBytes;
    for (uint32_t wc : wordCounts) accounted += size_t(wc) * 4;
    std::unordered_set<uint64_t> savedKeys;
    for (auto& [key, p] : fresh) {
        if (haveKey.count(key)) { savedKeys.insert(key); continue; }
        uint64_t digest = spirv_cache::words_digest(p.words.data(), p.words.size());
        uint32_t module = 0;
        bool found = false;
        auto it = byDigest.find(digest);
        if (it != byDigest.end()) {
            std::vector<uint32_t> words;
            if (unpack_packed(packed[it->second].data(), packed[it->second].size(), wordCounts[it->second], words) &&
                words == p.words) {
                module = it->second;
                found = true;
            }
        }
        std::vector<uint8_t> comp;
        if (!found) {
            uLongf size = compressBound(uLong(p.words.size() * 4));
            comp.resize(size);
            if (compress2(comp.data(), &size, reinterpret_cast<const Bytef*>(p.words.data()), uLong(p.words.size() * 4), 1) != Z_OK)
                continue;
            comp.resize(size);
        }
        const size_t cost = spirv_cache::kRecordBytes + (found ? 0 : size_t(p.words.size()) * 4);
        if (records.size() >= spirv_cache::kMaxModules || cost > spirv_cache::kMaxBytes - accounted) { savedKeys.insert(key); continue; }
        if (!found) {
            module = uint32_t(packed.size());
            byDigest.emplace(digest, module);
            packed.push_back(std::move(comp));
            wordCounts.push_back(uint32_t(p.words.size()));
            mods.push_back({0, 0, uint32_t(p.words.size()), digest});
        }
        accounted += cost;
        records.push_back({key, module, p.vertex});
        haveKey.insert(key);
        savedKeys.insert(key);
    }
    std::vector<uint8_t> bytes = spirv_cache::encode(packed, wordCounts, records, g_fp);
    if (bytes.empty() || !write_atomic(g_path, bytes)) return;
    uint64_t offset = spirv_cache::kHeaderBytes + 8;
    for (size_t i = 0; i < mods.size(); ++i) {
        mods[i].offset = offset + 8;
        mods[i].packed = uint32_t(packed[i].size());
        offset = mods[i].offset + ((packed[i].size() + 3) & ~size_t(3));
    }
    low.end();
    if (!install_index(std::move(mods), std::move(records))) return;
    std::lock_guard lk(g_m);
    for (uint64_t key : savedKeys) g_pending.erase(key);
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
        const auto& loc = g_mods[it->second.module];
        packedBuf.resize(loc.packed);
        words = loc.words;
        if (pread(g_fd, packedBuf.data(), loc.packed, (off_t)loc.offset) != (ssize_t)loc.packed) return false;
    }
    return unpack_packed(packedBuf.data(), packedBuf.size(), words, out);
}

bool spirv_cache_known(uint64_t hash) {
    std::lock_guard lk(g_m);
    return g_index.count(hash) != 0 || g_pending.count(hash) != 0;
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
    return g_pending.size();
}
}
