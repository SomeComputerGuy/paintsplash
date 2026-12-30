#include "thing_cards.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <set>
#include <string>
#include <string_view>

#include "cheats.h"
#include "release.h"
#include "runtime.h"
#include "savestate.h"
#include "script_name.h"

namespace thing_cards {
namespace {
constexpr uint32_t kItemNumber = 80, kItemMarks = 84, kReplicaMark = 0x80, kMostName = 64;
constexpr uint32_t kHandFirst = 1644, kHandEnd = 1648, kCardNumber = 224, kCardBaseNumber = 220, kMaxHand = 198;
constexpr std::string_view kReplicaWeapon = "ROBJ_SAMPLE_", kRealWeapon = "ROBJ_", kReplicaCard = "PNL_SMPL_", kRealCard = "PNL_", kPainted = "_100";
constexpr std::string_view kHasThing = "GF_REAL_", kThing = "REAL_";
constexpr std::string_view kPlacesThing[] = {"item_real_obj_init", "is_droppable_tarai", "can_appear_mirror_ball", "InitRobj", "Init_WasherGetEvent", "GimmickInit"};
constexpr std::string_view kSellsThings = "TalkO4_Peddler", kHuey = "PNL_SMPL_PAINKY";
const release::Data kBattleUi{0x100B5F44};
const release::Code kFindItem{0x0220330C}, kChosenCard{0x024314D8};
const release::Code kFlag{0x0222199C}, kSetFlag{0x02221A1C}, kHasCard{0x022C8190}, kInDeck{0x022124B0}, kReplicaMayAppear{0x02203ED8}, kCountThings{0x022B5358};

std::set<std::string, std::less<>> g_squeezed_here;
unsigned g_squeezed_loads = 0;

std::set<std::string, std::less<>>& squeezed_here() {
    if (const unsigned loads = ss::load_count(); loads != g_squeezed_loads) {
        g_squeezed_loads = loads;
        g_squeezed_here.clear();
    }
    return g_squeezed_here;
}

uint32_t real_weapon(uint32_t name) {
    static const uint32_t real = mem::host_alloc(kMostName);
    const std::string text = name && cheats::replicas_are_real() ? mem::read_cstr(name) : "";
    if (!text.starts_with(kReplicaWeapon)) return name;
    mem::write_cstr(real, std::string(kRealWeapon) + text.substr(kReplicaWeapon.size()), kMostName);
    return real;
}

uint32_t real_card(Cpu* c, uint32_t item) {
    static const uint32_t real = mem::host_alloc(kMostName);
    std::string text = item ? mem::read_cstr(ld32(item)) : "";
    if (!text.starts_with(kReplicaCard)) return item;
    if (text.ends_with(kPainted)) text.resize(text.size() - kPainted.size());
    mem::write_cstr(real, std::string(kRealCard) + text.substr(kReplicaCard.size()), kMostName);
    const uint32_t found = guest_call(c, kFindItem, {real});
    return found ? found : item;
}

bool ok(uint32_t p, uint32_t size) { return p >= mem::kMem2Start && p <= mem::kMem2End - size && !(p & 3); }

// the deck in the save is only written after the battle, the hand is what the player has now
bool in_hand(uint32_t number) {
    const uint32_t ui = ld32(kBattleUi);
    if (!ok(ui, kHandEnd + 4)) return false;
    const uint32_t end = ld32(ui + kHandEnd);
    uint32_t count = 0;
    for (uint32_t at = ld32(ui + kHandFirst); at && at < end && count < kMaxHand; at += 4, count++) {
        if (!ok(at, 4)) break;
        const uint32_t card = ld32(at);
        if (!ok(card, kCardNumber + 4)) continue;
        if (ld32(card + kCardNumber) == number || ld32(card + kCardBaseNumber) == number) return true;
    }
    return false;
}

uint32_t spin_card(Cpu* c, uint32_t item) {
    if (!item || !cheats::spin_gives_things() || mem::read_cstr(ld32(item)).starts_with(kHuey)) return item;
    const uint32_t real = real_card(c, item);
    return cheats::things_unlimited() || !in_hand(ld32(real + kItemNumber)) ? real : item;
}

// Rooms ask again after the squeeze: the Thing squeezed on this visit has to stay gone.
bool put_back(Cpu* c, std::string_view thing) {
    if (!cheats::things_unlimited()) return false;
    const std::string asks = running_script_function(c);
    return asks == kSellsThings || (!squeezed_here().contains(thing) && std::ranges::find(kPlacesThing, asks) != std::end(kPlacesThing));
}
}

std::string patch() {
    char text[2048];
    snprintf(text, sizeof text, R"ASM([ThingCards]
moduleMatches = 0x7467d6cf, 0xca6b9a52
0x%08X = bla import.paintsplash.WeaponLookedUp
0x%08X = bla import.paintsplash.CutoutAsksReplica
0x%08X = bla import.paintsplash.CutoutChosen
0x%08X = bla import.paintsplash.ScriptAsksFlag
0x%08X = bla import.paintsplash.ScriptAsksCard
0x%08X = bla import.paintsplash.ThingFits
0x%08X = bla import.paintsplash.ThingSqueezed
0x%08X = bla import.paintsplash.RoomChanges
0x%08X = bla import.paintsplash.WringerAsksFlag
0x%08X = bla import.paintsplash.WringerAsksFlag
0x%08X = bla import.paintsplash.WringerAsksFlag
0x%08X = bla import.paintsplash.WringerAsksDeck
0x%08X = bla import.paintsplash.ReplicaTaken
0x%08X = bla import.paintsplash.ReplicaTaken
0x%08X = bla import.paintsplash.SpinSkipsReplica
0x%08X = bla import.paintsplash.SpinCard
)ASM", release::code(0x021EC5E0), release::code(0x02430684), release::code(0x022FD0E4), release::code(0x024829A4), release::code(0x0254A930), release::code(0x022C7C94),
             release::code(0x022C7D90), release::code(0x022B5600), release::code(0x0262808C), release::code(0x02628A2C), release::code(0x02628B1C), release::code(0x026280B0),
             release::code(0x02203E44), release::code(0x02203EBC), release::code(0x021A266C), release::code(0x021A2A54));
    return text;
}

