// Mod packs (see packs.h).
#include "packs.h"

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <chrono>
#include <atomic>
#include <cctype>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <mutex>
#include <sstream>
#include <thread>
#include <tuple>
#include <unordered_map>

#include "disc/crypto.h"
#include "battle_marks.h"
#include "bonus_cards.h"
#include "cheats.h"
#include "card_menu.h"
#include "card_piles.h"
#include "card_upgrades.h"
#include "cut_top.h"
#include "drc_cards.h"
#include "drc_shapes.h"
#include "drc_turn.h"
#include "game_menu.h"
#include "hard_mode.h"
#include "hp_bars.h"
#include "gameid.h"
#include "instant_text.h"
#include "fast_scene.h"
#include "talk_on.h"
#include "card_shuffle.h"
#include "intro_skip.h"
#include "opening_skip.h"
#include "extra_worker.h"
#include "lz11.h"
#include "one_picture.h"
#include "native_rate.h"
#include "reshuffled.h"
#include "recomp/program.h"
#include "runtime.h"
#include "sound_volume.h"
#include "thing_cards.h"
#include "title_skip.h"
#include "tv_sound.h"
#include "under_page.h"
#include "unused_cards.h"
#include "paintsplash/gpack.h"

namespace packs {
namespace {

std::mutex g_mu;
std::string g_gameDir, g_cfg;
bool g_done = false;
recomp::CodePatch g_patch;
std::vector<Status> g_status;
uint32_t g_caveEnd = kCodeCave;
std::string g_stateKey;
// content replacement: lower-case path below content/ -> host path (files; folders); per lower-case
// folder its entries
std::unordered_map<std::string, std::string> g_contentFiles, g_contentDirs;
std::unordered_map<std::string, std::vector<DirEntry>> g_contentEntries;
// shader replacements: (base hash, aux hash, type) -> GLSL
struct ShaderKey {
    uint64_t base, aux;
    char type;
    bool operator<(const ShaderKey& o) const { return std::tie(base, aux, type) < std::tie(o.base, o.aux, o.type); }
};
std::map<ShaderKey, std::string> g_customShaders;
std::vector<gpack::TextureRule> g_textureRules;  // of all enabled packs, in list order

// Cemu's ApplyShaderPresets: each $name becomes its value (integers for "$name:int" variables)
std::string fill_variables(std::string src, const std::map<std::string, double>& vars, const std::vector<std::string>& ints) {
    std::string out;
    for (size_t i = 0; i < src.size();) {
        if (src[i] != '$') {
            out += src[i++];
            continue;
        }
        size_t j = i + 1;
        while (j < src.size() && (isalnum((unsigned char)src[j]) || src[j] == '_')) j++;
        std::string name = src.substr(i, j - i);
        auto it = vars.find(name);
        if (it == vars.end()) {
            out += name;  // unknown: left as it is (the compile reports it)
        } else if (std::find(ints.begin(), ints.end(), name) != ints.end()) {
            out += std::to_string((long long)it->second);
        } else {
            char b[64];
            snprintf(b, sizeof b, "%f", it->second);
            out += b;
        }
        i = j;
    }
    return out;
}


std::string lower(std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

// a pack's content/ folder into the index; returns the number of files
size_t index_content(const std::string& root, const std::string& rel = "") {
    size_t n = 0;
    const std::string dir = rel.empty() ? root : root + "/" + rel;
    if (DIR* h = opendir(dir.c_str())) {
        std::vector<std::pair<std::string, bool>> items;
        while (dirent* e = readdir(h)) {
            std::string name = e->d_name;
            if (name == "." || name == "..") continue;
            struct stat st;
            if (stat((dir + "/" + name).c_str(), &st) != 0) continue;
            items.push_back({name, S_ISDIR(st.st_mode)});
        }
        closedir(h);
        auto& entries = g_contentEntries[lower(rel)];
        for (auto& [name, isDir] : items) {
            std::string r = rel.empty() ? name : rel + "/" + name, host = dir + "/" + name;
            auto same = std::find_if(entries.begin(), entries.end(), [&](const DirEntry& d) { return lower(d.name) == lower(name); });
            if (same == entries.end()) entries.push_back({name, host});
            else same->host = host;
            if (isDir) {
                g_contentDirs[lower(r)] = host;
                n += index_content(root, r);
            } else {
                g_contentFiles[lower(r)] = host;
                n++;
            }
        }
    }
    return n;
}

std::string read_file(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t i = 0;
    for (;;) {
        size_t e = s.find(sep, i);
        out.push_back(s.substr(i, e == std::string::npos ? std::string::npos : e - i));
        if (e == std::string::npos) return out;
        i = e + 1;
    }
}

std::string parent(const std::string& dir) {
    std::string d = dir;
    while (d.size() > 1 && d.back() == '/') d.pop_back();
    size_t s = d.find_last_of('/');
    return s == std::string::npos ? "." : d.substr(0, s);
}

bool ends_with_i(const std::string& s, const char* suf) {
    size_t n = strlen(suf);
    return s.size() >= n && strcasecmp(s.c_str() + s.size() - n, suf) == 0;
}
bool starts_with_i(const std::string& s, const char* pre) { return strncasecmp(s.c_str(), pre, strlen(pre)) == 0; }

struct FileEntry {
    std::string name;
    bool dir;
};
std::vector<FileEntry> list_dir(const std::string& d) {
    std::vector<FileEntry> out;
    if (DIR* h = opendir(d.c_str())) {
        while (dirent* e = readdir(h)) {
            std::string n = e->d_name;
            if (n == "." || n == "..") continue;
            struct stat st;
            bool isDir = stat((d + "/" + n).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
            out.push_back({n, isDir});
        }
        closedir(h);
    }
    std::sort(out.begin(), out.end(), [](const FileEntry& a, const FileEntry& b) { return a.name < b.name; });
    return out;
}

// the patch files (Cemu: patch_*.asm; a pack with none may have a Cemuhook patches.txt) and the parts
// of the pack this port doesn't handle yet
struct PackFiles {
    std::vector<std::pair<std::string, std::string>> patches;
    std::vector<std::string> unsupported;
    size_t contentFiles = 0;  // game files in content/
    size_t pixelShaders = 0;  // <hash>_<hash>_ps.txt and _vs.txt
};
size_t count_files(const std::string& dir) {
    size_t n = 0;
    for (auto& e : list_dir(dir)) n += e.dir ? count_files(dir + "/" + e.name) : 1;
    return n;
}
PackFiles pack_files(const std::string& dir, const gpack::Rules& rules) {
    PackFiles pf;
    bool cemuhook = false;
    int shaders = 0;
    for (auto& e : list_dir(dir)) {
        if (e.dir) {
            if (!strcasecmp(e.name.c_str(), "content")) pf.contentFiles += count_files(dir + "/" + e.name);
            else if (!strcasecmp(e.name.c_str(), "aoc")) pf.unsupported.push_back("aoc");
            continue;
        }
        if (starts_with_i(e.name, "patch_") && ends_with_i(e.name, ".asm")) pf.patches.push_back({e.name, read_file(dir + "/" + e.name)});
        else if (!strcasecmp(e.name.c_str(), "patches.txt")) cemuhook = true;
        else if (ends_with_i(e.name, "_gs.txt")) shaders++;
        else if (ends_with_i(e.name, "_ps.txt") || ends_with_i(e.name, "_vs.txt")) pf.pixelShaders++;
    }
    if (cemuhook && pf.patches.empty()) pf.patches.push_back({"patches.txt", read_file(dir + "/patches.txt")});  // Cemu: only without patch_*.asm
    if (shaders) pf.unsupported.push_back("geometry shaders");
    if (pf.pixelShaders && rules.version <= 3) pf.unsupported.push_back("OpenGL shaders");
    std::map<std::string, int> secs;
    for (auto& s : rules.sections) secs[s]++;
    for (const char* s : {"Output", "Control", "RAM"})
        for (auto& [n, c] : secs)
            if (!strcasecmp(n.c_str(), s)) pf.unsupported.push_back(std::string("[") + s + "]");
    // texture rules: sampling (anisotropy, LOD bias) works; resolution and format changes don't yet
    // (evaluated with the default settings: their expressions use the preset variables)
    for (auto& r : gpack::texture_rules(read_file(dir + "/rules.txt"), gpack::resolve(rules, {}).vars)) {
        if (r.overwriteWidth != -1 || r.overwriteHeight != -1 || r.overwriteDepth != -1 || r.overwriteFormat != -1) {
            pf.unsupported.push_back("texture sizes");
            break;
        }
    }
    return pf;
}

// the pack's shader files (Cemu: <hex>_<hex>_ps|vs|gs[...].txt; packs of rules version 3 and older have
// pre-Vulkan GLSL, which Cemu's Vulkan renderer skips); how many
size_t index_shaders(const std::string& dir, const gpack::Rules& rules, const std::map<std::string, double>& vars) {
    if (rules.version <= 3) return 0;
    size_t n = 0;
    for (auto& e : list_dir(dir)) {
        if (e.dir) continue;
        unsigned long long base, aux;
        char type[16] = {};
        if (sscanf(e.name.c_str(), "%16llx_%16llx_%15[a-z_.]", &base, &aux, type) != 3) continue;
        if (strncmp(type, "ps", 2) && strncmp(type, "vs", 2) && strncmp(type, "gs", 2)) continue;
        if (strstr(type, "_msl")) continue;  // Metal sources
        ShaderKey k{base, aux, type[0]};
        // (a later pack in the list wins, as for content/ files and code patches: the app's loading order)
        g_customShaders[k] = fill_variables(read_file(dir + "/" + e.name), vars, rules.intVars);
        n++;
    }
    return n;
}

std::vector<uint8_t> read_bytes(const std::string& p) {
    std::string s = read_file(p);
    return std::vector<uint8_t>(s.begin(), s.end());
}

std::map<std::string, uint32_t> g_packImportAddrs;
std::set<uint32_t> g_packImportTaken;
bool task_perf_on() {
    const char* tp = getenv("PAINTSPLASH_CS_TASK_PERF");
    return !(tp && atoi(tp) == 0);
}
bool skip_fade_on() {
    const char* sf = getenv("PAINTSPLASH_SKIP_FADE");
    return !(sf && atoi(sf) == 0);
}
const char* kCsSkipFadeAsm = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
.origin = codecave
_SkipFadeFromUS:
mflr r0
stwu r1, -0x10(r1)
stw r0, 0x14(r1)
bl 0x0243F5FC
cmpwi r3, 0
bne _SkipFadeFromDoneUS
bl 0x0243F478
_SkipFadeFromDoneUS:
lwz r0, 0x14(r1)
mtlr r0
addi r1, r1, 0x10
blr
_SkipFadeEndUS:
mflr r0
stwu r1, -0x10(r1)
stw r0, 0x14(r1)
bl 0x02358538
lwz r3, 0x164(r31)
bl 0x0243F58C
lwz r0, 0x14(r1)
mtlr r0
addi r1, r1, 0x10
blr
0x024403B4 = bla _SkipFadeFromUS
0x0244068C = fmr f1, f30
0x02440774 = bla _SkipFadeEndUS
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
.origin = codecave
_SkipFadeFromEU:
mflr r0
stwu r1, -0x10(r1)
stw r0, 0x14(r1)
bl 0x0243F6D8
cmpwi r3, 0
bne _SkipFadeFromDoneEU
bl 0x0243F554
_SkipFadeFromDoneEU:
lwz r0, 0x14(r1)
mtlr r0
addi r1, r1, 0x10
blr
_SkipFadeEndEU:
mflr r0
stwu r1, -0x10(r1)
stw r0, 0x14(r1)
bl 0x02358614
lwz r3, 0x164(r31)
bl 0x0243F668
lwz r0, 0x14(r1)
mtlr r0
addi r1, r1, 0x10
blr
0x02440490 = bla _SkipFadeFromEU
0x02440768 = fmr f1, f30
0x02440850 = bla _SkipFadeEndEU
)ASM";
const char* kCsTitleViewAsm = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x0235DDF4 = bla import.paintsplash.CameraRegion
0x023BE0B8 = bla import.paintsplash.TitleCameras
0x023BD6B8 = bla import.paintsplash.OnePictureCameras
0x023BE210 = bla import.paintsplash.TitleDraw
0x023BE458 = bla import.paintsplash.TitleTop
0x023BE4A8 = bla import.paintsplash.TitleView
0x0238D1A8 = bla import.paintsplash.SheetPlace
0x02630E0C = bla import.paintsplash.LayoutPlace
0x026311D8 = bla import.paintsplash.LayoutPartPlace
0x022FBA3C = bla import.paintsplash.CutLineBegin
0x022FBA64 = bla import.paintsplash.CutLineEnd
0x02304CD4 = bla import.paintsplash.CutSheet
0x022F181C = bla import.paintsplash.CutSheetFit
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x0235DED0 = bla import.paintsplash.CameraRegion
0x023BE194 = bla import.paintsplash.TitleCameras
0x023BD794 = bla import.paintsplash.OnePictureCameras
0x023BE2EC = bla import.paintsplash.TitleDraw
0x023BE534 = bla import.paintsplash.TitleTop
0x023BE584 = bla import.paintsplash.TitleView
0x0238D284 = bla import.paintsplash.SheetPlace
0x02630EE8 = bla import.paintsplash.LayoutPlace
0x026312B4 = bla import.paintsplash.LayoutPartPlace
0x022FBB18 = bla import.paintsplash.CutLineBegin
0x022FBB40 = bla import.paintsplash.CutLineEnd
0x02304DB0 = bla import.paintsplash.CutSheet
0x022F18F8 = bla import.paintsplash.CutSheetFit
)ASM";
// A process of the game stays in the waiting list from its creation (EUR 025E0324) to the next picture. Its constructor (EUR 025E0620) then set
// both links of that list to 0: a fade deleted in the picture that made it (the title's clean-up stops the script that has just started one) left
// its freed child at the head of the list, and the world map's things were built in that memory. The constructor now leaves the links alone.
const char* kCsProcessLinksAsm = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x025E0568 = b 0x025E0588
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x025E0644 = b 0x025E0664
)ASM";
const char* kCsBuilderAsm = R"ASM([BuilderCode]
moduleMatches = 0xca6b9a52, 0x7467d6cf
.origin = codecave
_BuilderAsked:
stb r0, 0x132(r12)
mflr r9
bl import.builder.Asked
mtlr r9
li r3, 1
blr
_BuilderStops:
stb r0, 0x130(r31)
mflr r9
bl import.builder.Asked
mtlr r9
blr
_BuilderDrops:
stwu r1, -0x18(r1)
mflr r0
stw r0, 0x1C(r1)
stw r3, 8(r1)
stw r4, 0xC(r1)
addi r3, r3, 0x134
bl import.builder.LockBoth
lwz r3, 8(r1)
lwz r4, 0xC(r1)
bl 0x0211736C
lwz r3, 8(r1)
addi r3, r3, 0x134
bl import.builder.UnlockBoth
lwz r0, 0x1C(r1)
mtlr r0
addi r1, r1, 0x18
blr
0x0211AA94 = b _BuilderAsked
0x021175FC = bla _BuilderStops
0x02119F3C = bla _BuilderDrops
0x02119E40 = bla import.builder.LockBoth
0x02119EA0 = bla import.builder.UnlockBoth
)ASM";

