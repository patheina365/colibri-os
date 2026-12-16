#pragma once
#include <sys/types.h>
#define WNOHANG 1
#define WIFEXITED(s) (((s) & 0x7F) == 0)
#define WEXITSTATUS(s) (((s) >> 8) & 0xFF)
pid_t waitpid(pid_t pid, int *status, int options);
