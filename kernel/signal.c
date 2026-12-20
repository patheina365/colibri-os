/* Colibri OS -- errors and messages handed to a program (the core, see
   docs/SYSTEM-LAYER.md).

   Normally a program that touches memory it may not touch is ended. Some
   programs want to handle that themselves: Java does it on purpose all the
   time (a "guard page" at the end of a stack, a page it locks to stop all
   threads, a null pointer check done by the processor). Such a program
   names a handler. Colibri then saves the thread's registers on its stack,
   runs the handler, and the handler comes back through rt_sigreturn.

   Signals between programs and threads (kill, tgkill) use the same way.
   The layout of what is saved is Linux's (struct rt_sigframe); a Windows
   translator later would use the same delivery with its own layout. */
#include "kernel.h"

#define NSIG_ 65
#define SIG_DFL_ 0
#define SIG_IGN_ 1
#define SA_SIGINFO_   0x00000004ull
#define SA_ONSTACK_   0x08000000ull
#define SA_RESTORER_  0x04000000ull
#define SA_NODEFER_   0x40000000ull
#define SA_RESETHAND_ 0x80000000ull

typedef struct { u64 handler, flags, restorer, mask; } SigAction;

/* Per program: what each signal does (kept here, not in Process, so the
   program table stays as it was) */
static SigAction sig_actions[MAX_PROCS][NSIG_];

static SigAction *sig_table(Process *p) { return sig_actions[p - procs]; }

/* A new program starts with every signal at its default */
static void signal_reset(Process *p) { memset(sig_table(p), 0, sizeof(SigAction) * NSIG_); }

/* After execve: the new program has none of the old handlers (ignored stays ignored) */
static void signal_exec_reset(Process *p) {
    for (int i = 1; i < NSIG_; i++)
        if (sig_table(p)[i].handler != SIG_IGN_) memset(&sig_table(p)[i], 0, sizeof(SigAction));
}

static int signal_ignored(Process *p, int sig) { return sig_table(p)[sig].handler == SIG_IGN_; }
static u64 sig_bit(int sig) { return 1ull << (sig - 1); }

/* What happens without a handler: 1 = nothing, 0 = the program ends */
static int sig_default_ignored(int sig) { return sig == 17 || sig == 23 || sig == 28 || sig == 18; }   /* CHLD URG WINCH CONT */

/* Writing to / reading from the program's stack: only where it may */
static int sig_user_write(u64 dst, const void *src, u64 n) {
    Vm *v = current->vm;
    u64 a;
    if (dst < U_PROGRAM || dst + n > U_END || dst + n < dst) return 0;
    for (a = dst & ~0xFFFull; a < dst + n; a += PAGE_SIZE) {
        VmRegion *r = vm_find(v, a);
        if (!r || !(r->prot & VM_W)) return 0;
    }
    return vm_fill(v, dst, (const u8 *)src, n);
}

static int sig_user_read(u64 src, void *dst, u64 n) {
    Vm *v = current->vm;
    if (src < U_PROGRAM || src + n > U_END || src + n < src || !vm_covered(v, src, n)) return 0;
    if (!vm_commit(v, src, n)) return 0;
    return copy_from_user(v->pml4, src, (u8 *)dst, n);
}

/* Linux struct sigcontext (part of ucontext): the registers in this order */
typedef struct {
    u64 r8, r9, r10, r11, r12, r13, r14, r15, rdi, rsi, rbp, rbx, rdx, rax, rcx, rsp, rip, eflags;
    u16 cs, gs, fs, ss;
    u64 err, trapno, oldmask, cr2, fpstate, reserved[8];
} SigContext;

typedef struct {
    u64 uc_flags, uc_link;
    u64 ss_sp; u32 ss_flags, pad; u64 ss_size;
    SigContext mc;
    u64 sigmask;
} UContext;

typedef struct {
    u64 pretcode;               /* where the handler "returns" to: the program's restorer (calls rt_sigreturn) */
    UContext uc;
    u8 info[128];               /* siginfo */
} SigFrame;

/* Start the handler of sig on the running thread. f = its saved registers
   (from ring 3). code / addr: what siginfo says. 1 = started, 0 = could not
   (no handler: the caller decides what happens) */
