/* Colibri OS -- small C library for programs.
   Talks to the kernel through system calls (like Linux). */
#include "decimal.h"
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <math.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include <setjmp.h>
#include <sys/wait.h>
#include <sys/ioctl.h>
#include <termios.h>
#include "colibri.h"

int errno;

long c_syscall(long nr, long a, long b, long c, long d, long e) {
    long ret;
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(nr), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8)
                     : "rcx", "r11", "memory");
    return ret;
}
/* Memory that another program sees too (colibri.h): the only call with six arguments */
static long syscall6(long nr, long a, long b, long c, long d, long e, long g) {
    long ret;
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    register long r9 __asm__("r9") = g;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(nr), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return ret;
}
int c_shared_make(size_t n) {
    long fd = c_syscall(SYS_MEMFD_CREATE, (long)"shared", 0, 0, 0, 0), r;
    if (fd < 0) return (int)fd;
    r = c_syscall(SYS_FTRUNCATE, fd, (long)n, 0, 0, 0);
    if (r < 0) { close((int)fd); return (int)r; }
    return (int)fd;
}
void *c_shared_map(int fd, size_t n) {
    long a = syscall6(SYS_MMAP, 0, (long)n, 3, 1 /* MAP_SHARED */, fd, 0);
    return a < 0 ? 0 : (void *)a;
}
void c_keep_on_broken_pipe(void) {
    unsigned long ignore[4] = {1 /* SIG_IGN */, 0, 0, 0};
    c_syscall(SYS_SIGACTION, 13 /* SIGPIPE */, (long)ignore, 0, 8, 0);
}
void c_shared_unmap(void *p, size_t n) { if (p) c_syscall(SYS_MUNMAP, (long)p, (long)n, 0, 0, 0); }
#define SC(nr, a, b, c) c_syscall(nr, (long)(a), (long)(b), (long)(c), 0, 0)

static long check_err(long r) {
    if (r < 0) { errno = -r; return -1; }
    return r;
}

/* --- Start --------------------------------------------------------------- */
int main(int argc, char **argv);
void __colibri_start(long *sp);
static void (*atexit_funcs[32])(void);
static int atexit_count;

__asm__(".text\n.globl _start\n_start:\n  xor %rbp, %rbp\n  mov %rsp, %rdi\n  and $-16, %rsp\n  call __colibri_start\n  hlt\n");

char **environ;

void __colibri_start(long *sp) {
    int argc = (int)sp[0];
    char **argv = (char **)(sp + 1);
    environ = argv + argc + 1;
    exit(main(argc, argv));
}

int atexit(void (*f)(void)) {
    if (atexit_count >= 32) return -1;
    atexit_funcs[atexit_count++] = f;
    return 0;
}

_Noreturn void _exit(int code) {
    for (;;) SC(SYS_EXIT_GROUP, code, 0, 0);
}

_Noreturn void exit(int code) {
    while (atexit_count) atexit_funcs[--atexit_count]();
    fflush(stdout);
    _exit(code);
}

_Noreturn void abort(void) {
    write(2, "abort()\n", 8);
    _exit(134);
}

void __assert_fail(const char *expr, const char *file, int line) {
    fprintf(stderr, "Assertion failed: %s (%s:%d)\n", expr, file, line);
    abort();
}

