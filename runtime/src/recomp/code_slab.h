#pragma once
#ifdef __aarch64__
#include "coff_arm64.h"
#else
#include <llvm/ExecutionEngine/JITLink/x86_64.h>
#endif
#include <llvm/ExecutionEngine/Orc/MemoryMapper.h>
#include <llvm/ExecutionEngine/Orc/ObjectLinkingLayer.h>

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

namespace code_slab {

class Slab {
public:
    bool reserve(size_t size, bool far_away = false) {
        constexpr uintptr_t kStep = 16u << 20, kReach = 0x70000000;
        const uintptr_t exe = (uintptr_t)GetModuleHandleW(nullptr) & ~(kStep - 1);
        for (uintptr_t d = far_away ? uintptr_t(64) << 30 : kStep; d < (far_away ? uintptr_t(128) << 30 : kReach - size); d += kStep) {
            const uintptr_t below = exe > d + size ? exe - d - size : 0, above = exe + d;
            for (uintptr_t at : {below, above})
                if (at && (base_ = (uintptr_t)VirtualAlloc((void*)at, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE))) {
                    size_ = size;
                    return true;
                }
        }
        base_ = (uintptr_t)VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        size_ = base_ ? size : 0;
        return base_ != 0;
    }
    uintptr_t base() const { return base_; }
    size_t size() const { return size_; }
    void add(const RUNTIME_FUNCTION& f) {
        std::lock_guard<std::mutex> lk(m_);
        table_.push_back(f);
    }
    bool register_unwind_data() {
        std::sort(table_.begin(), table_.end(), [](const RUNTIME_FUNCTION& a, const RUNTIME_FUNCTION& b) { return a.BeginAddress < b.BeginAddress; });
        return table_.empty() || RtlAddFunctionTable(table_.data(), (DWORD)table_.size(), base_);
    }
    size_t functions() const { return table_.size(); }

private:
    uintptr_t base_ = 0;
    size_t size_ = 0;
    std::mutex m_;
    std::vector<RUNTIME_FUNCTION> table_;
};

class Mapper : public llvm::orc::InProcessMemoryMapper {
public:
    Mapper(size_t page, Slab& slab) : InProcessMemoryMapper(page), slab_(slab) {}
    static llvm::Expected<std::unique_ptr<Mapper>> Create(Slab& slab) { return std::make_unique<Mapper>(4096, slab); }
    void reserve(size_t bytes, OnReservedFunction done) override {
        if (used_ || bytes > slab_.size()) return done(llvm::make_error<llvm::StringError>("no room for the game code", llvm::inconvertibleErrorCode()));
        used_ = true;
        done(llvm::orc::ExecutorAddrRange(llvm::orc::ExecutorAddr(slab_.base()), slab_.size()));
    }
    void release(llvm::ArrayRef<llvm::orc::ExecutorAddr>, OnReleasedFunction done) override { done(llvm::Error::success()); }

private:
    Slab& slab_;
    bool used_ = false;
};

class Plugin : public llvm::orc::ObjectLinkingLayer::Plugin {
public:
    explicit Plugin(Slab& slab) : slab_(slab) {}
    void modifyPassConfig(llvm::orc::MaterializationResponsibility&, llvm::jitlink::LinkGraph&, llvm::jitlink::PassConfiguration& cfg) override {
        namespace jl = llvm::jitlink;
#ifdef __aarch64__
        cfg.PreFixupPasses.push_back([this](jl::LinkGraph& g) {
            coff_arm64::place(g, slab_.base());
            return llvm::Error::success();
        });
#else
        cfg.PostPrunePasses.push_back([](jl::LinkGraph& g) {
            constexpr auto kCoffPCRel32 = jl::x86_64::FirstPlatformRelocation;
            for (jl::Block* b : g.blocks()) {
                if (b->isZeroFill()) continue;
                const llvm::ArrayRef<char> code = b->getContent();
                for (jl::Edge& e : b->edges()) {
                    if (e.getKind() != kCoffPCRel32 || e.getTarget().isDefined() || e.getOffset() < 1) continue;
                    const uint8_t op = (uint8_t)code[e.getOffset() - 1];
                    if (op == 0xE8 || op == 0xE9) e.setKind(jl::x86_64::BranchPCRel32);
                }
            }
            jl::x86_64::GOTTableManager got(g);
            jl::x86_64::PLTTableManager plt(g, got);
            jl::visitExistingEdges(g, got, plt);
            return llvm::Error::success();
        });
        cfg.PreFixupPasses.push_back(jl::x86_64::optimizeGOTAndStubAccesses);
#endif
        cfg.PostFixupPasses.push_back([this](jl::LinkGraph& g) {
            if (jl::Section* s = g.findSectionByName(".pdata"))
                for (jl::Block* b : s->blocks()) {
                    const llvm::ArrayRef<char> data = b->getContent();
                    for (size_t i = 0; i + sizeof(RUNTIME_FUNCTION) <= data.size(); i += sizeof(RUNTIME_FUNCTION)) {
                        RUNTIME_FUNCTION f;
                        memcpy(&f, data.data() + i, sizeof f);
                        slab_.add(f);
                    }
                }
            return llvm::Error::success();
        });
    }
    llvm::Error notifyFailed(llvm::orc::MaterializationResponsibility&) override { return llvm::Error::success(); }
    llvm::Error notifyRemovingResources(llvm::orc::JITDylib&, llvm::orc::ResourceKey) override { return llvm::Error::success(); }
    void notifyTransferringResources(llvm::orc::JITDylib&, llvm::orc::ResourceKey, llvm::orc::ResourceKey) override {}

private:
    Slab& slab_;
};

}  // namespace code_slab