static int signal_start(Frame *f, int sig, int code, u64 addr, int from_pid) {
    SigAction *a = &sig_table(current)[sig];
    SigFrame fr;
    u8 fx[512] __attribute__((aligned(16)));
    u64 sp, fpstate, base;
    int on_alt;
    if (a->handler == SIG_DFL_ || a->handler == SIG_IGN_ || !(a->flags & SA_RESTORER_)) return 0;
    on_alt = cur->alt_size && f->rsp > cur->alt_sp && f->rsp <= cur->alt_sp + cur->alt_size;
    if ((a->flags & SA_ONSTACK_) && cur->alt_size && !on_alt) sp = cur->alt_sp + cur->alt_size;
    else sp = f->rsp - 128;                                 /* keep the "red zone" below the stack pointer */
    fpstate = (sp - 512) & ~63ull;
    base = ((fpstate - sizeof(SigFrame)) & ~15ull) - 8;     /* like after a call: (rsp + 8) % 16 == 0 */

    memset(&fr, 0, sizeof(fr));
    fr.pretcode = a->restorer;
    fr.uc.ss_sp = cur->alt_sp;
    fr.uc.ss_size = cur->alt_size;
    fr.uc.ss_flags = !cur->alt_size ? 2 : on_alt ? 1 : 0;  /* SS_DISABLE / SS_ONSTACK */
    fr.uc.mc.r8 = f->r8; fr.uc.mc.r9 = f->r9; fr.uc.mc.r10 = f->r10; fr.uc.mc.r11 = f->r11;
    fr.uc.mc.r12 = f->r12; fr.uc.mc.r13 = f->r13; fr.uc.mc.r14 = f->r14; fr.uc.mc.r15 = f->r15;
    fr.uc.mc.rdi = f->rdi; fr.uc.mc.rsi = f->rsi; fr.uc.mc.rbp = f->rbp; fr.uc.mc.rbx = f->rbx;
    fr.uc.mc.rdx = f->rdx; fr.uc.mc.rax = f->rax; fr.uc.mc.rcx = f->rcx; fr.uc.mc.rsp = f->rsp;
    fr.uc.mc.rip = f->rip; fr.uc.mc.eflags = f->rflags;
    fr.uc.mc.cs = 0x23; fr.uc.mc.ss = 0x1B;
    fr.uc.mc.err = f->vector < 32 ? f->error : 0;
    fr.uc.mc.trapno = f->vector < 32 ? f->vector : 0;
    fr.uc.mc.oldmask = cur->sig_mask;
    fr.uc.mc.cr2 = addr;
    fr.uc.mc.fpstate = fpstate;
    fr.uc.sigmask = cur->sig_mask;
    *(int *)(fr.info + 0) = sig;
    *(int *)(fr.info + 8) = code;
    if (sig == 11 || sig == 7 || sig == 8 || sig == 4 || sig == 5) *(u64 *)(fr.info + 16) = addr;   /* si_addr */
    else *(int *)(fr.info + 16) = from_pid;                                                     /* si_pid */

    __asm__ volatile("fxsave %0" : "=m"(fx));              /* the thread's floating point state (live) */
    if (!sig_user_write(fpstate, fx, 512) || !sig_user_write(base, &fr, sizeof(fr))) return 0;

    f->rip = a->handler;
    f->rsp = base;
    f->rdi = sig;
    f->rsi = base + __builtin_offsetof(SigFrame, info);
    f->rdx = base + __builtin_offsetof(SigFrame, uc);
    f->rax = 0;
    f->rflags &= ~(0x400ull | 0x100ull);                    /* direction and trap flag off, like Linux */
    cur->sig_mask |= a->mask | ((a->flags & SA_NODEFER_) ? 0 : sig_bit(sig));
    cur->sig_mask &= ~(sig_bit(9) | sig_bit(19));          /* KILL and STOP can never be blocked */
    if (a->flags & SA_RESETHAND_) a->handler = SIG_DFL_;
    return 1;
}

/* A processor exception in a program (ring 3). 1 = its handler runs now */
static int signal_fault_go(Frame *f, u64 addr);

/* Which file an address of the program lies in (for a crash message): "libxul.so+0x1234". The node whose
   pages a file mapping shows is looked for in the whole tree -- slow, but only when a program crashes. */
static Node *where_node(Node *n, FileMem *fm, int depth) {
    for (; n; n = n->next) {
        Node *k;
        if (!n->is_dir && n->fm == fm) return n;
        if (n->is_dir && depth < 24 && (k = where_node(n->child, fm, depth + 1))) return k;
    }
    return 0;
}

