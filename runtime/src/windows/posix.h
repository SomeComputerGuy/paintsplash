#pragma once
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>

#include <cstdlib>

#ifndef O_CLOEXEC
#define O_CLOEXEC _O_NOINHERIT
#endif
#ifndef O_DIRECTORY
#define O_DIRECTORY 0x10000000
#endif
#define F_GETFL 3
#define POSIX_FADV_DONTNEED 4
#define _SC_PHYS_PAGES 85
#define _SC_PAGESIZE 30
#ifndef S_ISLNK
#define S_ISLNK(m) 0
#endif

int setenv(const char* name, const char* value, int overwrite);
int unsetenv(const char* name);
int fsync(int fd);
ssize_t pread(int fd, void* out, size_t n, off_t at);
ssize_t pwrite(int fd, const void* in, size_t n, off_t at);
int fcntl(int fd, int command);
long sysconf(int name);
inline int getuid() { return 0; }
inline int fchmod(int, int) { return 0; }
inline int posix_fadvise(int, off_t, off_t, int) { return 0; }

struct mallinfo {
    size_t uordblks;
};
struct mallinfo mallinfo();

int mkdir(const char* path, int mode);
void fsync_later(int fd);
void sync();
