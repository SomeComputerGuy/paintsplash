#include "reshuffled.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "cheats.h"
#include "game_state.h"
#include "release.h"
#include "runtime.h"
#include "savestate.h"
#include "script_name.h"

namespace reshuffled {
namespace {

constexpr uint32_t kPouchSize = 2520;
constexpr uint32_t kPouchBasePaint = 0x110, kPouchMaxPaint = 0x114, kPouchLevel = 0x3F4;
constexpr uint32_t kUnitTeam = 0x3408, kUnitMinHp = 0x1E8, kUnitCondOffset = 0x28D0, kUnitActorId = 0x2D44;
constexpr uint32_t kCondPaintMagenta = 0x0E;
constexpr uint32_t kKamekMode = 0x1D10;
constexpr uint32_t kOfferItem = 16, kItemSize = 88;
constexpr uint32_t kActorStride = 0x140, kActorCount = 263, kActorHp = 0x18, kActorMsbtName = 0x34;
constexpr uint32_t kWeaponStride = 0x110, kWeaponCount = 858, kPlayerWeaponCount = 169;
constexpr uint32_t kWeaponCostR = 0x04, kWeaponCostB = 0x05, kWeaponCostY = 0x06, kWeaponHits = 0x0C;
constexpr uint32_t kWeaponDmg = 0x40, kWeaponDmg1 = 0x48, kWeaponDmg2 = 0x4C, kWeaponDmg3 = 0x50, kWeaponDmg4 = 0x54;
constexpr uint32_t kWeaponOrange = 0xB8, kWeaponRed = 0xBC, kWeaponMagenta = 0xC0, kWeaponDance = 0xD4;
constexpr uint32_t kSetEnemyList = 0x08, kSetBgm = 0x10, kEnemyListStride = 0x28, kEnemyListId = 0x04;
constexpr uint32_t kMsbtTag = 0x000E, kMsbtTagHeader = 4;
constexpr uint32_t kMsgRingSlots = 16, kMsgSlotBytes = 512, kMsgMaxChars = 255;

const release::Data kPouch{0x100B5F54};
const release::Data kMarioSpeedObj{0x100D7AE0}, kMarioRunSpeed{0x100D7B04};
const release::Code kReturnActorData{0x021EC1E8}, kReturnWeaponData{0x021EC5D4}, kReturnSetData{0x021EC508};
const release::Code kKamekSixCard{0x0218FE1C}, kSetCondition{0x021B7950};
const release::Code kGetBattleSpinCard{0x021A1A40}, kGetUnitBySlot{0x0212EAD8};
const release::Code kLevelPaintBonus{0x02211A58};

// Game Changes (independent of cheats/challenges gates)
std::atomic<bool> g_auto_flick{false}, g_show_damage{false}, g_show_stats{false};
// Challenges master + 11 challenges
std::atomic<bool> g_challenges{false};
std::atomic<bool> g_challenge_enemy_dmg{false}, g_challenge_enemy_hp{false}, g_challenge_boss_paint{false};
std::atomic<bool> g_challenge_battle_sets{false}, g_challenge_unpainted{false}, g_challenge_thing_paint{false};
std::atomic<bool> g_challenge_kamek_hide{false}, g_challenge_kamek_purple{false}, g_challenge_fewer_1up{false};
std::atomic<bool> g_challenge_no_roshambo_coins{false}, g_challenge_sleep_hammer{false};
// 7 new cheats (gated by cheats::enabled())
std::atomic<bool> g_cheat_level_damage{false}, g_cheat_no_oneshot{false}, g_cheat_boss_partners{false};
std::atomic<bool> g_cheat_partner_dmg{false}, g_cheat_boss_spin{false}, g_cheat_level_paint{false};
std::atomic<bool> g_cheat_fast_mario{false};

std::atomic<bool> g_tables_dirty{true};
std::atomic<bool> g_paint_dirty{false};
std::atomic<uint32_t> g_msg_ring{0};

bool ok(uint32_t at, uint32_t size) { return at >= mem::kMem2Start && at <= mem::kMem2End - size && !(at & 3); }
bool ok_str(uint32_t at) { return at >= mem::kMem2Start && at < mem::kMem2End - 4; }

// Effective option predicates (with exact precedence guards from SPEC.md)
bool challenges_on() { return g_challenges.load(std::memory_order_relaxed); }
bool enemy_dmg_on() { return challenges_on() && g_challenge_enemy_dmg.load(std::memory_order_relaxed) && !cheats::keeps_hp(); }
bool enemy_hp_on() { return challenges_on() && g_challenge_enemy_hp.load(std::memory_order_relaxed); }
bool boss_paint_on() { return challenges_on() && g_challenge_boss_paint.load(std::memory_order_relaxed); }
bool battle_sets_on() { return challenges_on() && g_challenge_battle_sets.load(std::memory_order_relaxed); }
bool unpainted_on() { return challenges_on() && g_challenge_unpainted.load(std::memory_order_relaxed) && !cheats::paints_cards(); }
bool thing_paint_on() { return challenges_on() && g_challenge_thing_paint.load(std::memory_order_relaxed) && !cheats::keeps_paint(); }
bool kamek_hide_on() { return challenges_on() && g_challenge_kamek_hide.load(std::memory_order_relaxed) && !cheats::disables_kamek(); }
bool kamek_purple_on() { return challenges_on() && g_challenge_kamek_purple.load(std::memory_order_relaxed); }
bool fewer_1up_on() { return challenges_on() && g_challenge_fewer_1up.load(std::memory_order_relaxed); }
bool no_roshambo_coins_on() { return challenges_on() && g_challenge_no_roshambo_coins.load(std::memory_order_relaxed) && !cheats::keeps_coins(); }
bool sleep_hammer_on() { return challenges_on() && g_challenge_sleep_hammer.load(std::memory_order_relaxed); }

bool level_damage_on() { return cheats::enabled() && g_cheat_level_damage.load(std::memory_order_relaxed); }
bool no_oneshot_on() { return cheats::enabled() && g_cheat_no_oneshot.load(std::memory_order_relaxed); }
bool boss_partners_on() { return cheats::enabled() && g_cheat_boss_partners.load(std::memory_order_relaxed); }
bool partner_dmg_on() { return cheats::enabled() && g_cheat_partner_dmg.load(std::memory_order_relaxed); }
bool boss_spin_on() { return cheats::enabled() && g_cheat_boss_spin.load(std::memory_order_relaxed); }
bool level_paint_on() { return cheats::enabled() && g_cheat_level_paint.load(std::memory_order_relaxed); }
bool fast_mario_on() { return cheats::enabled() && g_cheat_fast_mario.load(std::memory_order_relaxed); }

uint32_t current_level() {
    const uint32_t pouch = ld32(kPouch);
    if (!ok(pouch, kPouchSize)) return 0;
    const uint32_t lvl = ld32(pouch + kPouchLevel);
    return lvl > 99 ? 0 : lvl;
}

uint32_t alloc_cstr(const char* s) {
    const uint32_t len = (uint32_t)std::strlen(s) + 1;
    const uint32_t addr = mem::host_alloc(len, 4);
    mem::write_cstr(addr, s, len);
    return addr;
}

// Permanent guest string pool (allocated lazily on demand)
uint32_t intern_cstr(const char* s) {
    static std::mutex mu;
    static std::unordered_map<std::string, uint32_t> pool;
    std::lock_guard<std::mutex> lk(mu);
    auto it = pool.find(s);
    if (it != pool.end()) return it->second;
    const uint32_t addr = alloc_cstr(s);
    pool.emplace(s, addr);
    return addr;
}

struct ThingCost {
    const char* name;
    uint8_t r, b, y;
};
constexpr ThingCost kThingCosts[] = {
    {"M_1UP_KINOKO", 0, 50, 50},
    {"ROBJ_EXTINGUISHER", 100, 20, 20},
    {"ROBJ_LEMON", 20, 20, 100},
    {"ROBJ_BONE", 100, 100, 100},
    {"ROBJ_FAN", 100, 100, 100},
    {"ROBJ_LOUPE", 100, 100, 100},
    {"ROBJ_INSTANT_CAMERA", 100, 100, 100},
    {"ROBJ_INSTANT_CAMERA_ATTACK", 100, 100, 100},
    {"ROBJ_TUB", 100, 100, 100},
    {"ROBJ_OPENER", 100, 100, 100},
    {"ROBJ_TEAPOT", 100, 100, 100},
    {"ROBJ_BATTERY", 200, 5, 5},
    {"ROBJ_COMPASS", 100, 100, 100},
    {"ROBJ_COMPASS_ATTACK", 100, 100, 100},
    {"ROBJ_CORK", 100, 100, 100},
    {"ROBJ_WASHER", 100, 100, 100},
    {"ROBJ_WASHER_EU", 100, 100, 100},
    {"ROBJ_BULB", 20, 20, 200},
    {"ROBJ_SALT_AND_PERRER", 100, 100, 100},
    {"ROBJ_BRAZIER", 100, 100, 100},
    {"ROBJ_TURNIP", 200, 20, 20},
    {"ROBJ_PLUNGER", 100, 100, 100},
    {"ROBJ_DRYER", 100, 100, 100},
    {"ROBJ_ICE_PICK", 20, 200, 20},
    {"ROBJ_LUCKYCAT", 100, 100, 100},
    {"ROBJ_MIRROR_BALL", 100, 100, 100},
    {"ROBJ_PIGGY_BANK", 200, 20, 20},
    {"ROBJ_BALLOON", 200, 20, 20},
    {"ROBJ_HAMMER", 20, 20, 200},
    {"ROBJ_RECORDER", 20, 20, 200},
    {"ROBJ_MEGAPHONE", 20, 200, 20},
    {"M_PAINKY", 200, 200, 200},
    {"M_FIRE_HAMMER", 150, 0, 0},
};

struct BossPaintMod {
    const char* name;
    uint32_t offset;
    int32_t turns;
};
constexpr BossPaintMod kBossPaintMods[] = {
    {"BPK_HIP_ATTACK", kWeaponMagenta, 3},
    {"WDY_GLD_HEI_ATTACK", kWeaponRed, 2},
    {"WDY_COIN_1_ATTACK", kWeaponRed, 2},
    {"IGY_MAGIC_TRI_ATTACK", kWeaponOrange, 2},
    {"IGY_MAGIC_ATTACK", kWeaponOrange, 2},
    {"IGY_KOURA_ATTACK", kWeaponOrange, 2},
};

struct LethalMod {
    const char* name;
    int32_t dmg;
    bool has_bonuses;
    int32_t b1, b2, b3, b4;
};
constexpr LethalMod kLethalMods[] = {
    {"MTN_FIRE_ATTACK", 25, false, 0, 0, 0, 0},
    {"IGY_DOSSUN_ATTACK", 30, false, 0, 0, 0, 0},
    {"IGY_MAGIC_TRI_ATTACK", 15, false, 0, 0, 0, 0},
    {"LDW_MISSILE_KILL_ATTACK", 15, false, 0, 0, 0, 0},
    {"LAR_SPECIAL_HIP_ATTACK", 5, true, 10, 20, 30, 40},
    {"LMY_BIG_BALL_ATTACK", 3, false, 0, 0, 0, 0},
    {"LMY_BIG_BALL_LAST_ATTACK", 15, false, 0, 0, 0, 0},
};

struct SetPatchSpec {
    const char* set_name;
    int slot;  // >= 0 for Enemy_List[slot].enemyID, -1 for BGM
    const char* value;
};
constexpr SetPatchSpec kSetPatchSpecs[] = {
    {"BB_TR_SET_21", 1, "B_PKF"},
    {"BB_TR_SET_22", 1, "MTX_HEI"},
    {"BB_TR_SET_22", 2, "KPA_BBL"},
    {"BB_TR_SET_22", 3, "KPA_BBL"},
    {"BB_TR_SET_23", 1, "SLV_HEI"},
    {"BB_TR_SET_23", 2, "GBN"},
    {"BB_TR_SET_23", 3, "GBN"},
    {"BB_TR_SET_23", 4, "D_HEI"},
    {"BB_TR_SET_23", -1, "BGM_BTL_ThiefHeiho"},
    {"V2_VP_SET_02", 3, "B_MG_OUT_BRS"},
    {"V2_VP_SET_03", 2, "GBN"},
    {"V2_VP_SET_03", 3, "ST_MUC_R"},
    {"V2_VP_SET_03", 4, "ST_MUC_Y"},
};

// Captured guest tables & vanilla snapshots (protected by g_tables_mu)
std::mutex g_tables_mu;
uint32_t g_actor_base = 0;
uint32_t g_weapon_base = 0;
bool g_sets_captured = false;

std::array<int32_t, kActorCount> g_vanilla_actor_hp{};
int g_idx_ldw_ship = -1, g_idx_pat = -1, g_idx_st_hei_b = -1;
std::unordered_map<std::string, uint32_t> g_actor_by_msbt;

std::array<int32_t, kPlayerWeaponCount> g_vanilla_player_dmg{};
std::unordered_map<std::string, uint32_t> g_weapon_by_name;

struct ThingSnap {
    uint32_t addr = 0;
    uint8_t vr = 0, vb = 0, vy = 0;
    uint8_t mr = 0, mb = 0, my = 0;
};
std::vector<ThingSnap> g_thing_snaps;

struct BossPaintSnap {
    uint32_t addr = 0;
    uint32_t offset = 0;
    int32_t vanilla = 0;
    int32_t modded = 0;
};
std::vector<BossPaintSnap> g_boss_paint_snaps;

struct LethalSnap {
    uint32_t addr = 0;
    int32_t vdmg = 0, vb1 = 0, vb2 = 0, vb3 = 0, vb4 = 0;
    int32_t mdmg = 0, mb1 = 0, mb2 = 0, mb3 = 0, mb4 = 0;
    bool has_bonuses = false;
};
std::vector<LethalSnap> g_lethal_snaps;

uint32_t g_sleep_hammer_addr = 0;
int32_t g_vanilla_sleep_hits = 3, g_vanilla_sleep_dance = 0;

struct SetPatchSnap {
    uint32_t field_addr = 0;
    uint32_t vanilla_ptr = 0;
    uint32_t modded_ptr = 0;
};
std::vector<SetPatchSnap> g_set_snaps;

uint32_t g_applied_mask = ~0u;
uint32_t g_applied_level = ~0u;
unsigned g_applied_loads = ~0u;

// Level paint cache (protected by g_paint_mu)
std::mutex g_paint_mu;
uint32_t g_paint_bonus_level = ~0u;
uint32_t g_vanilla_paint_bonus = 0;
bool g_paint_applied_on = false;
uint32_t g_paint_applied_level = ~0u;
unsigned g_paint_applied_loads = ~0u;

// Boss spin captured Thing card name
std::mutex g_boss_spin_mu;
const char* g_boss_spin_thing = nullptr;

uint32_t compute_table_mask() {
    return (enemy_hp_on() ? 1u << 0 : 0u) |
           (boss_paint_on() ? 1u << 1 : 0u) |
           (battle_sets_on() ? 1u << 2 : 0u) |
           (thing_paint_on() ? 1u << 3 : 0u) |
           (sleep_hammer_on() ? 1u << 4 : 0u) |
           (level_damage_on() ? 1u << 5 : 0u) |
           (no_oneshot_on() ? 1u << 6 : 0u);
}

bool tables_still_valid_locked() {
    if (!g_actor_base || !g_weapon_base) return false;
    if (!ok(g_actor_base, kActorCount * kActorStride)) return false;
    if (!ok(g_weapon_base, kWeaponCount * kWeaponStride)) return false;
    const uint32_t a0 = ld32(g_actor_base), w0 = ld32(g_weapon_base);
    return ok_str(a0) && mem::read_cstr(a0) == "CAMERA_MAR" && ok_str(w0) && mem::read_cstr(w0) == "DUMMY";
}

void capture_tables_with_cpu_locked(Cpu* c) {
    if (tables_still_valid_locked() && g_sets_captured) return;
    GuestVolatileGuard guard(c);
    const uint32_t actor_base = guest_call(c, kReturnActorData, {intern_cstr("CAMERA_MAR")});
    const uint32_t weapon_base = guest_call(c, kReturnWeaponData, {intern_cstr("DUMMY")});
    if (!ok(actor_base, kActorCount * kActorStride) || !ok(weapon_base, kWeaponCount * kWeaponStride)) return;

    if (actor_base != g_actor_base) {
        g_actor_base = actor_base;
        g_idx_ldw_ship = g_idx_pat = g_idx_st_hei_b = -1;
        g_actor_by_msbt.clear();
        for (uint32_t i = 0; i < kActorCount; i++) {
            const uint32_t a = actor_base + i * kActorStride;
            g_vanilla_actor_hp[i] = (int32_t)ld32(a + kActorHp);
            const uint32_t id_p = ld32(a);
            if (ok_str(id_p)) {
                const std::string id = mem::read_cstr(id_p);
                if (id == "LDW_SHIP") g_idx_ldw_ship = (int)i;
                else if (id == "PAT") g_idx_pat = (int)i;
                else if (id == "ST_HEI_B") g_idx_st_hei_b = (int)i;
            }
            const uint32_t msbt_p = ld32(a + kActorMsbtName);
            if (ok_str(msbt_p)) {
                std::string msbt = mem::read_cstr(msbt_p);
                if (!msbt.empty() && !g_actor_by_msbt.contains(msbt)) g_actor_by_msbt.emplace(std::move(msbt), a);
            }
        }
    }

    if (weapon_base != g_weapon_base) {
        g_weapon_base = weapon_base;
        g_weapon_by_name.clear();
        for (uint32_t i = 0; i < kWeaponCount; i++) {
            const uint32_t w = weapon_base + i * kWeaponStride;
            if (i < kPlayerWeaponCount) g_vanilla_player_dmg[i] = (int32_t)ld32(w + kWeaponDmg);
            const uint32_t id_p = ld32(w);
            if (ok_str(id_p)) g_weapon_by_name.emplace(mem::read_cstr(id_p), w);
        }

        g_thing_snaps.clear();
        for (const auto& tc : kThingCosts) {
            auto it = g_weapon_by_name.find(tc.name);
            if (it == g_weapon_by_name.end()) continue;
            const uint32_t w = it->second;
            g_thing_snaps.push_back({w, ld8(w + kWeaponCostR), ld8(w + kWeaponCostB), ld8(w + kWeaponCostY), tc.r, tc.b, tc.y});
        }

        g_boss_paint_snaps.clear();
        for (const auto& bp : kBossPaintMods) {
            auto it = g_weapon_by_name.find(bp.name);
            if (it == g_weapon_by_name.end()) continue;
            const uint32_t w = it->second;
            g_boss_paint_snaps.push_back({w, bp.offset, (int32_t)ld32(w + bp.offset), bp.turns});
        }

        g_lethal_snaps.clear();
        for (const auto& lm : kLethalMods) {
            auto it = g_weapon_by_name.find(lm.name);
            if (it == g_weapon_by_name.end()) continue;
            const uint32_t w = it->second;
            g_lethal_snaps.push_back({
                w,
                (int32_t)ld32(w + kWeaponDmg),
                (int32_t)ld32(w + kWeaponDmg1),
                (int32_t)ld32(w + kWeaponDmg2),
                (int32_t)ld32(w + kWeaponDmg3),
                (int32_t)ld32(w + kWeaponDmg4),
                lm.dmg, lm.b1, lm.b2, lm.b3, lm.b4, lm.has_bonuses,
            });
        }

        g_sleep_hammer_addr = 0;
        if (auto it = g_weapon_by_name.find("M_SMALL_HAMMER_X3"); it != g_weapon_by_name.end()) {
            g_sleep_hammer_addr = it->second;
            g_vanilla_sleep_hits = (int32_t)ld32(g_sleep_hammer_addr + kWeaponHits);
            g_vanilla_sleep_dance = (int32_t)ld32(g_sleep_hammer_addr + kWeaponDance);
        }
    }

    if (!g_sets_captured) {
        g_set_snaps.clear();
        for (const auto& sp : kSetPatchSpecs) {
            const uint32_t set = guest_call(c, kReturnSetData, {intern_cstr(sp.set_name)});
            if (!ok(set, kSetBgm + 4)) continue;
            uint32_t field_addr = 0;
            if (sp.slot < 0) {
                field_addr = set + kSetBgm;
            } else {
                const uint32_t list = ld32(set + kSetEnemyList);
                const uint32_t entry = list + (uint32_t)sp.slot * kEnemyListStride;
                if (!ok(entry, kEnemyListStride)) continue;
                field_addr = entry + kEnemyListId;
            }
            g_set_snaps.push_back({field_addr, ld32(field_addr), intern_cstr(sp.value)});
        }
        g_sets_captured = !g_set_snaps.empty();
    }
}

void sync_tables_locked() {
    if (!tables_still_valid_locked()) return;
    const uint32_t mask = compute_table_mask();
    const uint32_t lvl = current_level();
    const unsigned loads = ss::load_count();
    if (!g_tables_dirty.load(std::memory_order_relaxed) && mask == g_applied_mask && lvl == g_applied_level && loads == g_applied_loads) return;

    // 1. Enemy HP (263 actors from CAMERA_MAR)
    const bool hp3x = (mask & (1u << 0)) != 0;
    for (uint32_t i = 0; i < kActorCount; i++) {
        int32_t hp = g_vanilla_actor_hp[i];
        if (hp3x) {
            hp *= 3;
            if ((int)i == g_idx_ldw_ship) hp = 3;
            else if ((int)i == g_idx_pat) hp = 100;
            else if ((int)i == g_idx_st_hei_b) hp *= 2;
        }
        st32(g_actor_base + i * kActorStride + kActorHp, (uint32_t)hp);
    }

    // 2. Boss paint status effects
    const bool boss_paint = (mask & (1u << 1)) != 0;
    for (const auto& s : g_boss_paint_snaps) st32(s.addr + s.offset, (uint32_t)(boss_paint ? s.modded : s.vanilla));

    // 3. Battle sets
    const bool sets = (mask & (1u << 2)) != 0;
    for (const auto& s : g_set_snaps) st32(s.field_addr, sets ? s.modded_ptr : s.vanilla_ptr);

    // 4. Thing paint costs (+ M_FIRE_HAMMER)
    const bool thing_paint = (mask & (1u << 3)) != 0;
    for (const auto& s : g_thing_snaps) {
        st8(s.addr + kWeaponCostR, thing_paint ? s.mr : s.vr);
        st8(s.addr + kWeaponCostB, thing_paint ? s.mb : s.vb);
        st8(s.addr + kWeaponCostY, thing_paint ? s.my : s.vy);
    }

    // 5. Sleep hammer (M_SMALL_HAMMER_X3)
    if (g_sleep_hammer_addr) {
        const bool sleep = (mask & (1u << 4)) != 0;
        st32(g_sleep_hammer_addr + kWeaponHits, (uint32_t)(sleep ? 1 : g_vanilla_sleep_hits));
        st32(g_sleep_hammer_addr + kWeaponDance, (uint32_t)(sleep ? 1 : g_vanilla_sleep_dance));
    }

    // 6. Level damage scaling (all 169 player weapons 0..168, deterministic from vanilla snapshot)
    const bool lvl_dmg = (mask & (1u << 5)) != 0;
    const float mult = lvl_dmg ? (1.0f + 0.1f * (float)lvl) : 1.0f;
    for (uint32_t i = 0; i < kPlayerWeaponCount; i++) {
        const int32_t dmg = lvl_dmg ? (int32_t)((float)g_vanilla_player_dmg[i] * mult) : g_vanilla_player_dmg[i];
        st32(g_weapon_base + i * kWeaponStride + kWeaponDmg, (uint32_t)dmg);
    }

    // 7. No one-shots (7 boss lethal weapon overrides)
    const bool no_os = (mask & (1u << 6)) != 0;
    for (const auto& s : g_lethal_snaps) {
        st32(s.addr + kWeaponDmg, (uint32_t)(no_os ? s.mdmg : s.vdmg));
        if (s.has_bonuses) {
            st32(s.addr + kWeaponDmg1, (uint32_t)(no_os ? s.mb1 : s.vb1));
            st32(s.addr + kWeaponDmg2, (uint32_t)(no_os ? s.mb2 : s.vb2));
            st32(s.addr + kWeaponDmg3, (uint32_t)(no_os ? s.mb3 : s.vb3));
            st32(s.addr + kWeaponDmg4, (uint32_t)(no_os ? s.mb4 : s.vb4));
        }
    }

    g_applied_mask = mask;
    g_applied_level = lvl;
    g_applied_loads = loads;
    g_tables_dirty.store(false, std::memory_order_relaxed);
}

void sync_paint_with_cpu(Cpu* c) {
    const uint32_t pouch = ld32(kPouch);
    if (!ok(pouch, kPouchSize)) return;
    const uint32_t lvl = current_level();
    const bool on = level_paint_on();
    const unsigned loads = ss::load_count();
    std::lock_guard<std::mutex> lk(g_paint_mu);
    if (!g_paint_dirty.load(std::memory_order_relaxed) && on == g_paint_applied_on && lvl == g_paint_applied_level && loads == g_paint_applied_loads) return;
    uint32_t vanilla_bonus = g_vanilla_paint_bonus;
    if (g_paint_bonus_level != lvl) {
        GuestVolatileGuard guard(c);
        vanilla_bonus = guest_call(c, kLevelPaintBonus, {lvl});
        g_vanilla_paint_bonus = vanilla_bonus;
        g_paint_bonus_level = lvl;
    }
    const uint32_t base = ld32(pouch + kPouchBasePaint);
    st32(pouch + kPouchMaxPaint, base + vanilla_bonus + (on ? 30u * lvl : 0u));
    g_paint_applied_on = on;
    g_paint_applied_level = lvl;
    g_paint_applied_loads = loads;
    g_paint_dirty.store(false, std::memory_order_relaxed);
}

void maybe_sync_on_guest(Cpu* c) {
    if (game_state::now() & game_state::kTitle) return;
    {
        std::lock_guard<std::mutex> lk(g_tables_mu);
        if (!tables_still_valid_locked() || !g_sets_captured) capture_tables_with_cpu_locked(c);
        sync_tables_locked();
    }
    if (g_paint_dirty.load(std::memory_order_relaxed)) sync_paint_with_cpu(c);
}

uint32_t lookup_weapon_for_card_locked(std::string_view suffix) {
    if (suffix.ends_with("_100")) suffix.remove_suffix(4);
    auto try_name = [&](const std::string& candidate) -> uint32_t {
        auto it = g_weapon_by_name.find(candidate);
        return it != g_weapon_by_name.end() ? it->second : 0;
    };
    if (suffix == "SALT_AND_PEPPER") return try_name("ROBJ_SALT_AND_PERRER");
    if (suffix == "SMPL_SALT_AND_PEPPER") return try_name("ROBJ_SAMPLE_SALT_AND_PERRER");
    if (suffix.starts_with("SMPL_")) {
        if (uint32_t w = try_name("ROBJ_SAMPLE_" + std::string(suffix.substr(5)))) return w;
    }
    if (uint32_t w = try_name("M_" + std::string(suffix))) return w;
    if (uint32_t w = try_name("ROBJ_" + std::string(suffix))) return w;
    // Handle PNL_HAMMERX2 -> M_HAMMER_X2, PNL_JUMPX3 -> M_JUMP_X3, etc.
    if (suffix.size() > 2 && suffix[suffix.size() - 2] == 'X' && suffix[suffix.size() - 3] != '_') {
        std::string with_us = "M_";
        with_us.append(suffix.substr(0, suffix.size() - 2));
        with_us.push_back('_');
        with_us.append(suffix.substr(suffix.size() - 2));
        if (uint32_t w = try_name(with_us)) return w;
    }
    return 0;
}

std::string build_stats_suffix(std::string_view key) {
    std::lock_guard<std::mutex> lk(g_tables_mu);
    if (!tables_still_valid_locked()) return {};
    char buf[96];
    if (key.starts_with("ItemHelp_PNL_")) {
        const uint32_t w = lookup_weapon_for_card_locked(key.substr(13));
        if (!w) return {};
        const int32_t dmg = (int32_t)ld32(w + kWeaponDmg);
        const int32_t hits = (int32_t)ld32(w + kWeaponHits);
        const uint8_t r = ld8(w + kWeaponCostR), b = ld8(w + kWeaponCostB), y = ld8(w + kWeaponCostY);
        std::string out;
        if (dmg > 0) {
            if (hits > 1) snprintf(buf, sizeof buf, " [DMG:%dx%d]", dmg, hits);
            else snprintf(buf, sizeof buf, " [DMG:%d]", dmg);
            out += buf;
        }
        if (r || b || y) {
            snprintf(buf, sizeof buf, " [R:%u B:%u Y:%u]", r, b, y);
            out += buf;
        }
        return out;
    }
    if (key.starts_with("Name_")) {
        auto it = g_actor_by_msbt.find(std::string(key));
        if (it == g_actor_by_msbt.end()) return {};
        const int32_t hp = (int32_t)ld32(it->second + kActorHp);
        if (hp <= 0) return {};
        snprintf(buf, sizeof buf, " [HP:%d]", hp);
        return buf;
    }
    return {};
}

uint32_t append_msbt_suffix(uint32_t src, std::string_view suffix) {
    static const uint32_t ring = mem::host_alloc(kMsgRingSlots * kMsgSlotBytes, 16);
    const uint32_t dst = ring + (g_msg_ring.fetch_add(1, std::memory_order_relaxed) & (kMsgRingSlots - 1)) * kMsgSlotBytes;
    uint32_t out_n = 0;
    uint32_t at = src;
    while (out_n < kMsgMaxChars) {
        if (!ok_str(at)) break;
        const uint16_t ch = ld16(at);
        if (ch == 0) break;
        if (ch == kMsbtTag) {
            const uint32_t param_words = ok_str(at + 6) ? (ld16(at + 6) / 2u) : 0u;
            const uint32_t tag_words = kMsbtTagHeader + param_words;
            if (out_n + tag_words >= kMsgMaxChars) break;
            for (uint32_t i = 0; i < tag_words; i++, at += 2) st16(dst + 2 * out_n++, ld16(at));
        } else {
            st16(dst + 2 * out_n++, ch);
            at += 2;
        }
    }
    for (char ch : suffix) {
        if (out_n >= kMsgMaxChars) break;
        st16(dst + 2 * out_n++, (uint16_t)(unsigned char)ch);
    }
    st16(dst + 2 * out_n, 0);
    return dst;
}

const char* boss_thing_for_actor(std::string_view actor_id) {
    if (actor_id == "MTN") return "PNL_EXTINGUISHER";
    if (actor_id == "IGY") return "PNL_BONE";
    if (actor_id == "LDW") return "PNL_BALLOON";
    if (actor_id == "WDY") return "PNL_INSTANT_CAMERA";
    if (actor_id == "LAR") return "PNL_CORK";
    if (actor_id == "LMY") return "PNL_ICE_PICK";
    if (actor_id == "ROY") return "PNL_WASHER";
    if (actor_id == "BEEF") return "PNL_SALT_AND_PEPPER";
    return nullptr;
}

}  // namespace

std::string patch() {
    char text[4096];
    snprintf(text, sizeof text, R"ASM([ReshuffledCode]
moduleMatches = 0x7467d6cf, 0xca6b9a52
.origin = codecave
_AutoFlick:
bl import.paintsplash.AutoFlickOn
cmpwi r3, 0
lwz r3, 0(r28)
beq _AutoFlickOff
b 0x%08X
_AutoFlickOff:
bl 0x%08X
b 0x%08X
_ScaleBattleDamage:
mflr r4
bl import.paintsplash.ScaleBattleDamage
mtlr r4
fctiwz f13, f0
b 0x%08X
_UnpaintAddedCard:
mflr r9
bl import.paintsplash.UnpaintAddedCard
mtlr r9
b 0x%08X
0x%08X = b _AutoFlick
0x%08X = bla import.paintsplash.ShowDamageTeam
0x%08X = bla import.paintsplash.FormatMsgText
0x%08X = b _ScaleBattleDamage
0x%08X = b _UnpaintAddedCard
0x%08X = bla import.paintsplash.KamekHideCards
0x%08X = bla import.paintsplash.KamekPurplePaint
0x%08X = bla import.paintsplash.SpinCardNo1Up
0x%08X = bla import.paintsplash.SpinCardNo1Up
0x%08X = bla import.paintsplash.OnLevelUp
0x%08X = bla import.paintsplash.FixMinHP
0x%08X = bla import.paintsplash.BossOnFlag
0x%08X = bla import.paintsplash.BossCardOnFlag
0x%08X = bla import.paintsplash.BossSpinScan
0x%08X = bla import.paintsplash.BossSpinCard
0x%08X = bla import.paintsplash.LevelMaxPaint
)ASM",
             release::code(0x0219E440), release::code(0x021923F4), release::code(0x0219E270),
             release::code(0x0213DC3C),
             release::code(0x0220D648),
             release::code(0x0219E26C),
             release::code(0x02140CA8),
             release::code(0x024389C0),
             release::code(0x0213DC38),
             release::code(0x0221249C),
             release::code(0x0218FBFC),
             release::code(0x02190608),
             release::code(0x021A2018),
             release::code(0x021A22E4),
             release::code(0x0217DEE8),
             release::code(0x024C84F0),
             release::code(0x024C9480),
             release::code(0x024C95A8),
             release::code(0x021A1E94),
             release::code(0x021A2480),
             release::code(0x02211B04));
    return text;
}