static void signal_where(u64 addr, char *out, int max) {
    VmRegion *r = vm_find(current->vm, addr);
    Node *root = node_find("/"), *n = 0;
    const char *name = "?";
    u64 off = 0;
    if (r && r->kind == VMK_FILE && r->fm && root) n = where_node(root->child, r->fm, 0);
    if (n) { name = n->name; off = r->off + (addr - r->start); }
    else if (r && r->kind == VMK_PROGRAM && addr >= LD_LOADER) { name = "ld-linux"; off = addr - LD_LOADER; }
    else if (r && r->kind == VMK_PROGRAM) {
        name = current->path;
        for (const char *c = current->path; *c; c++) if (*c == '/' && c[1]) name = c + 1;
        off = addr - LD_PROGRAM;
    } else if (r) name = r->kind == VMK_STACK ? "(stack)" : r->kind == VMK_HEAP ? "(heap)" : r->kind == VMK_DEVICE ? "(device or shared memory)" :
                         r->kind == VMK_FILE ? "(a file no longer there)" : "(memory)";
    if (r && !n && r->kind != VMK_PROGRAM) {               /* where in the region, and what it may */
        format(out, max, "%s+0x%lx of %lx..%lx %c%c%c", name, addr - r->start, r->start, r->end,
               r->prot & VM_R ? 'r' : '-', r->prot & VM_W ? 'w' : '-', r->prot & VM_X ? 'x' : '-');
        return;
    }
    format(out, max, "%s+0x%lx", name, off);
}

/* A crash the program does not catch: where it happened, for the log */
static void signal_crash_log(Frame *f, u64 addr) {
    char at[96], what[96];
    if (!current->linux) return;
    signal_where(f->rip, at, sizeof(at));
    signal_where(addr, what, sizeof(what));
    klog("Program %s (%d) crashed in %s, touching %p (%s)", current->name, current->pid, at, addr,
         vm_find(current->vm, addr) ? what : "nothing there");
}

static int signal_fault(Frame *f, u64 addr) {
    int r = signal_fault_go(f, addr);
    if (!r) signal_crash_log(f, addr);
    return r;
}

static int signal_fault_go(Frame *f, u64 addr) {
    int sig, code;
    switch (f->vector) {
    case 14: sig = 11; code = vm_find(current->vm, addr) ? 2 : 1; break;   /* SIGSEGV: ACCERR / MAPERR */
    case 13: sig = 11; code = 0x80; addr = 0; break;                       /* SIGSEGV, SI_KERNEL */
    case 0:  sig = 8;  code = 1; addr = f->rip; break;                     /* SIGFPE, FPE_INTDIV */
    case 16: case 19: sig = 8; code = 0; addr = f->rip; break;             /* SIGFPE */
    case 6:  sig = 4;  code = 2; addr = f->rip; break;                     /* SIGILL, ILL_ILLOPN */
    case 3: case 1: sig = 5; code = 1; addr = f->rip; break;               /* SIGTRAP */
    case 17: sig = 7;  code = 1; break;                                     /* SIGBUS, BUS_ADRALN */
    default: return 0;
    }
    if (cur->sig_mask & sig_bit(sig)) return 0;             /* blocked: like Linux, the program ends */
    return signal_start(f, sig, code, addr, 0);
}

/* Before a thread goes back to its program: start a waiting signal.
   f = its saved state. Returns the state to continue with. */
static Frame *signal_deliver(Frame *f) {
    u64 ready = cur->sig_pending & ~cur->sig_mask;
    int sig;
    if (!ready || (f->cs & 3) != 3) return f;
    sig = __builtin_ctzll(ready) + 1;
    cur->sig_pending &= ~sig_bit(sig);
    if (sig_table(current)[sig].handler == SIG_IGN_) return f;
    if (signal_start(f, sig, 0, 0, 0)) return f;
    if (sig_default_ignored(sig) && sig != 9) return f;
    klog("Program %s ended by signal %d", current->name, sig);
    current->exit_code = 128 + sig;
    current->exited = 1;
    process_kill(current->pid, 0);
    return schedule(f);
}

/* Send sig to one thread (tid) or, tid = 0, to the program pid.
   -> 0 or < 0 */
static int signal_send(int pid, int tid, int sig) {
    Process *p = proc_find(pid);
    Thread *t = 0;
    if (sig < 0 || sig >= NSIG_) return -C_EINVAL;
    if (!p || p->state != PS_READY || p->kernel) return -3;           /* ESRCH */
    if (!sig) return 0;                                                /* "does it exist?" */
    if (sig == 9) { process_kill(p->pid, 0); return 0; }               /* SIGKILL: no handler */
    for (int i = 0; i < thread_top; i++) {
        Thread *x = &threads[i];
        if (x->proc != p || x->state == TS_FREE || x->state == TS_DEAD) continue;
        if (tid ? x->tid == tid : !(x->sig_mask & sig_bit(sig))) { t = x; break; }
        if (!tid && !t) t = x;
    }
    if (!t) return -3;
    if (sig_table(p)[sig].handler == SIG_IGN_ || (sig_table(p)[sig].handler == SIG_DFL_ && sig_default_ignored(sig))) return 0;
    t->sig_pending |= sig_bit(sig);
    return 0;
}

