// RPX loading and function discovery (see program.h).
#include "program.h"
#include "decode.h"

#include "../gameid.h"
#include "../guest_map.h"
#include "../rpx_inflate.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace recomp {
namespace {

constexpr uint32_t SHT_SYMTAB = 2, SHT_RELA = 4, SHT_RPL_IMPORTS = 0x80000002u, SHT_RPL_FILEINFO = 0x80000004u;
constexpr uint32_t R_PPC_ADDR32 = 1, R_PPC_ADDR16_LO = 4, R_PPC_ADDR16_HI = 5, R_PPC_ADDR16_HA = 6, R_PPC_REL24 = 10;
constexpr size_t kMaxFileSize = 32u << 20, kMaxSectionSize = 32u << 20, kMaxInflatedTotal = 64u << 20;
constexpr uint32_t kMaxSections = 128, kMaxSymbols = 8192, kMaxRelocations = 500000;

using guestmap::be32;
using guestmap::be16;
int32_t sext(uint32_t v, int bits) { return (int32_t)(v << (32 - bits)) >> (32 - bits); }

struct Section {
    uint32_t nameOff, type, flags, addr, offset, fileSize, link, info;
    std::string name;
    std::vector<uint8_t> data;
};
struct Symbol {
    std::string name;
    uint32_t value;
    uint16_t shndx;
    uint8_t type;
    const Section* section = nullptr;
    std::string importLib;
    char importKind = 0;  // 'f' or 'd'
};

struct NameBudget {
    size_t total = 0;
};

bool read_name(const std::vector<uint8_t>& b, uint32_t off, NameBudget& budget, std::string& out) {
    return guestmap::cstrAt(b, off, budget.total, out);
}

// static target of a non-linking b/bc (0xFFFFFFFF if none)
uint32_t branch_target(uint32_t addr, uint32_t w) {
    uint32_t op = w >> 26;
    if (op == 18 && !(w & 1)) return (uint32_t)(sext(w & 0x03FFFFFC, 26) + (w & 2 ? 0 : (int32_t)addr));
    if (op == 16 && !(w & 1)) return (uint32_t)(sext(w & 0xFFFC, 16) + (w & 2 ? 0 : (int32_t)addr));
    return 0xFFFFFFFFu;
}

bool no_fallthrough(uint32_t w) {
    uint32_t op = w >> 26;
    if (op == 18) return !(w & 1);
    if (op == 16) return !(w & 1) && (w & 0x02800000u) == 0x02800000u;
    if (op == 19 && (((w >> 1) & 0x3FF) == 16 || ((w >> 1) & 0x3FF) == 528))
        return !(w & 1) && (w & 0x02800000u) == 0x02800000u;
    return false;
}

bool may_write_gpr(uint32_t w, uint32_t reg) {
    if (decode(w).kind == Kind::Unhandled) return true;
    const uint32_t op = w >> 26, rd = (w >> 21) & 31, ra = (w >> 16) & 31;
    switch (op) {
    case 4: {
        const uint32_t xo6 = (w >> 1) & 63;
        return (xo6 == 38 || xo6 == 39) && ra == reg;
    }
    case 7: case 8: case 12: case 13: case 14: case 15:
    case 32: case 34: case 40: case 42:
        return rd == reg;
    case 33: case 35: case 41: case 43:
        return rd == reg || ra == reg;
    case 46:
        return reg >= rd;
    case 20: case 21: case 23: case 24: case 25: case 26: case 27: case 28: case 29:
    case 37: case 39: case 45: case 49: case 51: case 53: case 55: case 57: case 61:
        return ra == reg;
    case 31: {
        const uint32_t xo = (w >> 1) & 1023;
        if (xo == 533 || xo == 597) return true;
        switch (xo) {
        case 0: case 4: case 32: case 54: case 86: case 144: case 150: case 151: case 215: case 246:
        case 278: case 407: case 467: case 470: case 512: case 535:
        case 598: case 599: case 662: case 663: case 725: case 727:
        case 854: case 918: case 982: case 983: case 1014:
            return false;
        case 24: case 26: case 28: case 60: case 124: case 183: case 247: case 284:
        case 316: case 412: case 439: case 444: case 476: case 536: case 567:
        case 631: case 695: case 759: case 792: case 824: case 922: case 954:
            return ra == reg;
        case 55: case 119: case 311: case 375:
            return rd == reg || ra == reg;
        default:
            return rd == reg;
        }
    }
    default:
        return false;
    }
}

const CodePatch* g_patch = nullptr;

}  // namespace

