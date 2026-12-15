#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace guestmap {

constexpr uint32_t kMem2DefaultEnd = 0x50000000;
constexpr uint32_t kDataImportBase = 0xC1000000;
constexpr uint32_t kDataImportStride = 0x1000;
constexpr uint32_t kHleFuncBase = 0xC2000000;
constexpr uint32_t kSlotBase = 0xC0000000;
constexpr uint32_t kSlotSize = 0x00040000;
constexpr uint32_t kTextTableBase = 0x02000000;
constexpr uint32_t kTextAreaEnd = kTextTableBase + 0x0E000000;
constexpr uint32_t kShtNobits = 8, kShfAlloc = 0x2, kShfRplZlib = 0x08000000;
constexpr uint32_t kMaxUncompressedSize = 32u << 20;
constexpr size_t kMaxNameBytes = 1024, kMaxNameTotal = 1u << 20;
inline uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
inline uint16_t be16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
inline bool cstrAt(const std::vector<uint8_t>& b, uint32_t off, size_t& budgetTotal, std::string& out) {
    if (off >= b.size()) return false;
    size_t remaining = kMaxNameTotal - budgetTotal;
    size_t maximum = kMaxNameBytes < remaining ? kMaxNameBytes : remaining;
    size_t end = off;
    while (end < b.size() && end - off <= maximum && b[end]) end++;
    if (end >= b.size() || end - off > maximum) return false;
    budgetTotal += end - off;
    out.assign((const char*)&b[off], end - off);
    return true;
}

struct Section {
    std::string name;
    uint32_t addr = 0;
    uint32_t size = 0;
    bool nobits = false;
    std::vector<uint8_t> data;
};

struct Cos {
    uint32_t maxSize = 0;
};

struct Layout {
    uint32_t entry = 0;
    uint32_t sdaBase = 0;
    uint32_t sda2Base = 0;
    uint32_t stackSize = 0;
    std::vector<Section> sections;
    Cos cos;
    uint32_t textLo = 0, textHi = 0;
    uint32_t dataEnd = 0;
    uint32_t mem2Hi = kMem2DefaultEnd;
};

bool parseRpx(const std::vector<uint8_t>& file, Layout& out, std::string& err);
bool loadCosBeside(const std::string& rpxPath, Layout& layout, std::string& err);
bool validate(const Layout& layout, std::string& err);
void apply(const Layout& layout, uint8_t* guestBase);

}
