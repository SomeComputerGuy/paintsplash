#pragma once
#include <sys/types.h>

constexpr int WNOHANG = 1, SIGKILL = 9;
constexpr bool WIFEXITED(int status) { return !(status & 0x10000); }
constexpr int WEXITSTATUS(int status) { return status & 0xFF; }
constexpr bool WIFSIGNALED(int status) { return status & 0x10000; }
constexpr int WTERMSIG(int status) { return status & 0xFF; }
pid_t waitpid(pid_t process, int* status, int flags);
int kill(pid_t process, int signal);
