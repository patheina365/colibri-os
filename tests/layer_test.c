/* Test of the system layer (docs/SYSTEM-LAYER.md) with raw Linux calls:
   memory promises, rights, threads, thread-local storage, waiting on an
   address, signals. Not part of the system: tests/build_tests.py builds it,
   run it in the Terminal of a test stick. Prints one line per check. */
#include <stdio.h>
#include <string.h>

typedef unsigned long u64;
typedef unsigned int u32;

static long sc6(long nr, long a, long b, long c, long d, long e, long f) {
    long r;
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    register long r9 __asm__("r9") = f;
    __asm__ volatile("syscall" : "=a"(r) : "a"(nr), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
    return r;
}
#define SC(n, a, b, c) sc6(n, (long)(a), (long)(b), (long)(c), 0, 0, 0)

static int fails;
static void check(const char *what, int ok) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) fails++;
}

/* --- threads: clone in assembly (the child starts on its own stack) --- */
long thread_spawn(void (*fn)(void *), void *arg, void *stack_top, u32 *ctid, void *tls);
__asm__(
    ".globl thread_spawn\n"
    "thread_spawn:\n"
    "    sub $16, %rdx\n"
    "    mov %rdi, (%rdx)\n"
    "    mov %rsi, 8(%rdx)\n"
    "    mov %rcx, %r10\n"                  /* child tid: cleared + woken at its end */
    "    mov %rdx, %rsi\n"
    "    mov %rcx, %rdx\n"                  /* parent tid: written at once */
    "    mov $0x3D0F00, %edi\n"             /* VM FS FILES SIGHAND THREAD SYSVSEM SETTLS PARENT_SETTID CHILD_CLEARTID */
    "    mov $56, %eax\n"
    "    syscall\n"
    "    test %rax, %rax\n"
    "    jnz 1f\n"
    "    pop %rax\n"
    "    pop %rdi\n"
    "    call *%rax\n"
    "    mov $60, %eax\n"
    "    xor %edi, %edi\n"
    "    syscall\n"
    "1:  ret\n");

static volatile u32 counter, go;
static u64 tls_blocks[32][4];

static void futex_wait(volatile u32 *a, u32 v) { sc6(202, (long)a, 128, v, 0, 0, 0); }
static void futex_wake(volatile u32 *a, int n) { sc6(202, (long)a, 129, n, 0, 0, 0); }

static void worker(void *arg) {
    u64 me;
    __asm__ volatile("mov %%fs:0, %0" : "=r"(me));           /* its own TLS block says who it is */
    while (!go) futex_wait(&go, 0);
    __atomic_fetch_add(&counter, (u32)(me == (u64)arg), __ATOMIC_SEQ_CST);
    futex_wake(&counter, 1);
}

/* --- signals --- */
void restorer(void);
__asm__(".globl restorer\nrestorer:\n    mov $15, %eax\n    syscall\n");

typedef struct { u64 handler, flags, restorer, mask; } SigAction;
static volatile int got_segv, got_fpe, got_usr1;
static volatile u64 segv_addr;
static char *guard;

static void on_segv(int sig, void *info, void *uc) {
    got_segv++;
    segv_addr = *(u64 *)((char *)info + 16);
    SC(10, guard, 4096, 3);                                  /* mprotect: allow it, then the access is repeated */
    (void)sig; (void)uc;
}
static void on_fpe(int sig, void *info, void *uc) {
    got_fpe++;
    ((u64 *)((char *)uc + 40))[16] += 2;                     /* uc_mcontext.gregs[REG_RIP]: skip "idiv %ecx" */
    (void)sig; (void)info;
}
static void on_usr1(int sig, void *info, void *uc) { got_usr1 = sig; (void)info; (void)uc; }

static void set_handler(int sig, void (*h)(int, void *, void *)) {
    SigAction a = {(u64)h, 0x04000004, (u64)restorer, 0};   /* SA_SIGINFO | SA_RESTORER */
    sc6(13, sig, (long)&a, 0, 8, 0, 0);
}

