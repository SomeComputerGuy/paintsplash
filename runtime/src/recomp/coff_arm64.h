#pragma once
#include <llvm/ADT/BitmaskEnum.h>
#include <llvm/ExecutionEngine/JITLink/aarch64.h>
#include <llvm/Object/COFF.h>
#include <llvm/Support/Endian.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace coff_arm64 {

LLVM_ENABLE_BITMASK_ENUMS_IN_NAMESPACE();

constexpr llvm::jitlink::Edge::Kind kImageRelative = llvm::jitlink::aarch64::RequestTLSDescEntryAndTransformToPageOffset12 + 1;

inline const char* edge_name(llvm::jitlink::Edge::Kind k) { return k == kImageRelative ? "ImageRelative" : llvm::jitlink::aarch64::getEdgeKindName(k); }

inline llvm::Error bad(const llvm::object::COFFObjectFile& o, const std::string& why) {
    return llvm::make_error<llvm::StringError>(o.getFileName().str() + ": " + why, llvm::inconvertibleErrorCode());
}

inline int64_t take_bits(char* at, unsigned low, unsigned count) {
    const uint32_t w = llvm::support::endian::read32le(at), mask = ((1u << count) - 1) << low;
    llvm::support::endian::write32le(at, w & ~mask);
    return (w & mask) >> low;
}

inline llvm::Expected<std::pair<llvm::jitlink::Edge::Kind, int64_t>> edge_of(const llvm::object::COFFObjectFile& o, uint16_t type, char* at) {
    namespace a64 = llvm::jitlink::aarch64;
    using namespace llvm::COFF;
    using Found = std::pair<llvm::jitlink::Edge::Kind, int64_t>;
    switch (type) {
    case IMAGE_REL_ARM64_BRANCH26: return Found{a64::Branch26PCRel, llvm::SignExtend64<28>(take_bits(at, 0, 26) << 2)};
    case IMAGE_REL_ARM64_BRANCH19: return Found{a64::CondBranch19PCRel, llvm::SignExtend64<21>(take_bits(at, 5, 19) << 2)};
    case IMAGE_REL_ARM64_BRANCH14: return Found{a64::TestAndBranch14PCRel, llvm::SignExtend64<16>(take_bits(at, 5, 14) << 2)};
    case IMAGE_REL_ARM64_PAGEBASE_REL21:
    case IMAGE_REL_ARM64_REL21: {
        const int64_t low = take_bits(at, 29, 2), high = take_bits(at, 5, 19);
        return Found{type == IMAGE_REL_ARM64_REL21 ? a64::ADRLiteral21 : a64::Page21, llvm::SignExtend64<21>(high << 2 | low)};
    }
    case IMAGE_REL_ARM64_PAGEOFFSET_12A: return Found{a64::PageOffset12, take_bits(at, 10, 12)};
    case IMAGE_REL_ARM64_PAGEOFFSET_12L: {
        const unsigned shift = a64::getPageOffset12Shift(llvm::support::endian::read32le(at));
        return Found{a64::PageOffset12, take_bits(at, 10, 12) << shift};
    }
    case IMAGE_REL_ARM64_ADDR32NB: return Found{kImageRelative, (int32_t)llvm::support::endian::read32le(at)};
    case IMAGE_REL_ARM64_REL32: return Found{a64::Delta32, (int64_t)(int32_t)llvm::support::endian::read32le(at) - 4};
    case IMAGE_REL_ARM64_ADDR64: return Found{a64::Pointer64, (int64_t)llvm::support::endian::read64le(at)};
    default: return bad(o, "relocation type " + std::to_string(type) + " is not supported");
    }
}