// A fault of the game: Kamek's music starts with the battle, and only the end of his visit stops it. In a battle that is over before he comes
// (won by the first strike) it plays on for good and keeps one of the ten places for prepared music; with all ten taken the game crashes.
// So the end of a battle also stops the music that comes before the battle's own.
const char* kCsKamekMusicAsm = R"ASM([KamekMusicUS]
moduleMatches = 0x7467d6cf
.origin = codecave
_KamekMusicEndsUS:
lwz r0, 0xB4(r30)
cmpwi r0, 1
beq _KamekMusicStopsUS
cmpwi r0, 3
bne _KamekMusicDoneUS
_KamekMusicStopsUS:
stwu r1, -0x10(r1)
mflr r0
stw r0, 0x14(r1)
addi r3, r30, 8
bl 0x02414A40
cmpwi r3, 0
beq _KamekMusicGoneUS
lwz r12, 0xC(r3)
lwz r0, 0x54(r12)
mtctr r0
fmr f1, f31
bctrl
_KamekMusicGoneUS:
lwz r0, 0x14(r1)
mtlr r0
addi r1, r1, 0x10
_KamekMusicDoneUS:
addi r3, r30, 0x20
blr
0x025AA5A0 = bla _KamekMusicEndsUS
[KamekMusicEU]
moduleMatches = 0xca6b9a52
.origin = codecave
_KamekMusicEndsEU:
lwz r0, 0xB4(r30)
cmpwi r0, 1
beq _KamekMusicStopsEU
cmpwi r0, 3
bne _KamekMusicDoneEU
_KamekMusicStopsEU:
stwu r1, -0x10(r1)
mflr r0
stw r0, 0x14(r1)
addi r3, r30, 8
bl 0x02414B1C
cmpwi r3, 0
beq _KamekMusicGoneEU
lwz r12, 0xC(r3)
lwz r0, 0x54(r12)
mtctr r0
fmr f1, f31
bctrl
_KamekMusicGoneEU:
lwz r0, 0x14(r1)
mtlr r0
addi r1, r1, 0x10
_KamekMusicDoneEU:
addi r3, r30, 0x20
blr
0x025AA67C = bla _KamekMusicEndsEU
)ASM";