/* --- System calls like Linux -------------------------------------------- */
ssize_t read(int fd, void *p, size_t n) { return check_err(SC(SYS_READ, fd, p, n)); }
/* a pipe may take fewer bytes than given: go on until all are in (or an error) */
ssize_t write(int fd, const void *p, size_t n) {
    size_t done = 0;
    while (done < n) {
        long r = SC(SYS_WRITE, fd, (const char *)p + done, n - done);
        if (r < 0) { if (!done) return check_err(r); break; }
        if (r == 0) break;
        done += r;
    }
    return n ? (ssize_t)done : check_err(SC(SYS_WRITE, fd, p, 0));
}
int pipe(int fds[2]) { return check_err(SC(SYS_PIPE, fds, 0, 0)); }
int dup(int fd) { return check_err(SC(SYS_DUP, fd, 0, 0)); }
int dup2(int a, int b) { return check_err(SC(SYS_DUP2, a, b, 0)); }
char *getcwd(char *b, size_t n) { return check_err(SC(SYS_GETCWD, b, n, 0)) < 0 ? 0 : b; }
int chdir(const char *p) { return check_err(SC(SYS_CHDIR, p, 0, 0)); }
pid_t getppid(void) { return SC(SYS_GETPPID, 0, 0, 0); }
pid_t waitpid(pid_t pid, int *status, int options) { return check_err(c_syscall(SYS_WAIT4, pid, (long)status, options, 0, 0)); }
int ioctl(int fd, unsigned long req, ...) {
    va_list va;
    long arg;
    va_start(va, req);
    arg = va_arg(va, long);
    va_end(va);
    return check_err(SC(SYS_IOCTL, fd, req, arg));
}
int fcntl(int fd, int cmd, ...) {
    va_list va;
    long arg;
    va_start(va, cmd);
    arg = va_arg(va, long);
    va_end(va);
    return check_err(SC(SYS_FCNTL, fd, cmd, arg));
}
int tcgetattr(int fd, struct termios *t) { return ioctl(fd, 0x5401, t); }
int tcsetattr(int fd, int when, const struct termios *t) { (void)when; return ioctl(fd, 0x5402, t); }
int ftruncate(int fd, off_t n) { return (int)check_err(c_syscall(77, fd, n, 0, 0, 0)); }      /* (Linux number: kernel/linux.c) */
int isatty(int fd) { struct termios t; return tcgetattr(fd, &t) == 0; }
int c_spawn_ex(const CSpawn *s) { return (int)check_err(SC(SYS_SPAWN_EX, s, 0, 0)); }
int c_sudo_ticket(const char *password) { return (int)SC(SYS_SUDO_TICKET, password, 0, 0); }
int close(int fd) { return check_err(SC(SYS_CLOSE, fd, 0, 0)); }
off_t lseek(int fd, off_t o, int w) { return check_err(SC(SYS_LSEEK, fd, o, w)); }
pid_t getpid(void) { return SC(SYS_GETPID, 0, 0, 0); }
int unlink(const char *p) { return check_err(SC(SYS_UNLINK, p, 0, 0)); }
int rmdir(const char *p) { return check_err(SC(SYS_UNLINK, p, 0, 0)); }
int mkdir(const char *p, unsigned m) { (void)m; return check_err(SC(SYS_MKDIR, p, 0, 0)); }
int open(const char *p, int flags, ...) { return check_err(SC(SYS_OPEN, p, flags, 0644)); }
int fstat(int fd, struct stat *s) { return check_err(SC(SYS_FSTAT, fd, s, 0)); }
int stat(const char *p, struct stat *s) {
    int fd = open(p, O_RDONLY), r;
    if (fd < 0) return -1;
    r = fstat(fd, s);
    close(fd);
    return r;
}
int remove(const char *p) { return unlink(p); }
int rename(const char *a, const char *b) { return check_err(SC(SYS_RENAME, a, b, 0)); }