inline llvm::Expected<std::unique_ptr<llvm::jitlink::LinkGraph>> read(llvm::MemoryBufferRef buffer, std::shared_ptr<llvm::orc::SymbolStringPool> names) {
    namespace jl = llvm::jitlink;
    using namespace llvm::COFF;
    auto file = llvm::object::COFFObjectFile::create(buffer);
    if (!file) return file.takeError();
    const llvm::object::COFFObjectFile& o = **file;
    if (o.getMachine() != IMAGE_FILE_MACHINE_ARM64) return bad(o, "not made for this processor");
    auto g = std::make_unique<jl::LinkGraph>(buffer.getBufferIdentifier().str(), std::move(names), llvm::Triple("aarch64-unknown-linux-gnu"),
                                             llvm::SubtargetFeatures(), edge_name);

    std::vector<jl::Block*> blocks(o.getNumberOfSections() + 1);
    std::vector<char*> contents(blocks.size());
    for (const llvm::object::SectionRef& ref : o.sections()) {
        const llvm::object::coff_section& s = *o.getCOFFSection(ref);
        if (s.Characteristics & (IMAGE_SCN_LNK_REMOVE | IMAGE_SCN_LNK_INFO | IMAGE_SCN_MEM_DISCARDABLE) || !s.SizeOfRawData) continue;
        auto name = o.getSectionName(&s);
        if (!name) return name.takeError();
        llvm::orc::MemProt may = llvm::orc::MemProt::Read;
        if (s.Characteristics & IMAGE_SCN_MEM_WRITE) may |= llvm::orc::MemProt::Write;
        if (s.Characteristics & IMAGE_SCN_MEM_EXECUTE) may |= llvm::orc::MemProt::Exec;
        jl::Section* to = g->findSectionByName(*name);
        if (!to) to = &g->createSection(g->allocateName(*name), may);
        else if (to->getMemProt() != may) return bad(o, "two kinds of section " + name->str());
        const size_t i = ref.getIndex() + 1;
        if (s.Characteristics & IMAGE_SCN_CNT_UNINITIALIZED_DATA) {
            blocks[i] = &g->createZeroFillBlock(*to, s.SizeOfRawData, llvm::orc::ExecutorAddr(), s.getAlignment(), 0);
        } else {
            llvm::ArrayRef<uint8_t> data;
            if (auto e = o.getSectionContents(&s, data)) return std::move(e);
            const llvm::MutableArrayRef<char> copy = g->allocateContent(llvm::ArrayRef<char>((const char*)data.data(), data.size()));
            contents[i] = copy.data();
            blocks[i] = &g->createMutableContentBlock(*to, copy, llvm::orc::ExecutorAddr(), s.getAlignment(), 0);
        }
        g->addAnonymousSymbol(*blocks[i], 0, 0, false, true);
    }

    std::vector<jl::Symbol*> symbols(o.getNumberOfSymbols());
    std::vector<uint8_t> selection(blocks.size());
    for (uint32_t i = 0; i < symbols.size();) {
        auto got = o.getSymbol(i);
        if (!got) return got.takeError();
        const llvm::object::COFFSymbolRef s = *got;
        const uint32_t at = i;
        i += 1 + s.getNumberOfAuxSymbols();
        const int32_t section = s.getSectionNumber();
        const bool shared = s.getStorageClass() == IMAGE_SYM_CLASS_EXTERNAL;
        if (section == IMAGE_SYM_ABSOLUTE || section == IMAGE_SYM_DEBUG) continue;
        auto name = o.getSymbolName(s);
        if (!name) return name.takeError();
        if (section == IMAGE_SYM_UNDEFINED) {
            if (!shared || s.getValue()) return bad(o, "symbol " + name->str() + " is not supported");
            symbols[at] = &g->addExternalSymbol(*name, 0, false);
            continue;
        }
        if ((size_t)section >= blocks.size()) return bad(o, "symbol " + name->str() + " is in no section");
        jl::Block* b = blocks[section];
        if (!b) continue;
        if (const auto* about = s.isSectionDefinition() ? s.getSectionDefinition() : nullptr) {
            selection[section] = about->Selection;
            symbols[at] = &g->addAnonymousSymbol(*b, 0, 0, false, true);
            continue;
        }
        if (s.getValue() > b->getSize()) return bad(o, "symbol " + name->str() + " is outside its section");
        const bool one_of_many = selection[section] && selection[section] != IMAGE_COMDAT_SELECT_NODUPLICATES;
        symbols[at] = &g->addDefinedSymbol(*b, s.getValue(), *name, 0, shared && one_of_many ? jl::Linkage::Weak : jl::Linkage::Strong,
                                           shared ? jl::Scope::Default : jl::Scope::Local, s.getComplexType() == IMAGE_SYM_DTYPE_FUNCTION, true);
    }

    for (const llvm::object::SectionRef& ref : o.sections()) {
        const size_t i = ref.getIndex() + 1;
        if (!contents[i]) continue;
        for (const llvm::object::RelocationRef& rel : ref.relocations()) {
            const llvm::object::coff_relocation& r = *o.getCOFFRelocation(rel);
            if (r.Type == IMAGE_REL_ARM64_ABSOLUTE) continue;
            const uint64_t at = rel.getOffset();
            if (at + (r.Type == IMAGE_REL_ARM64_ADDR64 ? 8 : 4) > blocks[i]->getSize()) return bad(o, "relocation outside its section");
            jl::Symbol* target = r.SymbolTableIndex < symbols.size() ? symbols[r.SymbolTableIndex] : nullptr;
            if (!target) return bad(o, "relocation without a symbol");
            auto edge = edge_of(o, r.Type, contents[i] + at);
            if (!edge) return edge.takeError();
            blocks[i]->addEdge(edge->first, (jl::Edge::OffsetT)at, *target, edge->second);
        }
    }
    return std::move(g);
}

inline void place(llvm::jitlink::LinkGraph& g, uint64_t base) {
    for (llvm::jitlink::Block* b : g.blocks())
        for (llvm::jitlink::Edge& e : b->edges()) {
            if (e.getKind() != kImageRelative) continue;
            e.setKind(llvm::jitlink::aarch64::Delta32);
            e.setAddend(e.getAddend() + (int64_t)((b->getAddress() + e.getOffset()).getValue() - base));
        }
}

}
