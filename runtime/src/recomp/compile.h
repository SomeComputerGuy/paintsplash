// Recompiling the game executable to object files with LLVM: the device-side
// replacement for tools/recomp/recomp.py + the C compiler. Used by the app (first start) and by
// runtime/tools/recomp_llvm.cpp on a PC.
#pragma once
#include <atomic>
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
    size_t moduleSize = 0;    // the most work (work_of, compile.cpp) in a module and object file; 0: kModuleSize
    int optLevel = kDefaultOptLevel;  // LLVM -O2 or -O3
    unsigned jobs = 0;
    std::atomic<size_t>* modulesDone = nullptr;   // progress (optional)
    std::atomic<size_t>* modulesTotal = nullptr;  // set once the executable is analyzed
    std::atomic<unsigned>* progress = nullptr;
    std::atomic<bool>* cancel = nullptr;
    std::atomic<long>* peakKB = nullptr;
    std::vector<std::string> worker;
};

struct CompileResult {
    size_t functions = 0, modules = 0, instructions = 0, unhandled = 0;
    size_t localized = 0, localFallback = 0;  // functions with registers in locals, and those kept in the struct
    double seconds = 0;
    size_t compiled = 0;               // modules compiled now (the others were in the cache)
    unsigned jobs = 0;
    std::vector<std::string> objects;  // the object files of this code, in module order
};

inline constexpr size_t kModuleSize = 16000;
inline constexpr unsigned long long kModuleKB = 160 << 10, kWorkKB = 8;

inline constexpr unsigned long long kFullBytes = 32ull << 20;
inline constexpr const char* kStorageFull = "storage full";

inline unsigned choose_jobs(unsigned cores) { return cores > 1 ? cores - 1 : 1; }

unsigned long long available_memory_bytes();
unsigned long long total_memory_bytes();

// true and `res` when all object files were written; else false and `err`
bool compile_game(const CompileOptions& opt, CompileResult& res, std::string& err);

#ifdef _WIN32
bool compile_part(const CompileOptions& opt, size_t index, const std::string& memory);
#endif

bool compile_game_killable(const CompileOptions& opt, CompileResult& res, std::string& err);

// the target features compile_game uses on this device (part of the code cache's key)
std::string host_features();
// this device's CPU model as LLVM names it (scheduling only)
std::string host_cpu_model();

}  // namespace recomp
