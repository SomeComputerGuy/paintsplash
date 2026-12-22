#pragma once
#include <cstdint>
#include <map>

#include "../release.h"

namespace recomp {

inline std::map<uint32_t, const char*> task_done_fences() {
    std::map<uint32_t, const char*> f{{release::code(0x025E1FB0), "sync"}};
    for (uint32_t usa : {0x025E1BC4u, 0x025E1D54u, 0x025E1D9Cu, 0x025E1DC8u, 0x025E2AA4u, 0x0243C214u}) f[release::code(usa)] = "isync";
    return f;
}

}  // namespace recomp
