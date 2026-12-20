/* Test of Linux calls many programs need (GLib, Firefox, Qt, Node ...), with raw Linux calls:
   eventfd, wait4 for any child, waitid, FIONREAD on pipes and local sockets, readahead, symlink on FAT.
   Not part of the system: tests/build_tests.py builds it, run it in the Terminal of a test stick.
   Prints one line per check and "all fine" at the end. */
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
#define SC4(n, a, b, c, d) sc6(n, (long)(a), (long)(b), (long)(c), (long)(d), 0, 0)

enum { READ = 0, WRITE = 1, CLOSE = 3, POLL = 7, IOCTL = 16, PIPE = 22, FORK = 57, EXIT = 60, WAIT4 = 61,
       SYMLINK = 88, READAHEAD = 187, WAITID = 247, EVENTFD2 = 290, SOCKETPAIR = 53 };
#define EAGAIN 11
#define ECHILD 10
#define EPERM 1

static int fails;
static void check(const char *what, int ok) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) fails++;
}

static void test_eventfd(void) {
    u64 v = 0;
    long fd = SC(EVENTFD2, 3, 0x800, 0);                    /* EFD_NONBLOCK */
    check("eventfd2 gives a file", fd >= 0);
    check("read gives the start value", SC(READ, fd, &v, 8) == 8 && v == 3);
    check("then nothing: EAGAIN", SC(READ, fd, &v, 8) == -EAGAIN);
    v = 5;
    SC(WRITE, fd, &v, 8);
    v = 2;
    SC(WRITE, fd, &v, 8);
    struct { int fd; short ev, rev; } p = {(int)fd, 1, 0};
    check("poll: readable after writes", SC(POLL, &p, 1, 0) == 1 && (p.rev & 1));
    check("read gives the sum", SC(READ, fd, &v, 8) == 8 && v == 7);
    check("a read of 4 bytes: EINVAL", SC(READ, fd, &v, 4) == -22);
    SC(CLOSE, fd, 0, 0);
    fd = SC(EVENTFD2, 2, 0x800 | 1, 0);                     /* EFD_SEMAPHORE */
    check("semaphore: gives 1, twice", SC(READ, fd, &v, 8) == 8 && v == 1 && SC(READ, fd, &v, 8) == 8 && v == 1);
    check("semaphore: then EAGAIN", SC(READ, fd, &v, 8) == -EAGAIN);
    SC(CLOSE, fd, 0, 0);
    check("unknown flag: EINVAL", SC(EVENTFD2, 0, 0x40, 0) == -22);
}

static void test_wait(void) {
    int status = 0;
    long a, b, got1, got2;
    unsigned char info[128];
    if ((a = SC(FORK, 0, 0, 0)) == 0) SC(EXIT, 7, 0, 0);
    if ((b = SC(FORK, 0, 0, 0)) == 0) SC(EXIT, 9, 0, 0);
    got1 = SC4(WAIT4, -1, &status, 0, 0);
    check("wait4(-1): one of the two", got1 == a || got1 == b);
    check("... with its exit code", ((status >> 8) & 0xFF) == (got1 == a ? 7 : 9));
    memset(info, 0xAA, sizeof(info));
    check("waitid P_ALL + WNOWAIT: the other one", SC4(WAITID, 0, 0, info, 4 | 0x1000000) == 0 &&
          *(int *)(info + 16) == (got1 == a ? b : a) && *(int *)(info + 0) == 17);
    got2 = *(int *)(info + 16);
    memset(info, 0, sizeof(info));
    check("waitid P_PID: still there (WNOWAIT kept it)", SC4(WAITID, 1, got2, info, 4) == 0 &&
          *(int *)(info + 16) == got2 && *(int *)(info + 24) == (got2 == a ? 7 : 9));
    check("then no child: ECHILD", SC4(WAIT4, -1, &status, 1, 0) == -ECHILD);
    if ((a = SC(FORK, 0, 0, 0)) == 0) { for (volatile long i = 0; i < 200000000; i++) {}
        SC(EXIT, 0, 0, 0); }
    memset(info, 0xAA, sizeof(info));
    check("WNOHANG while it runs: 0", SC4(WAIT4, -1, &status, 1, 0) == 0 &&
          SC4(WAITID, 0, 0, info, 4 | 1) == 0 && *(int *)(info + 16) == 0);
    check("then wait4 waits for it", SC4(WAIT4, -1, &status, 0, 0) == a);
}

