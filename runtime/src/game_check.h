#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace game_check {

struct Result {
    bool ran = false;
    bool list = false;
    bool known = false;
    bool same = false;
    bool cancelled = false;
    uint32_t listed = 0, missing = 0, damaged = 0, changed = 0;
    std::vector<std::string> names;
    bool complete() const { return ran && list && !missing && !damaged; }
};

using Progress = std::function<bool(uint64_t done, uint64_t total)>;

Result check(const std::string& gameDir, bool read, const Progress& progress = nullptr);

}