int nanosleep(const struct timespec *t, struct timespec *rem) {
    (void)rem;
    return check_err(SC(SYS_NANOSLEEP, t, 0, 0));
}
int usleep(unsigned us) {
    struct timespec t = {us / 1000000, (long)(us % 1000000) * 1000};
    return nanosleep(&t, 0);
}
unsigned sleep(unsigned s) {
    struct timespec t = {s, 0};
    nanosleep(&t, 0);
    return 0;
}
int clock_gettime(int clk, struct timespec *t) { return check_err(SC(SYS_CLOCK_GETTIME, clk, t, 0)); }
time_t time(time_t *t) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    if (t) *t = ts.tv_sec;
    return ts.tv_sec;
}
clock_t clock(void) { return (clock_t)c_millis(); }
uint64_t c_millis(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
double difftime(time_t a, time_t b) { return (double)(a - b); }

static struct tm tm_buf;
struct tm *gmtime(const time_t *t) {
    long s = *t, days = s / 86400, rem = s % 86400;
    long z, era, doe, yoe, y, doy, mp, d, m;
    if (rem < 0) { rem += 86400; days--; }          /* before 1970: whole days down, not towards 0 */
    tm_buf.tm_hour = rem / 3600;
    tm_buf.tm_min = rem % 3600 / 60;
    tm_buf.tm_sec = rem % 60;
    tm_buf.tm_wday = (int)(((days + 4) % 7 + 7) % 7);
    z = days + 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    tm_buf.tm_year = (int)(y + (m <= 2) - 1900);
    tm_buf.tm_mon = (int)m - 1;
    tm_buf.tm_mday = (int)d;
    tm_buf.tm_yday = (int)(days - ((365 * (y + (m <= 2) - 1) + (y + (m <= 2) - 1) / 4 - (y + (m <= 2) - 1) / 100 + (y + (m <= 2) - 1) / 400) - 719162));
    tm_buf.tm_isdst = 0;
    return &tm_buf;
}
struct tm *localtime(const time_t *t) { return gmtime(t); }   /* the PC clock already runs on local time */
time_t mktime(struct tm *t) {
    long y = t->tm_year + 1900, m = t->tm_mon + 1, d = t->tm_mday;
    if (m <= 2) { y--; m += 12; }
    return ((365 * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + d - 719469) * 86400) +
           t->tm_hour * 3600 + t->tm_min * 60 + t->tm_sec;
}
size_t strftime(char *s, size_t max, const char *f, const struct tm *t) {
    static const char *days[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char *mon[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    size_t n = 0;
    char tmp[64];
    while (*f && n + 1 < max) {
        if (*f != '%') { s[n++] = *f++; continue; }
        f++;
        tmp[0] = 0;
        switch (*f) {
        case 'Y': snprintf(tmp, 64, "%d", t->tm_year + 1900); break;
        case 'm': snprintf(tmp, 64, "%02d", t->tm_mon + 1); break;
        case 'd': snprintf(tmp, 64, "%02d", t->tm_mday); break;
        case 'H': snprintf(tmp, 64, "%02d", t->tm_hour); break;
        case 'M': snprintf(tmp, 64, "%02d", t->tm_min); break;
        case 'S': snprintf(tmp, 64, "%02d", t->tm_sec); break;
        case 'A': snprintf(tmp, 64, "%s", days[t->tm_wday % 7]); break;
        case 'B': snprintf(tmp, 64, "%s", mon[t->tm_mon % 12]); break;
        case 'a': snprintf(tmp, 64, "%.3s", days[t->tm_wday % 7]); break;
        case 'b': case 'h': snprintf(tmp, 64, "%.3s", mon[t->tm_mon % 12]); break;
        case 'y': snprintf(tmp, 64, "%02d", (t->tm_year + 1900) % 100); break;
        case 'j': snprintf(tmp, 64, "%03d", t->tm_yday + 1); break;
        case 'e': snprintf(tmp, 64, "%2d", t->tm_mday); break;
        case 'I': snprintf(tmp, 64, "%02d", t->tm_hour % 12 ? t->tm_hour % 12 : 12); break;
        case 'p': snprintf(tmp, 64, "%s", t->tm_hour < 12 ? "AM" : "PM"); break;
        case 'u': snprintf(tmp, 64, "%d", t->tm_wday ? t->tm_wday : 7); break;
        case 'w': snprintf(tmp, 64, "%d", t->tm_wday); break;
        case 'F': snprintf(tmp, 64, "%04d-%02d-%02d", t->tm_year + 1900, t->tm_mon + 1, t->tm_mday); break;
        case 'T': snprintf(tmp, 64, "%02d:%02d:%02d", t->tm_hour, t->tm_min, t->tm_sec); break;
        case 'R': snprintf(tmp, 64, "%02d:%02d", t->tm_hour, t->tm_min); break;
        case 'D': snprintf(tmp, 64, "%02d/%02d/%02d", t->tm_mon + 1, t->tm_mday, (t->tm_year + 1900) % 100); break;
        case 'n': tmp[0] = '\n'; tmp[1] = 0; break;
        case 't': tmp[0] = '\t'; tmp[1] = 0; break;
        case '%': tmp[0] = '%'; tmp[1] = 0; break;
        }
        if (*f) f++;
        for (int i = 0; tmp[i] && n + 1 < max; i++) s[n++] = tmp[i];
    }
    s[n] = 0;
    return n;
}

/* --- Memory (malloc) -----------------------------------------------------
   Blocks with a header; free blocks sit in a list. Big requests
   get their own memory from the kernel. */
typedef struct Block {
    size_t size;                /* usable size */
    struct Block *next;         /* only when free */
    size_t is_free, is_big;
} Block;
#define HEADER sizeof(Block)
static Block *free_list;

static void *from_kernel(size_t n) {
    long a = c_syscall(SYS_MMAP, 0, (long)n, 3, 0x22, -1);
    return a < 0 ? 0 : (void *)a;
}

void *malloc(size_t n) {
    Block **p, *b;
    if (n == 0) n = 1;
    n = (n + 15) & ~(size_t)15;
    if (n >= 256 * 1024) {
        b = from_kernel(n + HEADER);
        if (!b) { errno = ENOMEM; return 0; }
        b->size = n;
        b->is_big = 1;
        b->is_free = 0;
        return (char *)b + HEADER;
    }
    for (p = &free_list; *p; p = &(*p)->next) {
        b = *p;
        if (b->size >= n) {
            if (b->size >= n + HEADER + 64) {          /* split */
                Block *tail = (Block *)((char *)b + HEADER + n);
                tail->size = b->size - n - HEADER;
                tail->next = b->next;
                tail->is_free = 1;
                tail->is_big = 0;
                b->size = n;
                *p = tail;
            } else *p = b->next;
            b->is_free = 0;
            return (char *)b + HEADER;
        }
    }
    {
        size_t chunk = 1024 * 1024;
        b = from_kernel(chunk);
        if (!b) { errno = ENOMEM; return 0; }
        b->size = chunk - HEADER;
        b->is_big = 0;
        b->is_free = 0;
        free((char *)b + HEADER);                 /* sorts it into the list */
        return malloc(n);
    }
}

void free(void *ptr) {
    Block *b, **p;
    if (!ptr) return;
    b = (Block *)((char *)ptr - HEADER);
    if (b->is_big) { c_syscall(SYS_MUNMAP, (long)b, (long)(b->size + HEADER), 0, 0, 0); return; }
    if (b->is_free) return;                                /* freed twice: ignore */
    b->is_free = 1;
    /* insert sorted by address and merge with neighbours */
    for (p = &free_list; *p && *p < b; p = &(*p)->next) ;
    b->next = *p;
    *p = b;
    if (b->next && (char *)b + HEADER + b->size == (char *)b->next) {
        b->size += HEADER + b->next->size;
        b->next = b->next->next;
    }
    if (p != &free_list) {
        Block *v = free_list;
        while (v && v->next != b) v = v->next;
        if (v && (char *)v + HEADER + v->size == (char *)b) {
            v->size += HEADER + b->size;
            v->next = b->next;
        }
    }
}

void *calloc(size_t a, size_t b) {
    void *p = malloc(a * b);
    if (p) memset(p, 0, a * b);
    return p;
}

void *realloc(void *old, size_t n) {
    Block *b;
    void *new_ptr;
    if (!old) return malloc(n);
    if (!n) { free(old); return 0; }
    b = (Block *)((char *)old - HEADER);
    if (b->size >= n) return old;
    new_ptr = malloc(n);
    if (!new_ptr) return 0;
    memcpy(new_ptr, old, b->size);
    free(old);
    return new_ptr;
}

/* --- Text ---------------------------------------------------------------- */
void *memcpy(void *dst, const void *src, size_t n) {
    void *r = dst;
    __asm__ volatile("rep movsb" : "+D"(dst), "+S"(src), "+c"(n) :: "memory");
    return r;
}
void *memmove(void *dst, const void *src, size_t n) {
    unsigned char *a = dst;
    const unsigned char *b = src;
    if (a == b || !n) return dst;
    if (a < b || a >= b + n) return memcpy(dst, src, n);
    while (n--) a[n] = b[n];
    return dst;
}
void *memset(void *dst, int val, size_t n) {
    void *r = dst;
    __asm__ volatile("rep stosb" : "+D"(dst), "+c"(n) : "a"(val) : "memory");
    return r;
}
int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *x = a, *y = b;
    for (; n; n--, x++, y++) if (*x != *y) return *x - *y;
    return 0;
}
void *memchr(const void *s, int c, size_t n) {
    const unsigned char *p = s;
    for (; n; n--, p++) if (*p == (unsigned char)c) return (void *)p;
    return 0;
}
size_t strlen(const char *s) { const char *p = s; while (*p) p++; return p - s; }
size_t strnlen(const char *s, size_t m) { size_t n = 0; while (n < m && s[n]) n++; return n; }
char *strcpy(char *dst, const char *src) { char *r = dst; while ((*dst++ = *src++)) {} return r; }
char *strncpy(char *dst, const char *src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = 0;
    return dst;
}
char *strcat(char *dst, const char *src) { strcpy(dst + strlen(dst), src); return dst; }
char *strncat(char *dst, const char *src, size_t n) {
    char *e = dst + strlen(dst);
    while (n-- && *src) *e++ = *src++;
    *e = 0;
    return dst;
}
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}
int strncmp(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) {
        if (*a != *b) return (unsigned char)*a - (unsigned char)*b;
        if (!*a) return 0;
    }
    return 0;
}
int strcasecmp(const char *a, const char *b) {
    while (*a && tolower(*a) == tolower(*b)) { a++; b++; }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}
