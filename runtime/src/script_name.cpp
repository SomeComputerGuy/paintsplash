#include "script_name.h"

#include "release.h"
#include "runtime.h"

namespace {
constexpr uint32_t kFunction = 24, kNameLength = 44, kFunctionName = 48;
constexpr uint32_t kShortName = 11;  // names up to this length stand in place, longer ones behind a pointer (020F5BC4)
const release::Data kScripts{0x100B5F3C};
const release::Code kScriptRun{0x0211CF98};

bool ok(uint32_t p, uint32_t size) { return p >= mem::kMem2Start && p <= mem::kMem2End - size && !(p & 3); }
}

std::string running_script_function(Cpu* c) {
    const uint32_t run = guest_call_preserving(c, kScriptRun, {ld32(kScripts)}), context = ok(run, 4) ? ld32(run) : 0;
    const uint32_t function = ok(context, kFunction + 4) ? ld32(context + kFunction) : 0;
    if (!ok(function, kFunctionName + 16)) return {};
    if (ld32(function + kNameLength) <= kShortName) return mem::read_cstr(function + kFunctionName);
    const uint32_t name = ld32(function + kFunctionName);
    return ok(name, 64) ? mem::read_cstr(name) : "";
}