void set_code_patch(const CodePatch* p) { g_patch = p; }
const CodePatch* code_patch() { return g_patch; }

bool Program::load(const std::string& path, std::string& err, Program* baseOut) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return err = "cannot open " + path, false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || (size_t)n > kMaxFileSize) {
        fclose(f);
        return err = "RPX input exceeds size limit (" + path + ")", false;
    }
    std::vector<uint8_t> d((size_t)n);
    bool ok = n > 0 && fread(d.data(), 1, n, f) == (size_t)n;
    fclose(f);
    if (!ok) return err = "cannot read " + path, false;
    return load(d, err, baseOut);
}

bool Program::load(const std::vector<uint8_t>& file, std::string& err, Program* baseOut) {
    if (!parse(file, err)) return false;
    if (patch) {
        Program base;
        base.patch = nullptr;
        if (!base.load(file, err)) return false;
        std::set<uint32_t> all(entries.begin(), entries.end());
        all.insert(base.entries.begin(), base.entries.end());
        entries.assign(all.begin(), all.end());
        for (const auto& [addr, slot] : importCalls) {
            if (addr >= base.textLo && addr < base.textHi) {
                const uint32_t ow = base.word(addr);
                const uint32_t op = ow >> 26;
                const uint32_t xo = (ow >> 1) & 1023u;
                const bool wasLink = (ow & 1u) && (op == 18 || op == 16 || (op == 19 && (xo == 16 || xo == 528)));
                if (!wasLink) noLinkCalls.insert(addr);
            }
        }
        if (baseOut) *baseOut = std::move(base);
    }
    discover();
    return true;
}