char *strcasestr(const char *hay, const char *needle) {
    size_t n = strlen(needle);
    for (; *hay; hay++) if (!strncasecmp(hay, needle, n)) return (char *)hay;
    return n ? 0 : (char *)hay;
}
int strncasecmp(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) {
        int x = tolower((unsigned char)*a), y = tolower((unsigned char)*b);
        if (x != y) return x - y;
        if (!x) return 0;
    }
    return 0;
}
char *strchr(const char *s, int c) {
    for (;; s++) {
        if (*s == (char)c) return (char *)s;
        if (!*s) return 0;
    }
}
char *strrchr(const char *s, int c) {
    const char *r = 0;
    for (;; s++) {
        if (*s == (char)c) r = s;
        if (!*s) return (char *)r;
    }
}
char *strstr(const char *h, const char *n) {
    size_t l = strlen(n);
    if (!l) return (char *)h;
    for (; *h; h++) if (*h == *n && !strncmp(h, n, l)) return (char *)h;
    return 0;
}
char *strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}
char *strndup(const char *s, size_t m) {
    size_t n = strnlen(s, m);
    char *p = malloc(n + 1);
    if (p) { memcpy(p, s, n); p[n] = 0; }
    return p;
}
size_t strspn(const char *s, const char *a) { size_t n = 0; while (s[n] && strchr(a, s[n])) n++; return n; }
size_t strcspn(const char *s, const char *a) { size_t n = 0; while (s[n] && !strchr(a, s[n])) n++; return n; }
char *strtok(char *s, const char *delim) {
    static char *next_tok;
    char *start;
    if (s) next_tok = s;
    if (!next_tok) return 0;
    next_tok += strspn(next_tok, delim);
    if (!*next_tok) { next_tok = 0; return 0; }
    start = next_tok;
    next_tok += strcspn(next_tok, delim);
    if (*next_tok) *next_tok++ = 0;
    else next_tok = 0;
    return start;
}
char *strerror(int e) {
    switch (e) {
    case ENOENT: return "File not found";
    case ENOMEM: return "Out of memory";
    case EEXIST: return "Already exists";
    case EBUSY: return "The program is open -- close it first, or use sudo";
    case EPERM: return "Not allowed -- part of the system, use sudo";
    case EACCES: return "Locked";
    case EAGAIN: return "Try again in a moment";
    case ENOTEMPTY: return "Folder is not empty";
    case ENOSPC: return "The stick is full";
    case EISDIR: return "Is a directory";
    case ENOTDIR: return "Not a directory";
    case EINVAL: return "Invalid argument";
    case ENOSYS: return "Not implemented";
    }
    return "Error";
}

