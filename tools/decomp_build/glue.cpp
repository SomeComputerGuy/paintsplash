#include "gabi.h"

extern "C" void decomp_register(const char* unit, uint32_t addr, const char* name, void (*fn)(Cpu*));

#if defined(GABI_SHARED_TLS) && defined(GABI_TLS_OWNER)
namespace gabi {
#ifdef GABI_SITE_LR
__attribute__((visibility("default"))) thread_local constinit ThreadState tls{nullptr, 0, 0, nullptr, 0, {}};
#else
__attribute__((visibility("default"))) thread_local constinit ThreadState tls{nullptr, 0, 0, nullptr, 0};
#endif
}
#endif

gabi::Candidate::Candidate(u32 a, const char* n, EntryFn f, RetKind r) : addr(a), name(n), fn(f), ret(r), next(nullptr) {
    decomp_register(DECOMP_UNIT, a, n, f);
}
