#include "cemu_save.h"

#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <iterator>
#include <set>

#include "release.h"

namespace cemu_save {
namespace {

namespace fs = std::filesystem;

constexpr int kDepth = 16, kMostFolders = 4000;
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

// save/user, with the files right in it: Cemu has a folder for each account there
bool lies_as_ours(const fs::path& folder) { return small(folder.filename().string()) == "user" && small(folder.parent_path().filename().string()) == "save"; }

bool is_account(const std::string& name) { return name.size() == 8 && name[0] == '8' && name.find_first_not_of("0123456789abcdefABCDEF") == name.npos; }

// the large folders of an emulator that hold no saves, and what this program keeps beside its own save
bool skipped(const std::string& folder) {
    static const std::set<std::string> names = {"title", "sys", "content", "code", "shadercache", "graphicpacks", "gameprofiles", "resources", "screenshots", "save-latest", "save-restored"};
    const std::string name = small(folder);
    return (name.starts_with(".") && name != ".local" && name != ".var") || name.starts_with("save-kept-") || name.starts_with("save-before-import") || names.contains(name);
}

// the ways to Cemu's saves are looked at first: the home folder of a computer has more folders than are looked into
bool on_the_way(const std::string& folder) {
    static const std::set<std::string> names = {".local", "share", ".var", "app", "info.cemu.cemu", "data", "appdata", "roaming", "local", "library", "application support", "emulation", "saves", "cemu", "mlc01", "usr", "save", "00050000", "user"};
    const std::string name = small(folder);
    return names.contains(name) || is_account(name) || title_in(name);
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

struct Place {
    fs::path folder, real;  // real: without links
    int depth;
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

Found look(const fs::path& chosen, uint64_t title, const fs::path& present, const std::function<bool()>& stop) {
    std::error_code e;
    fs::path top = fs::absolute(chosen, e).lexically_normal();
    if (!top.has_filename()) top = top.parent_path();
    fs::path real = fs::canonical(top, e);
    if (e) real = top;
    Found found;
    std::vector<std::pair<Save, fs::file_time_type>> all;
    std::set<fs::path> known = {real};
    std::deque<Place> open = {{top, real, 0}};
    int seen = 0;
    for (; !open.empty() && seen < kMostFolders; seen++) {
        if (stop && stop()) return {};
        const Place at = open.front();
        open.pop_front();
        if (const fs::path data = at.folder / "data00.bin"; fs::is_regular_file(data, e) && !other_game(at.folder) && !other_game(at.real)) {
            if (std::error_code g; fs::equivalent(at.folder, present / "user", g)) {
                found.present = true;
                continue;
            }
            Save save{.folder = at.folder, .title = title_of(at.folder), .ours = lies_as_ours(at.real)};
            if (!save.title) save.title = title_of(at.real);
            for (const fs::path& f : {at.folder, at.real})
                if (save.account.empty() && is_account(f.filename().string())) save.account = f.filename().string();
            struct stat st{};
            if (!stat(data.string().c_str(), &st)) save.saved = st.st_mtime;
            all.emplace_back(std::move(save), fs::last_write_time(data, e));
        }
        if (at.depth == kDepth) continue;
        std::vector<Place> first;
        std::error_code f;
        for (fs::directory_iterator it(at.folder, f), end; !f && it != end; it.increment(f)) {
            std::error_code g;
            const fs::path name = it->path().filename();
            if (!it->is_directory(g) || skipped(name.string())) continue;
            Place in{it->path(), at.real / name, at.depth + 1};
            if (it->symlink_status(g).type() != fs::file_type::directory) in.real = fs::canonical(it->path(), g);
            if (g || !known.insert(in.real).second) continue;
            if (on_the_way(name.string())) first.push_back(std::move(in));
            else open.push_back(std::move(in));
        }
        open.insert(open.begin(), first.begin(), first.end());
    }
    found.cut_short = !open.empty();
    const auto rank = [&](const Save& s) { return s.title == title ? 2 : s.title ? 0 : 1; };
    std::sort(all.begin(), all.end(), [&](const auto& a, const auto& b) { return rank(a.first) != rank(b.first) ? rank(a.first) > rank(b.first) : a.second != b.second ? a.second > b.second : a.first.folder < b.first.folder; });
    std::string bytes;
    for (auto& [save, changed] : all) {
        save.user = files_in(save.folder, false);
        if (save.title) save.common = files_in(save.folder.parent_path() / "common", true);
        save.whole = std::all_of(save.user.begin(), save.user.end(), [&](const fs::path& f) { return readable(f, bytes) && whole(f.filename().string(), bytes); }) &&
                     std::all_of(save.common.begin(), save.common.end(), [&](const fs::path& f) { return readable(f, bytes); });
        found.saves.push_back(std::move(save));
    }
    return found;
}

}  // namespace cemu_save
