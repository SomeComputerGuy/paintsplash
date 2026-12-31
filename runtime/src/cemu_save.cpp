#include "cemu_save.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <iterator>

#include "release.h"

namespace cemu_save {
namespace {

namespace fs = std::filesystem;

constexpr int kDepth = 9, kMostFolders = 4000;
constexpr size_t kSaveFile = 16 << 20, kProgress = 716, kSetup = 12, kSum = 8;

std::string small(std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

bool title_folder(const std::string& name) { return name.size() == 8 && name[0] == '1' && name.find_first_not_of("0123456789abcdef") == name.npos; }

uint64_t title_in(const std::string& folder) {
    const std::string name = small(folder);
    if (!title_folder(name)) return 0;
    const uint64_t title = 0x0005000000000000ull | strtoull(name.c_str(), nullptr, 16);
    release::Id id;
    return release::of_title(title, id) ? title : 0;
}

uint64_t title_of(const fs::path& at) {
    std::vector<fs::path> parts(at.begin(), at.end());
    for (auto it = parts.rbegin(); it != parts.rend(); ++it)
        if (const uint64_t title = title_in(it->string())) return title;
    return 0;
}

// TITLE/user/ACCOUNT of a game that is not this one
bool other_game(const fs::path& account) {
    const fs::path user = account.parent_path();
    const std::string title = small(user.parent_path().filename().string());
    return small(user.filename().string()) == "user" && title_folder(title) && !title_in(title);
}

// the large folders of an emulator that hold no saves
bool skipped(const std::string& folder) {
    static const char* const names[] = {"title", "sys", "content", "code", "shadercache", "graphicpacks", "gameprofiles", "resources", "screenshots"};
    const std::string name = small(folder);
    return name.starts_with(".") || std::any_of(std::begin(names), std::end(names), [&](const char* n) { return name == n; });
}

uint32_t crc32(const std::string& bytes, size_t n) {
    uint32_t c = ~0u;
    for (size_t i = 0; i < n; i++) {
        c ^= (uint8_t)bytes[i];
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
    }
    return ~c;
}

bool readable(const fs::path& file, std::string& bytes) {
    std::error_code e;
    if (fs::file_size(file, e) > kSaveFile || e) return false;
    std::ifstream in(file, std::ios::binary);
    bytes.assign(std::istreambuf_iterator<char>(in), {});
    return in.is_open() && !in.bad();
}

std::vector<fs::path> files_in(const fs::path& folder, bool any) {
    std::vector<fs::path> out;
    std::error_code e;
    for (fs::directory_iterator it(folder, e), end; !e && it != end; it.increment(e)) {
        std::error_code f;
        if (it->is_regular_file(f) && (any || save_name(it->path().filename().string()))) out.push_back(it->path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

struct Candidate {
    fs::path folder;
    uint64_t title;
    fs::file_time_type changed;
};

}  // namespace

bool save_name(const std::string& n) {
    return n == "cf.bin" || n == "pr.bin" || (n.size() == 10 && n.starts_with("data") && isdigit((unsigned char)n[4]) && isdigit((unsigned char)n[5]) && n.ends_with(".bin"));
}

// the game ends data00.bin with the CRC-32 of what stands before it, as text
bool whole(const std::string& name, const std::string& bytes) {
    if (name == "pr.bin") return bytes.size() == kProgress;
    if (name == "cf.bin") return bytes.size() == kSetup;
    if (!name.starts_with("data") || bytes.size() <= kSum || !bytes.starts_with("<Header")) return false;
    char* end = nullptr;
    const std::string sum = bytes.substr(bytes.size() - kSum);
    return strtoul(sum.c_str(), &end, 16) == crc32(bytes, bytes.size() - kSum) && !*end;
}

Found look(const fs::path& chosen, uint64_t title) {
    std::error_code e;
    fs::path top = fs::absolute(chosen, e).lexically_normal();
    if (!top.has_filename()) top = top.parent_path();
    std::vector<Candidate> all;
    std::deque<std::pair<fs::path, int>> open = {{top, 0}};
    for (int seen = 0; !open.empty() && seen < kMostFolders; seen++) {
        const auto [folder, depth] = open.front();
        open.pop_front();
        if (const fs::path data = folder / "data00.bin"; fs::is_regular_file(data, e) && !other_game(folder)) all.push_back({folder, title_of(folder), fs::last_write_time(data, e)});
        if (depth == kDepth) continue;
        std::error_code f;
        for (fs::directory_iterator it(folder, f), end; !f && it != end; it.increment(f)) {
            std::error_code g;
            if (it->is_directory(g) && !it->is_symlink(g) && !skipped(it->path().filename().string())) open.emplace_back(it->path(), depth + 1);
        }
    }
    Found found;
    if (all.empty()) return found;
    const auto rank = [&](const Candidate& c) { return c.title == title ? 2 : c.title ? 0 : 1; };
    std::sort(all.begin(), all.end(), [&](const Candidate& a, const Candidate& b) { return rank(a) != rank(b) ? rank(a) > rank(b) : a.changed > b.changed; });
    found.title = all[0].title;
    if (!rank(all[0])) {
        found.seen = Seen::OtherRegion;
        return found;
    }
    found.user = files_in(all[0].folder, false);
    if (all[0].title) found.common = files_in(all[0].folder.parent_path() / "common", true);
    std::string bytes;
    const bool good = std::all_of(found.user.begin(), found.user.end(), [&](const fs::path& f) { return readable(f, bytes) && whole(f.filename().string(), bytes); }) &&
                      std::all_of(found.common.begin(), found.common.end(), [&](const fs::path& f) { return readable(f, bytes); });
    found.seen = good ? Seen::Save : Seen::Damaged;
    return found;
}

}  // namespace cemu_save
