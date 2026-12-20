/* firefox for Colibri: the program "firefox" in the runtime (bin/firefox, so the Terminal finds it).
   Mozilla's own small "firefox" starter sits at fixed low addresses (where Colibri's kernel lives); the real
   Firefox, firefox-bin, can be placed anywhere. This one can too, and only hands over to firefox-bin with the
   same arguments and environment (execve). No C library: _start does it with one system call.
   Built by tools/prepare_firefox.py with clang + ld.lld. */
#define FIREFOX "/system/runtimes/firefox/firefox/firefox-bin"

/* Firefox's crash reporter has nowhere to send to on Colibri: off, so a crash is written to the kernel log
   (with the place) instead of a minidump nobody reads */
static char *env[96];
static const char no_reporter[] = "MOZ_CRASHREPORTER_DISABLE=1";

__attribute__((used)) static void go(long *sp) {
    long argc = sp[0], r, n = 0;
    char **argv = (char **)(sp + 1), **envp = argv + argc + 1;
    static const char path[] = FIREFOX;
    argv[0] = (char *)path;
    while (envp[n] && n < 94) { env[n] = envp[n]; n++; }
    env[n++] = (char *)no_reporter;
    env[n] = 0;
    envp = env;
    __asm__ volatile("syscall" : "=a"(r) : "a"(59), "D"(path), "S"(argv), "d"(envp) : "rcx", "r11", "memory");   /* execve */
    __asm__ volatile("syscall" :: "a"(60), "D"(127) : "rcx", "r11", "memory");                                    /* exit(127) */
    for (;;) {}
}

/* The first instruction: the stack holds argc, argv ..., 0, envp ..., 0 */
__attribute__((naked, noreturn)) void _start(void) {
    __asm__ volatile("mov %%rsp, %%rdi\n"
                     "and $-16, %%rsp\n"
                     "call go\n"
                     "hlt\n" ::: "memory");
}
