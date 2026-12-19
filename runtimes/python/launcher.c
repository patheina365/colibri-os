/* python3 for Colibri: the program "python3" in the runtime. The glibc build of python-build-standalone has its
   python3 at fixed low addresses (where Colibri's kernel lives), but it also has Python as a library that can be
   placed anywhere (lib/libpython3.13.so.1.0). This small program can be placed anywhere too and only hands over
   to that library. Built by tools/prepare_python.py with clang + ld.lld against the runtime's own libpython and
   Linux Base's glibc; no C library start files needed (_start below does their job). */
int Py_BytesMain(int argc, char **argv);
int __libc_start_main(int (*main)(int, char **, char **), int argc, char **argv, void (*init)(void),
                      void (*fini)(void), void (*rtld_fini)(void), void *stack_end);

__attribute__((used)) static int python_main(int argc, char **argv, char **envp) { (void)envp; return Py_BytesMain(argc, argv); }

/* The first instruction: the stack holds argc, then argv; rdx: what the loader wants run at exit */
__attribute__((naked, noreturn)) void _start(void) {
    __asm__ volatile(
        "xor %%ebp, %%ebp\n"
        "mov %%rdx, %%r9\n"              /* rtld_fini */
        "mov (%%rsp), %%esi\n"           /* argc */
        "lea 8(%%rsp), %%rdx\n"          /* argv */
        "and $-16, %%rsp\n"
        "push %%rax\n"                   /* (keeps the stack 16-aligned) */
        "push %%rsp\n"                   /* stack_end (the 7th argument) */
        "xor %%ecx, %%ecx\n"             /* init */
        "xor %%r8d, %%r8d\n"             /* fini */
        "lea python_main(%%rip), %%rdi\n"
        "call *__libc_start_main@GOTPCREL(%%rip)\n"
        "hlt\n" ::: "memory");
}