void set_option(std::string_view name, int value) {
    static constexpr struct {
        std::string_view name;
        std::atomic<bool>* flag;
        bool affects_tables;
        bool affects_paint;
    } kOptions[] = {
        {"auto_flick", &g_auto_flick, false, false},
        {"show_damage", &g_show_damage, false, false},
        {"show_stats", &g_show_stats, false, false},
        {"challenges", &g_challenges, true, false},
        {"challenge_enemy_dmg", &g_challenge_enemy_dmg, false, false},
        {"challenge_enemy_hp", &g_challenge_enemy_hp, true, false},
        {"challenge_boss_paint", &g_challenge_boss_paint, true, false},
        {"challenge_battle_sets", &g_challenge_battle_sets, true, false},
        {"challenge_unpainted", &g_challenge_unpainted, false, false},
        {"challenge_thing_paint", &g_challenge_thing_paint, true, false},
        {"challenge_kamek_hide", &g_challenge_kamek_hide, false, false},
        {"challenge_kamek_purple", &g_challenge_kamek_purple, false, false},
        {"challenge_fewer_1up", &g_challenge_fewer_1up, false, false},
        {"challenge_no_roshambo_coins", &g_challenge_no_roshambo_coins, false, false},
        {"challenge_sleep_hammer", &g_challenge_sleep_hammer, true, false},
        {"cheat_level_damage", &g_cheat_level_damage, true, false},
        {"cheat_no_oneshot", &g_cheat_no_oneshot, true, false},
        {"cheat_boss_partners", &g_cheat_boss_partners, false, false},
        {"cheat_partner_dmg", &g_cheat_partner_dmg, false, false},
        {"cheat_boss_spin", &g_cheat_boss_spin, false, false},
        {"cheat_level_paint", &g_cheat_level_paint, false, true},
        {"cheat_fast_mario", &g_cheat_fast_mario, false, false},
    };
    for (const auto& o : kOptions) {
        if (o.name == name) {
            o.flag->store(value != 0, std::memory_order_relaxed);
            if (o.affects_tables) g_tables_dirty.store(true, std::memory_order_relaxed);
            if (o.affects_paint) g_paint_dirty.store(true, std::memory_order_relaxed);
            return;
        }
    }
}

