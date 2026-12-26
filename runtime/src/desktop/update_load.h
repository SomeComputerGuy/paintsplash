#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>

#include "../update.h"

namespace desktop::update_load {

enum class Seen { Nothing, Newer, NoFile, Limited, Unreachable };
struct Check {
    Seen seen = Seen::Unreachable;
    int64_t again = 0;
    update::Release release;
};
Check check(const std::string& own, const update::Package& package, bool pre, int64_t not_before, const std::atomic<bool>& stop);

enum class Result { Done, Lost, Damaged, NotWritten };
bool holds(const std::filesystem::path& file, const update::Release& release);
Result load(const update::Release& release, const std::filesystem::path& to, std::atomic<uint64_t>& done, const std::atomic<bool>& stop);

}  // namespace desktop::update_load