const char* kCsBattleCameraAsm = R"ASM([BattleCameraCode]
moduleMatches = 0xca6b9a52, 0x7467d6cf
.origin = codecave
_CameraUnitThere:
lwz r11, 0x14(r31)
lwz r12, 0x80(r11)
lwz r12, 0x18(r12)
cmpwi r12, 0
beq _CameraWaits
b 0x0212A110
_CameraWaits:
b 0x0212A65C
0x0212A10C = b _CameraUnitThere
)ASM";
const char* kCsItemGetPosGuardAsm = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
.origin = codecave
_GuardItemGetPosUS:
cmpwi r3, 0
beqlr
b 0x02262E98
0x0251678C = bl _GuardItemGetPosUS
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
.origin = codecave
_GuardItemGetPosEU:
cmpwi r3, 0
beqlr
b 0x02262F24
0x02516868 = bl _GuardItemGetPosEU
)ASM";

const char* kCsVictoryTimerAsm = R"ASM([VictoryTimerCode]
moduleMatches = 0xca6b9a52, 0x7467d6cf
0x0214C670 = ble 0x0214C6C4
0x0214D328 = ble 0x0214D374
)ASM";
const char* kCsFilmEndAsm = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x02434D48 = li r3, 1
0x02434DFC = lwz r12, 0xB0(r30)
0x02434E00 = lbz r0, 0x41(r12)
0x02434E04 = cmpwi r0, 0
0x02434E08 = beq 0x024350DC
0x02434E0C = b 0x02434DC8
0x02435020 = lwz r5, 0xB0(r30)
0x02435024 = lbz r0, 0x41(r5)
0x02435028 = cmpwi r0, 0
0x0243502C = beq 0x024350DC
0x02435030 = b 0x02434FEC
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x02434E24 = li r3, 1
0x02434ED8 = lwz r12, 0xB0(r30)
0x02434EDC = lbz r0, 0x41(r12)
0x02434EE0 = cmpwi r0, 0
0x02434EE4 = beq 0x024351B8
0x02434EE8 = b 0x02434EA4
0x024350FC = lwz r5, 0xB0(r30)
0x02435100 = lbz r0, 0x41(r5)
0x02435104 = cmpwi r0, 0
0x02435108 = beq 0x024351B8
0x0243510C = b 0x024350C8
)ASM";
const char* kCsTaskPerfAsm = R"ASM([SharedConstants]
moduleMatches = 0xca6b9a52, 0x7467d6cf
TASK_MGR_OBJ_SIZE = 0x3878
OS_SEMAPHORE_SIZE = 0x20
NEW_TASK_MGR_OBJ_SIZE = TASK_MGR_OBJ_SIZE + OS_SEMAPHORE_SIZE
[SharedCode]
moduleMatches = 0xca6b9a52, 0x7467d6cf
.origin = codecave
_TaskManagerInitHook:
mflr r30
li r4, 0
mr r3, r31
addi r3, r3, TASK_MGR_OBJ_SIZE
bl import.coreinit.OSInitSemaphore
mtlr r30
li r9, 0
blr
_TaskManagerSubmitHook:
mflr r29
mr r3, r31
addi r3, r3, TASK_MGR_OBJ_SIZE
bl import.coreinit.OSSignalSemaphore
mtlr r29
lwz r3, 0x10(r1)
blr
_TaskManagerRunQueuedTask:
mr r31, r3
mflr r29
mr r3, r31
addi r3, r3, TASK_MGR_OBJ_SIZE
bl import.coreinit.OSWaitSemaphore
mtlr r29
blr
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x025E249C = li r3, NEW_TASK_MGR_OBJ_SIZE
0x0233D068 = li r3, NEW_TASK_MGR_OBJ_SIZE
0x0233D098 = li r3, NEW_TASK_MGR_OBJ_SIZE
0x0243C284 = li r3, NEW_TASK_MGR_OBJ_SIZE
0x025E2588 = bla _TaskManagerInitHook
0x025E2AA8 = bla _TaskManagerSubmitHook
0x025E1F14 = bla _TaskManagerRunQueuedTask
[ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x025E23C0 = li r3, NEW_TASK_MGR_OBJ_SIZE
0x0233CF8C = li r3, NEW_TASK_MGR_OBJ_SIZE
0x0233CFBC = li r3, NEW_TASK_MGR_OBJ_SIZE
0x0243C1A8 = li r3, NEW_TASK_MGR_OBJ_SIZE
0x025E24AC = bla _TaskManagerInitHook
0x025E29CC = bla _TaskManagerSubmitHook
0x025E1E38 = bla _TaskManagerRunQueuedTask
)ASM";
void add_pack_imports(gpack::Module& m, const std::vector<std::pair<std::string, std::string>>& patches) {
    static std::mutex mu;
    std::lock_guard<std::mutex> lk(mu);
    std::set<std::string> names;
    for (auto& [fn, text] : patches) {
        (void)fn;
        for (size_t i = 0; i + 7 <= text.size(); i++) {
            if (strncasecmp(text.c_str() + i, "import.", 7) != 0) continue;
            size_t j = i + 7;
            while (j < text.size() && (isalnum((unsigned char)text[j]) || text[j] == '_' || text[j] == '.')) j++;
            while (j > i + 7 && text[j - 1] == '.') j--;
            if (j > i + 7) names.insert(text.substr(i + 7, j - i - 7));
        }
    }
    for (auto& name : names) {
        auto got = g_packImportAddrs.find(name);
        uint32_t addr;
        if (got != g_packImportAddrs.end()) {
            addr = got->second;
        } else {
            size_t dot = name.find('.');
            if (dot == std::string::npos) continue;
            PpcFunc f = hle_find(lower(name.substr(0, dot)).c_str(), name.substr(dot + 1).c_str());
            if (!f) continue;
            uint32_t slot = 2166136261u;
            for (unsigned char ch : name) slot = (slot ^ ch) * 16777619u;
            do addr = kImports + 8 * (slot++ & 0xFFFF);
            while (!g_packImportTaken.insert(addr).second);
            g_packImportAddrs[name] = addr;
            dispatch::place_host(addr, f, name);
        }
        m.imports[name] = addr;
    }
}