int isdigit(int c) { return c >= '0' && c <= '9'; }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isalpha(int c) { return isupper(c) || islower(c); }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int isspace(int c) { return c == ' ' || (c >= 9 && c <= 13); }
int isprint(int c) { return c >= 32 && c < 127; }
int isgraph(int c) { return c > 32 && c < 127; }
int iscntrl(int c) { return (c >= 0 && c < 32) || c == 127; }
int ispunct(int c) { return isgraph(c) && !isalnum(c); }
int toupper(int c) { return islower(c) ? c - 32 : c; }
int tolower(int c) { return isupper(c) ? c + 32 : c; }

/* --- Numbers -------------------------------------------------------------- */
/* Whole numbers from text: base 2..36 (0: "0x.." 16, "0.." 8, else 10). Too big: the biggest there is, and
   errno = ERANGE. No digits: 0, and *end is where it started. */
static unsigned long long read_whole(const char *s, char **end, int base, int *neg, int *over) {
    const char *start = s;
    unsigned long long w = 0;
    int any = 0;
    *neg = *over = 0;
    if (base < 0 || base == 1 || base > 36) { if (end) *end = (char *)start; errno = EINVAL; return 0; }
    while (isspace((unsigned char)*s)) s++;
    if (*s == '-' || *s == '+') *neg = *s++ == '-';
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X') && isxdigit((unsigned char)s[2])) { s += 2; base = 16; }
    if (base == 0) base = s[0] == '0' ? 8 : 10;
    for (;; s++) {
        int d;
        if (isdigit((unsigned char)*s)) d = *s - '0';
        else if (isalpha((unsigned char)*s)) d = tolower((unsigned char)*s) - 'a' + 10;
        else break;
        if (d >= base) break;
        any = 1;
        if (w > (~0ull - (unsigned)d) / (unsigned)base) *over = 1;
        else w = w * (unsigned)base + (unsigned)d;
    }
    if (end) *end = (char *)(any ? s : start);
    return w;
}
unsigned long long strtoull(const char *s, char **end, int base) {
    int neg, over;
    unsigned long long w = read_whole(s, end, base, &neg, &over);
    if (over) { errno = ERANGE; return ~0ull; }
    return neg ? -w : w;
}
long long strtoll(const char *s, char **end, int base) {
    int neg, over;
    unsigned long long w = read_whole(s, end, base, &neg, &over), most = neg ? 1ull << 63 : (1ull << 63) - 1;
    if (over || w > most) { errno = ERANGE; return neg ? (long long)(1ull << 63) : (long long)most; }
    return neg ? (long long)-w : (long long)w;
}
long strtol(const char *s, char **e, int b) { return (long)strtoll(s, e, b); }
unsigned long strtoul(const char *s, char **e, int b) { return (unsigned long)strtoull(s, e, b); }
int atoi(const char *s) { return (int)strtol(s, 0, 10); }
long atol(const char *s) { return strtol(s, 0, 10); }
long long atoll(const char *s) { return strtoll(s, 0, 10); }