void on_swap() {
    // 1. Live Mario run speed float (once static object vtable is initialized)
    if (ld32(kMarioSpeedObj) != 0) {
        const float target = fast_mario_on() ? 0.85f : 0.45f;
        if (ldf32(kMarioRunSpeed) != target) stf32(kMarioRunSpeed, target);
    }

    if (game_state::now() & game_state::kTitle) return;

    // 2. Reconcile data tables if already captured on a guest thread (never call guest_call here!)
    {
        std::lock_guard<std::mutex> lk(g_tables_mu);
        if (tables_still_valid_locked()) {
            const uint32_t mask = compute_table_mask();
            const uint32_t lvl = current_level();
            const unsigned loads = ss::load_count();
            if (g_tables_dirty.load(std::memory_order_relaxed) || mask != g_applied_mask || lvl != g_applied_level || loads != g_applied_loads)
                sync_tables_locked();
        }
    }

    // 3. Reconcile max paint on live toggle / save-state load (using cached bonus if available; else mark dirty for guest thread)
    const uint32_t pouch = ld32(kPouch);
    if (ok(pouch, kPouchSize)) {
        const uint32_t lvl = current_level();
        const bool on = level_paint_on();
        const unsigned loads = ss::load_count();
        std::lock_guard<std::mutex> lk(g_paint_mu);
        if (g_paint_dirty.load(std::memory_order_relaxed) || on != g_paint_applied_on || lvl != g_paint_applied_level || loads != g_paint_applied_loads) {
            if (g_paint_bonus_level == lvl) {
                const uint32_t base = ld32(pouch + kPouchBasePaint);
                st32(pouch + kPouchMaxPaint, base + g_vanilla_paint_bonus + (on ? 30u * lvl : 0u));
                g_paint_applied_on = on;
                g_paint_applied_level = lvl;
                g_paint_applied_loads = loads;
                g_paint_dirty.store(false, std::memory_order_relaxed);
            } else {
                g_paint_dirty.store(true, std::memory_order_relaxed);
            }
        }
    }
}

