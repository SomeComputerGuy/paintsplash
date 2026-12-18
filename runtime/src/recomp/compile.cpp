// LLVM compile pipeline for the recompiled game (see compile.h).
#include "compile.h"

#include <llvm/Support/FileSystem.h>
#include <llvm/TargetParser/Host.h>

#if defined(__aarch64__) && defined(__linux__)
#include <sys/auxv.h>
#endif
#include <algorithm>
#include <functional>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <vector>

#include "../disc/crypto.h"
#include "../gameid.h"
#include "../release.h"
#include "codegen.h"
#include "emit.h"
#include "locals.h"
#include "program.h"

namespace recomp {

std::string host_cpu_model() { return llvm::sys::getHostCPUName().str(); }

std::string host_features() {
    std::string f;
#if defined(__aarch64__) && defined(__linux__)
    unsigned long hw = getauxval(AT_HWCAP);
    if (hw & (1UL << 8)) f += "+lse,";        // HWCAP_ATOMICS
    if (hw & (1UL << 9)) f += "+fullfp16,";   // HWCAP_FPHP
    if (hw & (1UL << 20)) f += "+dotprod,";   // HWCAP_ASIMDDP
    if (hw & (1UL << 15)) f += "+rcpc,";      // HWCAP_LRCPC
    if (hw & (1UL << 12)) f += "+rdm,";       // HWCAP_ASIMDRDM (bit 7 is CRC32)
    unsigned long hw2 = getauxval(AT_HWCAP2);
    static const bool sveOn = getenv("PAINTSPLASH_SVE") && atoi(getenv("PAINTSPLASH_SVE")) != 0;
    const bool sve = sveOn && (hw & (1UL << 22));  // HWCAP_SVE
    const bool sve2 = sve && (hw2 & (1UL << 1));  // HWCAP2_SVE2
    f += sve ? "+sve," : "-sve,";
    f += sve2 ? "+sve2," : "-sve2,";
    f += "-sme";
#else
    f += "-sve,-sve2,-sme";
#endif
    return f;
}

unsigned long long available_memory_bytes() {
#if defined(__linux__)
    {
        std::ifstream f("/proc/meminfo");
        std::string line;
        while (std::getline(f, line))
            if (line.rfind("MemAvailable:", 0) == 0) return strtoull(line.c_str() + 13, nullptr, 10) << 10;
    }
#endif
    return 0;
}

size_t module_count(size_t functions, size_t perModule) {
    perModule = clamp_per_module(perModule);
    return functions ? (functions - 1) / perModule + 1 : 0;
}

bool compile_game(const CompileOptions& opt, CompileResult& res, std::string& err) {
    auto t0 = std::chrono::steady_clock::now();
    unsigned jobs = opt.jobs ? opt.jobs : choose_jobs(std::thread::hardware_concurrency(), available_memory_bytes());
    res.jobs = jobs;
    Program prog;
    if (!prog.load(opt.rpxPath, err)) return false;
    if (!gameid::select(prog.sha256, prog.entry)) {
        err = "this game version is not supported (RPX sha256 " + prog.sha256 + ")";
        return false;
    }
    Hooks hooks;
    if (!hooks.parse(opt.hooksText, err)) return false;

    std::string cpu = opt.cpu.empty() ? "generic" : opt.cpu;
    std::string features = !opt.features.empty() ? opt.features : opt.cpu.empty() ? host_features() : "";
    std::string tune = !opt.features.empty() ? opt.tune : opt.cpu.empty() ? llvm::sys::getHostCPUName().str() : "";

    // Modules are cut at every perModule-th entry of the unpatched executable, so mod pack patches
    // (CodePatch) change only the modules that hold patched code; code caves get modules of their own.
    // Each module's object file is named by a hash of everything its code depends on: the cache keeps
    // the unchanged ones, and switching packs back finds the earlier objects.
    size_t perModule = clamp_per_module(opt.perModule);
    std::vector<uint32_t> cuts;
    {
        Program base;
        const Program* b = &prog;
        if (code_patch()) {
            base.patch = nullptr;
            if (!base.load(opt.rpxPath, err)) return false;
            b = &base;
        }
        for (size_t i = 0; i < b->entries.size(); i += perModule) cuts.push_back(b->entries[i]);
    }
    std::vector<std::vector<uint32_t>> modules(cuts.size());
    std::vector<uint32_t> caveFuncs;
    for (uint32_t a : prog.entries) {
        if (a >= prog.caveLo && a < prog.caveHi) {
            caveFuncs.push_back(a);
            continue;
        }
        auto it = std::upper_bound(cuts.begin(), cuts.end(), a);
        modules[(it == cuts.begin() ? 0 : it - cuts.begin() - 1)].push_back(a);
    }
    for (size_t i = 0; i < caveFuncs.size(); i += perModule)
        modules.emplace_back(caveFuncs.begin() + i, caveFuncs.begin() + std::min(caveFuncs.size(), i + perModule));
    modules.erase(std::remove_if(modules.begin(), modules.end(), [](auto& m) { return m.empty(); }), modules.end());
    std::vector<std::string> names(modules.size());
    for (size_t i = 0; i < modules.size(); i++) {
        std::string d = opt.baseKey + "\ncpu " + cpu + " " + features + " " + tune + " -O" + std::to_string(opt.optLevel) + "\n";
        auto put = [&](uint32_t v) { d.append((const char*)&v, 4); };
        auto isEntry = [&](uint32_t a) { return std::binary_search(prog.entries.begin(), prog.entries.end(), a); };
        if (getenv("PAINTSPLASH_PACK_TRACE") && atoi(getenv("PAINTSPLASH_PACK_TRACE")) && modules[i][0] >= prog.caveLo && modules[i][0] < prog.caveHi)
            d += "pack trace\n";  // emit.cpp, trace()
        for (uint32_t f : modules[i]) {
            uint32_t end = prog.funcEnd(f);
            put(f), put(end), put(prog.inText(end) && isEntry(end));
            for (uint32_t a = f; a < end; a += 4) {
                uint32_t w = prog.word(a), op = w >> 26;
                put(w);
                // targets outside the function: a call / tail call when they are entries, else a dispatch
                uint32_t t = 0xFFFFFFFFu;
                if (op == 18) t = (uint32_t)(((int32_t)((w & 0x03FFFFFC) << 6) >> 6) + (w & 2 ? 0 : (int32_t)a));
                else if (op == 16) t = (uint32_t)((int32_t)(int16_t)(w & 0xFFFC) + (w & 2 ? 0 : (int32_t)a));
                if (t != 0xFFFFFFFFu && (t < f || t >= end)) put(t), put(isEntry(t));
            }
        }
        uint8_t h[20];
        disc::sha1((const uint8_t*)d.data(), d.size(), h);
        char hex[48] = "m_";
        for (int k = 0; k < 20; k++) snprintf(hex + 2 + 2 * k, 3, "%02x", h[k]);
        names[i] = hex;
    }
    llvm::sys::fs::create_directories(opt.outDir);
    std::vector<size_t> todo;
    for (size_t i = 0; i < modules.size(); i++)
        if (!llvm::sys::fs::exists(opt.outDir + "/" + names[i] + ".o")) todo.push_back(i);
    if (opt.modulesTotal) *opt.modulesTotal = todo.size();
    std::atomic<size_t> next{0}, instructions{0}, unhandled{0}, localized{0}, localFallback{0};
    std::atomic<bool> failed{false};
    std::mutex errm;
    auto fail = [&](const std::string& why) {
        std::lock_guard<std::mutex> lk(errm);
        if (!failed.exchange(true)) err = why;
    };
    auto worker = [&] {
        for (size_t n; !failed && (n = next++) < todo.size();) {
            if (opt.cancel && *opt.cancel) return fail("cancelled");
            const size_t i = todo[n];
            EmitStats st;
            LocalsStats ls;
            std::string path = opt.outDir + "/" + names[i] + ".o", tmp = path + ".part", e;
            if (!compile_module(prog, hooks, modules[i], opt.opsBitcode, names[i], cpu, features, tune, opt.optLevel, tmp, st, ls, e)) return fail(e);
            if (llvm::sys::fs::rename(tmp, path)) return fail(std::string("cannot write ") + path);
            localized += ls.functions;
            localFallback += ls.fallback;
            instructions += st.instructions;
            unhandled += st.unhandled;
            if (opt.modulesDone) ++*opt.modulesDone;
        }
    };
    if (todo.empty()) jobs = 0;
    res.jobs = jobs;
    std::vector<std::thread> pool;
    for (unsigned j = 0; j < jobs; j++) pool.emplace_back(worker);
    for (auto& t : pool) t.join();
    res.functions = prog.entries.size();
    res.modules = modules.size();
    res.compiled = todo.size();
    for (auto& n : names) res.objects.push_back(n + ".o");
    res.instructions = instructions;
    res.unhandled = unhandled;
    res.localized = localized;
    res.localFallback = localFallback;
    res.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return !failed;
}

}  // namespace recomp
