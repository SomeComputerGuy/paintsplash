#pragma once
#include <cstdint>
#if defined(_WIN64) && (defined(__x86_64__) || defined(_M_X64))
#include <intrin.h>
#else
#include <pthread.h>
#endif

namespace gx2 {
inline uintptr_t thread_identity() {
#if defined(__aarch64__) && defined(__linux__)
    return (uintptr_t)__builtin_thread_pointer();
#elif defined(__x86_64__) && defined(__linux__)
    uintptr_t p;
    __asm__("mov %%fs:0, %0" : "=r"(p));
    return p;
#elif defined(_WIN64) && (defined(__x86_64__) || defined(_M_X64))
    return (uintptr_t)__readgsqword(0x30);
#elif defined(_WIN64) && defined(__aarch64__)
    uintptr_t p;
    __asm__("mov %0, x18" : "=r"(p));
    return p;
#else
    return (uintptr_t)pthread_self();
#endif
}
}
