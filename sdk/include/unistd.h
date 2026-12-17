#pragma once
#include <stddef.h>
typedef long ssize_t;
typedef long off_t;
typedef int pid_t;
ssize_t read(int, void *, size_t);
ssize_t write(int, const void *, size_t);
int close(int);
off_t lseek(int, off_t, int);
int ftruncate(int, off_t);
int usleep(unsigned);
unsigned sleep(unsigned);
pid_t getpid(void);
int unlink(const char *);
int rmdir(const char *);
_Noreturn void _exit(int);
int pipe(int fds[2]);
int dup(int);
int dup2(int, int);
char *getcwd(char *, size_t);
int chdir(const char *);
int isatty(int);
pid_t getppid(void);
extern char **environ;
#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