uint64_t game_title(const std::string& gameDir, uint32_t crc) {
    const uint64_t id = gameid::title_id(gameDir);
    release::Id r;
    if (release::of_title(id, r)) return id;
    return crc == 0x7467d6cf ? release::title_of(release::Id::CS_USA) : crc == 0xca6b9a52 ? release::title_of(release::Id::CS_EUR) : 0;
}

}  // namespace

void init(const std::string& gameDir) {
    std::lock_guard<std::mutex> lk(g_mu);
    const std::string dir = config::packs_dir.empty() ? parent(gameDir) + "/packs" : config::packs_dir;
    std::string cfg = read_file(dir + "/enabled.txt");
    const bool taskPerf = task_perf_on(), skipFade = skip_fade_on();
    const std::string key = cfg + (taskPerf ? "\ncs-task-perf" : "") + (skipFade ? "\ncs-skip-fade" : "");
    if (g_done && g_gameDir == gameDir && g_cfg == key) return;
    g_done = true;
    g_gameDir = gameDir;
    g_cfg = key;
    g_patch = {};
    g_status.clear();
    g_caveEnd = kCodeCave;
    g_stateKey.clear();
    g_contentFiles.clear();
    g_contentDirs.clear();
    g_contentEntries.clear();
    g_customShaders.clear();
    g_textureRules.clear();
    recomp::set_code_patch(nullptr);
    std::vector<std::string> folders;
    std::map<std::string, std::map<std::string, std::string>> selection;
    for (auto& line : split(cfg, '\n')) {
        auto f = split(line, '\t');
        if (f.size() >= 2 && f[0] == "pack") folders.push_back(f[1]);
        else if (f.size() >= 4 && f[0] == "preset") selection[f[1]][f[2]] = f[3];
    }
    std::vector<uint8_t> rpx = read_bytes(gameid::game_rpx_path(gameDir));
    gpack::Module m = gpack::module_info(rpx);
    uint32_t cave = kCodeCave;
    if (rpx.size() >= 0x1C)
        if (const gameid::Build* build = gameid::by_entry(gameid::entry_of((const char*)rpx.data())))
            release::select_id(gameid::dump_release(build->releaseId, gameid::title_id(gameDir)));
    auto builtin = [&](const char* file, const char* text, const char* what) {
        if (m.crc != 0x7467d6cf && m.crc != 0xca6b9a52) return false;
        std::vector<std::pair<std::string, std::string>> patches{{file, text}};
        add_pack_imports(m, patches);
        gpack::PatchResult pr;
        if (!gpack::apply_patches(patches, {}, m, cave, pr)) {
            for (auto& e : pr.errors) LOG("[packs] built-in Color Splash %s patch: %s", what, e.c_str());
            return false;
        }
        for (auto& w : pr.writes) g_patch.writes.push_back({w.addr, w.bytes});
        for (uint32_t a : pr.codePointers) g_patch.entries.push_back(a);
        cave = pr.caveEnd;
        LOG("[packs] built-in Color Splash %s patch: %d groups applied, cave to %08X", what, pr.groups, cave);
        return true;
    };
    const bool builtinDone = taskPerf && builtin("patch_taskmgr.asm", kCsTaskPerfAsm, "task performance");
    if (builtinDone) g_stateKey += "cs-task-perf\n";
    for (auto& folder : folders) {
        Status st;
        st.folder = folder;
        std::string pdir = dir + "/" + folder;
        gpack::Rules rules;
        std::string err;
        if (!gpack::parse_rules(read_file(pdir + "/rules.txt"), rules, err)) {
            st.notes.push_back(err);
            LOG("[packs] %s: %s", folder.c_str(), err.c_str());
            g_status.push_back(st);
            continue;
        }
        st.name = rules.name;
        if (!rules.titleIds.empty()) {
            uint64_t mine = game_title(gameDir, m.crc);
            if (mine && std::find(rules.titleIds.begin(), rules.titleIds.end(), mine) == rules.titleIds.end()) {
                g_status.push_back(st);
                continue;
            }
        }
        PackFiles pf = pack_files(pdir, rules);
        for (auto& u : pf.unsupported) st.notes.push_back("not supported yet: " + u);
        for (auto& e : list_dir(pdir))
            if (e.dir && !strcasecmp(e.name.c_str(), "content")) {
                size_t n = index_content(pdir + "/" + e.name);
                LOG("[packs] %s: %zu game files from content/", folder.c_str(), n);
            }
        if (size_t n = index_shaders(pdir, rules, gpack::resolve(rules, selection[folder]).vars))
            LOG("[packs] %s: %zu shader replacements", folder.c_str(), n);
        {
            auto tr = gpack::texture_rules(read_file(pdir + "/rules.txt"), gpack::resolve(rules, selection[folder]).vars);
            size_t used = 0;
            for (auto& r : tr)
                if (r.anisotropy >= 0 || r.lodBias != -1 || r.relativeLodBias != -1) {
                    g_textureRules.push_back(r);
                    used++;
                }
            if (used) LOG("[packs] %s: %zu texture rules", folder.c_str(), used);
        }
        if (!pf.patches.empty() && !(builtinDone && folder == "ColorSplash_ImprovePerformance")) {
            add_pack_imports(m, pf.patches);
            gpack::Resolved res = gpack::resolve(rules, selection[folder]);
            gpack::PatchResult pr;
            if (gpack::apply_patches(pf.patches, res.vars, m, cave, pr)) {
                if (pr.caveEnd > kCodeCaveEnd) {
                    st.notes.push_back("not applied: the code caves of all packs exceed 4 MiB");
                } else {
                    st.groups = pr.groups;
                    st.groupsOther = pr.groupsOther;
                    for (auto& w : pr.writes) g_patch.writes.push_back({w.addr, w.bytes});
                    for (uint32_t a : pr.codePointers) g_patch.entries.push_back(a);
                    if (!pr.entryCallbacks.empty()) st.notes.push_back("not supported yet: .callback entry");
                    if (!pr.writes.empty()) {
                        g_stateKey += folder + "\n" + std::to_string(cave) + "\n";
                        for (auto& [k, v] : res.vars) g_stateKey += k + "=" + std::to_string(v) + "\n";
                    }
                    cave = pr.caveEnd;
                }
            } else {
                st.groupsOther = pr.groupsOther;
                for (auto& e : pr.errors) st.notes.push_back(e);
            }
        } else if (builtinDone && folder == "ColorSplash_ImprovePerformance" && !pf.patches.empty())
            st.notes.push_back("the built-in setting applies this pack");
        LOG("[packs] %s (%s): %d patch groups applied, %d for other game versions%s", folder.c_str(), st.name.c_str(), st.groups,
            st.groupsOther, st.notes.empty() ? "" : "; notes:");
        for (auto& n : st.notes) LOG("[packs]   %s", n.c_str());
        g_status.push_back(st);
    }
    builtin("patch_card_views.asm", drc_cards::kGamePatch, "card views");
    builtin("patch_card_upgrades.asm", card_upgrades::patch().c_str(), "card upgrades");
    builtin("patch_bonus_cards.asm", bonus_cards::patch().c_str(), "won cards of the red bonus room side by side");
    builtin("patch_card_menu.asm", card_menu::patch().c_str(), "left stick in the battle card menu");
    builtin("patch_card_piles.asm", card_piles::patch().c_str(), "equal battle cards on one pile");
    builtin("patch_battle_marks.asm", battle_marks::kPatch, "button marks in battles");
    if (skipFade) builtin("patch_skip_fade.asm", kCsSkipFadeAsm, "opening fade");
    builtin("patch_one_picture.asm", one_picture::kPatch, "one picture or two only by our setting");
    builtin("patch_title_view.asm", kCsTitleViewAsm, "title view");
    builtin("patch_film_end.asm", kCsFilmEndAsm, "opening film end");
    builtin("patch_intro_skip.asm", intro_skip::kPatch, "intro film");
    builtin("patch_title_skip.asm", title_skip::patch().c_str(), "end of the title animation");
    builtin("patch_opening_skip.asm", opening_skip::patch().c_str(), "start after the opening");
    builtin("patch_card_shuffle.asm", card_shuffle::patch().c_str(), "shuffled cards");
    builtin("patch_instant_text.asm", instant_text::kPatch, "instant text");
    builtin("patch_talk_on.asm", talk_on::kPatch, "talk goes on while A is held");
    builtin("patch_fast_scene.asm", fast_scene::kPatch, "fast forward of a scene");
    builtin("patch_sound_volume.asm", sound_volume::kPatch, "music and effects volume");
    builtin("patch_tv_sound.asm", tv_sound::kPatch, "surround sound");
    builtin("patch_game_menu.asm", game_menu::kPatch, "Game Menu button");
    if (builtin("patch_native_rate.asm", native_rate::patch().c_str(), "60 steps a second"))
        for (uint32_t a : native_rate::called()) g_patch.entries.push_back(a);
    builtin("patch_cut_top.asm", cut_top::kPatch, "cutouts on the top display");
    builtin("patch_menu_turn.asm", drc_turn::kPatch, "Game Menu over the cover");
    builtin("patch_under_page.asm", under_page::kPatch, "nothing drawn under a whole page");
    builtin("patch_process_links.asm", kCsProcessLinksAsm, "links of a new process");
    builtin("patch_builder.asm", kCsBuilderAsm, "waiting model builder");
    builtin("patch_kamek_music.asm", kCsKamekMusicAsm, "Kamek's music ends with the battle");
    builtin("patch_battle_camera.asm", kCsBattleCameraAsm, "battle camera waits for Mario");
    builtin("patch_item_get_pos.asm", kCsItemGetPosGuardAsm, "null item guard before Item::GetPos");
    builtin("patch_victory_timer.asm", kCsVictoryTimerAsm, "battle victory timer overshoot guard");
    builtin("patch_cheats.asm", cheats::patch().c_str(), "coins, paint and Hammer Scraps of the cheats");
    builtin("patch_unused_cards.asm", unused_cards::patch().c_str(), "unused cards");
    builtin("patch_thing_cards.asm", thing_cards::patch().c_str(), "cheats for thing cards");
    builtin("patch_reshuffled.asm", reshuffled::patch().c_str(), "Reshuffled mods, challenges and cheats");
    builtin("patch_hp_bars.asm", hp_bars::patch().c_str(), "enemy HP bars");
    builtin("patch_hard_mode.asm", hard_mode::patch().c_str(), "faster enemies, feints, unblockable attacks, ambushes and what a defeat costs");
    builtin("patch_lz11.asm", lz11::patch().c_str(), "fast LZ11 archive unpacker");
    builtin("patch_extra_worker.asm", extra_worker::patch().c_str(), "work for the extra game thread");
    if (g_patch.writes.empty()) return;
    std::set<uint32_t> written;
    for (const auto& w : g_patch.writes)
        if (!written.insert(w.addr).second) LOG("[packs] two patches change %08X, only the later one works", w.addr);
    g_patch.caveLo = kCodeCave;
    g_patch.caveHi = cave;
    g_caveEnd = (drc_shapes::reserve(cave) + 0xFFFF) & ~0xFFFFu;
    // the key: everything that changes the code (the writes themselves, with the entries)
    std::string blob;
    for (auto& w : g_patch.writes) {
        blob.append((const char*)&w.addr, 4);
        blob.append((const char*)w.bytes.data(), w.bytes.size());
    }
    for (uint32_t a : g_patch.entries) blob.append((const char*)&a, 4);
    uint8_t h[20];
    disc::sha1((const uint8_t*)blob.data(), blob.size(), h);
    char hex[41];
    for (int i = 0; i < 20; i++) snprintf(hex + 2 * i, 3, "%02x", h[i]);
    g_patch.key = std::string("packs ") + hex;
    LOG("[packs] %zu writes, code cave %08X-%08X, %zu extra entries (%s)", g_patch.writes.size(), g_patch.caveLo, g_patch.caveHi,
        g_patch.entries.size(), g_patch.key.c_str());
    recomp::set_code_patch(&g_patch);
}

