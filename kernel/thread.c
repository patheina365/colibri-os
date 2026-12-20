/* Colibri OS -- threads and waiting on an address (the core, see docs/SYSTEM-LAYER.md).

   A thread is one worker of a program. All threads of a program share its
   memory, files and windows; each has its own registers, stack, kernel
   stack and thread-local storage (the FS base).

   Waiting on an address: a thread sleeps "as long as this number in memory
   still says X"; another thread changes the number and wakes it. Locks,
   condition variables and "wait for that thread to end" are all built on
   this one thing. Linux calls it futex, Windows WaitOnAddress. */
#include "kernel.h"

/* A new thread in the running program. It starts with the same registers
   as the caller (frame f), but rax = 0, its own stack and its own TLS base.
   -> its thread id, or < 0 */
static i64 thread_create(Frame *f, u64 stack, u64 tls, int set_tls) {
    Thread *t;
    Frame *cf;
    u64 fl = (u64)irq_save();
    t = thread_new(current, next_pid++);
    irq_restore(fl);
    if (!t) return -C_EAGAIN;
    cf = (Frame *)(t->kstack + KSTACK_SIZE - sizeof(Frame));
    *cf = *f;
    cf->rax = 0;
    if (stack) cf->rsp = stack;
    t->krsp = (u64)cf;
    __asm__ volatile("fxsave %0" : "=m"(t->fpu));          /* the caller's floating point state */
    t->fs_base = set_tls ? tls : cur->fs_base;
    t->gs_base = cur->gs_base;
    t->sig_mask = cur->sig_mask;
    t->state = TS_READY;
    return t->tid;
}

/* Wake up to n threads of program p that wait on addr. -> how many */
static int wake_address(Process *p, u64 addr, int n) {
    int woken = 0;
    for (int i = 0; i < thread_top && woken < n; i++) {
        Thread *t = &threads[i];
        if (t->proc != p || t->state != TS_WAITING || t->wait_addr != addr) continue;
        t->wait_addr = 0;
        t->wake = 0;
        ((Frame *)t->krsp)->rax = 0;                     /* its wait ends with "woken" */
        t->state = TS_READY;
        woken++;
    }
    return woken;
}

/* Move up to n waiters from addr to addr2 (Linux FUTEX_REQUEUE) -> how many */
static int move_waiters(Process *p, u64 addr, u64 addr2, int n) {
    int moved = 0;
    for (int i = 0; i < thread_top && moved < n; i++) {
        Thread *t = &threads[i];
        if (t->proc != p || t->state != TS_WAITING || t->wait_addr != addr) continue;
        t->wait_addr = addr2;
        moved++;
    }
    return moved;
}

/* Sleep while the 32-bit number at addr is still "expected".
   timeout_ms: -1 = no limit. Returns through schedule; the caller's
   result is 0 (woken), -C_EAGAIN (number had changed), -C_ETIMEDOUT */
static Frame *wait_on_address(Frame *f, u64 addr, u32 expected, i64 timeout_ms) {
    u32 now;
    if ((addr & 3) || addr < U_PROGRAM || addr + 4 > U_END) { f->rax = -C_EINVAL; return f; }
    now = *(volatile u32 *)addr;                            /* a page not taken yet is taken now (vm_fault) */
    if (now != expected) { f->rax = -C_EAGAIN; return f; }
    if (timeout_ms == 0) { f->rax = -C_ETIMEDOUT; return f; }
    cur->wait_addr = addr;
    cur->wake = timeout_ms > 0 ? ticks + (u64)timeout_ms : 0;
    cur->state = TS_WAITING;
    f->rax = timeout_ms > 0 ? -C_ETIMEDOUT : 0;             /* what it says if time runs out */
    return schedule(f);
}

/* The running thread ends (not the last one: that ends the program) */
static Frame *thread_exit(Frame *f, int code) {
    Thread *t = cur;
    (void)code;
    if (t->clear_tid && t->clear_tid >= U_PROGRAM && t->clear_tid + 4 <= U_END) {
        u32 zero = 0;
        if (vm_covered(current->vm, t->clear_tid, 4) && vm_fill(current->vm, t->clear_tid, (const u8 *)&zero, 4))
            wake_address(current, t->clear_tid, 1);         /* "join": who waits for this thread */
    }
    t->state = TS_DEAD;
    t->wait_addr = 0;
    current->threads--;
    return schedule(f);
}