bool hide_painted_in_shop(uint32_t shop_offer) {
    if (!unpainted_on() || !ok(shop_offer, kOfferItem + 4)) return false;
    const uint32_t item = ld32(shop_offer + kOfferItem);
    if (!ok(item, kItemSize)) return false;
    const uint32_t name = ld32(item);
    return ok_str(name) && mem::read_cstr(name).ends_with("_100");
}

bool roshambo_no_coins() { return no_roshambo_coins_on(); }

bool roshambo_free_entry(Cpu* c) { return no_roshambo_coins_on() && running_script_function(c) == "TryPayCoin"; }

HLE(paintsplash, AutoFlickOn) {
    maybe_sync_on_guest(c);
    c->r[3] = g_auto_flick.load(std::memory_order_relaxed) ? 1u : 0u;
}

HLE(paintsplash, ShowDamageTeam) {
    const uint32_t team = ld32(c->r[26] + kUnitTeam);
    c->r[8] = (g_show_damage.load(std::memory_order_relaxed) && team == 2) ? 0u : team;
}

HLE(paintsplash, FormatMsgText) {
    c->r[0] = ld32(c->r[1] + 0x14);
    maybe_sync_on_guest(c);
    if (!g_show_stats.load(std::memory_order_relaxed)) return;
    const uint32_t text_ptr = c->r[3], key_ptr = c->r[31];
    if (!ok_str(text_ptr) || !ok_str(key_ptr)) return;
    const std::string key = mem::read_cstr(key_ptr);
    const std::string suffix = build_stats_suffix(key);
    if (!suffix.empty()) c->r[3] = append_msbt_suffix(text_ptr, suffix);
}