void apply_memory() {
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& w : g_patch.writes) memcpy(mem::ptr(w.addr), w.bytes.data(), w.bytes.size());
    if (!g_patch.writes.empty()) LOG("[packs] wrote %zu patches into guest memory", g_patch.writes.size());
}

extern "C" void paintsplash_pack_trace(Cpu* c, uint32_t addr) {
    static std::vector<uint32_t> runs((kCodeCaveEnd - kCodeCave) / 4), reported((kCodeCaveEnd - kCodeCave) / 4);
    static auto last = std::chrono::steady_clock::now();
    uint32_t i = (addr - kCodeCave) / 4;
    if (i >= runs.size()) return;
    runs[i]++;
    static const std::vector<uint32_t> at = [] {
        std::vector<uint32_t> v;
        if (const char* e = getenv("PAINTSPLASH_PACK_TRACE_AT"))
            for (const char* p = e; *p;) {
                char* q;
                v.push_back((uint32_t)strtoul(p, &q, 16));
                p = *q ? q + 1 : q;
            }
        return v;
    }();
    if (std::find(at.begin(), at.end(), addr) != at.end() && (runs[i] <= 5 || runs[i] % 150 == 0)) {
        std::string m;
        char b[24];
        for (int r = 0; r < 32; r++)
            if (r <= 12 || r >= 28) snprintf(b, sizeof b, " r%d=%08X", r, c->r[r]), m += b;
        LOG("[packs] at %08X #%u:%s lr=%08X", addr, runs[i], m.c_str(), c->lr);
    }
    auto now = std::chrono::steady_clock::now();
    if (now - last < std::chrono::seconds(5)) return;
    last = now;
    std::string line;
    for (size_t k = 0; k < runs.size(); k++) {
        if (runs[k] == reported[k]) continue;
        char b[32];
        snprintf(b, sizeof b, " %08X+%u", kCodeCave + 4 * (uint32_t)k, runs[k] - reported[k]);
        line += b;
        reported[k] = runs[k];
        if (line.size() > 900) {
            LOG("[packs] trace%s", line.c_str());
            line.clear();
        }
    }
    if (!line.empty()) LOG("[packs] trace%s", line.c_str());
}

