/* A real glibc program (Debian's libc6, unchanged) for Colibri's Linux layer:
   the dynamic loader ld-linux, stdio, threads with a mutex, thread-local
   storage, malloc, files, dlopen + dlsym (graphics drivers load their parts
   like this), the number of cores.

   There are no glibc headers here (that would be another download), so the
   few functions are declared by hand and _start is written out, as glibc's
   Scrt1.o does it. Build (<glibc> = extern.nosync/linux-dl/glibc/root/usr/lib/x86_64-linux-gnu):
     clang -target x86_64-linux-gnu -O2 -fPIC -ffreestanding -fno-stack-protector -c glibc_hello.c
     ld.lld -pie --dynamic-linker=/lib64/ld-linux-x86-64.so.2 glibc_hello.o \
            <glibc>/libc.so.6 -o glibc_hello
   Run: glibc_hello (every line at once) or glibc_hello buffered (one big write at the end).                       */

typedef unsigned long size_t;
typedef unsigned long pthread_t;
typedef struct { char opaque[40]; } pthread_mutex_t;    /* x86-64 glibc: 40 bytes */
typedef struct FILE FILE;

int printf(const char *, ...);
int snprintf(char *, size_t, const char *, ...);
void *malloc(size_t);
void free(void *);
void *memset(void *, int, size_t);
int strcmp(const char *, const char *);
char *getenv(const char *);
FILE *fopen(const char *, const char *);
size_t fwrite(const void *, size_t, size_t, FILE *);
size_t fread(void *, size_t, size_t, FILE *);
int fclose(FILE *);
int setvbuf(FILE *, char *, int, size_t);
extern FILE *stdout;
int pthread_create(pthread_t *, const void *, void *(*)(void *), void *);
int pthread_join(pthread_t, void **);
int pthread_mutex_init(pthread_mutex_t *, const void *);
int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
void *dlopen(const char *, int);
void *dlsym(void *, const char *);
char *dlerror(void);
long sysconf(int);
const char *gnu_get_libc_version(void);
long readlink(const char *, char *, size_t);
int __libc_start_main(int (*)(int, char **, char **), int, char **, void (*)(void), void (*)(void), void (*)(void), void *);

#define RTLD_NOW 2
#define SC_NPROCESSORS_ONLN 84

long write(int, const void *, size_t);
#define rawwrite write
static int fails;
static void check(const char *what, int ok) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) fails++;
}

static __thread int my_number;                 /* each thread its own */
static pthread_mutex_t lock;
static int sum, tls_ok;

static void *worker(void *arg) {
    int n = (int)(long)arg;
    my_number = n;
    for (volatile int i = 0; i < 20000; i++) ;
    pthread_mutex_lock(&lock);
    sum += n;
    if (my_number == n) tls_ok++;
    pthread_mutex_unlock(&lock);
    return 0;
}

int main(int argc, char **argv, char **envp) {
    pthread_t t[16];
    char buf[128], back[64];
    FILE *f;
    void *m;
    double (*cosine)(double);
    char *big;
    long cores, n;
    (void)envp;
    if (argc < 2) setvbuf(stdout, 0, 2, 0);    /* no buffer: every line shows at once ("buffered": test the big write at the end) */

    printf("glibc %s on Colibri, program %s\n", gnu_get_libc_version(), argv[0]);
    n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) buf[n] = 0;
    check("readlink /proc/self/exe", n > 0);
    check("environment (PATH)", getenv("PATH") != 0);

    pthread_mutex_init(&lock, 0);
    for (int i = 0; i < 16; i++) if (pthread_create(&t[i], 0, worker, (void *)(long)i)) t[i] = 0;
    for (int i = 0; i < 16; i++) if (t[i]) pthread_join(t[i], 0);
    check("16 threads, mutex: sum 120", sum == 120);
    check("each thread its own __thread", tls_ok == 16);

    big = malloc(50 << 20);
    if (big) memset(big, 7, 50 << 20);
    check("malloc 50 MB", big && big[(50 << 20) - 1] == 7);
    free(big);

    f = fopen("/documents/glibc-test.txt", "w");
    if (f) { fwrite("Colibri", 1, 8, f); fclose(f); }
    f = fopen("/documents/glibc-test.txt", "r");
    memset(back, 0, sizeof(back));
    if (f) { fread(back, 1, 8, f); fclose(f); }
    check("write and read a file", !strcmp(back, "Colibri"));

    m = dlopen("libm.so.6", RTLD_NOW);
    if (!m) printf("      dlopen: %s\n", dlerror());
    cosine = m ? (double (*)(double))dlsym(m, "cos") : 0;
    check("dlopen libm.so.6 + dlsym cos", cosine != 0);
    check("cos(0) = 1", cosine && cosine(0.0) == 1.0);

    cores = sysconf(SC_NPROCESSORS_ONLN);
    snprintf(buf, sizeof(buf), "cores online: %ld", cores);
    check(buf, cores >= 1);

    if (fails) printf("FAILED: %d\n", fails);
    else printf("ALL OK: 0 failed\n");
    return fails != 0;
}

/* What Scrt1.o does: hand argc, argv and main to glibc */
__asm__(".globl _start\n"
        "_start:\n"
        "    xor %ebp, %ebp\n"
        "    mov %rdx, %r9\n"                  /* rtld_fini from the loader */
        "    pop %rsi\n"                       /* argc */
        "    mov %rsp, %rdx\n"                 /* argv */
        "    and $-16, %rsp\n"
        "    push %rax\n"
        "    push %rsp\n"                      /* stack_end */
        "    xor %r8d, %r8d\n"
        "    xor %ecx, %ecx\n"
        "    lea main(%rip), %rdi\n"
        "    call *__libc_start_main@GOTPCREL(%rip)\n"
        "    hlt\n");
