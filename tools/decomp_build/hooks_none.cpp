#include "decomp/decomp.h"

extern "C" {
__attribute__((weak)) extern const uint32_t g_recomp_decomp_kept[] = {0u};
__attribute__((weak)) extern const unsigned g_recomp_decomp_kept_count = 0;
__attribute__((weak)) extern const uint32_t g_recomp_decomp_import_calls[][2] = {{0u, 0u}};
__attribute__((weak)) extern const unsigned g_recomp_decomp_import_call_count = 0;
}

namespace decomp {
namespace {
const char* const kEmptyUnits[] = {""};
const UnitAlias kEmptyAliases[] = {{"", 0}};
const uint32_t kEmptyFrameExact[] = {0u};
Slot kEmptySlots[] = {{0u, 0, "", nullptr}};
}
const char* const* kUnits = kEmptyUnits;
unsigned kNumUnits = 0;
const UnitAlias* kAliases = kEmptyAliases;
unsigned kNumAliases = 0;
Slot* g_slots = kEmptySlots;
unsigned kNumSlots = 0;
const uint32_t* kFrameExact = kEmptyFrameExact;
unsigned kNumFrameExact = 0;
}
