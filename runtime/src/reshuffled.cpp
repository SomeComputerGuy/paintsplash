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
constexpr uint32_t kPouchPaintR = 0x104, kPouchPaintB = 0x108, kPouchPaintY = 0x10C;
constexpr uint32_t kPouchBasePaint = 0x110, kPouchMaxPaint = 0x114, kPouchCards = 280, kPouchLevel = 0x3F4;
constexpr uint32_t kCardPlaces = 99;
constexpr uint32_t kUnitMinHp = 0x1E8, kUnitHp = 0x1EC, kUnitFlags = 0x204;
constexpr uint32_t kUnitCondOffset = 0x28D0, kUnitActorId = 0x2D44, kUnitTeam = 0x3408;
constexpr uint32_t kCondPaintMagenta = 0x0E;
constexpr uint32_t kKamekMode = 0x1D10;
constexpr uint32_t kOfferItem = 16, kItemSize = 88, kItemCardData = 0x08, kItemNumber = 80, kMostItems = 4096;
constexpr uint32_t kCardDataWeapon = 0x10;
constexpr uint32_t kHandFirst = 1644, kHandEnd = 1648, kCardBaseNumber = 220, kCardNumber = 224, kMaxHand = 198;
constexpr uint32_t kActorStride = 0x140, kActorCount = 263, kActorHp = 0x18, kActorMsbtName = 0x34;
constexpr uint32_t kWeaponStride = 0x110, kWeaponCount = 858, kPlayerWeaponCount = 169;
constexpr uint32_t kWeaponCostR = 0x04, kWeaponCostB = 0x05, kWeaponCostY = 0x06, kWeaponHits = 0x0C;
constexpr uint32_t kWeaponDmgUnpainted = 0x3C, kWeaponDmg = 0x40;
constexpr uint32_t kWeaponDmg1 = 0x48, kWeaponDmg2 = 0x4C, kWeaponDmg3 = 0x50, kWeaponDmg4 = 0x54;
constexpr uint32_t kWeaponOrange = 0xB8, kWeaponRed = 0xBC, kWeaponMagenta = 0xC0, kWeaponDance = 0xD4;
constexpr uint32_t kWeaponScript = 0xF0;
constexpr uint32_t kSetEnemyList = 0x08, kSetBgm = 0x10, kEnemyListStride = 0x28, kEnemyListId = 0x04;
constexpr uint32_t kMsbtTag = 0x000E, kMsbtTagHeader = 4;
constexpr uint32_t kMsgRingSlots = 16, kMsgSlotBytes = 512, kMsgMaxChars = 255;

// Saved fixed guest memory layout inside mem::kFixedStart (0x6FFF0000..0x6FFFFFFF, 64 KiB).
// savestate.cpp automatically saves and restores mem::kFixedStart (zeroing it on legacy states).
constexpr uint32_t kFixedMsgRing = mem::kFixedStart;                  // 0x6FFF0000..0x6FFF1FFF (8 KiB)
constexpr uint32_t kFixedStrPool = mem::kFixedStart + 0x2000;         // 0x6FFF2000..0x6FFF3FFF (8 KiB)
constexpr uint32_t kFixedStrPoolSize = 0x2000;
constexpr uint32_t kFixedSnapBlock = mem::kFixedStart + 0x4000;       // 0x6FFF4000..0x6FFFFFFF (48 KiB)
constexpr uint32_t kFixedSnapBlockSize = 0xC000;
constexpr uint32_t kSnapMagic = 0x52534846u;  // 'RSHF'
constexpr uint32_t kSnapVersion = 1u;

const release::Data kPouch{0x100B5F54}, kBattleUi{0x100B5F44};
const release::Data kMarioSpeedObj{0x100D7AE0}, kMarioRunSpeed{0x100D7B04};
const release::Code kReturnActorData{0x021EC1E8}, kReturnWeaponData{0x021EC5D4}, kReturnSetData{0x021EC508};
const release::Code kKamekSixCard{0x0218FE1C}, kSetCondition{0x021B7950};
const release::Code kGetBattleSpinCard{0x021A1A40}, kGetUnitBySlot{0x0212EAD8};
const release::Code kLevelPaintBonus{0x02211A58}, kPushCardToDeck{0x022108E8};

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
bool ok_str(uint32_t at) {
    return (at >= mem::kMem2Start && at < mem::kMem2End - 4) ||
           (at >= mem::kFixedStart && at < mem::kFixedStart + mem::kFixedSize - 4);
}

// Effective option predicates (with exact precedence guards from SPEC.md)
bool challenges_on() { return g_challenges.load(std::memory_order_relaxed); }
bool enemy_dmg_on() { return challenges_on() && g_challenge_enemy_dmg.load(std::memory_order_relaxed) && !cheats::keeps_hp(); }
bool enemy_hp_on() { return challenges_on() && g_challenge_enemy_hp.load(std::memory_order_relaxed); }
bool boss_paint_on() { return challenges_on() && g_challenge_boss_paint.load(std::memory_order_relaxed); }
bool battle_sets_on() { return challenges_on() && g_challenge_battle_sets.load(std::memory_order_relaxed); }
bool unpainted_on() { return challenges_on() && g_challenge_unpainted.load(std::memory_order_relaxed) && !cheats::paints_cards(); }
bool thing_paint_on() { return challenges_on() && g_challenge_thing_paint.load(std::memory_order_relaxed) && !cheats::keeps_paint(); }
bool kamek_hide_on() { return challenges_on() && g_challenge_kamek_hide.load(std::memory_order_relaxed) && !cheats::disables_kamek(); }
bool kamek_purple_on() { return challenges_on() && g_challenge_kamek_purple.load(std::memory_order_relaxed) && !cheats::disables_kamek(); }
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