static void test_fionread(void) {
    int p[2], s[2], n = -1;
    SC(PIPE, p, 0, 0);
    SC(WRITE, p[1], "hello", 5);
    check("FIONREAD on a pipe: 5", SC(IOCTL, p[0], 0x541B, &n) == 0 && n == 5);
    SC(CLOSE, p[0], 0, 0);
    SC(CLOSE, p[1], 0, 0);
    check("socketpair", SC4(SOCKETPAIR, 1, 1, 0, s) == 0);
    SC(WRITE, s[0], "abc", 3);
    n = -1;
    check("FIONREAD on a local socket: 3", SC(IOCTL, s[1], 0x541B, &n) == 0 && n == 3);
    n = -1;
    check("SIOCOUTQ: 0", SC(IOCTL, s[0], 0x5411, &n) == 0 && n == 0);
    check("other ioctl on a socket: ENOTTY", SC(IOCTL, s[0], 0x5401, &n) == -25);
    SC(CLOSE, s[0], 0, 0);
    SC(CLOSE, s[1], 0, 0);
}

static void test_proc(void) {
    static char buf[65536];
    long fd = SC4(257, -100, "/proc/self/maps", 0, 0), n = 0, r;
    check("/proc/self/maps opens", fd >= 0);
    while (fd >= 0 && (r = SC(READ, fd, buf + n, sizeof(buf) - 1 - n)) > 0) n += r;
    buf[n] = 0;
    check("... has the stack", strstr(buf, "[stack]") != 0);
    check("... and the program", strstr(buf, "linux_calls_test") != 0);
    SC(CLOSE, fd, 0, 0);
    check("/proc/self/nothing: ENOENT", SC4(257, -100, "/proc/self/nothing", 0, 0) == -2);
}

static void test_shm_dup(void) {
    long fd = SC4(257, -100, "/dev/shm/colibri-test", 2 | 0x40 | 0x80 | 0x80000, 0600), fd2, r;
    char *p, *q;
    check("shm_open: /dev/shm/x is made", fd >= 0);
    check("... once only (O_EXCL)", SC4(257, -100, "/dev/shm/colibri-test", 2 | 0x40 | 0x80, 0600) == -17);
    check("... it can grow", SC(77, fd, 8192, 0) == 0);
    fd2 = SC4(257, -100, "/dev/shm/colibri-test", 2, 0);
    p = (char *)sc6(9, 0, 8192, 3, 1, fd, 0);                /* PROT_READ|WRITE, MAP_SHARED */
    q = (char *)sc6(9, 0, 8192, 3, 1, fd2, 0);
    check("two maps of it", (long)p > 0 && (long)q > 0);
    if ((long)p > 0 && (long)q > 0) { p[5000] = 42; check("... show the same memory", q[5000] == 42); }
    check("unlink takes the name away", SC(87, "/dev/shm/colibri-test", 0, 0) == 0 &&
          SC4(257, -100, "/dev/shm/colibri-test", 2, 0) == -2);
    check("... the memory stays for who has it", (long)q > 0 && q[5000] == 42);
    SC(CLOSE, fd2, 0, 0);
    check("unlink of a normal file still works", (r = SC4(257, -100, "/tmp/colibri-unlink-test", 0x41, 0600)) >= 0 &&
          SC(CLOSE, r, 0, 0) == 0 && SC(87, "/tmp/colibri-unlink-test", 0, 0) == 0 &&
          SC4(257, -100, "/tmp/colibri-unlink-test", 0, 0) == -2);
    check("dup2 copy loses close-at-exec", SC(33, fd, 50, 0) == 50 && SC(72, 50, 1, 0) == 0 && SC(72, fd, 1, 0) == 1);
    SC(CLOSE, 50, 0, 0);
    SC(CLOSE, fd, 0, 0);
    fd = SC4(257, -100, "/proc/self/fd/0", 0, 0);
    check("/proc/self/fd/0 opens file 0 again", fd >= 0);
    SC(CLOSE, fd, 0, 0);
    char buf[4096];
    fd = SC4(257, -100, "/proc/cpuinfo", 0, 0);
    r = fd >= 0 ? SC(READ, fd, buf, sizeof(buf) - 1) : 0;
    buf[r > 0 ? r : 0] = 0;
    check("/proc/cpuinfo has a processor", strstr(buf, "processor") != 0);
    SC(CLOSE, fd, 0, 0);
}

