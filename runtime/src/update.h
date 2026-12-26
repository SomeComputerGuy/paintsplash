#pragma once
#include <cstdint>
#include <string>

namespace update {

inline constexpr uint64_t kMost = 400ull << 20;
extern const char* const kLatestPage;
extern const char* const kLatest;
extern const char* const kAll;

struct Package {
    std::string name, ending, code;
};

enum class Found { Nothing, Newer, NoFile, Unreadable };
enum class Prepares { No, Whole, Unknown };

struct Release {
    std::string version, url, sha256, notes;
    uint64_t size = 0;
    Prepares prepares = Prepares::Unknown;
};

bool allowed(const std::string& url);
std::string tag_of(const std::string& page);
bool newer(const std::string& version, const std::string& than);
Found find(const std::string& json, const std::string& own, const Package& package, bool pre, Release& release);
int64_t again_at(int64_t now, int64_t retry_after, int64_t remaining, int64_t reset);

}
