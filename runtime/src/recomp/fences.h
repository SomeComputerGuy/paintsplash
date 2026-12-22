#pragma once
#include <cstdint>
#include <map>
#include <set>

#include "../release.h"

namespace recomp {

inline std::map<uint32_t, const char*> ready_flag_fences() {
    std::map<uint32_t, const char*> f{{release::code(0x025E1FB0), "sync"}};
    for (uint32_t usa : {0x0228D0D4u, 0x02291E5Cu, 0x0233A5D8u, 0x0233A9B8u, 0x0233A9E0u, 0x0233B0DCu, 0x02343D64u, 0x025E1BC4u,
                         0x025E1D54u, 0x025E1D9Cu, 0x025E1DC8u, 0x025E2AA4u, 0x0243C214u})
        f[release::code(usa)] = "isync";
    return f;
}

inline std::set<uint32_t> core_spins() { return {release::code(0x0228D0C8), release::code(0x02291E50)}; }

}  // namespace recomp
