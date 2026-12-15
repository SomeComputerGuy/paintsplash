#include <cstring>
#include <mutex>

#include "../runtime.h"

namespace {

constexpr uint32_t kFlockCount = 100;
constexpr uint32_t kIobCount = 20;
constexpr uint32_t kIobSize = 16;
constexpr uint32_t kGhsErrnoOff = 0x300;
constexpr uint32_t kEhGlobalsOff = 0x408;
constexpr uint32_t kMtxSize = 0x2C;
constexpr uint32_t kIobFlagIn = 0x4;
constexpr uint32_t kIobFlagOut = 0x2;

uint32_t g_iob_base = 0;
uint32_t g_iob_lock_base = 0;
uint32_t g_flock_mutex_base = 0;
uint32_t g_atexit_slot = 0;
uint32_t g_stdio_slot = 0;
uint32_t g_cpp_init_slot = 0;
uint32_t g_cpp_cleanup_slot = 0;
bool g_flock_used[kFlockCount];
std::mutex g_flock_state_mutex;

uint32_t flock_mutex_addr(uint32_t index) {
    if (!g_flock_mutex_base) g_flock_mutex_base = mem::runtime_alloc(kFlockCount * kMtxSize, 16);
    return g_flock_mutex_base + index * kMtxSize;
}
uint32_t flock_file_mutex_addr(uint32_t index) {
    std::lock_guard<std::mutex> lk(g_flock_state_mutex);
    return flock_mutex_addr(index);
}
void flock_create_at(uint32_t flock_ptr) {
    std::lock_guard<std::mutex> lk(g_flock_state_mutex);
    uint32_t index = 0;
    while (index < kFlockCount && g_flock_used[index]) index++;
    if (index == kFlockCount) fatal("[ghs] __ghs_flock_create: no flock available");
    g_flock_used[index] = true;
    ghs_os_mutex_init(flock_mutex_addr(index));
    st32(flock_ptr, index);
}

void ghs_set_iob(uint32_t base) {
    g_iob_base = base;
    memset(mem::ptr(base), 0, kIobCount * kIobSize);
    st32(base + 0 * kIobSize + 12, kIobFlagIn);
    st32(base + 1 * kIobSize + 12, kIobFlagOut | (1u << 18));
    st32(base + 2 * kIobSize + 12, kIobFlagOut | (2u << 18));
    g_iob_lock_base = base + kIobCount * kIobSize;
    memset(mem::ptr(g_iob_lock_base), 0, kIobCount * 4);
    memset(g_flock_used, 0, sizeof(g_flock_used));
    for (uint32_t i = 0; i < 3; i++) flock_create_at(g_iob_lock_base + i * 4);
}

uint32_t slot_value(uint32_t slot) { return slot ? ld32(slot) : 0; }
}

void ghs_init_data_imports(uint32_t iob_slot, uint32_t fopen_max_slot, uint32_t atexit_slot, uint32_t stdio_slot, uint32_t cpp_init_slot, uint32_t cpp_cleanup_slot) {
    g_atexit_slot = atexit_slot;
    g_stdio_slot = stdio_slot;
    g_cpp_init_slot = cpp_init_slot;
    g_cpp_cleanup_slot = cpp_cleanup_slot;
    if (fopen_max_slot) st16(fopen_max_slot, (uint16_t)kIobCount);
    if (atexit_slot) st32(atexit_slot, 0);
    if (stdio_slot) st32(stdio_slot, 0);
    if (cpp_init_slot) st32(cpp_init_slot, 0);
    if (cpp_cleanup_slot) st32(cpp_cleanup_slot, 0);
    if (iob_slot) ghs_set_iob(iob_slot);
}
void ghs_ss_save(uint8_t* saved) {
    std::lock_guard<std::mutex> lk(g_flock_state_mutex);
    for (uint32_t i = 0; i < kFlockCount; i++) saved[i] = g_flock_used[i];
}
void ghs_ss_load(const uint8_t* saved) {
    std::lock_guard<std::mutex> lk(g_flock_state_mutex);
    memset(g_flock_used, 0, sizeof(g_flock_used));
    if (saved) {
        for (uint32_t i = 0; i < kFlockCount; i++) g_flock_used[i] = saved[i] != 0;
        return;
    }
    if (!g_iob_base) return;
    for (uint32_t i = 0; i < kIobCount; i++) {
        uint32_t index = ld32(g_iob_lock_base + i * 4);
        if (index < kFlockCount) g_flock_used[index] = true;
    }
}
void ghs_cpp_exception_init_thread(Cpu* c, uint32_t thread) {
    uint32_t fn = slot_value(g_cpp_init_slot);
    if (fn && thread) guest_call(c, fn, {thread + kEhGlobalsOff});
}

void ghs_cpp_exception_cleanup_thread(Cpu* c, uint32_t thread) {
    uint32_t fn = slot_value(g_cpp_cleanup_slot);
    if (!fn || !thread || !ld32(thread + kEhGlobalsOff)) return;
    guest_call(c, fn, {thread + kEhGlobalsOff});
    st32(thread + kEhGlobalsOff, 0);
}
void ghs_run_atexit_cleanup(Cpu* c, int status) {
    uint32_t fn = slot_value(g_atexit_slot);
    if (fn) guest_call(c, fn, {(uint32_t)status});
}
void ghs_run_stdio_cleanup(Cpu* c) {
    uint32_t fn = slot_value(g_stdio_slot);
    if (fn) guest_call(c, fn, {});
}
void ghs_run_exit_cleanup(Cpu* c, int status) {
    ghs_run_atexit_cleanup(c, status);
    ghs_run_stdio_cleanup(c);
}

HLE(coreinit, __ghs_flock_create) { flock_create_at(arg(c, 0)); }

HLE(coreinit, __ghs_flock_destroy) {
    uint32_t index = arg(c, 0);
    if (index >= kFlockCount) fatal("[ghs] __ghs_flock_destroy: index %u out of range", index);
    std::lock_guard<std::mutex> lk(g_flock_state_mutex);
    g_flock_used[index] = false;
}

HLE(coreinit, __ghs_flock_ptr) {
    ret(c, g_iob_lock_base + ((arg(c, 0) - g_iob_base) / kIobSize) * 4);
}

HLE(coreinit, __ghs_flock_file) {
    uint32_t index = arg(c, 0);
    if (index >= kFlockCount) fatal("[ghs] __ghs_flock_file: index %u out of range", index);
    ghs_os_mutex_lock(flock_file_mutex_addr(index));
}

HLE(coreinit, __ghs_funlock_file) {
    uint32_t index = arg(c, 0);
    if (index >= kFlockCount) fatal("[ghs] __ghs_funlock_file: index %u out of range", index);
    ghs_os_mutex_unlock(flock_file_mutex_addr(index));
}

HLE(coreinit, __ghs_mtx_init) {
    uint32_t p = mem_default_alloc(kMtxSize, 8);
    ghs_os_mutex_init(p);
    st32(arg(c, 0), p);
}

HLE(coreinit, __ghs_mtx_dst) {
    mem_default_free(ld32(arg(c, 0)));
    st32(arg(c, 0), 0);
}

HLE(coreinit, __ghs_mtx_lock) { ghs_os_mutex_lock(ld32(arg(c, 0))); }
HLE(coreinit, __ghs_mtx_unlock) { ghs_os_mutex_unlock(ld32(arg(c, 0))); }
HLE(coreinit, __gh_set_errno) { uint32_t t = threads::current_thread(); if (t) st32(t + kGhsErrnoOff, arg(c, 0)); }
