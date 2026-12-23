#pragma once

constexpr int RTLD_NOW = 2, RTLD_LOCAL = 0, RTLD_NOLOAD = 4;
struct Dl_info {
    const char* dli_fname;
    void* dli_fbase;
    const char* dli_sname;
    void* dli_saddr;
};
void* dlopen(const char* file, int flags);
void* dlsym(void* library, const char* name);
int dladdr(const void* address, Dl_info* info);