static void test_gs(void) {
    static unsigned long box[2] = {0x1234567890abcdefUL, 77};
    unsigned long got = 0, back = 0, v;
    check("arch_prctl(ARCH_SET_GS)", SC(158, 0x1001, box, 0) == 0);
    check("... ARCH_GET_GS gives it back", SC(158, 0x1004, &got, 0) == 0 && got == (unsigned long)box);
    for (int i = 0; i < 50; i++) SC(24, 0, 0, 0);            /* sched_yield: other programs run between */
    __asm__ volatile("mov %%gs:0, %0" : "=r"(v));
    check("%gs:0 reads it, after the kernel ran others", v == box[0]);
    __asm__ volatile("mov %%gs:8, %0" : "=r"(v));
    check("%gs:8 too", v == 77);
    SC(158, 0x1001, 0, 0);
    check("set back to 0", SC(158, 0x1004, &back, 0) == 0 && back == 0);
}

static void test_pass_fds(void) {
    int sv[2], p[20][2], got[20];
    char data = 'x';
    struct { long base, len; } iov = {(long)&data, 1};
    struct { long name, namelen; void *iov; long iovlen; void *ctl; long ctllen; int flags; } m;
    static char ctl[16 + 4 * 32];
    int ok = 1, n;
    SC4(SOCKETPAIR, 1, 1, 0, sv);
    for (int i = 0; i < 20; i++) { SC(PIPE, p[i], 0, 0); char b = (char)i; SC(WRITE, p[i][1], &b, 1); }
    memset(&m, 0, sizeof(m));
    m.iov = &iov; m.iovlen = 1; m.ctl = ctl; m.ctllen = 16 + 4 * 20;
    *(long *)ctl = 16 + 4 * 20; *(int *)(ctl + 8) = 1; *(int *)(ctl + 12) = 1;
    for (int i = 0; i < 20; i++) *(int *)(ctl + 16 + 4 * i) = p[i][0];
    check("sendmsg with 20 files", SC(46, sv[0], &m, 0) == 1);
    memset(ctl, 0, sizeof(ctl));
    m.ctllen = sizeof(ctl);
    check("recvmsg gets the byte", SC(47, sv[1], &m, 0) == 1);
    n = (int)((*(long *)ctl - 16) / 4);
    check("... and all 20 files", n == 20);
    for (int i = 0; i < n && i < 20; i++) {
        char b = -1;
        got[i] = *(int *)(ctl + 16 + 4 * i);
        if (SC(READ, got[i], &b, 1) != 1 || b != (char)i) ok = 0;
        SC(CLOSE, got[i], 0, 0);
    }
    check("... in the order they were sent", ok && n == 20);
    for (int i = 0; i < 20; i++) { SC(CLOSE, p[i][0], 0, 0); SC(CLOSE, p[i][1], 0, 0); }
    SC(CLOSE, sv[0], 0, 0);
    SC(CLOSE, sv[1], 0, 0);
}

static void test_many_pieces(void) {
    int sv[2];
    static char data[200], back[200];
    static struct { long base, len; } iov[100];
    struct { long name, namelen; void *iov; long iovlen; void *ctl; long ctllen; int flags; } m;
    SC4(SOCKETPAIR, 1, 1, 0, sv);
    for (int i = 0; i < 100; i++) { data[2 * i] = (char)i; data[2 * i + 1] = (char)~i; iov[i].base = (long)(data + 2 * i); iov[i].len = 2; }
    memset(&m, 0, sizeof(m));
    m.iov = iov; m.iovlen = 100;
    check("sendmsg with 100 pieces (Linux allows 1024)", SC(46, sv[0], &m, 0) == 200);
    check("... all 200 bytes arrive in order", SC(READ, sv[1], back, 200) == 200 && !memcmp(back, data, 200));
    SC(CLOSE, sv[0], 0, 0);
    SC(CLOSE, sv[1], 0, 0);
}

static void test_files(void) {
    check("readahead: fine on an open file", SC(READAHEAD, 0, 0, 4096) == 0);
    check("readahead: EBADF without a file", SC(READAHEAD, 999, 0, 4096) == -9);
    check("symlink on FAT: EPERM", SC(SYMLINK, "/tmp/a", "/tmp/b", 0) == -EPERM);
}

int main(void) {
    test_eventfd();
    test_wait();
    test_fionread();
    test_files();
    test_proc();
    test_shm_dup();
    test_gs();
    test_pass_fds();
    test_many_pieces();
    printf(fails ? "%d FAILED\n" : "all fine\n", fails);
    return fails != 0;
}
