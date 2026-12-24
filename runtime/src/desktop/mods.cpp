#include "mods.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>

#include "../android/unpack.h"
#include "../packs.h"
#include "../release.h"
#include "../runtime.h"
#include "../savestate.h"
#include "../ui/texts.h"
#include "options.h"

namespace desktop::mods {
namespace {

namespace fs = std::filesystem;
using ui::text;

struct Loaded {
    std::string packs, code;
    bool task_perf = true;
};

fs::path g_packs;
std::string g_game;
Loaded g_loaded;
std::map<std::string, About> g_about;

std::string small(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::vector<std::string> parts(const std::string& line) {
    std::vector<std::string> out = {""};
    for (char c : line)
        if (c == '\t') out.emplace_back();
        else out.back() += c;
    return out;
}

std::vector<fs::path> files_in(const fs::path& dir) {
    std::vector<fs::path> out;
    std::error_code e;
    for (fs::recursive_directory_iterator it(dir, e), end; !e && it != end; it.increment(e))
        if (it->is_regular_file(e)) out.push_back(it->path().lexically_relative(dir));
    return out;
}

fs::path named(const fs::path& dir, const char* name, bool folder) {
    std::error_code e;
    for (fs::directory_iterator it(dir, e), end; !e && it != end; it.increment(e))
        if (small(it->path().filename().string()) == name && it->is_directory(e) == folder) return it->path();
    return {};
}

void write(const std::vector<Pack>& packs) {
    std::error_code e;
    fs::create_directories(g_packs, e);
    std::ofstream out(g_packs / "enabled.txt", std::ios::trunc);
    for (const Pack& p : packs)
        if (p.on) out << "pack\t" << p.folder << "\n";
    for (const Pack& p : packs)
        for (const auto& [category, preset] : p.chosen) out << "preset\t" << p.folder << "\t" << category << "\t" << preset << "\n";
}

std::string selection(const Pack& p) {
    std::string out;
    for (const auto& [category, preset] : p.chosen) out += category + "\t" + preset + "\n";
    return out;
}

Loaded now() {
    Loaded l;
    for (const Pack& p : all()) {
        if (!p.on) continue;
        std::error_code e;
        const std::string one = p.folder + "\n" + selection(p);
        l.packs += one + std::to_string((long long)fs::last_write_time(g_packs / p.folder, e).time_since_epoch().count()) + "\n";
        if (about(p).groups) l.code += one;
    }
    l.task_perf = options::number("cs_task_perf", 1);
    return l;
}

void find(const fs::path& dir, std::vector<fs::path>& rules, std::vector<fs::path>& contents) {
    const bool has = !named(dir, "rules.txt", false).empty();
    if (has) rules.push_back(dir);
    std::error_code e;
    for (fs::directory_iterator it(dir, e), end; !e && it != end; it.increment(e)) {
        if (!it->is_directory(e)) continue;
        if (!has && small(it->path().filename().string()) == "content") contents.push_back(it->path());
        else find(it->path(), rules, contents);
    }
}

std::string clean(std::string n) {
    for (char& c : n)
        if (!std::isalnum((unsigned char)c) && !strchr("._ -", c)) c = '_';
    n.erase(0, std::min(n.find_first_not_of(' '), n.size()));
    n.erase(n.find_last_not_of(' ') + 1);
    return n.empty() || n[0] == '.' ? "pack" + n : n;
}

std::string rules_text(std::string name, std::string archive) {
    std::replace(name.begin(), name.end(), '"', '\'');
    std::replace(archive.begin(), archive.end(), '\n', ' ');
    std::ostringstream out;
    out << "[Definition]\ntitleIds = " << std::hex << std::uppercase;
    const char* between = "";
    for (const release::Id id : {release::Id::CS_JPN, release::Id::CS_USA, release::Id::CS_EUR}) {
        out << std::exchange(between, ",");
        out.width(16);
        out.fill('0');
        out << release::title_of(id);
    }
    out << "\nname = \"" << name << "\"\ndescription = Game files from " << archive << "\nversion = 6\n";
    return out.str();
}

bool install(const fs::path& from, const std::string& name, const std::string& rules) {
    std::error_code e;
    if (!rules.empty()) {
        std::ofstream out(from / "rules.txt", std::ios::binary);
        out << rules;
        if (!out.flush()) return false;
    }
    fs::remove_all(g_packs / name, e);
    fs::rename(from, g_packs / name, e);
    return !e;
}

int by_game_files(const fs::path& from, const fs::path& to) {
    std::map<std::string, std::vector<std::string>> game;
    for (const fs::path& f : files_in(fs::path(g_game) / "content")) game[small(f.filename().string())].push_back(f.generic_string());
    int placed = 0;
    for (const fs::path& f : files_in(from)) {
        const auto same = game.find(small(f.filename().string()));
        if (same == game.end()) continue;
        std::string match;
        for (std::string end = small(f.generic_string());;) {
            std::vector<std::string> hits;
            for (const std::string& g : same->second)
                if (const std::string s = small(g); s == end || s.ends_with("/" + end)) hits.push_back(g);
            if (hits.size() == 1) match = hits[0];
            const size_t cut = end.find('/');
            if (!hits.empty() || cut == end.npos) break;
            end = end.substr(cut + 1);
        }
        if (match.empty()) continue;
        std::error_code e;
        fs::create_directories((to / match).parent_path(), e);
        fs::rename(from / f, to / match, e);
        placed += !e;
    }
    return placed;
}

}  // namespace

std::string About::summary() const {
    std::string files;
    const auto add = [&](const std::string& s) { files += (files.empty() ? "" : "; ") + s; };
    if (content) add(ui::count_text("packs_content", content));
    if (texture_rules) add(ui::count_text("packs_texture_rules", texture_rules));
    if (shaders) add(ui::count_text("packs_shaders", shaders));
    if (patches && groups) return text("packs_applies") + (files.empty() ? "" : "; " + files);
    if (!files.empty()) return files;
    if (patches && other_groups) return text("packs_other_version");
    if (!notes.empty()) return text("packs_error", {notes[0]});
    if (unsupported.empty()) return text("packs_nothing");
    std::string all;
    for (const std::string& u : unsupported) all += (all.empty() ? "" : ", ") + u;
    return text("packs_unsupported", {all});
}

void use(const std::string& packs, const std::string& game) {
    g_packs = packs;
    g_game = game;
    std::error_code e;
    fs::remove_all(g_packs / ".import", e);
    g_loaded = now();
}

std::vector<Pack> all() {
    std::vector<Pack> out;
    std::set<std::string> there;
    std::error_code e;
    for (fs::directory_iterator it(g_packs, e), end; !e && it != end; it.increment(e))
        if (it->is_directory(e) && !named(it->path(), "rules.txt", false).empty() && it->path().filename().string()[0] != '.') there.insert(it->path().filename().string());
    std::map<std::string, std::map<std::string, std::string>> chosen;
    std::ifstream in(g_packs / "enabled.txt");
    for (std::string line; std::getline(in, line);) {
        const auto p = parts(line);
        if (p.size() >= 2 && p[0] == "pack" && there.erase(p[1])) out.push_back({p[1], true, {}});
        if (p.size() >= 4 && p[0] == "preset") chosen[p[1]][p[2]] = p[3];
    }
    std::vector<std::string> off(there.begin(), there.end());
    std::sort(off.begin(), off.end(), [](const std::string& a, const std::string& b) { return small(a) < small(b); });
    for (const std::string& f : off) out.push_back({f, false, {}});
    for (Pack& p : out) p.chosen = chosen[p.folder];
    return out;
}

About about(const Pack& pack) {
    std::error_code e;
    const std::string key = pack.folder + "\n" + selection(pack) + std::to_string((long long)fs::last_write_time(g_packs / pack.folder, e).time_since_epoch().count());
    if (const auto known = g_about.find(key); known != g_about.end()) return known->second;
    About a;
    std::istringstream in(packs::describe((g_packs / pack.folder).string(), selection(pack), g_game));
    for (std::string line; std::getline(in, line);) {
        const auto f = parts(line);
        if (f.size() < 2) continue;
        const int n = atoi(f[1].c_str()), more = f.size() > 2 ? atoi(f[2].c_str()) : 0;
        if (f[0] == "name") a.name = f[1];
        else if (f[0] == "description") {
            a.description = f[1];
            std::replace(a.description.begin(), a.description.end(), '|', '\n');
        } else if (f[0] == "category" && f.size() >= 4) a.categories.push_back({f[1], f[2], {f.begin() + 3, f.end()}});
        else if (f[0] == "patches") {
            a.patches = true;
            a.groups = n;
            a.other_groups = more;
        } else if (f[0] == "content") {
            a.content = n;
            a.added = more;
        } else if (f[0] == "added") a.added_files.push_back(f[1]);
        else if (f[0] == "shaders") a.shaders = n;
        else if (f[0] == "texrules") a.texture_rules = n;
        else if (f[0] == "versions") a.versions = f[1];
        else if (f[0] == "note") a.notes.push_back(f[1]);
        else if (f[0] == "unsupported") {
            static const std::map<std::string, const char*> known = {{"aoc", "packs_no_dlc"}, {"geometry shaders", "packs_no_geometry"}, {"OpenGL shaders", "packs_no_opengl"},
                                                                     {"texture sizes", "packs_no_texture_sizes"}};
            const auto it = known.find(f[1]);
            a.unsupported.push_back(it == known.end() ? f[1] : text(it->second));
        }
    }
    if (a.name.empty()) a.name = pack.folder;
    return g_about[key] = a;
}

void set_on(const std::string& folder, bool on) {
    std::vector<Pack> packs = all();
    const auto at = std::find_if(packs.begin(), packs.end(), [&](const Pack& p) { return p.folder == folder; });
    if (at == packs.end() || at->on == on) return;
    Pack p = *at;
    p.on = on;
    packs.erase(at);
    packs.push_back(p);
    write(packs);
}

void choose(const std::string& folder, const std::string& category, const std::string& preset) {
    std::vector<Pack> packs = all();
    for (Pack& p : packs)
        if (p.folder == folder) p.chosen[category] = preset;
    write(packs);
}

void move(const std::string& folder, int to) {
    std::vector<Pack> packs = all();
    const auto at = std::find_if(packs.begin(), packs.end(), [&](const Pack& p) { return p.folder == folder; });
    if (at == packs.end()) return;
    const Pack p = *at;
    packs.erase(at);
    packs.insert(packs.begin() + std::clamp(to, 0, (int)packs.size()), p);
    write(packs);
}

void remove(const std::string& folder) {
    std::error_code e;
    if (folder.empty() || folder[0] == '.' || folder.find('/') != folder.npos) return;
    fs::remove_all(g_packs / folder, e);
    std::vector<Pack> packs = all();
    std::erase_if(packs, [&](const Pack& p) { return p.folder == folder; });
    write(packs);
}

std::vector<std::string> import(const std::string& archive, std::string& error) {
    const fs::path stage = g_packs / ".import", from = archive;
    std::error_code e;
    fs::remove_all(stage, e);
    fs::create_directories(stage, e);
    std::vector<std::string> out;
    const auto put = [&](const fs::path& dir, const std::string& wanted, const std::string& rules) {
        std::string name = wanted;
        for (int i = 2; std::any_of(out.begin(), out.end(), [&](const std::string& o) { return small(o) == small(name); }); i++) name = wanted + "-" + std::to_string(i);
        if (install(dir, name, rules)) out.push_back(name);
        else error = text("files_not_written");
    };
    const int fd = ::open(archive.c_str(), O_RDONLY | O_CLOEXEC);
    const std::string why = fd < 0 ? "cannot open" : unpack(fd, stage.string());
    if (fd >= 0) ::close(fd);
    if (!why.empty()) {
        LOG("[mods] %s: %s", archive.c_str(), why.c_str());
        error = text("packs_unreadable");
    } else {
        const std::string own = clean(from.stem().string());
        std::vector<fs::path> rules, contents;
        find(stage, rules, contents);
        std::sort(rules.begin(), rules.end(), [](const fs::path& a, const fs::path& b) { return a.string().size() > b.string().size(); });
        for (const fs::path& r : rules) put(r, r == stage ? own : clean(r.filename().string()), "");
        if (rules.empty())
            for (const fs::path& c : contents) {
                const fs::path root = c.parent_path();
                const std::string name = root == stage ? own : clean(root.filename().string());
                put(root, name, rules_text(name, from.filename().string()));
            }
        if (rules.empty() && contents.empty()) {
            const fs::path root = stage / ".matched";
            if (by_game_files(stage, root / "content")) put(root, own, rules_text(own, from.filename().string()));
            else error = text("packs_no_mod");
        }
    }
    fs::remove_all(stage, e);
    return out;
}

int same_files(const std::string& folder, const std::string& other) {
    std::set<std::string> mine;
    for (const fs::path& f : files_in(named(g_packs / folder, "content", true))) mine.insert(small(f.generic_string()));
    int n = 0;
    for (const fs::path& f : files_in(named(g_packs / other, "content", true))) n += mine.contains(small(f.generic_string()));
    return n;
}

std::string pending() {
    const std::string is = now().packs;
    return is == g_loaded.packs ? "" : is.empty() ? "-" : is;
}

bool states_lost() {
    const Loaded l = now();
    if (l.code == g_loaded.code && l.task_perf == g_loaded.task_perf) return false;
    for (int n = 1; n <= ss::kAllSlots; n++)
        if (const ss::SlotInfo s = ss::slot_info(n); s.used && s.compatible) return true;
    return false;
}

}  // namespace desktop::mods