const std::vector<Status>& status() { return g_status; }

std::string content_file(const std::string& rel) {
    if (g_contentFiles.empty()) return "";
    std::string key = lower(rel);
    auto it = g_contentFiles.find(key);
    // A language pack (Common/Pack/permanent_2d_<Us|Eu><Language>.pack, the game's text) made for the
    // other region counts for that language: most dialogue and translation mods ship only UsEnglish
    // (issue #49), the European game reads EuEnglish. The exact name wins.
    static const std::string kLang = "common/pack/permanent_2d_";
    if (it == g_contentFiles.end() && key.compare(0, kLang.size(), kLang) == 0 && key.size() > kLang.size() + 2) {
        std::string region = key.substr(kLang.size(), 2);
        if (region == "us" || region == "eu") {
            std::string other = key;
            other.replace(kLang.size(), 2, region == "us" ? "eu" : "us");
            it = g_contentFiles.find(other);
        }
    }
    if (it == g_contentFiles.end()) return "";
    static std::mutex mu;
    static std::set<std::string> logged;
    std::lock_guard<std::mutex> lk(mu);
    if (logged.insert(it->first).second) LOG("[packs] game file %s from %s", rel.c_str(), it->second.c_str());
    return it->second;
}
const TextureOverride* texture_override(uint32_t format, uint32_t tileMode, uint32_t width, uint32_t height, uint32_t depth,
                                        uint32_t addr) {
    if (g_textureRules.empty()) return nullptr;
    const bool mem1 = addr >= 0xF4000000u && addr < 0xF6000000u;
    const uint64_t key = (uint64_t)format | (uint64_t)tileMode << 12 | (uint64_t)width << 17 | (uint64_t)height << 31 |
                         (uint64_t)std::min<uint32_t>(depth, 255) << 45 | (uint64_t)mem1 << 53;
    thread_local std::unordered_map<uint64_t, std::pair<bool, TextureOverride>> cache;
    auto it = cache.find(key);
    if (it != cache.end()) return it->second.first ? &it->second.second : nullptr;
    TextureOverride o;
    bool any = false;
    auto in = [](const std::vector<int>& v, uint32_t x) { return std::find(v.begin(), v.end(), (int)x) != v.end(); };
    for (const gpack::TextureRule& r : g_textureRules) {
        if (!r.formats.empty() && !in(r.formats, format)) continue;
        if (in(r.formatsExcluded, format)) continue;
        if (!r.tileModes.empty() && !in(r.tileModes, tileMode)) continue;
        if (in(r.tileModesExcluded, tileMode)) continue;
        if (r.width != -1 && (uint32_t)r.width != width) continue;
        if (r.height != -1 && (uint32_t)r.height != height) continue;
        if (r.depth != -1 && (uint32_t)r.depth != depth) continue;
        if ((r.inMem1 == 1 && !mem1) || (r.inMem1 == 2 && mem1)) continue;
        if (r.lodBias != -1) o.hasLodBias = true, o.lodBias = r.lodBias, any = true;
        if (r.relativeLodBias != -1) o.hasRelativeLodBias = true, o.relativeLodBias = r.relativeLodBias, any = true;
        if (r.anisotropy != -1) o.anisotropy = r.anisotropy, any = true;
    }
    auto& e = cache[key] = {any, o};
    return any ? &e.second : nullptr;
}

