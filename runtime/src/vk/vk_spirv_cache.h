// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace gfx {
void spirv_cache_open(const std::string& dir, uint64_t fingerprint);
bool spirv_cache_read(uint64_t hash, std::vector<uint32_t>& out);
bool spirv_cache_known(uint64_t hash);
void spirv_cache_store(uint64_t hash, bool vertex, const std::vector<uint32_t>& spirv);
void spirv_cache_request_save();
void spirv_cache_save_and_wait();
size_t spirv_cache_pending();
}

namespace gfx::spirv_cache {
inline constexpr char kMagic[] = "PSVKSC04";
inline constexpr size_t kHeaderBytes = 40;
inline constexpr size_t kMaxBytes = 128u * 1024u * 1024u;
inline constexpr size_t kMaxSourceBytes = 4u * 1024u * 1024u;
inline constexpr size_t kMaxSpirvWords = 1024u * 1024u;
inline constexpr size_t kMaxModules = 65536;
inline constexpr size_t kRecordBytes = 40;
struct Loc {
    uint64_t offset = 0;
    uint32_t packed = 0, words = 0;
    uint64_t digest = 0;
};
struct Rec {
    uint64_t key = 0;
    uint32_t module = 0;
    bool vertex = false;
    uint32_t sourceLength = 0;
    uint64_t sourceLow = 0, sourceHigh = 0;
};
inline uint64_t checksum(const uint8_t* p, size_t n) {
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
inline uint64_t words_digest(const uint32_t* w, size_t n) { return checksum(reinterpret_cast<const uint8_t*>(w), n * 4); }
inline bool spirv_valid(const std::vector<uint32_t>& words) {
    if (words.size() < 5 || words.size() > kMaxSpirvWords || words[0] != 0x07230203 || words[1] != 0x00010300 || !words[3] ||
        words[3] > 0x400000 || words[4] != 0)
        return false;
    for (size_t i = 5; i < words.size();) {
        size_t length = words[i] >> 16;
        if (!length || length > words.size() - i) return false;
        i += length;
    }
    return words.size() > 5;
}
inline void put_le(std::vector<uint8_t>& out, uint64_t value, size_t bytes) {
    for (size_t i = 0; i < bytes; ++i) out.push_back(uint8_t(value >> (i * 8)));
}
inline bool take_le(const std::vector<uint8_t>& in, size_t& offset, uint64_t& value, size_t bytes) {
    if (offset > in.size() || bytes > in.size() - offset) return false;
    value = 0;
    for (size_t i = 0; i < bytes; ++i) value |= uint64_t(in[offset++]) << (i * 8);
    return true;
}
std::vector<uint8_t> encode(const std::vector<std::vector<uint8_t>>& packed,
                                   const std::vector<uint32_t>& wordCounts, const std::vector<Rec>& records,
                                   uint64_t fingerprint);
bool parse(const std::vector<uint8_t>& file, uint64_t fingerprint, std::vector<Loc>& modules,
                  std::vector<Rec>& records);
}
