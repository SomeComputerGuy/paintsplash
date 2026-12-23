#pragma once
#include <sys/types.h>

#include <cstddef>

constexpr int PROT_READ = 1, MAP_PRIVATE = 2;
#define MAP_FAILED ((void*)-1)
void* mmap(void* address, size_t size, int protection, int flags, int fd, off_t offset);
int munmap(void* address, size_t size);
