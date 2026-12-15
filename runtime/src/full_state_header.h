// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace ss {
struct FullStateHeader {
    char magic[8];
    uint32_t version;
    uint32_t header_size;
    uint64_t created;
    char area[32];
    uint8_t build[16];
    uint64_t game_id;
    uint32_t cpu_size;
    uint32_t blocks;
    uint64_t raw_size;
    uint32_t controller = 0;
    uint32_t reserved = 0;
};
inline constexpr char kPsMagic[8] = {'P', 'S', 'H', 'D', 'S', 'T', 'A', 'T'};
inline constexpr uint32_t kBuildKindShift = 8;
inline constexpr uint32_t kBuildKindMask = 3u << kBuildKindShift;
inline constexpr uint32_t kKnownReservedBits = kBuildKindMask;
inline uint32_t build_kind(uint32_t reserved) { return (reserved & kBuildKindMask) >> kBuildKindShift; }
inline bool header_reserved_ok(uint32_t reserved) {
    return !(reserved & ~kKnownReservedBits) && build_kind(reserved) <= 2;
}
inline bool read_full_state_header(FILE* file, FullStateHeader& h, std::string& why) {
    h = {};
    if (fread(&h, sizeof h, 1, file) != 1 || memcmp(h.magic, kPsMagic, 8)) { why = "not a save state"; return false; }
    if (h.header_size != sizeof h) { why = "saved by another version"; return false; }
    if (h.controller > 2 || !header_reserved_ok(h.reserved)) { why = "invalid controller mode"; return false; }
    return true;
}
}
