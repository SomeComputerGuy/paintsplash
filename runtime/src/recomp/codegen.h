#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace recomp {

struct Program;
struct Hooks;
struct EmitStats;
struct LocalsStats;

constexpr int kDefaultOptLevel = 3;

struct ModuleProgress {
    std::atomic<float> share{0};
    std::atomic<double> generateFrom{0};
};

double process_seconds();
double module_share(const ModuleProgress& p, double seconds);

bool compile_module(const Program& prog, const Hooks& hooks, const std::vector<uint32_t>& functions, const std::string& opsBitcode,
                    const std::string& name, const std::string& cpu, const std::string& features, const std::string& tune, int optLevel,
                    const std::string& path, const std::function<bool(const std::string& ir)>& known, EmitStats& st, LocalsStats& ls,
                    ModuleProgress& progress, std::string& err);

}