/* Numbers with a point from text: exactly the nearest double (sdk/lib/decimal.c), also "inf" and "nan".
   Only the point counts ("1,2" is two numbers; a German 1,5 is changed first). */
#define KEEP_DIGITS 768
double strtod(const char *s, char **end) {
    char dig[KEEP_DIGITS];
    int n = 0, point = 0, sticky = 0, neg = 0, any = 0, seen_point = 0;
    long ex = 0;
    long double guess = 0;
    const char *start = s;
    while (isspace((unsigned char)*s)) s++;
    if (*s == '-' || *s == '+') neg = *s++ == '-';
    if (!strncasecmp(s, "inf", 3) || !strncasecmp(s, "nan", 3)) {
        int inf = tolower((unsigned char)*s) == 'i';
        s += 3;
        if (inf && !strncasecmp(s, "inity", 5)) s += 5;
        if (end) *end = (char *)s;
        return inf ? (neg ? -__builtin_inf() : __builtin_inf()) : (neg ? -__builtin_nan("") : __builtin_nan(""));
    }
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X') && (isxdigit((unsigned char)s[2]) || (s[2] == '.' && isxdigit((unsigned char)s[3])))) {
        unsigned long long m = 0;                       /* C99's hex numbers: 0x1.8p3 = 12 */
        long two = 0, pe = 0;
        int lost = 0;
        for (s += 2;; s++) {
            int d;
            if (*s == '.' && !seen_point) { seen_point = 1; continue; }
            if (!isxdigit((unsigned char)*s)) break;
            d = isdigit((unsigned char)*s) ? *s - '0' : tolower((unsigned char)*s) - 'a' + 10;
            if (m >> 60) { lost |= d != 0; if (!seen_point) two += 4; }
            else { m = m << 4 | (unsigned)d; if (seen_point) two -= 4; }
        }
        if ((*s == 'p' || *s == 'P') && (isdigit((unsigned char)s[1]) || ((s[1] == '-' || s[1] == '+') && isdigit((unsigned char)s[2])))) {
            int pneg = *++s == '-';
            if (*s == '-' || *s == '+') s++;
            while (isdigit((unsigned char)*s)) { if (pe < 100000) pe = pe * 10 + (*s - '0'); s++; }
            two += pneg ? -pe : pe;
        }
        if (end) *end = (char *)s;
        {
            double r = ldexp((double)(m | (unsigned)lost), (int)(two < -3000 ? -3000 : two > 3000 ? 3000 : two));
            return neg ? -r : r;
        }
    }
    for (;; s++) {
        if (*s == '.' && !seen_point) { seen_point = 1; continue; }
        if (!isdigit((unsigned char)*s)) break;
        any = 1;
        if (*s == '0' && !n) { if (seen_point) point--; continue; }    /* zeros in front count only for the point */
        if (n < KEEP_DIGITS) dig[n++] = *s; else if (*s != '0') sticky = 1;
        if (!seen_point) point++;
    }
    if (!any) { if (end) *end = (char *)start; return 0; }
    if (*s == 'e' || *s == 'E') {
        const char *e = s + 1;
        int eneg = 0;
        if (*e == '-' || *e == '+') eneg = *e++ == '-';
        if (isdigit((unsigned char)*e)) {
            while (isdigit((unsigned char)*e)) { if (ex < 100000) ex = ex * 10 + (*e - '0'); e++; }   /* (1e999999999 must not count for ever) */
            s = e;
            if (eneg) ex = -ex;
        }
    }
    if (end) *end = (char *)s;
    while (n && dig[n - 1] == '0') n--;
    if (!n) return neg ? -0.0 : 0.0;
    point += (int)ex;
    if (point > 310) { errno = ERANGE; return neg ? -__builtin_inf() : __builtin_inf(); }
    if (point < -330) { errno = ERANGE; return neg ? -0.0 : 0.0; }
    {   /* a guess from the first 19 digits, then exactly */
        unsigned long long m = 0;
        int k = n < 19 ? n : 19, p = point - k;
        long double ten = 10;
        for (int i = 0; i < k; i++) m = m * 10 + (unsigned)(dig[i] - '0');
        guess = (long double)m;
        for (int a = p < 0 ? -p : p; a; a >>= 1, ten *= ten) if (a & 1) guess = p < 0 ? guess / ten : guess * ten;
        if (k == n && !sticky && m < (1ull << 53) && p >= -22 && p <= 22) {     /* the quick way is exact here */
            static const double tens[] = {1, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16,
                                          1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
            double v = p < 0 ? (double)m / tens[-p] : (double)m * tens[p];
            return neg ? -v : v;
        }
    }
    {
        double v = decimal_double(dig, n, point, sticky, guess);
        if (v == 0 || v > 1.7976931348623157e308) errno = ERANGE;
        return neg ? -v : v;
    }
}
float strtof(const char *s, char **e) { return (float)strtod(s, e); }
double atof(const char *s) { return strtod(s, 0); }
int abs(int x) { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }
long long llabs(long long x) { return x < 0 ? -x : x; }
div_t div(int a, int b) { div_t d = {a / b, a % b}; return d; }

