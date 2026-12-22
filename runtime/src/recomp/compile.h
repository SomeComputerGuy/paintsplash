// Recompiling the game executable to AArch64 object files with LLVM: the device-side
// replacement for tools/recomp/recomp.py + the C compiler. Used by the app (first start) and by
// runtime/tools/recomp_llvm.cpp on a PC.
#pragma once
#include <algorithm>
#include <atomic>
#include <climits>
#include <cstddef>
#include <string>
#include <vector>

#include "codegen.h"

namespace recomp {

struct CompileOptions {
    std::string rpxPath;
    std::string opsBitcode;   // ops.c as LLVM bitcode
    std::string hooksText;    // the hooks*.txt files, concatenated
    std::string outDir;       // m_<hash>.o are written here (existing ones are kept: the hash names their content)
    std::string baseKey;      // what the code depends on besides its own instructions (code_base_key, loader.h)
    std::string cpu;          // target CPU ("" = the host's, e.g. on the device; "generic" for a PC build)
    std::string features;     // another device's CPU features (its host_features(): code made here for it; "" = ours)
    std::string tune;         // that device's CPU model, for scheduling only ("" = generic there)
    size_t perModule = 1500;  // guest functions per module (and object file)
    int optLevel = kDefaultOptLevel;  // LLVM -O2 or -O3
    unsigned jobs = 0;
    std::atomic<size_t>* modulesDone = nullptr;   // progress (optional)
    std::atomic<size_t>* modulesTotal = nullptr;  // set once the executable is analyzed
    std::atomic<bool>* cancel = nullptr;
    std::atomic<long>* peakKB = nullptr;
};

struct CompileResult {
    size_t functions = 0, modules = 0, instructions = 0, unhandled = 0;
    size_t localized = 0, localFallback = 0;  // functions with registers in locals, and those kept in the struct
    double seconds = 0;
    size_t compiled = 0;               // modules compiled now (the others were in the cache)
    unsigned jobs = 0;
    std::vector<std::string> objects;  // the object files of this code, in module order
};

inline size_t clamp_per_module(size_t perModule) { return perModule ? perModule : 1500; }

inline constexpr unsigned long long kJobBytes = 2461ull * 1024 * 1024 / 2;
inline constexpr unsigned long long kReserveBytes = 3ull << 30;

inline constexpr unsigned long long kFullBytes = 32ull << 20;
inline constexpr const char* kStorageFull = "storage full";

inline unsigned jobs_by_memory(unsigned long long availableBytes) {
    unsigned long long n = availableBytes > kReserveBytes ? (availableBytes - kReserveBytes) / kJobBytes : 0;
    return n ? (unsigned)std::min<unsigned long long>(n, UINT_MAX) : 1u;
}

inline unsigned jobs_by_ram_class(unsigned cores, unsigned long long totalBytes) {
    if (!cores) return 1u;
    return totalBytes < (7ull << 30) ? std::min(cores, 2u) : totalBytes < (14ull << 30) ? std::min(cores, 4u) : std::max(1u, cores - 1);
}

inline unsigned choose_jobs(unsigned cores, unsigned long long totalBytes, unsigned long long availableBytes) {
    return std::max(1u, std::min(jobs_by_ram_class(cores, totalBytes), jobs_by_memory(availableBytes)));
}

unsigned long long available_memory_bytes();
unsigned long long total_memory_bytes();

// true and `res` when all object files were written; else false and `err`
bool compile_game(const CompileOptions& opt, CompileResult& res, std::string& err);

bool compile_game_killable(const CompileOptions& opt, CompileResult& res, std::string& err);

// how many modules compile_game will produce (for progress)
size_t module_count(size_t functions, size_t perModule);

// the target features compile_game uses on this device (part of the code cache's key)
std::string host_features();
// this device's CPU model as LLVM names it (scheduling only)
std::string host_cpu_model();

}  // namespace recomp
