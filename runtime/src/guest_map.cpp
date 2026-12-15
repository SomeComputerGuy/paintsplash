#include "runtime.h"

#include "rpx_inflate.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace guestmap {
namespace {

constexpr uint32_t kRplFileInfo = 0x80000004;
constexpr uint64_t kMaxAggregateSize = 64ull << 20;

bool sectionBytes(const std::vector<uint8_t>& file, uint32_t offset, uint32_t size, uint32_t flags, std::vector<uint8_t>& out) {
    if ((uint64_t)offset + size > file.size()) return false;
    if (flags & kShfRplZlib) {
        if (size < 4) return false;
        uLongf dlen = be32(&file[offset]);
        if (dlen > kMaxUncompressedSize) return false;
        out.assign(dlen, 0);
        if (!inflate_exact(&file[offset + 4], size - 4, out.data(), dlen)) return false;
        return true;
    }
    if (size > kMaxUncompressedSize) return false;
    out.assign(file.begin() + offset, file.begin() + offset + size);
    return true;
}

struct RawSection {
    uint32_t nameOff = 0, type = 0, flags = 0, addr = 0, offset = 0, size = 0;
};

void derive(Layout& layout) {
    if (layout.cos.maxSize) {
        uint64_t end = (uint64_t)mem::kMem2Start + layout.cos.maxSize;
        layout.mem2Hi = end > kMem2DefaultEnd ? kMem2DefaultEnd : (uint32_t)end;
    } else {
        layout.mem2Hi = kMem2DefaultEnd;
    }
}

uint32_t appMaxSize(const std::string& xml, size_t appOpen) {
    size_t gt = xml.find('>', appOpen);
    if (gt == std::string::npos) return 0;
    int depth = 1;
    for (size_t p = gt + 1; depth > 0 && p < xml.size();) {
        size_t lt = xml.find('<', p);
        if (lt == std::string::npos) return 0;
        size_t end = xml.find('>', lt);
        if (end == std::string::npos) return 0;
        if (xml.compare(lt, 2, "</") == 0) {
            depth--;
        } else {
            if (depth == 1 && xml.compare(lt, 9, "<max_size") == 0
                && std::string(" \t\r\n/>").find(xml[lt + 9]) != std::string::npos) {
                size_t vlt = xml.find('<', end + 1);
                if (vlt == std::string::npos) return 0;
                return (uint32_t)strtoul(xml.substr(end + 1, vlt - end - 1).c_str(), nullptr, 16);
            }
            if (xml[end - 1] != '/') depth++;
        }
        p = end + 1;
    }
    return 0;
}

bool parseCos(const std::vector<uint8_t>& xmlBytes, Cos& out, std::string& err) {
    out = Cos{};
    if (xmlBytes.empty()) return err = "empty cos.xml", false;
    std::string xml(xmlBytes.begin(), xmlBytes.end());
    for (size_t p = xml.find("<!--"); p != std::string::npos; p = xml.find("<!--", p)) {
        size_t e = xml.find("-->", p + 4);
        if (e == std::string::npos) { xml.erase(p); break; }
        xml.erase(p, e + 3 - p);
    }
    size_t app = xml.find("<app");
    if (app == std::string::npos || app + 4 >= xml.size() || std::string(" \t\r\n/>").find(xml[app + 4]) == std::string::npos)
        return err = "cos.xml has no <app> element", false;
    out.maxSize = appMaxSize(xml, app);
    return true;
}

bool overlaps(uint64_t aLo, uint64_t aHi, uint64_t bLo, uint64_t bHi) { return aLo < bHi && bLo < aHi; }

}

