#include "script_name.h"

#include "release.h"
#include "runtime.h"

namespace {
constexpr uint32_t kFunction = 24, kFunctionName = 48;
const release::Data kScripts{0x100B5F3C};
const release::Code kScriptRun{0x0211CF98};

bool ok(uint32_t p, uint32_t size) { return p >= mem::kMem2Start && p <= mem::kMem2End - size && !(p & 3); }
}

std::string running_script_function(Cpu* c) {
    const uint32_t run = guest_call(c, kScriptRun, {ld32(kScripts)}), context = ok(run, 4) ? ld32(run) : 0;
    const uint32_t function = ok(context, kFunction + 4) ? ld32(context + kFunction) : 0;
    if (!ok(function, kFunctionName + 16)) return {};
    const uint32_t name = ld32(function + kFunctionName);
    return mem::read_cstr(ok(name, 64) ? name : function + kFunctionName);
}