/* --- Linux calls ------------------------------------------------------------ */

/* rt_sigaction(sig, new, old, size) */
static i64 sys_sigaction(int sig, u64 act, u64 oact) {
    SigAction *a;
    if (sig < 1 || sig >= NSIG_) return -C_EINVAL;
    a = &sig_table(current)[sig];
    if (oact) { if (!user_ok(oact, sizeof(SigAction))) return -C_EFAULT; *(SigAction *)oact = *a; }
    if (act) {
        if (!user_ok(act, sizeof(SigAction))) return -C_EFAULT;
        if (sig == 9 || sig == 19) return -C_EINVAL;
        *a = *(SigAction *)act;
        a->mask &= ~(sig_bit(9) | sig_bit(19));
    }
    return 0;
}

/* rt_sigprocmask(how, set, oldset, size) */
static i64 sys_sigprocmask(int how, u64 set, u64 oset) {
    u64 m;
    if (oset) { if (!user_ok(oset, 8)) return -C_EFAULT; *(u64 *)oset = cur->sig_mask; }
    if (!set) return 0;
    if (!user_ok(set, 8)) return -C_EFAULT;
    m = *(u64 *)set;
    if (how == 0) cur->sig_mask |= m;                       /* SIG_BLOCK */
    else if (how == 1) cur->sig_mask &= ~m;                 /* SIG_UNBLOCK */
    else if (how == 2) cur->sig_mask = m;                   /* SIG_SETMASK */
    else return -C_EINVAL;
    cur->sig_mask &= ~(sig_bit(9) | sig_bit(19));
    return 0;
}

/* sigaltstack(new, old): stack_t = { sp, flags, size } */
static i64 sys_sigaltstack(u64 ss, u64 oss) {
    if (oss) {
        if (!user_ok(oss, 24)) return -C_EFAULT;
        *(u64 *)oss = cur->alt_sp;
        *(u32 *)(oss + 8) = cur->alt_size ? 0 : 2;
        *(u32 *)(oss + 12) = 0;
        *(u64 *)(oss + 16) = cur->alt_size;
    }
    if (ss) {
        u32 flags;
        if (!user_ok(ss, 24)) return -C_EFAULT;
        flags = *(u32 *)(ss + 8);
        if (flags & 2) { cur->alt_sp = cur->alt_size = 0; return 0; }   /* SS_DISABLE */
        if (*(u64 *)(ss + 16) < 2048) return -C_ENOMEM;
        cur->alt_sp = *(u64 *)ss;
        cur->alt_size = *(u64 *)(ss + 16);
    }
    return 0;
}

/* rt_sigreturn: the handler is done -- back to the saved registers */
static Frame *sys_sigreturn(Frame *f) {
    UContext uc;
    u8 fx[512] __attribute__((aligned(16)));
    u64 base = f->rsp - 8;                                  /* the handler's "ret" took pretcode */
    if (!sig_user_read(base + 8, &uc, sizeof(uc))) {
        process_kill(current->pid, "its signal handler broke its stack");
        return schedule(f);
    }
    f->r8 = uc.mc.r8; f->r9 = uc.mc.r9; f->r10 = uc.mc.r10; f->r11 = uc.mc.r11;
    f->r12 = uc.mc.r12; f->r13 = uc.mc.r13; f->r14 = uc.mc.r14; f->r15 = uc.mc.r15;
    f->rdi = uc.mc.rdi; f->rsi = uc.mc.rsi; f->rbp = uc.mc.rbp; f->rbx = uc.mc.rbx;
    f->rdx = uc.mc.rdx; f->rax = uc.mc.rax; f->rcx = uc.mc.rcx; f->rsp = uc.mc.rsp;
    f->rip = uc.mc.rip;
    f->rflags = (uc.mc.eflags & 0xCD5) | 0x202;             /* only the arithmetic flags, DF, TF; interrupts on */
    f->cs = 0x23; f->ss = 0x1B;
    cur->sig_mask = uc.sigmask & ~(sig_bit(9) | sig_bit(19));
    if (uc.mc.fpstate && sig_user_read(uc.mc.fpstate, fx, 512)) {
        *(u32 *)(fx + 24) &= 0xFFFF;                        /* MXCSR: reserved bits must be 0, or fxrstor faults */
        *(u32 *)(fx + 28) = 0;
        __asm__ volatile("fxrstor %0" ::"m"(fx));
    }
    if (cur->sig_pending & ~cur->sig_mask) return signal_deliver(f);
    return f;
}
