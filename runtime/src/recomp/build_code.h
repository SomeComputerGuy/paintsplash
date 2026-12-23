#pragma once
#include <atomic>
#include <cstddef>
#include <string>
#include <vector>

namespace recomp {

extern std::atomic<size_t> g_compile_done, g_compile_total;
extern std::atomic<unsigned> g_compile_progress;  // of 10000
extern std::atomic<bool> g_compile_cancel;

// recompiles the game with LLVM on the device into `outDir`, logging time and memory; "" or why not. `features` /
// `tune`: for another device's CPU (its cpuFeatures / cpuModel), "" for this one
std::string compile_code(const std::string& gameDir, const std::string& outDir, std::vector<std::string>& objects,
                         const std::string& features = "", const std::string& tune = "");

#ifdef _WIN32
bool compile_part(const std::string& gameDir, const std::string& outDir, const std::string& memory, size_t index);
#endif

}  // namespace recomp
