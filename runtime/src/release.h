#pragma once
#include <cstdint>
#include <string>

namespace release {

enum class Id { USA, EUR, JPN, CS_USA, CS_EUR };

inline constexpr uint32_t kCsUsaEntry = 0x0267B084;
inline constexpr uint32_t kCsEurEntry = 0x0267B160;

// chooses the release from the executable's entry point; false if it is neither
bool select(uint32_t entryPoint);
void select_id(Id id);
Id id();
Id boot_id();
bool is_color_splash(Id id);
const char* name();           // "USA" / "EUR" / "JPN"
const char* name_of(Id id);
const char* name_of_entry(uint32_t entryPoint);  // "" if unknown
bool known_entry(uint32_t entryPoint);

// the running release's address of a USA code / data address (unchanged for USA; for code inside a
// function that differs between the releases: 0)
uint32_t code(uint32_t usa);
uint32_t data(uint32_t usa);
// the USA address of a code address of the running release (0 if it has none): function names
uint32_t usa_code(uint32_t addr);

// the address map's text of the release with this entry point ("" for USA; part of the code cache
// key: it decides the function names)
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