static unsigned long rand_state = 1;
int rand(void) { rand_state = rand_state * 6364136223846793005ul + 1442695040888963407ul; return (int)(rand_state >> 33); }
void srand(unsigned s) { rand_state = s; }

void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *)) {
    /* Insertion sort for small arrays, Shellsort otherwise -- small and safe */
    char *a = base, tmp[256];
    size_t gap, i, j;
    if (size > sizeof(tmp)) return;
    for (gap = n / 2; gap > 0; gap = gap == 2 ? 1 : gap * 5 / 11) {
        for (i = gap; i < n; i++) {
            memcpy(tmp, a + i * size, size);
            for (j = i; j >= gap && cmp(a + (j - gap) * size, tmp) > 0; j -= gap)
                memcpy(a + j * size, a + (j - gap) * size, size);
            memcpy(a + j * size, tmp, size);
        }
    }
}
void *bsearch(const void *k, const void *base, size_t n, size_t size, int (*cmp)(const void *, const void *)) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        int c = cmp(k, (const char *)base + m * size);
        if (!c) return (char *)base + m * size;
        if (c < 0) hi = m;
        else lo = m + 1;
    }
    return 0;
}
char *getenv(const char *n) {
    size_t l = strlen(n);
    for (char **e = environ; e && *e; e++) if (!strncmp(*e, n, l) && (*e)[l] == '=') return *e + l + 1;
    return 0;
}
int system(const char *b) { (void)b; return -1; }