const std::string* custom_shader(uint64_t baseHash, uint64_t auxHash, char type) {
    if (g_customShaders.empty()) return nullptr;
    auto it = g_customShaders.find(ShaderKey{baseHash, auxHash, type});
    if (it == g_customShaders.end()) return nullptr;
    static std::mutex mu;
    static std::set<const std::string*> logged;  // once per replacement (the renderer translates a shader per state variant)
    std::lock_guard<std::mutex> lk(mu);
    if (logged.insert(&it->second).second)
        LOG("[packs] shader %016llx_%016llx_%cs replaced", (unsigned long long)baseHash, (unsigned long long)auxHash, type);
    return &it->second;
}

std::string content_dir(const std::string& rel) {
    if (g_contentDirs.empty()) return "";
    auto it = g_contentDirs.find(lower(rel));
    return it == g_contentDirs.end() ? "" : it->second;
}
std::vector<DirEntry> content_entries(const std::string& relDir) {
    if (g_contentEntries.empty()) return {};
    auto it = g_contentEntries.find(lower(relDir));
    return it == g_contentEntries.end() ? std::vector<DirEntry>{} : it->second;
}

}  // namespace packs

namespace packs {
uint32_t cave_end() { return g_caveEnd; }
std::string state_key() { return g_stateKey; }

std::string describe(const std::string& packDir, const std::string& selectionText, const std::string& gameDir) {
    std::string out;
    gpack::Rules rules;
    std::string err;
    if (!gpack::parse_rules(read_file(packDir + "/rules.txt"), rules, err)) return "note\t" + err + "\n";
    auto clean = [](std::string s) {
        for (char& c : s)
            if (c == '\t' || c == '\n' || c == '\r') c = ' ';
        return s;
    };
    out += "name\t" + clean(rules.name) + "\npath\t" + clean(rules.path) + "\ndescription\t" + clean(rules.description) + "\nversion\t" +
           std::to_string(rules.version) + "\n";
    std::map<std::string, std::string> sel;
    for (auto& line : split(selectionText, '\n')) {
        auto f = split(line, '\t');
        if (f.size() >= 2) sel[f[0]] = f[1];
    }
    gpack::Resolved res = gpack::resolve(rules, sel);
    for (auto& [cat, names] : res.visible) {
        if (names.empty()) continue;
        out += "category\t" + clean(cat) + "\t" + clean(res.active[cat]);
        for (auto& n : names) out += "\t" + clean(n);
        out += "\n";
    }
    PackFiles pf = pack_files(packDir, rules);
    if (!pf.patches.empty()) {
        std::vector<uint8_t> rpx = read_bytes(gameid::game_rpx_path(gameDir));
        gpack::Module mm = gpack::module_info(rpx);
        if (!rpx.empty()) add_pack_imports(mm, pf.patches);
        gpack::PatchResult pr;
        bool ok = !rpx.empty() && gpack::apply_patches(pf.patches, res.vars, mm, kCodeCave, pr);
        out += "patches\t" + std::to_string(ok ? pr.groups : 0) + "\t" + std::to_string(pr.groupsOther) + "\n";
        for (auto& e : pr.errors) out += "note\t" + clean(e) + "\n";
    }
    if (pf.pixelShaders && rules.version > 3) out += "shaders\t" + std::to_string(pf.pixelShaders) + "\n";
    {
        size_t n = 0;
        for (auto& r : gpack::texture_rules(read_file(packDir + "/rules.txt"), res.vars))
            if (r.anisotropy >= 0 || r.lodBias != -1 || r.relativeLodBias != -1) n++;
        if (n) out += "texrules\t" + std::to_string(n) + "\n";
    }
    if (pf.contentFiles) {
        // files the game doesn't have: added (a file another game version has does nothing here)
        std::vector<std::string> mine;
        std::function<void(const std::string&, const std::string&)> walk = [&](const std::string& d, const std::string& rel) {
            for (auto& e : list_dir(d)) {
                std::string r = rel.empty() ? e.name : rel + "/" + e.name;
                if (e.dir) walk(d + "/" + e.name, r);
                else mine.push_back(r);
            }
        };
        for (auto& e : list_dir(packDir))
            if (e.dir && !strcasecmp(e.name.c_str(), "content")) walk(packDir + "/" + e.name, "");
        std::vector<std::string> added;
        for (auto& r : mine) {
            std::string p = gameDir + "/content/" + r;
            struct stat st;
            bool found = stat(p.c_str(), &st) == 0;
            if (!found) {  // the game's names ignore case
                std::string dir = gameDir + "/content", rest = r;
                found = true;
                while (found && !rest.empty()) {
                    size_t s = rest.find('/');
                    std::string part = rest.substr(0, s);
                    rest = s == std::string::npos ? "" : rest.substr(s + 1);
                    std::string hit;
                    for (auto& e : list_dir(dir))
                        if (!strcasecmp(e.name.c_str(), part.c_str())) hit = e.name;
                    found = !hit.empty();
                    dir += "/" + hit;
                }
            }
            if (!found) added.push_back(r);
        }
        out += "content\t" + std::to_string(pf.contentFiles) + "\t" + std::to_string(added.size()) + "\n";
        for (size_t i = 0; i < added.size() && i < 5; i++) out += "added\t" + clean(added[i]) + "\n";
    }
    if (!rules.titleIds.empty()) {
        uint64_t mine = game_title(gameDir, gpack::module_crc(read_bytes(gameid::game_rpx_path(gameDir))));
        if (mine && std::find(rules.titleIds.begin(), rules.titleIds.end(), mine) == rules.titleIds.end()) {
            std::string v;
            for (uint64_t t : rules.titleIds) {
                release::Id r;
                const char* n = release::of_title(t, r) ? release::name_of(r) : "?";
                if (v.find(n) == std::string::npos) v += (v.empty() ? "" : ", ") + std::string(n);
            }
            out += "versions\t" + v + "\n";
        }
    }
    for (auto& u : pf.unsupported) out += "unsupported\t" + clean(u) + "\n";
    return out;
}

}  // namespace packs

