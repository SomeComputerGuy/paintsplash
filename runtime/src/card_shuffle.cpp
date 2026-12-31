// The cards in white spots and blocks change places, by a number that is kept in the save.
#include "card_shuffle.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>

#include "card_shuffle_places.h"
#include "release.h"
#include "runtime.h"

namespace card_shuffle {
namespace {
// Two numbers that every save holds and nothing in the game reads: GS_Pile01_FLG, GS_Tape01_FLG
constexpr uint32_t kHigh = 1064, kLow = 1125;
constexpr uint32_t kSetTable = 0x10, kSetTableLength = 0x14, kSetSize = 0x24, kMostSets = 1024;
constexpr uint32_t kRoomPlaces = 4, kRoomPlaceCount = 8, kMostRooms = 64, kMostPlaces = 1024;
struct List { uint32_t rooms, size, set; };
constexpr List kSpots{0x14, 0x34, 0xC}, kBlocks{0xC, 0x6C, 0x40};

const release::Data kSwitches{0x100B5F58}, kItems{0x100B4E00};
std::atomic<bool> g_on{false};
std::atomic<int> g_number{0};

struct Course {
    uint32_t rooms, number, changed, set;  // changed: one of the places, to see whether the game loaded the level anew
};
std::map<uint32_t, Course> g_courses;
std::mutex g_courses_mutex;

bool ok(uint32_t p, uint32_t size = 4) { return p >= mem::kMem2Start && p <= mem::kMem2End - size; }
const char* name_at(uint32_t p) { return ok(p) ? (const char*)ppc_ptr(p) : ""; }

// 0: this save has no number
uint32_t number_of_save() {
    const uint32_t flags = ld32(kSwitches);
    return ok(flags, 0x500) ? ld8(flags + kHigh) << 8 | ld8(flags + kLow) : 0;
}

const std::vector<uint8_t>& holds(uint32_t number) {
    static uint32_t made = 0;
    static std::vector<uint8_t> sets;
    if (sets.empty() || made != number) {
        made = number;
        sets.clear();
        if (number) sets = shuffled(number - 1);
        else
            for (const Place& place : kPlaces) sets.push_back(place.set);
    }
    return sets;
}

std::vector<uint32_t> set_names() {
    std::vector<uint32_t> names(kSetCount);
    const uint32_t table = ld32(kItems + kSetTable), count = std::min(ld32(kItems + kSetTableLength), kMostSets);
    if (!ok(table, count * kSetSize)) return names;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t name = ld32(table + i * kSetSize);
        const auto at = std::find_if(std::begin(kSets), std::end(kSets), [&](const char* set) { return !strcmp(set, name_at(name)); });
        if (at != std::end(kSets)) names[at - std::begin(kSets)] = name;
    }
    return names;
}

void fill(uint32_t course, const List& list) {
    if (!ok(course, 0x40)) return;
    std::lock_guard lock(g_courses_mutex);
    const uint32_t rooms = ld32(course + list.rooms), number = number_of_save();
    const auto known = g_courses.find(course);
    if (known != g_courses.end() && known->second.rooms == rooms && known->second.number == number && (!known->second.changed || ld32(known->second.changed) == known->second.set)) return;
    if (!ok(rooms)) return;
    const std::vector<uint32_t> names = set_names();
    if (std::find(names.begin(), names.end(), 0u) != names.end()) return;
    const std::vector<uint8_t>& sets = holds(number);
    Course done{rooms, number, 0, 0};
    for (uint32_t r = 0; r < kMostRooms; r++) {
        const uint32_t room = ld32(rooms + 4 * r);
        if (!ok(room, 12)) break;
        const uint32_t places = ld32(room + kRoomPlaces), count = std::min(ld32(room + kRoomPlaceCount), kMostPlaces);
        for (uint32_t i = 0; i < count && ok(places, count * list.size); i++) {
            const uint32_t place = places + i * list.size, key = place_key(name_at(ld32(room)), name_at(ld32(place)));
            const Place* at = std::lower_bound(std::begin(kPlaces), std::end(kPlaces), key, [](const Place& p, uint32_t k) { return p.key < k; });
            if (at == std::end(kPlaces) || at->key != key) continue;
            done.changed = place + list.set;
            const uint8_t set = sets[at - kPlaces];
            if (strcmp(name_at(ld32(done.changed)), kSets[set])) st32(done.changed, names[set]);
            done.set = ld32(done.changed);
        }
    }
    g_courses[course] = done;
}
}

std::string patch() {
    char text[240];
    snprintf(text, sizeof text, "[CardShuffle]\nmoduleMatches = 0x7467d6cf, 0xca6b9a52\n0x%08X = bla import.card_shuffle.PlacedInCourse\n0x%08X = bla import.card_shuffle.SpotsOfCourse\n",
             release::code(0x021EF86C), release::code(0x021EF8E8));
    return text;
}

void enable(bool on) { g_on = on; }
void set_number(int number) { g_number = std::clamp(number, 0, kNumbers - 1); }

void new_game(uint32_t flags) {
    const uint32_t number = g_on ? g_number + 1 : 0;
    st8(flags + kHigh, number >> 8);
    st8(flags + kLow, number & 0xFF);
    if (number) LOG("[game] a new game with shuffled cards, number %04u", number - 1);
}

HLE(card_shuffle, PlacedInCourse) {
    c->r[3] = c->r[12];
    fill(c->r[3], kBlocks);
}

HLE(card_shuffle, SpotsOfCourse) {
    c->r[3] = c->r[12];
    fill(c->r[3], kSpots);
}
}