int main(void) {
    /* 1. memory: promise a lot, pay for little */
    {
        long big = sc6(9, 0, 8ul << 30, 0, 0x4022, -1, 0);   /* 8 GB, PROT_NONE, NORESERVE */
        check("reserve 8 GB without taking it", big > 0 && big < 0x800000000000l);
        check("open up 1 MB of it", SC(10, big, 1 << 20, 3) == 0);
        if (big > 0) { ((volatile char *)big)[12345] = 7; check("write into it", ((volatile char *)big)[12345] == 7); }
        check("give it back", SC(11, big, 8ul << 30, 0) == 0);
        long fixed = sc6(9, 0x450000000000l, 4096, 3, 0x32, -1, 0);   /* MAP_FIXED */
        check("place exactly at an address", fixed == 0x450000000000l);
        long code = sc6(9, 0, 4096, 7, 0x22, -1, 0);         /* read + write + run (a JIT) */
        if (code > 0) {
            unsigned char ret42[] = {0xB8, 42, 0, 0, 0, 0xC3};   /* mov eax, 42; ret */
            memcpy((void *)code, ret42, sizeof(ret42));
            check("run code it wrote itself (JIT)", ((int (*)(void))code)() == 42);
        } else check("memory that may run", 0);
    }
    /* 2. thread-local storage */
    {
        static u64 block[4] = {0x1234};
        u64 v = 0;
        check("arch_prctl SET_FS", SC(158, 0x1002, block, 0) == 0);
        __asm__ volatile("mov %%fs:0, %0" : "=r"(v));
        check("read own TLS", v == 0x1234);
    }
    /* 3. threads + waiting on an address */
    {
        enum { N = 20 };
        static u32 tids[N];
        int started = 0;
        for (int i = 0; i < N; i++) {
            char *stack = (char *)sc6(9, 0, 65536, 3, 0x22, -1, 0);
            tls_blocks[i][0] = (u64)&tls_blocks[i];
            if ((long)stack > 0 && thread_spawn(worker, &tls_blocks[i], stack + 65536, &tids[i], &tls_blocks[i]) > 0) started++;
        }
        check("start 20 threads", started == N);
        go = 1;
        futex_wake(&go, 1000);
        for (int k = 0; k < 2000 && counter < N; k++) { u32 c = counter; if (c < N) sc6(202, (long)&counter, 128, c, (long)&(u64[2]){0, 5000000}, 0, 0); }
        check("all 20 ran, each with its own TLS", counter == N);
        for (int i = 0; i < N; i++) while (tids[i]) futex_wait(&tids[i], tids[i]);   /* join: the kernel clears tid */
        check("join all 20 (tid cleared at the end)", 1);
        check("main thread: gettid == getpid", SC(186, 0, 0, 0) == SC(39, 0, 0, 0));
    }
    /* 4. signals */
    {
        guard = (char *)sc6(9, 0, 4096, 0, 0x22, -1, 0);     /* a guard page: no rights */
        set_handler(11, on_segv);
        guard[100] = 5;                                      /* faults; the handler opens it; repeated */
        check("SIGSEGV handler repairs a guard page", got_segv == 1 && guard[100] == 5);
        check("si_addr is the address touched", segv_addr == (u64)guard + 100);
        set_handler(8, on_fpe);
        { int a = 7, b = 0; __asm__ volatile("xor %%edx, %%edx; idivl %%ecx" : "+a"(a) : "c"(b) : "rdx", "cc"); }
        check("SIGFPE handler skips a division by zero", got_fpe == 1);
        set_handler(10, on_usr1);
        SC(234, SC(39, 0, 0, 0), SC(186, 0, 0, 0), 10);       /* tgkill myself SIGUSR1 */
        SC(24, 0, 0, 0);                                     /* sched_yield: delivered on the way back */
        check("tgkill SIGUSR1 to itself", got_usr1 == 10);
    }
    printf("%s: %d failed\n", fails ? "SOME FAILED" : "ALL OK", fails);
    return fails != 0;
}