// Save-state-safe string pool inside kFixedStrPool (never uses host_alloc 0x6800xxxx).
// First 4 bytes store byte count used past kFixedStrPool + 4 so loaded states preserve all
// previously interned pointers without overwriting them.
uint32_t intern_cstr(const char* s) {
    static std::mutex mu;
    static std::unordered_map<std::string, uint32_t> pool;
    static unsigned pool_loads = ~0u;
    std::lock_guard<std::mutex> lk(mu);
    const unsigned loads = ss::load_count();
    if (loads != pool_loads) {
        pool.clear();
        uint32_t used = ld32(kFixedStrPool);
        if (used > kFixedStrPoolSize - 4) {
            used = 0;
            st32(kFixedStrPool, 0);
        }
        uint32_t off = 0;
        while (off < used) {
            const uint32_t addr = kFixedStrPool + 4 + off;
            const std::string existing = mem::read_cstr(addr);
            const uint32_t step = ((uint32_t)existing.size() + 1u + 3u) & ~3u;
            if (!existing.empty()) pool.emplace(existing, addr);
            if (step == 0 || off + step > used) break;
            off += step;
        }
        pool_loads = loads;
    }
    auto it = pool.find(s);
    if (it != pool.end()) return it->second;
    const uint32_t len = (uint32_t)std::strlen(s) + 1u;
    const uint32_t step = (len + 3u) & ~3u;
    uint32_t used = ld32(kFixedStrPool);
    if (used > kFixedStrPoolSize - 4 || used + step > kFixedStrPoolSize - 4) {
        // Fallback: reuse start if exhausted (never happens in normal play; pool is 8 KiB)
        used = 0;
        pool.clear();
    }
    const uint32_t addr = kFixedStrPool + 4 + used;
    mem::write_cstr(addr, s, len);
    st32(kFixedStrPool, used + step);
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
constexpr size_t kSetPatchCount = sizeof(kSetPatchSpecs) / sizeof(kSetPatchSpecs[0]);

struct PlayerWeaponVanilla {
    int32_t dmg_unpainted = 0;  // +0x3C
    int32_t dmg = 0;            // +0x40
    int32_t dmg1 = 0, dmg2 = 0, dmg3 = 0, dmg4 = 0;  // +0x48..0x54
    uint8_t is_heal = 0;
    uint8_t pad[3]{};
};

// Persisted vanilla baselines inside kFixedSnapBlock so saving in one process and loading
// in a fresh process never compounds modded MEM2 values (e.g. 3x -> 9x HP or mult^2 dmg).
struct SavedBaselines {
    uint32_t magic;
    uint32_t version;
    uint32_t actor_base;
    uint32_t weapon_base;
    int32_t actor_hp[kActorCount];
    PlayerWeaponVanilla player_weapons[kPlayerWeaponCount];
    uint32_t thing_count;
    struct {
        uint32_t addr;
        uint8_t vr, vb, vy, pad;
    } things[36];
    uint32_t boss_paint_count;
    struct {
        uint32_t addr, offset;
        int32_t vanilla;
    } boss_paints[8];
    uint32_t lethal_count;
    struct {
        uint32_t addr;
        int32_t vdmg, vb1, vb2, vb3, vb4;
    } lethals[8];
    uint32_t sleep_hammer_addr;
    int32_t vanilla_sleep_hits;
    int32_t vanilla_sleep_dance;
    uint32_t set_count;
    struct {
        uint32_t field_addr, vanilla_ptr;
    } sets[16];
};
static_assert(sizeof(SavedBaselines) <= kFixedSnapBlockSize, "SavedBaselines exceeds kFixedSnapBlock");

// Captured guest tables & vanilla snapshots (protected by g_tables_mu; NEVER held across guest_call)
std::mutex g_tables_mu;
uint32_t g_actor_base = 0;
uint32_t g_weapon_base = 0;
uint32_t g_sets_base = 0;
bool g_sets_captured = false;
unsigned g_sets_captured_loads = ~0u;

std::array<int32_t, kActorCount> g_vanilla_actor_hp{};
int g_idx_ldw_ship = -1, g_idx_pat = -1, g_idx_st_hei_b = -1;
std::unordered_map<std::string, uint32_t> g_actor_by_msbt;
std::unordered_map<std::string, uint32_t> g_actor_by_id;

std::array<PlayerWeaponVanilla, kPlayerWeaponCount> g_vanilla_player_weapons{};
std::unordered_map<std::string, uint32_t> g_weapon_by_name;

// Item table maps (from cheats::item_table_addr(), protected by g_tables_mu)
uint32_t g_items_from = 0;
unsigned g_items_loads = ~0u;
std::unordered_map<std::string, std::string> g_card_to_weapon;
std::unordered_map<std::string, uint32_t> g_card_to_number;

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

// Level paint cache (protected by g_paint_mu; NEVER held across guest_call)
std::mutex g_paint_mu;
uint32_t g_paint_bonus_level = ~0u;
uint32_t g_vanilla_paint_bonus = 0;
bool g_paint_applied_on = false;
uint32_t g_paint_applied_level = ~0u;
unsigned g_paint_applied_loads = ~0u;

// Boss spin captured Thing card name
std::mutex g_boss_spin_mu;
const char* g_boss_spin_thing = nullptr;

// Live battle unit overrides for mid-battle ON/OFF toggling (Fix #8)
std::mutex g_live_units_mu;
unsigned g_live_units_loads = ~0u;
std::unordered_map<uint32_t, float> g_live_min_hp;
std::unordered_map<uint32_t, uint32_t> g_live_boss_flags;

bool is_heal_weapon(uint32_t w) {
    const uint32_t scr_p = ld32(w + kWeaponScript);
    if (!ok_str(scr_p)) return false;
    const std::string scr = mem::read_cstr(scr_p);
    return scr == "btl/player/as_btl_kinoko" || scr == "btl/player/as_btl_1up_kinoko";
}

bool is_koopaling_actor(std::string_view id) {
    return id == "MTN" || id == "IGY" || id == "LDW" || id == "WDY" ||
           id == "LAR" || id == "LMY" || id == "ROY";
}

bool is_koopaling_unit(uint32_t unit) {
    if (!ok(unit, kUnitTeam + 4) || ld32(unit + kUnitTeam) != 2) return false;
    const uint32_t id_p = ld32(unit + kUnitActorId);
    return ok_str(id_p) && is_koopaling_actor(mem::read_cstr(id_p));
}

void write_max_paint(uint32_t pouch, uint32_t new_max) {
    st32(pouch + kPouchMaxPaint, new_max);
    for (uint32_t off : {kPouchPaintR, kPouchPaintB, kPouchPaintY}) {
        if (ld32(pouch + off) > new_max) st32(pouch + off, new_max);
    }
}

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

void refresh_item_maps_locked() {
    const uint32_t table = cheats::item_table_addr();
    const uint32_t items = ok(table, 8) ? ld32(table) : 0;
    const uint32_t count = items ? ld32(table + 4) : 0;
    if (!count || count > kMostItems || !ok(items, count * 4)) return;
    const unsigned loads = ss::load_count();
    if (items == g_items_from && loads == g_items_loads) return;
    g_card_to_weapon.clear();
    g_card_to_number.clear();
    for (uint32_t n = 0; n < count; n++) {
        const uint32_t item = ld32(items + n * 4);
        if (!ok(item, kItemSize)) continue;
        const uint32_t name_p = ld32(item);
        if (!ok_str(name_p)) continue;
        const std::string name = mem::read_cstr(name_p);
        g_card_to_number.emplace(name, ld32(item + kItemNumber));
        const uint32_t card_data = ld32(item + kItemCardData);
        if (ok(card_data, kCardDataWeapon + 4)) {
            const uint32_t wname_p = ld32(card_data + kCardDataWeapon);
            if (ok_str(wname_p)) g_card_to_weapon.emplace(name, mem::read_cstr(wname_p));
        }
    }
    g_items_from = items;
    g_items_loads = loads;
}

void save_baselines_locked() {
    SavedBaselines sb{};
    sb.magic = kSnapMagic;
    sb.version = kSnapVersion;
    sb.actor_base = g_actor_base;
    sb.weapon_base = g_weapon_base;
    for (uint32_t i = 0; i < kActorCount; i++) sb.actor_hp[i] = g_vanilla_actor_hp[i];
    for (uint32_t i = 0; i < kPlayerWeaponCount; i++) sb.player_weapons[i] = g_vanilla_player_weapons[i];
    sb.thing_count = (uint32_t)std::min<size_t>(g_thing_snaps.size(), std::size(sb.things));
    for (uint32_t i = 0; i < sb.thing_count; i++) {
        sb.things[i] = {g_thing_snaps[i].addr, g_thing_snaps[i].vr, g_thing_snaps[i].vb, g_thing_snaps[i].vy, 0};
    }
    sb.boss_paint_count = (uint32_t)std::min<size_t>(g_boss_paint_snaps.size(), std::size(sb.boss_paints));
    for (uint32_t i = 0; i < sb.boss_paint_count; i++) {
        sb.boss_paints[i] = {g_boss_paint_snaps[i].addr, g_boss_paint_snaps[i].offset, g_boss_paint_snaps[i].vanilla};
    }
    sb.lethal_count = (uint32_t)std::min<size_t>(g_lethal_snaps.size(), std::size(sb.lethals));
    for (uint32_t i = 0; i < sb.lethal_count; i++) {
        sb.lethals[i] = {g_lethal_snaps[i].addr, g_lethal_snaps[i].vdmg, g_lethal_snaps[i].vb1,
                         g_lethal_snaps[i].vb2, g_lethal_snaps[i].vb3, g_lethal_snaps[i].vb4};
    }
    sb.sleep_hammer_addr = g_sleep_hammer_addr;
    sb.vanilla_sleep_hits = g_vanilla_sleep_hits;
    sb.vanilla_sleep_dance = g_vanilla_sleep_dance;
    sb.set_count = (uint32_t)std::min<size_t>(g_set_snaps.size(), std::size(sb.sets));
    for (uint32_t i = 0; i < sb.set_count; i++) {
        sb.sets[i] = {g_set_snaps[i].field_addr, g_set_snaps[i].vanilla_ptr};
    }
    std::memcpy(mem::ptr(kFixedSnapBlock), &sb, sizeof sb);
}

// Perform ALL guest_call lookups with NO mutex held (Fix #9), then populate/restore under g_tables_mu.
void capture_tables_with_cpu(Cpu* c) {
    const unsigned loads = ss::load_count();
    {
        std::lock_guard<std::mutex> lk(g_tables_mu);
        if (tables_still_valid_locked() && g_sets_captured && g_sets_captured_loads == loads) return;
    }

    uint32_t actor_base = 0;
    uint32_t weapon_base = 0;
    uint32_t dorobo_set = 0;
    std::array<uint32_t, kSetPatchCount> set_addrs{};
    {
        GuestVolatileGuard guard(c);
        actor_base = guest_call(c, kReturnActorData, {intern_cstr("CAMERA_MAR")});
        weapon_base = guest_call(c, kReturnWeaponData, {intern_cstr("DUMMY")});
        if (!ok(actor_base, kActorCount * kActorStride) || !ok(weapon_base, kWeaponCount * kWeaponStride)) return;
        dorobo_set = guest_call(c, kReturnSetData, {intern_cstr("WR_DOROBO_SET_01")});
        for (size_t i = 0; i < kSetPatchCount; i++) {
            set_addrs[i] = guest_call(c, kReturnSetData, {intern_cstr(kSetPatchSpecs[i].set_name)});
        }
    }

    std::lock_guard<std::mutex> lk(g_tables_mu);
    SavedBaselines sb{};
    std::memcpy(&sb, mem::ptr(kFixedSnapBlock), sizeof sb);
    const bool has_saved = (sb.magic == kSnapMagic && sb.version == kSnapVersion);

    const bool reload_actors = (actor_base != g_actor_base) || (loads != g_sets_captured_loads);
    if (reload_actors) {
        const bool use_saved_actors = has_saved && sb.actor_base == actor_base;
        g_actor_base = actor_base;
        g_idx_ldw_ship = g_idx_pat = g_idx_st_hei_b = -1;
        g_actor_by_msbt.clear();
        g_actor_by_id.clear();
        for (uint32_t i = 0; i < kActorCount; i++) {
            const uint32_t a = actor_base + i * kActorStride;
            g_vanilla_actor_hp[i] = use_saved_actors ? sb.actor_hp[i] : (int32_t)ld32(a + kActorHp);
            const uint32_t id_p = ld32(a);
            std::string id;
            if (ok_str(id_p)) {
                id = mem::read_cstr(id_p);
                if (!id.empty() && !g_actor_by_id.contains(id)) g_actor_by_id.emplace(id, a);
                if (id == "LDW_SHIP") g_idx_ldw_ship = (int)i;
                else if (id == "PAT") g_idx_pat = (int)i;
                else if (id == "ST_HEI_B") g_idx_st_hei_b = (int)i;
            }
            const uint32_t msbt_p = ld32(a + kActorMsbtName);
            if (ok_str(msbt_p)) {
                std::string msbt = mem::read_cstr(msbt_p);
                // Restrict Name_* [HP:...] map to real enemy actors (Fix #6)
                const bool non_enemy = id.starts_with("CAMERA_") || id.starts_with("N_") ||
                                       id == "PAINKY" || id == "LAR_EKNP" ||
                                       msbt == "Name_MAR" || msbt == "Name_N_KNP";
                if (!non_enemy && !msbt.empty() && !g_actor_by_msbt.contains(msbt)) {
                    g_actor_by_msbt.emplace(std::move(msbt), a);
                }
            }
        }
    }

    const bool reload_weapons = (weapon_base != g_weapon_base) || (loads != g_sets_captured_loads);
    if (reload_weapons) {
        const bool use_saved_weapons = has_saved && sb.weapon_base == weapon_base;
        g_weapon_base = weapon_base;
        g_weapon_by_name.clear();
        for (uint32_t i = 0; i < kWeaponCount; i++) {
            const uint32_t w = weapon_base + i * kWeaponStride;
            if (i < kPlayerWeaponCount) {
                if (use_saved_weapons) {
                    g_vanilla_player_weapons[i] = sb.player_weapons[i];
                } else {
                    g_vanilla_player_weapons[i] = {
                        (int32_t)ld32(w + kWeaponDmgUnpainted),
                        (int32_t)ld32(w + kWeaponDmg),
                        (int32_t)ld32(w + kWeaponDmg1),
                        (int32_t)ld32(w + kWeaponDmg2),
                        (int32_t)ld32(w + kWeaponDmg3),
                        (int32_t)ld32(w + kWeaponDmg4),
                        (uint8_t)(is_heal_weapon(w) ? 1 : 0),
                        {},
                    };
                }
            }
            const uint32_t id_p = ld32(w);
            if (ok_str(id_p)) g_weapon_by_name.emplace(mem::read_cstr(id_p), w);
        }

        g_thing_snaps.clear();
        for (const auto& tc : kThingCosts) {
            auto it = g_weapon_by_name.find(tc.name);
            if (it == g_weapon_by_name.end()) continue;
            const uint32_t w = it->second;
            uint8_t vr = ld8(w + kWeaponCostR), vb = ld8(w + kWeaponCostB), vy = ld8(w + kWeaponCostY);
            if (use_saved_weapons) {
                for (uint32_t k = 0; k < sb.thing_count; k++) {
                    if (sb.things[k].addr == w) {
                        vr = sb.things[k].vr;
                        vb = sb.things[k].vb;
                        vy = sb.things[k].vy;
                        break;
                    }
                }
            }
            g_thing_snaps.push_back({w, vr, vb, vy, tc.r, tc.b, tc.y});
        }

        g_boss_paint_snaps.clear();
        for (const auto& bp : kBossPaintMods) {
            auto it = g_weapon_by_name.find(bp.name);
            if (it == g_weapon_by_name.end()) continue;
            const uint32_t w = it->second;
            int32_t vanilla = (int32_t)ld32(w + bp.offset);
            if (use_saved_weapons) {
                for (uint32_t k = 0; k < sb.boss_paint_count; k++) {
                    if (sb.boss_paints[k].addr == w && sb.boss_paints[k].offset == bp.offset) {
                        vanilla = sb.boss_paints[k].vanilla;
                        break;
                    }
                }
            }
            g_boss_paint_snaps.push_back({w, bp.offset, vanilla, bp.turns});
        }

        g_lethal_snaps.clear();
        for (const auto& lm : kLethalMods) {
            auto it = g_weapon_by_name.find(lm.name);
            if (it == g_weapon_by_name.end()) continue;
            const uint32_t w = it->second;
            int32_t vdmg = (int32_t)ld32(w + kWeaponDmg);
            int32_t vb1 = (int32_t)ld32(w + kWeaponDmg1);
            int32_t vb2 = (int32_t)ld32(w + kWeaponDmg2);
            int32_t vb3 = (int32_t)ld32(w + kWeaponDmg3);
            int32_t vb4 = (int32_t)ld32(w + kWeaponDmg4);
            if (use_saved_weapons) {
                for (uint32_t k = 0; k < sb.lethal_count; k++) {
                    if (sb.lethals[k].addr == w) {
                        vdmg = sb.lethals[k].vdmg;
                        vb1 = sb.lethals[k].vb1;
                        vb2 = sb.lethals[k].vb2;
                        vb3 = sb.lethals[k].vb3;
                        vb4 = sb.lethals[k].vb4;
                        break;
                    }
                }
            }
            g_lethal_snaps.push_back({w, vdmg, vb1, vb2, vb3, vb4, lm.dmg, lm.b1, lm.b2, lm.b3, lm.b4, lm.has_bonuses});
        }

        g_sleep_hammer_addr = 0;
        if (auto it = g_weapon_by_name.find("M_SMALL_HAMMER_X3"); it != g_weapon_by_name.end()) {
            g_sleep_hammer_addr = it->second;
            if (use_saved_weapons && sb.sleep_hammer_addr == g_sleep_hammer_addr) {
                g_vanilla_sleep_hits = sb.vanilla_sleep_hits;
                g_vanilla_sleep_dance = sb.vanilla_sleep_dance;
            } else {
                g_vanilla_sleep_hits = (int32_t)ld32(g_sleep_hammer_addr + kWeaponHits);
                g_vanilla_sleep_dance = (int32_t)ld32(g_sleep_hammer_addr + kWeaponDance);
            }
        }
    }

    const uint32_t sets_base = set_addrs[0];
    if (!g_sets_captured || g_sets_captured_loads != loads || sets_base != g_sets_base) {
        g_set_snaps.clear();
        // Resolve BGM_BTL_ThiefHeiho directly to its native in-ELF MEM2 string pointer from WR_DOROBO_SET_01
        uint32_t thief_bgm_ptr = 0;
        if (ok(dorobo_set, kSetBgm + 4)) {
            const uint32_t p = ld32(dorobo_set + kSetBgm);
            if (ok_str(p) && mem::read_cstr(p) == "BGM_BTL_ThiefHeiho") thief_bgm_ptr = p;
        }
        if (!thief_bgm_ptr) thief_bgm_ptr = intern_cstr("BGM_BTL_ThiefHeiho");

        for (size_t i = 0; i < kSetPatchCount; i++) {
            const auto& sp = kSetPatchSpecs[i];
            const uint32_t set = set_addrs[i];
            if (!ok(set, kSetBgm + 4)) continue;
            uint32_t field_addr = 0;
            uint32_t modded_ptr = 0;
            if (sp.slot < 0) {
                field_addr = set + kSetBgm;
                modded_ptr = thief_bgm_ptr;
            } else {
                const uint32_t list = ld32(set + kSetEnemyList);
                const uint32_t entry = list + (uint32_t)sp.slot * kEnemyListStride;
                if (!ok(entry, kEnemyListStride)) continue;
                field_addr = entry + kEnemyListId;
                // Resolve enemy ID directly to its native in-ELF MEM2 string pointer in data_btl.elf
                if (auto it = g_actor_by_id.find(sp.value); it != g_actor_by_id.end()) {
                    modded_ptr = ld32(it->second);
                }
                if (!ok_str(modded_ptr)) modded_ptr = intern_cstr(sp.value);
            }
            uint32_t vanilla_ptr = ld32(field_addr);
            if (has_saved) {
                for (uint32_t k = 0; k < sb.set_count; k++) {
                    if (sb.sets[k].field_addr == field_addr && ok_str(sb.sets[k].vanilla_ptr)) {
                        vanilla_ptr = sb.sets[k].vanilla_ptr;
                        break;
                    }
                }
            }
            g_set_snaps.push_back({field_addr, vanilla_ptr, modded_ptr});
        }
        g_sets_base = sets_base;
        g_sets_captured = !g_set_snaps.empty();
        g_sets_captured_loads = loads;
    }

    refresh_item_maps_locked();
    save_baselines_locked();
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

    // 6. Level damage scaling (attack weapons in 0..168; scales 0x3C, 0x40, and 0x48..0x54 from vanilla; excludes heal-only Mushrooms)
    const bool lvl_dmg = (mask & (1u << 5)) != 0;
    const float mult = lvl_dmg ? (1.0f + 0.1f * (float)lvl) : 1.0f;
    auto scale_v = [&](int32_t v) -> uint32_t {
        return (uint32_t)(lvl_dmg ? (int32_t)((float)v * mult) : v);
    };
    for (uint32_t i = 0; i < kPlayerWeaponCount; i++) {
        const auto& vw = g_vanilla_player_weapons[i];
        if (vw.is_heal) continue;
        const uint32_t w = g_weapon_base + i * kWeaponStride;
        st32(w + kWeaponDmgUnpainted, scale_v(vw.dmg_unpainted));
        st32(w + kWeaponDmg, scale_v(vw.dmg));
        st32(w + kWeaponDmg1, scale_v(vw.dmg1));
        st32(w + kWeaponDmg2, scale_v(vw.dmg2));
        st32(w + kWeaponDmg3, scale_v(vw.dmg3));
        st32(w + kWeaponDmg4, scale_v(vw.dmg4));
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

// Perform guest_call(kLevelPaintBonus) with NO mutex held (Fix #9), then update & clamp under g_paint_mu (Fix #7).
void sync_paint_with_cpu(Cpu* c) {
    const uint32_t pouch = ld32(kPouch);
    if (!ok(pouch, kPouchSize)) return;
    const uint32_t lvl = current_level();
    const bool on = level_paint_on();
    const unsigned loads = ss::load_count();

    bool need_call = false;
    {
        std::lock_guard<std::mutex> lk(g_paint_mu);
        if (!g_paint_dirty.load(std::memory_order_relaxed) && on == g_paint_applied_on && lvl == g_paint_applied_level && loads == g_paint_applied_loads) return;
        need_call = (g_paint_bonus_level != lvl);
    }

    uint32_t fetched_bonus = 0;
    if (need_call) {
        GuestVolatileGuard guard(c);
        fetched_bonus = guest_call(c, kLevelPaintBonus, {lvl});
    }

    std::lock_guard<std::mutex> lk(g_paint_mu);
    if (need_call) {
        g_vanilla_paint_bonus = fetched_bonus;
        g_paint_bonus_level = lvl;
    }
    const uint32_t base = ld32(pouch + kPouchBasePaint);
    write_max_paint(pouch, base + g_vanilla_paint_bonus + (on ? 30u * lvl : 0u));
    g_paint_applied_on = on;
    g_paint_applied_level = lvl;
    g_paint_applied_loads = loads;
    g_paint_dirty.store(false, std::memory_order_relaxed);
}

void reconcile_live_battle_units() {
    const bool in_battle = (game_state::now() & game_state::kBattle) != 0;
    const unsigned loads = ss::load_count();
    std::lock_guard<std::mutex> lk(g_live_units_mu);
    if (!in_battle || loads != g_live_units_loads) {
        g_live_min_hp.clear();
        g_live_boss_flags.clear();
        g_live_units_loads = loads;
        return;
    }
    const bool no_os = no_oneshot_on();
    for (const auto& [unit, orig_hp] : g_live_min_hp) {
        if (!is_koopaling_unit(unit)) continue;
        const float want = no_os ? 0.0f : orig_hp;
        if (ldf32(unit + kUnitMinHp) != want) stf32(unit + kUnitMinHp, want);
    }
    const bool bp = boss_partners_on();
    for (const auto& [unit, mask] : g_live_boss_flags) {
        if (!ok(unit, kUnitFlags + 4)) continue;
        const uint32_t cur = ld32(unit + kUnitFlags);
        const uint32_t want = bp ? (cur & ~mask) : (cur | mask);
        if (cur != want) st32(unit + kUnitFlags, want);
    }
}

void maybe_sync_on_guest(Cpu* c) {
    if (game_state::now() & game_state::kTitle) return;
    capture_tables_with_cpu(c);
    {
        std::lock_guard<std::mutex> lk(g_tables_mu);
        sync_tables_locked();
    }
    reconcile_live_battle_units();
    if (g_paint_dirty.load(std::memory_order_relaxed)) sync_paint_with_cpu(c);
}

uint32_t lookup_weapon_for_card_locked(std::string_view card_name) {
    refresh_item_maps_locked();
    std::string key(card_name);
    if (auto it = g_card_to_weapon.find(key); it != g_card_to_weapon.end()) {
        if (auto wit = g_weapon_by_name.find(it->second); wit != g_weapon_by_name.end()) return wit->second;
    }
    if (key.ends_with("_100")) {
        key.resize(key.size() - 4);
        if (auto it = g_card_to_weapon.find(key); it != g_card_to_weapon.end()) {
            if (auto wit = g_weapon_by_name.find(it->second); wit != g_weapon_by_name.end()) return wit->second;
        }
    }
    return 0;
}

std::string build_stats_suffix(std::string_view key) {
    std::lock_guard<std::mutex> lk(g_tables_mu);
    if (!tables_still_valid_locked()) return {};
    char buf[96];
    if (key.starts_with("ItemHelp_PNL_")) {
        // key.substr(9) == "PNL_<suffix>"
        const uint32_t w = lookup_weapon_for_card_locked(key.substr(9));
        if (!w) return {};
        const int32_t dmg0 = (int32_t)ld32(w + kWeaponDmgUnpainted);
        const int32_t dmg = (int32_t)ld32(w + kWeaponDmg);
        const int32_t d1 = (int32_t)ld32(w + kWeaponDmg1);
        const int32_t d2 = (int32_t)ld32(w + kWeaponDmg2);
        const int32_t d3 = (int32_t)ld32(w + kWeaponDmg3);
        const int32_t d4 = (int32_t)ld32(w + kWeaponDmg4);
        const int32_t hits = (int32_t)ld32(w + kWeaponHits);
        const uint8_t r = ld8(w + kWeaponCostR), b = ld8(w + kWeaponCostB), y = ld8(w + kWeaponCostY);
        std::string out;
        if (is_heal_weapon(w)) {
            if (dmg0 > 0 && dmg > 0) {
                snprintf(buf, sizeof buf, " [HP +%d/%d]", dmg0, dmg0 + dmg);
                out += buf;
            } else if (dmg > 0) {
                snprintf(buf, sizeof buf, " [HP +%d]", dmg);
                out += buf;
            }
        } else {
            const int32_t max_d = std::max({d1, d2, d3, d4});
            if (dmg > 0 && d1 > dmg && max_d > dmg) {
                // Replacement-mode weapons (Things/Replicas): miss (0x40) .. Excellent (max 0x48..0x54)
                if (hits > 1) snprintf(buf, sizeof buf, " [DMG:%d-%dx%d]", dmg, max_d, hits);
                else snprintf(buf, sizeof buf, " [DMG:%d-%d]", dmg, max_d);
                out += buf;
            } else if (dmg == 0 && max_d > 0) {
                // Action-command-only weapons (e.g. Hurlhammer, Fire Flower)
                int32_t min_d = max_d;
                for (int32_t d : {d1, d2, d3, d4})
                    if (d > 0 && d < min_d) min_d = d;
                if (dmg0 > 0) {
                    if (hits > 1) snprintf(buf, sizeof buf, " [DMG:%d/%dx%d]", dmg0, dmg0 + max_d, hits);
                    else snprintf(buf, sizeof buf, " [DMG:%d/%d]", dmg0, dmg0 + max_d);
                } else if (min_d != max_d) {
                    snprintf(buf, sizeof buf, " [DMG:%d-%d]", min_d, max_d);
                } else {
                    snprintf(buf, sizeof buf, " [DMG:%d]", max_d);
                }
                out += buf;
            } else if (dmg > 0) {
                // Standard cards: unpainted (0x3C) / painted (0x3C + 0x40)
                if (dmg0 > 0) {
                    if (hits > 1) snprintf(buf, sizeof buf, " [DMG:%d/%dx%d]", dmg0, dmg0 + dmg, hits);
                    else snprintf(buf, sizeof buf, " [DMG:%d/%d]", dmg0, dmg0 + dmg);
                } else {
                    if (hits > 1) snprintf(buf, sizeof buf, " [DMG:%dx%d]", dmg, hits);
                    else snprintf(buf, sizeof buf, " [DMG:%d]", dmg);
                }
                out += buf;
            }
        }
        if (r || b || y) {
            snprintf(buf, sizeof buf, " [R:%u B:%u Y:%u]", r, b, y);
            out += buf;
        }
        return out;
    }
    if (key.starts_with("Name_") && (game_state::now() & game_state::kBattle)) {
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
    const uint32_t dst = kFixedMsgRing + (g_msg_ring.fetch_add(1, std::memory_order_relaxed) & (kMsgRingSlots - 1)) * kMsgSlotBytes;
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
    if (actor_id == "ROY") return release::id() == release::Id::CS_EUR ? "PNL_WASHER_EU" : "PNL_WASHER";
    if (actor_id == "BEEF") return "PNL_SALT_AND_PEPPER";
    return nullptr;
}

bool in_hand_or_pouch(const char* card_name) {
    uint32_t number = 0;
    {
        std::lock_guard<std::mutex> lk(g_tables_mu);
        refresh_item_maps_locked();
        auto it = g_card_to_number.find(card_name);
        if (it == g_card_to_number.end()) return false;
        number = it->second;
    }
    const uint32_t ui = ld32(kBattleUi);
    if (ok(ui, kHandEnd + 4)) {
        const uint32_t end = ld32(ui + kHandEnd);
        uint32_t count = 0;
        for (uint32_t at = ld32(ui + kHandFirst); at && at < end && count < kMaxHand; at += 4, count++) {
            if (!ok(at, 4)) break;
            const uint32_t card = ld32(at);
            if (!ok(card, kCardNumber + 4)) continue;
            if (ld32(card + kCardNumber) == number || ld32(card + kCardBaseNumber) == number) return true;
        }
    }
    const uint32_t pouch = ld32(kPouch);
    if (ok(pouch, kPouchSize)) {
        for (uint32_t i = 0; i < kCardPlaces; i++) {
            if (ld16(pouch + kPouchCards + 2 * i) == number) return true;
        }
    }
    return false;
}

uint32_t filter_spin_card_name(uint32_t card) {
    if (!ok_str(card)) return card;
    std::string name = mem::read_cstr(card);
    if (fewer_1up_on() && name == "PNL_1UP_KINOKO_100") {
        return intern_cstr("PNL_SALT_AND_PEPPER");
    }
    if (unpainted_on() && name.ends_with("_100")) {
        const std::string plain = name.substr(0, name.size() - 4);
        bool exists = false;
        {
            std::lock_guard<std::mutex> lk(g_tables_mu);
            refresh_item_maps_locked();
            exists = g_card_to_number.contains(plain);
        }
        if (exists) return intern_cstr(plain.c_str());
    }
    return card;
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
lwz r0, 0x2C2C(r31)
cmpwi r0, 2
bne _AutoFlickOff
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
mflr r0
b 0x%08X
0x%08X = b _AutoFlick
0x%08X = bla import.paintsplash.ShowDamageTeam
0x%08X = bla import.paintsplash.FormatMsgText
0x%08X = b _ScaleBattleDamage
0x%08X = b _UnpaintAddedCard
0x%08X = bla import.paintsplash.UnpaintBattleEndCard
0x%08X = bla import.paintsplash.UnpaintBattleEndCard
0x%08X = bla import.paintsplash.KamekHideCards
0x%08X = bla import.paintsplash.KamekPurplePaint
0x%08X = bla import.paintsplash.SpinCardNo1Up
0x%08X = bla import.paintsplash.SpinCardNo1Up
0x%08X = bla import.paintsplash.SpinCardNo1Up
0x%08X = bla import.paintsplash.SpinCardNo1Up
0x%08X = bla import.paintsplash.OnLevelUp
0x%08X = bla import.paintsplash.FixMinHP
0x%08X = bla import.paintsplash.BossOnFlag
0x%08X = bla import.paintsplash.BossCardOnFlag
0x%08X = bla import.paintsplash.BossSpinScan
0x%08X = bla import.paintsplash.BossSpinCard
0x%08X = bla import.paintsplash.BossSpinCard
0x%08X = bla import.paintsplash.BossSpinCard
0x%08X = bla import.paintsplash.LevelMaxPaint
)ASM",
             release::code(0x0219E440), release::code(0x021923F4), release::code(0x0219E270),
             release::code(0x0213DC3C),
             release::code(0x0220D64C),
             release::code(0x0219E26C),
             release::code(0x02140CA8),
             release::code(0x024389C0),
             release::code(0x0213DC38),
             release::code(0x0220D648),
             release::code(0x0242CD30),
             release::code(0x0242CDA4),
             release::code(0x0218FBFC),
             release::code(0x02190608),
             release::code(0x021A2018),
             release::code(0x021A225C),
             release::code(0x021A22E4),
             release::code(0x021A2718),
             release::code(0x0217DEE8),
             release::code(0x024C84F0),
             release::code(0x024C9480),
             release::code(0x024C95A8),
             release::code(0x021A1E94),
             release::code(0x021A240C),
             release::code(0x021A244C),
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
        if (tables_still_valid_locked() && g_sets_captured && g_sets_captured_loads == ss::load_count()) {
            const uint32_t mask = compute_table_mask();
            const uint32_t lvl = current_level();
            const unsigned loads = ss::load_count();
            if (g_tables_dirty.load(std::memory_order_relaxed) || mask != g_applied_mask || lvl != g_applied_level || loads != g_applied_loads)
                sync_tables_locked();
        }
    }

    // 3. Reconcile live battle units for mid-battle cheat_no_oneshot / cheat_boss_partners toggles
    reconcile_live_battle_units();

    // 4. Reconcile max paint on live toggle / save-state load (clamping current paint if reduced)
    const uint32_t pouch = ld32(kPouch);
    if (ok(pouch, kPouchSize)) {
        const uint32_t lvl = current_level();
        const bool on = level_paint_on();
        const unsigned loads = ss::load_count();
        std::lock_guard<std::mutex> lk(g_paint_mu);
        if (g_paint_dirty.load(std::memory_order_relaxed) || on != g_paint_applied_on || lvl != g_paint_applied_level || loads != g_paint_applied_loads) {
            if (g_paint_bonus_level == lvl) {
                const uint32_t base = ld32(pouch + kPouchBasePaint);
                write_max_paint(pouch, base + g_vanilla_paint_bonus + (on ? 30u * lvl : 0u));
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

HLE(paintsplash, UnpaintBattleEndCard) {
    uint32_t card_id = c->r[4];
    if (unpainted_on()) {
        uint32_t plain = 0;
        if (cheats::is_unpainted_of(card_id, &plain)) card_id = plain;
    }
    guest_call(c, kPushCardToDeck, {c->r[3], card_id});
}

HLE(paintsplash, KamekHideCards) {
    const uint32_t ui = c->r[31];
    c->r[4] = (kamek_hide_on() && ok(ui, kKamekMode + 4)) ? 2u : ld32(ui + kKamekMode);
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
    c->r[3] = filter_spin_card_name(card);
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
    if (hp == 1.0f && is_koopaling_unit(unit)) {
        {
            std::lock_guard<std::mutex> lk(g_live_units_mu);
            g_live_units_loads = ss::load_count();
            g_live_min_hp[unit] = hp;
        }
        if (no_oneshot_on()) {
            stf32(unit + kUnitMinHp, 0.0f);
            return;
        }
    }
    stf32(unit + kUnitMinHp, hp);
}

HLE(paintsplash, BossOnFlag) {
    const uint32_t unit = c->r[3];
    if (ok(unit, kUnitFlags + 4)) {
        std::lock_guard<std::mutex> lk(g_live_units_mu);
        g_live_units_loads = ss::load_count();
        g_live_boss_flags[unit] |= 0x20000000u;
    }
    if (!boss_partners_on()) c->r[0] |= 0x20000000u;
}

HLE(paintsplash, BossCardOnFlag) {
    const uint32_t unit = c->r[3];
    if (ok(unit, kUnitFlags + 4)) {
        std::lock_guard<std::mutex> lk(g_live_units_mu);
        g_live_units_loads = ss::load_count();
        g_live_boss_flags[unit] |= 0x08000000u;
    }
    if (!boss_partners_on()) c->r[0] |= 0x08000000u;
}

HLE(paintsplash, BossSpinScan) {
    const uint32_t mgr = c->r[3], slot = c->r[4];
    if (slot == 3) {
        std::lock_guard<std::mutex> lk(g_boss_spin_mu);
        g_boss_spin_thing = nullptr;
    }
    const uint32_t unit = guest_call(c, kGetUnitBySlot, {mgr, slot});
    if (ok(unit, kUnitTeam + 4) && ld32(unit + kUnitTeam) == 2 &&
        (ld32(unit + kUnitFlags) & 0x10000001u) == 0 && ldf32(unit + kUnitHp) > 0.0f) {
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
        if (thing && (cheats::things_unlimited() || !in_hand_or_pouch(thing))) {
            c->r[3] = intern_cstr(thing);
            return;
        }
    }
    const uint32_t card = guest_call(c, kGetBattleSpinCard, {c->r[3], c->r[4], c->r[5]});
    c->r[3] = filter_spin_card_name(card);
}

HLE(paintsplash, LevelMaxPaint) {
    const uint32_t pouch = c->r[31], base = c->r[12], vanilla_bonus = c->r[3];
    const uint32_t lvl = ok(pouch, kPouchSize) ? ld32(pouch + kPouchLevel) : 0u;
    const bool on = level_paint_on();
    const uint32_t new_max = base + vanilla_bonus + (on ? 30u * lvl : 0u);
    {
        std::lock_guard<std::mutex> lk(g_paint_mu);
        g_paint_bonus_level = lvl;
        g_vanilla_paint_bonus = vanilla_bonus;
        g_paint_applied_on = on;
        g_paint_applied_level = lvl;
        g_paint_applied_loads = ss::load_count();
        g_paint_dirty.store(false, std::memory_order_relaxed);
    }
    if (ok(pouch, kPouchSize)) {
        for (uint32_t off : {kPouchPaintR, kPouchPaintB, kPouchPaintY}) {
            if (ld32(pouch + off) > new_max) st32(pouch + off, new_max);
        }
    }
    c->r[0] = new_max;
}

}  // namespace reshuffled