bool Program::parse(const std::vector<uint8_t>& d, std::string& err) {
    if (d.size() < 0x34 || memcmp(d.data(), "\x7F" "ELF", 4) != 0) return err = "not an RPX executable", false;
    if (d.size() > kMaxFileSize) return err = "RPX input exceeds size limit", false;
    if (d[4] != 1 || d[5] != 2 || be16(&d[18]) != 20) return err = "not a 32-bit big-endian PowerPC RPX", false;
    sha256 = gameid::sha256_hex(d.data(), d.size());
    entry = be32(&d[0x18]);
    uint32_t shoff = be32(&d[0x20]);
    uint16_t shentsize = be16(&d[0x2E]), shnum = be16(&d[0x30]), shstrndx = be16(&d[0x32]);
    if (shnum > kMaxSections) return err = "RPX section count exceeds limit", false;
    if (shnum == 0 || shentsize < 40 || shstrndx >= shnum) return err = "corrupt section table", false;
    if ((uint64_t)shoff + (uint64_t)shnum * shentsize > d.size()) return err = "corrupt section table", false;
    NameBudget nameBudget;
    std::vector<Section> secs(shnum);
    size_t inflatedTotal = 0;
    for (uint32_t i = 0; i < shnum; i++) {
        size_t o = shoff + (size_t)i * shentsize;
        Section& s = secs[i];
        s.nameOff = be32(&d[o]);
        s.type = be32(&d[o + 4]);
        s.flags = be32(&d[o + 8]);
        s.addr = be32(&d[o + 12]);
        s.offset = be32(&d[o + 16]);
        s.fileSize = be32(&d[o + 20]);
        s.link = be32(&d[o + 24]);
        s.info = be32(&d[o + 28]);
        if (s.fileSize > kMaxSectionSize) return err = "RPX section exceeds size limit", false;
        if (s.type == guestmap::kShtNobits) {
            inflatedTotal += s.fileSize;
            if (inflatedTotal > kMaxInflatedTotal) return err = "RPX aggregate inflated size exceeds limit", false;
            continue;
        }
        if (s.fileSize == 0) continue;
        if ((uint64_t)s.offset + s.fileSize > d.size()) return err = "corrupt section", false;
        if (s.flags & guestmap::kShfRplZlib) {
            if (s.fileSize < 4) return err = "corrupt compressed section", false;
            uLongf size = be32(&d[s.offset]);
            if (size > kMaxSectionSize || size > kMaxInflatedTotal - inflatedTotal) return err = "RPX inflated section exceeds size limit", false;
            s.data.resize(size);
            if (!inflate_exact(&d[s.offset + 4], s.fileSize - 4, s.data.data(), size))
                return err = "corrupt compressed section", false;
        } else {
            s.data.assign(d.begin() + s.offset, d.begin() + s.offset + s.fileSize);
        }
        inflatedTotal += s.data.size();
        if (inflatedTotal > kMaxInflatedTotal) return err = "RPX aggregate inflated size exceeds limit", false;
    }
    for (auto& s : secs)
        if (!read_name(secs[shstrndx].data, s.nameOff, nameBudget, s.name)) return err = "corrupt section names", false;
    sdaBase = sda2Base = r2Const = r13Const = 0;
    for (auto& s : secs) {
        if (s.type == SHT_RPL_FILEINFO && s.data.size() >= 0x5A && be32(&s.data[0]) == 0xCAFE0402u) {
            sdaBase = be32(&s.data[0x24]);
            sda2Base = be32(&s.data[0x28]);
        }
    }
    const Section* text = nullptr;
    for (auto& s : secs)
        if (s.name == ".text") text = &s;
    if (!text) return err = "no .text section", false;
    textLo = text->addr;
    textHi = text->addr + ((uint32_t)text->data.size() & ~3u);
    std::vector<uint8_t> textBytes = text->data, cave;
    const CodePatch* pt = patch;  // (nullptr for the unpatched layout, compile.cpp)
    if (pt && pt->caveHi > pt->caveLo) {
        caveLo = pt->caveLo & ~3u;
        caveHi = (pt->caveHi + 3) & ~3u;
        if (caveHi > textLo) return err = "code cave overlaps .text", false;
        cave.assign(caveHi - caveLo, 0);
    }
    std::set<uint32_t> patched;
    if (pt)
        for (auto& w : pt->writes)
            for (size_t k = 0; k < w.bytes.size(); k++) {
                uint32_t a = w.addr + (uint32_t)k;
                if (a >= textLo && a < textHi) textBytes[a - textLo] = w.bytes[k], patched.insert(a & ~3u);
                else if (a >= caveLo && a < caveHi) cave[a - caveLo] = w.bytes[k];
            }
    words.resize(textBytes.size() / 4);
    for (size_t i = 0; i < words.size(); i++) words[i] = be32(&textBytes[4 * i]);
    caveWords.resize(cave.size() / 4);
    for (size_t i = 0; i < caveWords.size(); i++) caveWords[i] = be32(&cave[4 * i]);
    // code in the cave: what control flow reaches from the branches into it and the address-taken
    // entries (packs also write instructions as data, e.g. `.int 0x7CCC42E6` for mftb; data that is
    // never reached stays data and ends the functions before it)
    caveIsCode.assign(caveWords.size(), false);
    if (!caveWords.empty()) {
        std::vector<uint32_t> work;
        auto inCave = [&](uint32_t a) { return a >= caveLo && a < caveHi; };
        if (pt)
            for (uint32_t a : pt->entries)
                if (inCave(a)) work.push_back(a);
        for (size_t i = 0; i < words.size(); i++) {
            uint32_t a = textLo + 4 * (uint32_t)i, w = words[i], op = w >> 26, t = 0xFFFFFFFFu;
            if (op == 18) t = (uint32_t)(sext(w & 0x03FFFFFC, 26) + (w & 2 ? 0 : (int32_t)a));
            else if (op == 16) t = (uint32_t)(sext(w & 0xFFFC, 16) + (w & 2 ? 0 : (int32_t)a));
            if (inCave(t)) work.push_back(t);
        }
        while (!work.empty()) {
            uint32_t a = work.back() & ~3u;
            work.pop_back();
            for (; inCave(a) && !caveIsCode[(a - caveLo) >> 2]; a += 4) {
                caveIsCode[(a - caveLo) >> 2] = true;
                uint32_t w = caveWords[(a - caveLo) >> 2], op = w >> 26;
                if (op == 18 || op == 16) {
                    uint32_t t = op == 18 ? (uint32_t)(sext(w & 0x03FFFFFC, 26) + (w & 2 ? 0 : (int32_t)a))
                                          : (uint32_t)(sext(w & 0xFFFC, 16) + (w & 2 ? 0 : (int32_t)a));
                    if (inCave(t)) work.push_back(t);
                }
                if (no_fallthrough(w)) break;
            }
        }
    }

    // symbols
    std::vector<Symbol> syms;
    size_t symbolCount = 0;
    for (auto& s : secs)
        if (s.type == SHT_SYMTAB) symbolCount += s.data.size() / 16;
    if (symbolCount > kMaxSymbols) return err = "RPX symbol count exceeds limit", false;
    for (auto& s : secs) {
        if (s.type != SHT_SYMTAB) continue;
        if (s.link >= secs.size()) return err = "corrupt symbol table", false;
        const auto& strtab = secs[s.link].data;
        for (size_t j = 0; j + 16 <= s.data.size(); j += 16) {
            Symbol y;
            if (!read_name(strtab, be32(&s.data[j]), nameBudget, y.name)) return err = "corrupt symbol names", false;
            y.value = be32(&s.data[j + 4]);
            y.type = s.data[j + 12] & 0xF;
            y.shndx = be16(&s.data[j + 14]);
            if (y.shndx > 0 && y.shndx < secs.size()) y.section = &secs[y.shndx];
            if (y.section && y.section->type == SHT_RPL_IMPORTS) {
                size_t us = y.section->name.find('_');
                y.importLib = us == std::string::npos ? "" : y.section->name.substr(us + 1);
                y.importKind = y.section->name.size() > 1 ? y.section->name[1] : 0;
            }
            syms.push_back(y);
        }
    }
    for (auto& y : syms)
        if (!y.importLib.empty() && y.type != 3)  // not section symbols
            imports[y.value] = Import{y.importLib, y.name, y.importKind == 'f', 0};
    uint32_t n = 0;
    for (auto& [slot, imp] : imports)
        if (!imp.function) imp.dataAddr = guestmap::kDataImportBase + n++ * guestmap::kDataImportStride;
    if ((uint64_t)guestmap::kDataImportBase + (uint64_t)n * guestmap::kDataImportStride > guestmap::kHleFuncBase)
        return err = "too many data imports for the data import region", false;

    // relocations
    size_t relocTotal = 0;
    for (auto& s : secs)
        if (s.type == SHT_RELA) relocTotal += s.data.size() / 12;
    if (relocTotal > kMaxRelocations) return err = "RPX relocation count exceeds limit", false;
    std::map<uint32_t, std::vector<std::pair<uint32_t, bool>>> codeRefs;  // target -> (site, site in .text)
    for (auto& s : secs) {
        if (s.type != SHT_RELA) continue;
        if (s.info >= secs.size()) return err = "corrupt relocation section", false;
        const Section& target = secs[s.info];
        for (size_t k = 0; k + 12 <= s.data.size(); k += 12) {
            uint32_t off = be32(&s.data[k]), info = be32(&s.data[k + 4]);
            int32_t addend = (int32_t)be32(&s.data[k + 8]);
            uint32_t typ = info & 0xFF, si = info >> 8;
            if (si >= syms.size()) return err = "corrupt relocation symbol", false;
            if (target.name == ".text" && patched.count(off & ~3u)) continue;
            const Symbol& y = syms[si];
            if (!y.importLib.empty()) {
                if (typ == R_PPC_REL24) importCalls[off] = y.value;
                else if (target.name == ".text") {
                    auto it = imports.find(y.value);
                    uint32_t v = (it != imports.end() && !it->second.function ? it->second.dataAddr : y.value) + addend;
                    if (typ == R_PPC_ADDR16_HA) immOverride[off & ~3u] = (uint16_t)((v + 0x8000) >> 16);
                    else if (typ == R_PPC_ADDR16_LO) immOverride[off & ~3u] = (uint16_t)v;
                    else if (typ == R_PPC_ADDR16_HI) immOverride[off & ~3u] = (uint16_t)(v >> 16);
                }
                continue;
            }
            if (typ == R_PPC_REL24) {
                if (y.name == "$UNDEF") undefCalls.insert(off);
                continue;
            }
            uint32_t tgt = y.value + addend;
            if ((typ == R_PPC_ADDR32 || typ == R_PPC_ADDR16_LO || typ == R_PPC_ADDR16_HI || typ == R_PPC_ADDR16_HA) && y.shndx > 0 &&
                y.section && (target.flags & guestmap::kShfAlloc) && target.type != guestmap::kShtNobits && !target.data.empty()) {
                uint32_t n = typ == R_PPC_ADDR32 ? 4u : 2u;
                if (off < target.addr || (uint64_t)(off - target.addr) + n > target.data.size()) {
                    char buf[128];
                    snprintf(buf, sizeof buf, "RPX relocation at %08X lies outside section %s", off, target.name.c_str());
                    return err = buf, false;
                }
                uint32_t v = typ == R_PPC_ADDR32 ? tgt : typ == R_PPC_ADDR16_LO ? (tgt & 0xFFFF) : typ == R_PPC_ADDR16_HI ? tgt >> 16 : ((tgt + 0x8000) >> 16) & 0xFFFF;
                if (target.name == ".text" && off >= textLo && (uint64_t)(off - textLo) + n <= (uint64_t)words.size() * 4)
                    for (uint32_t b = 0; b < n; b++) {
                        uint32_t a = off + b - textLo;
                        uint32_t shift = 8 * (3 - (a & 3));
                        words[a >> 2] = (words[a >> 2] & ~(0xFFu << shift)) | (((v >> (8 * (n - 1 - b))) & 0xFF) << shift);
                    }
            }
            if (y.section && inText(tgt) && (typ == R_PPC_ADDR32 || typ == R_PPC_ADDR16_LO)) codeRefs[tgt].push_back({off, target.name == ".text"});
        }
    }

    // jump tables: a table of `b` right after the dispatching bctr, its address formed just before
    auto bRun = [&](uint32_t t) {
        uint32_t n = 0;
        while (inText(t + 4 * n) && (word(t + 4 * n) >> 26) == 18 && !(word(t + 4 * n) & 3)) n++;
        return n;
    };
    for (auto& [t, refs] : codeRefs) {
        bool near = false;
        for (auto& [site, inTextSec] : refs) near |= inTextSec && site >= t - 40 && site < t;
        if (!near || t < textLo || t - textLo < 4 || word(t - 4) != 0x4E800420u) continue;
        int count = -1;
        for (int k = 2; k < 12 && t - textLo >= 4u * k; k++) {
            uint32_t w = word(t - 4 * k);
            if ((w >> 26) == 10) { count = (int)(w & 0xFFFF) + 1; break; }
        }
        jumpTables[t - 4] = {t, count < 0 ? bRun(t) : (uint32_t)count, 4};
    }
    std::map<uint32_t, uint32_t> held;
    uint32_t prev = 0;
    for_each_word([&](uint32_t a, uint32_t w) {
        if (prev == 0x48000005u && (w & 0xFC1FFFFFu) == 0x7C0802A6u) held[(w >> 21) & 31] = a;
        prev = w;
        const uint32_t regionLo = a >= textLo ? textLo : caveLo;
        if (w != 0x4E800420u || jumpTables.count(a) || held.empty() || a - regionLo < 48) return;
        uint32_t t = 0, size = 0;
        int count = -1;
        for (uint32_t k = 1; k < 12; k++) {
            uint32_t v = word(a - 4 * k), u = word(a - 4 * k - 4);
            if (!size && (v >> 26) == 7) size = v & 0xFFFF;
            else if (count < 0 && ((v >> 26) == 10 || (v >> 26) == 11)) count = (int)(v & 0xFFFF) + 1;
            else if (!t && (v >> 26) == 14 && (u >> 26) == 15 && ((u >> 21) & 31) == ((v >> 21) & 31) &&
                     ((v >> 21) & 31) == ((v >> 16) & 31) && held.count((u >> 16) & 31))
                t = held[(u >> 16) & 31] + ((u & 0xFFFF) << 16) + (uint32_t)sext(v & 0xFFFF, 16);
        }
        if (t && size) jumpTables[a] = {t, count < 0 ? bRun(t) : (uint32_t)count, size};
    });
    // function entries: the entry point, call targets, address-taken code (minus jump tables)
    std::set<uint32_t> e = {entry};
    if (patch)
        for (uint32_t a : patch->entries)
            if (inText(a)) e.insert(a);
    for_each_word([&](uint32_t a, uint32_t w) {
        uint32_t op = w >> 26;
        if (op == 18 && (w & 1)) {
            if (importCalls.count(a) || undefCalls.count(a)) return;
            uint32_t t = (uint32_t)(sext(w & 0x03FFFFFC, 26) + (w & 2 ? 0 : (int32_t)a));
            if (inText(t)) e.insert(t);
        } else if (op == 16 && (w & 1)) {
            uint32_t t = (uint32_t)(sext(w & 0xFFFC, 16) + (w & 2 ? 0 : (int32_t)a));
            if (inText(t)) e.insert(t);
        }
    });
    std::set<uint32_t> tables;
    for (auto& [b, jt] : jumpTables) tables.insert(jt.table);
    for (auto& [t, refs] : codeRefs)
        if (!tables.count(t)) e.insert(t);
    entries.assign(e.begin(), e.end());
    return true;
}