extern "C" void imp_coreinit_OSInitSemaphore(Cpu* c);
extern "C" void imp_coreinit_OSSignalSemaphore(Cpu* c);
extern "C" void imp_coreinit_OSWaitSemaphore(Cpu* c);

namespace {
constexpr uint32_t kTaskMgrSize = 0x3878, kSemaphoreSize = 0x20;
bool task_perf() {
    static const bool on = packs::task_perf_on();
    return on;
}
void armed(int bit, uint32_t site) {
    static std::atomic<uint32_t> seen{0};
    if (!(seen.fetch_or(1u << bit) & (1u << bit))) LOG("[packs] cs_task_perf site %08X armed", site);
}
void task_mgr_alloc(Cpu* c, int bit, uint32_t site) {
    if (!task_perf()) return;
    armed(bit, site);
    c->r[3] += kSemaphoreSize;
}
void task_mgr_semaphore(Cpu* c, uint32_t mgr, void (*fn)(Cpu*), int bit, uint32_t site) {
    if (!task_perf()) return;
    armed(bit, site);
    if (fn == imp_coreinit_OSWaitSemaphore && (int32_t)ld32(mgr + kTaskMgrSize + 0xC) <= 0) {
        static std::atomic<uint32_t> blocks{0};
        const uint32_t n = ++blocks;
        if ((n & (n - 1)) == 0) LOG("[packs] cs_task_perf wait blocks: %u so far, task manager %08X", n, mgr);
    }
    const uint32_t r3 = c->r[3], r4 = c->r[4];
    c->r[3] = mgr + kTaskMgrSize;
    c->r[4] = 0;
    fn(c);
    c->r[3] = r3;
    c->r[4] = r4;
}
}

extern "C" void site_0233CF90(Cpu* c) { task_mgr_alloc(c, 0, 0x0233CF90); }
extern "C" void site_0233CFC0(Cpu* c) { task_mgr_alloc(c, 1, 0x0233CFC0); }
extern "C" void site_0243C1AC(Cpu* c) { task_mgr_alloc(c, 2, 0x0243C1AC); }
extern "C" void site_025E23C4(Cpu* c) { task_mgr_alloc(c, 3, 0x025E23C4); }
extern "C" void site_025E24AC(Cpu* c) { task_mgr_semaphore(c, c->r[31], imp_coreinit_OSInitSemaphore, 4, 0x025E24AC); }
extern "C" void site_025E29CC(Cpu* c) { task_mgr_semaphore(c, c->r[31], imp_coreinit_OSSignalSemaphore, 5, 0x025E29CC); }
extern "C" void site_025E1E38(Cpu* c) { task_mgr_semaphore(c, c->r[3], imp_coreinit_OSWaitSemaphore, 6, 0x025E1E38); }