HLE(paintsplash, ScaleBattleDamage) {
    maybe_sync_on_guest(c);
    const uint32_t attacker = c->r[23], target = c->r[28];
    const uint32_t a_team = ok(attacker, kUnitTeam + 4) ? ld32(attacker + kUnitTeam) : ~0u;
    const uint32_t t_team = ok(target, kUnitTeam + 4) ? ld32(target + kUnitTeam) : ~0u;
    double dmg = c->f[0].ps0;
    if (enemy_dmg_on() && a_team == 2 && t_team != 2 && dmg > 1.0) dmg *= 2.0;
    if (partner_dmg_on() && a_team == 1 && t_team == 2 && dmg > 0.0) dmg *= 2.0;
    c->f[0].ps0 = c->f[0].ps1 = dmg;
}

HLE(paintsplash, UnpaintAddedCard) {
    maybe_sync_on_guest(c);
    if (!unpainted_on()) return;
    uint32_t plain = 0;
    if (cheats::is_unpainted_of(c->r[4], &plain)) c->r[4] = plain;
}

HLE(paintsplash, KamekHideCards) {
    const uint32_t ui = c->r[31];
    if (kamek_hide_on() && ok(ui, kKamekMode + 4)) {
        st32(ui + kKamekMode, 2);
        c->r[4] = 2;
    } else {
        c->r[4] = ld32(ui + kKamekMode);
    }
}