HLE(paintsplash, WeaponLookedUp) { c->r[31] = real_weapon(c->r[3]); }

HLE(paintsplash, CutoutAsksReplica) {
    const uint32_t marks = ld32(c->r[3] + kItemMarks);
    c->r[0] = cheats::replicas_are_real() ? marks & ~kReplicaMark : marks;
}

HLE(paintsplash, CutoutChosen) {
    const uint32_t item = guest_call(c, kChosenCard, {c->r[3]});
    c->r[3] = cheats::replicas_are_real() ? real_card(c, item) : item;
}

HLE(paintsplash, ScriptAsksFlag) {
    const uint32_t name = c->r[4];
    c->r[3] = guest_call(c, kFlag, {c->r[3], name});
    if (!c->r[3] || !cheats::things_unlimited()) return;
    const std::string flag = mem::read_cstr(name);
    c->r[3] = !flag.starts_with(kHasThing) || !put_back(c, std::string_view(flag).substr(kHasThing.size()));
}

HLE(paintsplash, ScriptAsksCard) {
    const uint32_t name = c->r[3];
    c->r[3] = guest_call(c, kHasCard, {name});
    if (!c->r[3] || !cheats::things_unlimited()) return;
    const std::string card = mem::read_cstr(name);
    const std::string_view kind = card.starts_with(kThing) ? kThing : kRealCard;
    c->r[3] = !card.starts_with(kind) || !put_back(c, std::string_view(card).substr(kind.size()));
}

HLE(paintsplash, ThingFits) { c->r[0] = cheats::things_unlimited() || !c->r[3]; }

HLE(paintsplash, ThingSqueezed) {
    const std::string flag = mem::read_cstr(c->r[4]);
    if (flag.starts_with(kHasThing)) squeezed_here().insert(flag.substr(kHasThing.size()));
    guest_call(c, kSetFlag, {c->r[3], c->r[4]});
}

HLE(paintsplash, RoomChanges) {
    squeezed_here().clear();
    guest_call(c, kCountThings, {});
}

HLE(paintsplash, WringerAsksFlag) {
    if (cheats::things_unlimited()) squeezed_here().clear();
    c->r[3] = cheats::things_unlimited() ? 0 : guest_call(c, kFlag, {c->r[3], c->r[4]});
}

HLE(paintsplash, WringerAsksDeck) { c->r[3] = cheats::things_unlimited() ? 0 : guest_call(c, kInDeck, {c->r[3], c->r[4]}); }

HLE(paintsplash, ReplicaTaken) {
    c->r[3] = cheats::things_unlimited() ? !guest_call(c, kReplicaMayAppear, {c->r[31]}) : guest_call(c, kFlag, {c->r[3], c->r[4]});
}

HLE(paintsplash, SpinSkipsReplica) {
    const uint32_t replica = c->r[22];
    c->r[17] = !cheats::things_unlimited() && spin_card(c, replica) == replica;
}

HLE(paintsplash, SpinCard) { c->r[3] = spin_card(c, guest_call(c, kFindItem, {c->r[3]})); }
}
