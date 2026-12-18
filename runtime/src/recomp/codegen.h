#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace recomp {

struct Program;
struct Hooks;
struct EmitStats;
struct LocalsStats;

constexpr int kDefaultOptLevel = 3;

bool compile_module(const Program& prog, const Hooks& hooks, const std::vector<uint32_t>& functions, const std::string& opsBitcode,
                    const std::string& name, const std::string& cpu, const std::string& features, const std::string& tune, int optLevel,
                    const std::string& path, EmitStats& st, LocalsStats& ls, std::string& err);

}