HLE(paintsplash, KamekPurplePaint) {
    if (kamek_purple_on()) {
        const uint32_t mario = cheats::mario_unit();
        if (ok(mario, kUnitCondOffset + 0x50)) {
            GuestVolatileGuard guard(c);
            guest_call(c, kSetCondition, {mario + kUnitCondOffset, kCondPaintMagenta, 13});
        }
        return;
    }
    guest_call(c, kKamekSixCard, {c->r[3]});
}

HLE(paintsplash, SpinCardNo1Up) {
    const uint32_t card = guest_call(c, kGetBattleSpinCard, {c->r[3], c->r[4], c->r[5]});
    if (fewer_1up_on() && ok_str(card) && mem::read_cstr(card) == "PNL_1UP_KINOKO_100") {
        c->r[3] = intern_cstr("PNL_SALT_AND_PEPPER");
        return;
    }
    c->r[3] = card;
}

HLE(paintsplash, OnLevelUp) {
    g_tables_dirty.store(true, std::memory_order_relaxed);
    g_paint_dirty.store(true, std::memory_order_relaxed);
    maybe_sync_on_guest(c);
    c->r[5] = 1;
}

HLE(paintsplash, FixMinHP) {
    const uint32_t unit = c->r[3];
    const float hp = (float)c->f[31].ps0;
    if (no_oneshot_on() && hp == 1.0f && ok(unit, kUnitTeam + 4) && ld32(unit + kUnitTeam) == 2) return;
    stf32(unit + kUnitMinHp, hp);
}