/* setjmp/longjmp (for programs that need it) */
__asm__(".globl setjmp\nsetjmp:\n"
        "  mov %rbx, (%rdi)\n  mov %rbp, 8(%rdi)\n  mov %r12, 16(%rdi)\n  mov %r13, 24(%rdi)\n"
        "  mov %r14, 32(%rdi)\n  mov %r15, 40(%rdi)\n  lea 8(%rsp), %rdx\n  mov %rdx, 48(%rdi)\n"
        "  mov (%rsp), %rdx\n  mov %rdx, 56(%rdi)\n  xor %eax, %eax\n  ret\n"
        ".globl longjmp\nlongjmp:\n"
        "  mov %esi, %eax\n  test %eax, %eax\n  jnz 1f\n  inc %eax\n1:\n"
        "  mov (%rdi), %rbx\n  mov 8(%rdi), %rbp\n  mov 16(%rdi), %r12\n  mov 24(%rdi), %r13\n"
        "  mov 32(%rdi), %r14\n  mov 40(%rdi), %r15\n  mov 48(%rdi), %rsp\n  jmp *56(%rdi)\n");

/* --- Directories --------------------------------------------------------- */
struct CDir { int fd; int pos, n; char buf[4096]; struct dirent e; };
DIR *opendir(const char *p) {
    int fd = open(p, O_RDONLY | O_DIRECTORY);
    DIR *d;
    if (fd < 0) return 0;
    d = calloc(1, sizeof(DIR));
    if (!d) { close(fd); return 0; }
    d->fd = fd;
    return d;
}
struct dirent *readdir(DIR *d) {
    unsigned char *q;
    if (d->pos >= d->n) {
        long n = SC(SYS_GETDENTS64, d->fd, d->buf, sizeof(d->buf));
        if (n <= 0) return 0;
        d->n = (int)n;
        d->pos = 0;
    }
    q = (unsigned char *)d->buf + d->pos;
    d->e.d_ino = *(unsigned long *)q;
    d->e.d_reclen = *(unsigned short *)(q + 16);
    d->e.d_type = q[18];
    strncpy(d->e.d_name, (char *)q + 19, 255);
    d->e.d_name[255] = 0;
    d->pos += d->e.d_reclen;
    return &d->e;
}
int closedir(DIR *d) { close(d->fd); free(d); return 0; }
