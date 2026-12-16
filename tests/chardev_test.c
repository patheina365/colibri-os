/* Test of the device layer (kernel/chardev.c) with raw Linux calls on the
   sample device /dev/example: open, stat, read, write, ioctl, mmap, poll,
   dup, close. Not part of the system: tests/build_tests.py builds it, run it
   in the Terminal of a test stick. Prints one line per check. */
#include <stdio.h>
#include <string.h>

typedef unsigned long u64;

static long sc6(long nr, long a, long b, long c, long d, long e, long f) {
    long r;
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    register long r9 __asm__("r9") = f;
    __asm__ volatile("syscall" : "=a"(r) : "a"(nr), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
    return r;
}
#define SC(n, a, b, c) sc6(n, (long)(a), (long)(b), (long)(c), 0, 0, 0)

#define AT_FDCWD (-100)
#define EX_DOUBLE  0xC0DE0001ul
#define EX_WRITTEN 0xC0DE0002ul

static int fails;
static void check(const char *what, int ok) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) fails++;
}

int main(void) {
    char buf[64];
    unsigned char st[144];
    u64 n = 21;
    long fd, fd2, r;
    char *page;
    struct { int fd; short ev, rev; } pfd;

    fd = sc6(257, AT_FDCWD, (long)"/dev/example", 2, 0, 0, 0);                  /* openat, O_RDWR */
    check("open /dev/example", fd >= 0);
    if (fd < 0) { printf("FAILED: %d\n", ++fails); return 1; }
    check("open /dev/nothing-here fails (ENOENT)", sc6(257, AT_FDCWD, (long)"/dev/nothing-here", 0, 0, 0, 0) == -2);
    check("access /dev/example", SC(21, "/dev/example", 0, 0) == 0);

    memset(st, 0, sizeof(st));
    r = SC(4, "/dev/example", st, 0);                                           /* stat */
    check("stat: a character device", r == 0 && (*(unsigned *)(st + 24) & 0170000) == 0020000);
    check("stat: device number 240:0", (*(u64 *)(st + 40) >> 8 & 0xFFF) == 240);
    memset(st, 0, sizeof(st));
    check("fstat on the open file, same number", SC(5, fd, st, 0) == 0 && (*(u64 *)(st + 40) >> 8 & 0xFFF) == 240);

    memset(buf, 0, sizeof(buf));
    r = SC(0, fd, buf, sizeof(buf));                                            /* read */
    check("read: its greeting", r > 0 && !strcmp(buf, "Hello from /dev/example\n"));
    check("write 5 bytes", SC(1, fd, "Hello", 5) == 5);
    check("write 3 more", SC(1, fd, "abc", 3) == 3);

    check("ioctl EX_DOUBLE", SC(16, fd, EX_DOUBLE, &n) == 0 && n == 42);
    check("ioctl EX_WRITTEN: 8 bytes written", SC(16, fd, EX_WRITTEN, 0) == 8);
    check("unknown ioctl: ENOTTY", SC(16, fd, 0x1234, 0) == -25);
    check("ioctl bad pointer: EFAULT", SC(16, fd, EX_DOUBLE, 8) == -14);

    page = (char *)sc6(9, 0, 4096, 3, 1, fd, 0);                                /* mmap(0, 4096, RW, SHARED, fd, 0) */
    check("mmap its page", (u64)page < (u64)-4096);
    if ((u64)page < (u64)-4096) {
        check("the page says \"Colibri example page\"", !strcmp(page + 64, "Colibri example page"));
        check("its counter is in the page too (8)", *(u64 *)page == 8);
        *(u64 *)page = 100;                                                    /* the driver sees what we write */
        check("write into the page, the driver sees it", SC(16, fd, EX_WRITTEN, 0) == 100);
        check("mprotect read-only", SC(10, page, 4096, 1) == 0);
        check("still reads after mprotect", !strcmp(page + 64, "Colibri example page"));
        check("munmap", SC(11, page, 4096, 0) == 0);
    }
    check("mmap offset 4096: refused", (u64)sc6(9, 0, 4096, 3, 1, fd, 4096) >= (u64)-4096);

    pfd.fd = (int)fd; pfd.ev = 1 | 4; pfd.rev = 0;
    check("poll: readable and writable", SC(7, &pfd, 1, 0) == 1 && pfd.rev == 5);

    fd2 = SC(32, fd, 0, 0);                                                     /* dup */
    check("dup", fd2 >= 0);
    check("close the first", SC(3, fd, 0, 0) == 0);
    check("the copy still works (same open)", SC(16, fd2, EX_WRITTEN, 0) == 100);
    check("close the copy", SC(3, fd2, 0, 0) == 0);

    fd = sc6(257, AT_FDCWD, (long)"/dev/example", 2, 0, 0, 0);
    check("a new open has its own counter (0)", fd >= 0 && SC(16, fd, EX_WRITTEN, 0) == 0);
    SC(3, fd, 0, 0);

    if (fails) printf("FAILED: %d\n", fails);
    else printf("ALL OK: 0 failed\n");
    return fails != 0;
}