HLE(paintsplash, BossOnFlag) {
    if (!boss_partners_on()) c->r[0] |= 0x20000000u;
}

HLE(paintsplash, BossCardOnFlag) {
    if (!boss_partners_on()) c->r[0] |= 0x08000000u;
}

HLE(paintsplash, BossSpinScan) {
    const uint32_t mgr = c->r[3], slot = c->r[4];
    if (slot == 3) {
        std::lock_guard<std::mutex> lk(g_boss_spin_mu);
        g_boss_spin_thing = nullptr;
    }
    const uint32_t unit = guest_call(c, kGetUnitBySlot, {mgr, slot});
    if (ok(unit, kUnitActorId + 4)) {
        const uint32_t id_p = ld32(unit + kUnitActorId);
        if (ok_str(id_p)) {
            if (const char* thing = boss_thing_for_actor(mem::read_cstr(id_p))) {
                std::lock_guard<std::mutex> lk(g_boss_spin_mu);
                g_boss_spin_thing = thing;
            }
        }
    }
    c->r[3] = unit;
}

HLE(paintsplash, BossSpinCard) {
    if (boss_spin_on()) {
        const char* thing = nullptr;
        {
            std::lock_guard<std::mutex> lk(g_boss_spin_mu);
            thing = g_boss_spin_thing;
        }
        if (thing) {
            c->r[3] = intern_cstr(thing);
            return;
        }
    }
    c->r[3] = guest_call(c, kGetBattleSpinCard, {c->r[3], c->r[4], c->r[5]});
}

HLE(paintsplash, LevelMaxPaint) {
    const uint32_t pouch = c->r[31], base = c->r[12], vanilla_bonus = c->r[3];
    const uint32_t lvl = ok(pouch, kPouchSize) ? ld32(pouch + kPouchLevel) : 0u;
    const bool on = level_paint_on();
    {
        std::lock_guard<std::mutex> lk(g_paint_mu);
        g_paint_bonus_level = lvl;
        g_vanilla_paint_bonus = vanilla_bonus;
        g_paint_applied_on = on;
        g_paint_applied_level = lvl;
        g_paint_applied_loads = ss::load_count();
        g_paint_dirty.store(false, std::memory_order_relaxed);
    }
    c->r[0] = base + vanilla_bonus + (on ? 30u * lvl : 0u);
}

}  // namespace reshuffled
