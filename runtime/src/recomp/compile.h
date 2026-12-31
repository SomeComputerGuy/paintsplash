// Recompiling the game executable to object files with LLVM. Used by the app (first start) and by
// runtime/tools/recomp_llvm.cpp on a PC.
#pragma once
#include <atomic>
#include <cstddef>
#include <string>
#include <vector>

#include "../game_functions.h"
#include "codegen.h"
#include "jobs.h"

namespace recomp {

struct CompileOptions {
    std::string rpxPath;
    std::string opsBitcode;   // ops.c as LLVM bitcode
    std::string hooksText = game_functions::kReplaced;  // addresses, as in hooks*.txt
    std::string outDir;       // the object files are written here, named by what they were made from and what they hold
    std::string baseKey;      // what the code depends on besides its own instructions (code_base_key, loader.h)
    std::string partKey;      // what an object depends on besides its LLVM IR and target (code_part_key, loader.h); "": none is kept
    std::string cpu;          // target CPU ("" = the host's, e.g. on the device; "generic" for a PC build)
    size_t moduleSize = 0;    // the most work (work_of, compile.cpp) in a module and object file; 0: kModuleSize
    int optLevel = kDefaultOptLevel;  // LLVM -O2 or -O3
    unsigned jobs = 0;
    bool tv = false;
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
    size_t kept = 0;                   // modules made again from changed sources with the same result
    unsigned jobs = 0;
    std::vector<std::string> objects;  // the object files of this code, in module order
};

inline constexpr size_t kModuleSize = 16000;

inline constexpr unsigned long long kFullBytes = 32ull << 20;
inline constexpr const char* kStorageFull = "storage full";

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
std::string host_processor();  // its name and features, for the log

}  // namespace recomp
