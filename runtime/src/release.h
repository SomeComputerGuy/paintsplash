#pragma once
#include <cstdint>
#include <iterator>
#include <string>

namespace release {

enum class Id { CS_USA, CS_EUR, CS_JPN };

inline constexpr uint32_t kCsUsaEntry = 0x0267B084;
inline constexpr uint32_t kCsEurEntry = 0x0267B160;
inline constexpr uint64_t kTitleIds[] = {0x000500001F600A00ull, 0x000500001F600B00ull, 0x000500001F600900ull};

inline uint64_t title_of(Id id) { return kTitleIds[(int)id]; }
inline bool of_title(uint64_t title, Id& out) {
    for (int i = 0; i < (int)std::size(kTitleIds); i++)
        if (kTitleIds[i] == title) return out = (Id)i, true;
    return false;
}

void select_id(Id id);
Id id();
const char* name();
const char* name_of(Id id);
bool known_entry(uint32_t entryPoint);

uint32_t code(uint32_t usa);
uint32_t data(uint32_t usa);
// the USA address of a code address of the running release (0 if it has none): function names
uint32_t usa_code(uint32_t addr);

std::string map_text(uint32_t entryPoint);

// a USA address constant that reads as the running release's address
struct Code {
    uint32_t usa;
    operator uint32_t() const { return code(usa); }
};
struct Data {
    uint32_t usa;
    operator uint32_t() const { return data(usa); }
};

}  // namespace release
