// The patches of the game's code (see packs.h).
#include "packs.h"


#include <algorithm>
#include <chrono>
#include <atomic>
#include <cctype>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <mutex>
#include <sstream>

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
std::string g_gameDir, g_switches;
bool g_done = false;
recomp::CodePatch g_patch;
uint32_t g_caveEnd = kCodeCave;
std::string g_stateKey;
std::string lower(std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

std::string read_file(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

std::vector<uint8_t> read_bytes(const std::string& p) {
    std::string s = read_file(p);
    return std::vector<uint8_t>(s.begin(), s.end());
}

std::map<std::string, uint32_t> g_importAddrs;
std::set<uint32_t> g_importTaken;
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
void add_imports(gpack::Module& m, const std::string& text) {
    static std::mutex mu;
    std::lock_guard<std::mutex> lk(mu);
    std::set<std::string> names;
    for (size_t i = 0; i + 7 <= text.size(); i++) {
        if (strncasecmp(text.c_str() + i, "import.", 7) != 0) continue;
        size_t j = i + 7;
        while (j < text.size() && (isalnum((unsigned char)text[j]) || text[j] == '_' || text[j] == '.')) j++;
        while (j > i + 7 && text[j - 1] == '.') j--;
        if (j > i + 7) names.insert(text.substr(i + 7, j - i - 7));
    }
    for (auto& name : names) {
        auto got = g_importAddrs.find(name);
        uint32_t addr;
        if (got != g_importAddrs.end()) {
            addr = got->second;
        } else {
            size_t dot = name.find('.');
            if (dot == std::string::npos) continue;
            PpcFunc f = hle_find(lower(name.substr(0, dot)).c_str(), name.substr(dot + 1).c_str());
            if (!f) continue;
            uint32_t slot = 2166136261u;
            for (unsigned char ch : name) slot = (slot ^ ch) * 16777619u;
            do addr = kImports + 8 * (slot++ & 0xFFFF);
            while (!g_importTaken.insert(addr).second);
            g_importAddrs[name] = addr;
            dispatch::place_host(addr, f, name);
        }
        m.imports[name] = addr;
    }
}

}  // namespace

void init(const std::string& gameDir) {
    std::lock_guard<std::mutex> lk(g_mu);
    const bool taskPerf = task_perf_on(), skipFade = skip_fade_on();
    const std::string switches = std::string(taskPerf ? "cs-task-perf\n" : "") + (skipFade ? "cs-skip-fade\n" : "");
    if (g_done && g_gameDir == gameDir && g_switches == switches) return;
    g_done = true;
    g_gameDir = gameDir;
    g_switches = switches;
    g_patch = {};
    g_caveEnd = kCodeCave;
    g_stateKey.clear();
    recomp::set_code_patch(nullptr);
    std::vector<uint8_t> rpx = read_bytes(gameid::game_rpx_path(gameDir));
    gpack::Module m = gpack::module_info(rpx);
    uint32_t cave = kCodeCave;
    if (rpx.size() >= 0x1C)
        if (const gameid::Build* build = gameid::by_entry(gameid::entry_of((const char*)rpx.data())))
            release::select_id(gameid::dump_release(build->releaseId, gameid::title_id(gameDir)));
    auto builtin = [&](const char* file, const char* text, const char* what) {
        if (m.crc != 0x7467d6cf && m.crc != 0xca6b9a52) return false;
        add_imports(m, text);
        gpack::PatchResult pr;
        if (!gpack::apply_patches(file, text, m, cave, pr)) {
            for (auto& e : pr.errors) LOG("[packs] built-in Color Splash %s patch: %s", what, e.c_str());
            return false;
        }
        for (auto& w : pr.writes) g_patch.writes.push_back({w.addr, w.bytes});
        for (uint32_t a : pr.codePointers) g_patch.entries.push_back(a);
        cave = pr.caveEnd;
        LOG("[packs] built-in Color Splash %s patch: %d groups applied, cave to %08X", what, pr.groups, cave);
        return true;
    };
    if (taskPerf && builtin("patch_taskmgr.asm", kCsTaskPerfAsm, "task performance")) g_stateKey += "cs-task-perf\n";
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

uint32_t cave_end() { return g_caveEnd; }
std::string state_key() { return g_stateKey; }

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
