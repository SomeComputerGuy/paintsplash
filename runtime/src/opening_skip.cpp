// A new game begins on the world map, with Port Prisma as it is once its first Paint Star is taken.
#include "opening_skip.h"

#include <atomic>
#include <cstdio>

#include "card_shuffle.h"
#include "release.h"
#include "runtime.h"

namespace opening_skip {
namespace {
// What playing the opening leaves in the save: the flags that are on, the numbers and the cards the game hands out
struct Flags { uint16_t first, count; };
constexpr Flags kAbilities[] = {{1, 1}, {28, 1}, {46, 1}, {71, 1}, {75, 1}, {171, 1}, {269, 1}, {272, 1}, {275, 1}, {293, 1}, {296, 1}, {299, 1}, {317, 1}, {322, 1}};
constexpr Flags kStory[] = {{5621, 1}, {6310, 1}, {6322, 2}, {6336, 1}, {6345, 1}, {6358, 1}, {6361, 1}, {8000, 6}, {8018, 2}, {8024, 1}, {8029, 1}, {8043, 1}, {8054, 2}, {8057, 1}};
constexpr Flags kTextsRead[] = {{1745, 2}, {1757, 1}, {1759, 2}, {1763, 8}, {2027, 1}, {2029, 1}, {2049, 1}, {2052, 1}, {2219, 3}, {2239, 1}, {2242, 2}, {2261, 2}, {2265, 1}, {2299, 2}, {2305, 7}, {2321, 1}, {2380, 6}, {2388, 1}, {2390, 5}, {2396, 3}, {2400, 1}, {2417, 14}, {2529, 1}, {2540, 2}, {2579, 1}, {2581, 1}, {2628, 1}, {2637, 9}, {2657, 1}, {2737, 1}, {2740, 6}, {3447, 1}, {3599, 2}, {3686, 1}, {4010, 1}, {4041, 3}, {4137, 1}, {4140, 1}, {4144, 1}, {4203, 3}, {4377, 1}, {4379, 1}, {4485, 1}, {4487, 1}, {4591, 1}, {4864, 1}, {4874, 1}, {4881, 1}, {4957, 2}, {4978, 1}, {4980, 2}, {5016, 1}, {5021, 4}, {5036, 1}, {5049, 1}, {5123, 1}, {5129, 2}, {5178, 1}, {5281, 1}, {5335, 1}, {5418, 1}, {5471, 4}, {5493, 1}, {5497, 1}};
struct Score { uint16_t number; uint8_t value; };
constexpr Score kScores[] = {{873, 4}, {888, 1}, {939, 1}, {1099, 3}, {1116, 17}, {1124, 2}};
struct Cards { uint16_t card, count; };
constexpr Cards kCards[] = {{119, 2}, {122, 2}, {296, 2}, {95, 8}, {98, 7}};
constexpr uint32_t kOpeningRuns = 6324, kFlagBits = 0x500;
constexpr uint32_t kMap = 0x10, kLastPlayed = 0x90, kLastSaved = 0xA0, kOnWorldMap = 0xF0, kHp = 0xF4, kMostHp = 0xF8, kCoins = 0xFC, kDeck = 0x118, kScraps = 0x3FC, kNextLevel = 0x400, kCoinsInAll = 0x408;
constexpr uint32_t kFirstCoins = 20, kFirstHp = 50, kFirstNextLevel = 5;

const release::Code kLoaded{0x021EDD00};
const release::Data kSwitches{0x100B5F58}, kPouch{0x100B5F54};
std::atomic<bool> g_on{false};

void set_flag(uint32_t flags, uint32_t n, bool on) {
    const uint32_t word = flags + kFlagBits + n / 32 * 4, bit = 1u << n % 32;
    st32(word, on ? ld32(word) | bit : ld32(word) & ~bit);
}

template <size_t N> void set_flags(uint32_t flags, const Flags (&list)[N]) {
    for (const Flags& range : list)
        for (uint32_t n = 0; n < range.count; n++) set_flag(flags, range.first + n, true);
}

void open_the_world(uint32_t flags, uint32_t pouch) {
    set_flags(flags, kAbilities);
    set_flags(flags, kStory);
    set_flags(flags, kTextsRead);
    set_flag(flags, kOpeningRuns, false);
    for (const Score& score : kScores) st8(flags + score.number, score.value);
    mem::write_cstr(pouch + kMap, "Fld_TN_RedArea", 32);
    mem::write_cstr(pouch + kLastPlayed, "Fld_TN", 16);
    mem::write_cstr(pouch + kLastSaved, "Fld_TN", 16);
    st8(pouch + kOnWorldMap, 1);
    st32(pouch + kMostHp, kFirstHp), st32(pouch + kHp, kFirstHp);
    st32(pouch + kCoins, kFirstCoins), st32(pouch + kCoinsInAll, kFirstCoins);
    st32(pouch + kScraps, 1), st32(pouch + kNextLevel, kFirstNextLevel);
    uint32_t place = pouch + kDeck;
    for (const Cards& cards : kCards)
        for (uint32_t i = 0; i < cards.count; i++, place += 2) st16(place, cards.card);
}
}

std::string patch() {
    char text[160];
    snprintf(text, sizeof text, "[OpeningSkip]\nmoduleMatches = 0x7467d6cf, 0xca6b9a52\n0x%08X = bla import.opening_skip.SaveLoaded\n", release::code(0x02440124));
    return text;
}

void enable(bool on) { g_on = on; }

HLE(opening_skip, SaveLoaded) {
    uint32_t loaded = guest_call(c, kLoaded, {c->r[3]});
    const uint32_t flags = ld32(kSwitches), pouch = ld32(kPouch);
    if (!loaded && flags) card_shuffle::new_game(flags);
    card_shuffle::save_loaded();
    if (!loaded && g_on && flags && pouch) {
        LOG("[game] a new game starts after the opening");
        open_the_world(flags, pouch);
        loaded = 1;
    }
    c->r[3] = loaded;
}
}