bool parseRpx(const std::vector<uint8_t>& file, Layout& out, std::string& err) {
    out = Layout{};
    if (file.size() < 0x34 || memcmp(file.data(), "\x7F" "ELF\x01\x02", 6) != 0) return err = "not an RPX executable", false;
    uint32_t shoff = be32(&file[0x20]);
    uint16_t shentsize = be16(&file[0x2E]), shnum = be16(&file[0x30]), shstrndx = be16(&file[0x32]);
    if (!shnum || shstrndx >= shnum || shentsize < 40 || (uint64_t)shoff + (uint64_t)shnum * shentsize > file.size())
        return err = "corrupt section table", false;
    std::vector<RawSection> raw(shnum);
    for (uint32_t i = 0; i < shnum; i++) {
        size_t o = (size_t)shoff + (size_t)i * shentsize;
        raw[i].nameOff = be32(&file[o]);
        raw[i].type = be32(&file[o + 4]);
        raw[i].flags = be32(&file[o + 8]);
        raw[i].addr = be32(&file[o + 12]);
        raw[i].offset = be32(&file[o + 16]);
        raw[i].size = be32(&file[o + 20]);
    }
    std::vector<uint8_t> shstr;
    if (!sectionBytes(file, raw[shstrndx].offset, raw[shstrndx].size, raw[shstrndx].flags, shstr))
        return err = "corrupt section names", false;
    out.entry = be32(&file[0x18]);
    bool haveText = false;
    uint64_t textLo = 0, textHi = 0, retained = 0;
    size_t nameTotal = 0;
    if (raw.back().type != kRplFileInfo) return err = "corrupt RPL file info section", false;
    for (uint32_t i = 0; i < raw.size(); i++) {
        auto& s = raw[i];
        std::string name;
        if (!cstrAt(shstr, s.nameOff, nameTotal, name)) return err = "corrupt section names", false;
        if (s.type == kRplFileInfo && i + 1 == raw.size()) {
            std::vector<uint8_t> info;
            if (!sectionBytes(file, s.offset, s.size, s.flags, info) || info.size() < 0x5A || be32(&info[0]) != 0xCAFE0402)
                return err = "corrupt RPL file info section", false;
            out.sdaBase = be32(&info[0x24]);
            out.sda2Base = be32(&info[0x28]);
            out.stackSize = be32(&info[0x2C]);
            continue;
        }
        if (!s.size) continue;
        bool loadable = (s.flags & kShfAlloc) && s.addr >= kTextTableBase && s.addr < kSlotBase;
        if (!loadable) {
            if (s.type != kShtNobits && (uint64_t)s.offset + s.size > file.size()) return err = "corrupt section " + name, false;
            continue;
        }
        Section sec;
        sec.name = name;
        sec.addr = s.addr;
        sec.nobits = s.type == kShtNobits;
        if (sec.nobits) {
            if (s.size > kMaxUncompressedSize) return err = "corrupt compressed section " + name, false;
            sec.size = s.size;
        } else {
            if (!sectionBytes(file, s.offset, s.size, s.flags, sec.data))
                return err = "corrupt compressed section " + name, false;
            sec.size = (uint32_t)sec.data.size();
        }
        if (!sec.size) continue;
        retained += sec.size;
        if (retained > kMaxAggregateSize) return err = "RPX aggregate inflated size exceeds limit", false;
        if (name == ".text") {
            if (!haveText || sec.addr < textLo) textLo = sec.addr;
            haveText = true;
            textHi = std::max(textHi, (uint64_t)sec.addr + sec.size);
        }
        if (sec.nobits || sec.addr >= mem::kMem2Start) out.dataEnd = std::max(out.dataEnd, sec.addr + sec.size);
        out.sections.push_back(std::move(sec));
    }
    if (!haveText) return err = "no .text section", false;
    out.textLo = (uint32_t)textLo;
    out.textHi = (uint32_t)textHi;
    derive(out);
    return true;
}

bool loadCosBeside(const std::string& rpxPath, Layout& layout, std::string& err) {
    size_t slash = rpxPath.rfind('/');
    std::string path = (slash == std::string::npos ? std::string("cos.xml") : rpxPath.substr(0, slash + 1) + "cos.xml");
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        layout.cos = Cos{};
        derive(layout);
        return true;
    }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), {});
    if (!parseCos(bytes, layout.cos, err)) {
        layout.cos = Cos{};
        derive(layout);
        return false;
    }
    derive(layout);
    return true;
}

bool validate(const Layout& layout, std::string& err) {
    if (!layout.textHi || layout.textHi <= layout.textLo) return err = "missing .text range", false;
    static const uint32_t reserved[][2] = {
        {mem::kRuntimeStart, mem::kRuntimeEnd}, {kSlotBase, kSlotBase + kSlotSize},
    };
    for (auto& s : layout.sections) {
        uint64_t end = (uint64_t)s.addr + s.size;
        for (auto& r : reserved)
            if (overlaps(s.addr, end, r[0], r[1]))
                return err = "section " + s.name + " collides with a runtime-owned region", false;
        if (s.addr < mem::kMem2Start && end > (uint64_t)kTextAreaEnd)
            return err = "section " + s.name + " is outside the text area", false;
    }
    if (layout.dataEnd < mem::kMem2Start) return err = "loaded data ends below MEM2", false;
    if ((uint64_t)layout.mem2Hi <= (((uint64_t)layout.dataEnd + 0xFFF) & ~0xFFFull)) return err = "MEM2 end is not past the loaded data end", false;
    return true;
}

void apply(const Layout& layout, uint8_t* guestBase) {
    for (auto& s : layout.sections) {
        uint8_t* dst = guestBase + s.addr;
        if (s.nobits) memset(dst, 0, s.size);
        else memcpy(dst, s.data.data(), s.size);
    }
}

}
