#include "thing_cards.h"

#include <cstdio>
#include <string>
#include <string_view>

#include "cheats.h"
#include "release.h"
#include "runtime.h"

namespace thing_cards {
namespace {
constexpr uint32_t kItemMarks = 84, kReplicaMark = 0x80, kMostName = 64;
constexpr std::string_view kReplicaWeapon = "ROBJ_SAMPLE_", kRealWeapon = "ROBJ_", kReplicaCard = "PNL_SMPL_", kRealCard = "PNL_", kPainted = "_100";
const release::Code kFindItem{0x0220330C}, kChosenCard{0x024314D8};

uint32_t real_weapon(uint32_t name) {
    static const uint32_t real = mem::host_alloc(kMostName);
    const std::string text = name && cheats::replicas_are_real() ? mem::read_cstr(name) : "";
    if (!text.starts_with(kReplicaWeapon)) return name;
    mem::write_cstr(real, std::string(kRealWeapon) + text.substr(kReplicaWeapon.size()), kMostName);
    return real;
}

uint32_t real_card(Cpu* c, uint32_t item) {
    static const uint32_t real = mem::host_alloc(kMostName);
    std::string text = item && cheats::replicas_are_real() ? mem::read_cstr(ld32(item)) : "";
    if (!text.starts_with(kReplicaCard)) return item;
    if (text.ends_with(kPainted)) text.resize(text.size() - kPainted.size());
    mem::write_cstr(real, std::string(kRealCard) + text.substr(kReplicaCard.size()), kMostName);
    const uint32_t found = guest_call(c, kFindItem, {real});
    return found ? found : item;
}
}

std::string patch() {
    char text[1024];
    snprintf(text, sizeof text, R"ASM([ThingCards]
moduleMatches = 0x7467d6cf, 0xca6b9a52
0x%08X = bla import.paintsplash.WeaponLookedUp
0x%08X = bla import.paintsplash.CutoutAsksReplica
0x%08X = bla import.paintsplash.CutoutChosen
)ASM", release::code(0x021EC5E0), release::code(0x02430684), release::code(0x022FD0E4));
    return text;
}

HLE(paintsplash, WeaponLookedUp) { c->r[31] = real_weapon(c->r[3]); }

HLE(paintsplash, CutoutAsksReplica) {
    const uint32_t marks = ld32(c->r[3] + kItemMarks);
    c->r[0] = cheats::replicas_are_real() ? marks & ~kReplicaMark : marks;
}

HLE(paintsplash, CutoutChosen) { c->r[3] = real_card(c, guest_call(c, kChosenCard, {c->r[3]})); }
}