uint32_t Program::funcOf(uint32_t a) const {
    auto it = std::upper_bound(entries.begin(), entries.end(), a);
    return it == entries.begin() ? 0 : *(it - 1);
}

uint32_t Program::funcEnd(uint32_t start) const {
    uint32_t regionEnd = textHi;
    if (start >= caveLo && start < caveHi) {  // a cave function ends where its instructions do
        regionEnd = start + 4;
        while (regionEnd < caveHi && caveIsCode[(regionEnd - caveLo) >> 2]) regionEnd += 4;
    }
    auto it = std::upper_bound(entries.begin(), entries.end(), start);
    return it == entries.end() || *it > regionEnd ? regionEnd : *it;
}

// branch targets that land inside another function become entries (tail calls)
void Program::discover() {
    fixpointRounds = 0;
    for (;;) {
        std::set<uint32_t> add;
        for_each_word([&](uint32_t a, uint32_t w) {
            uint32_t t = branch_target(a, w);
            if (t == 0xFFFFFFFFu || !inText(t) || std::binary_search(entries.begin(), entries.end(), t)) return;
            if (funcOf(t) != funcOf(a) || (t >= caveLo && t < caveHi) != (a >= caveLo && a < caveHi)) add.insert(t);
        });
        fixpointRounds++;
        if (add.empty()) break;
        std::set<uint32_t> all(entries.begin(), entries.end());
        all.insert(add.begin(), add.end());
        entries.assign(all.begin(), all.end());
    }
    std::set<uint32_t> live(entries.begin(), entries.end());
    for (auto& [b, jt] : jumpTables)
        for (uint32_t i = 0; i < jt.count; i++) live.insert(jt.table + jt.size * i);
    for (auto& [a, v] : importCalls) live.insert(a);
    for (uint32_t a : undefCalls) live.insert(a);
    for (auto& [a, v] : immOverride) live.insert(a);
    for (size_t i = 0; i < caveWords.size(); i++)
        if (caveIsCode[i]) live.insert(caveLo + 4 * (uint32_t)i);
    std::vector<uint32_t> work(live.begin(), live.end());
    while (!work.empty()) {
        uint32_t a = work.back();
        work.pop_back();
        if (!inText(a)) continue;
        uint32_t w = word(a);
        uint32_t t = importCalls.count(a) || undefCalls.count(a) ? 0xFFFFFFFFu : branch_target(a, w);
        if (t != 0xFFFFFFFFu && inText(t) && !live.count(t)) {
            live.insert(t);
            work.push_back(t);
        }
        if (!no_fallthrough(w) && inText(a + 4) && !live.count(a + 4)) {
            live.insert(a + 4);
            work.push_back(a + 4);
        }
    }
    dataWords.clear();
    for (size_t i = 0; i < words.size(); i++) {
        uint32_t a = textLo + 4 * (uint32_t)i;
        if (!live.count(a) && decode(words[i]).kind == Kind::Unhandled) dataWords.insert(a);
    }
    bool writesR2 = false, writesR13 = false;
    for_each_word([&](uint32_t a, uint32_t w) {
        if (dataWords.count(a)) return;
        if (may_write_gpr(w, 2)) writesR2 = true;
        if (may_write_gpr(w, 13)) writesR13 = true;
    });
    r2Const = (sda2Base && !writesR2) ? sda2Base : 0u;
    r13Const = (sdaBase && !writesR13) ? sdaBase : 0u;
}

void Program::forget_code() {
    words = std::vector<uint32_t>();
    caveWords = std::vector<uint32_t>();
    caveIsCode = std::vector<bool>();
    importCalls.clear();
    undefCalls.clear();
    immOverride.clear();
    jumpTables.clear();
    dataWords.clear();
}

}  // namespace recomp
