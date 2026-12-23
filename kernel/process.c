/* Colibri OS -- programs (processes).
   Every program runs in "ring 3": it has its own memory and may touch
   neither the kernel nor other programs. If it crashes, only this
   program is ended.

   Memory of a program (everything above the kernel):
     0x4000_0000_0000  the program itself (ELF, loadable anywhere)
     0x5000_0000_0000  memory it asks for (mmap)
     0x6000_0000_0000  its window images (shared with the kernel)
     0x7FFF_FFF0_0000  stack (1 MB)

   A program has one or more threads (its workers). They share the
   memory, the open files and the windows; each has its own registers,
   stack and kernel stack (struct Thread).

   Switching: the timer interrupts every 10 ms. schedule() saves the
   state of the running thread and returns the state of the next
   one. */
#include "kernel.h"

#define MAX_PROCS     64
#define MAX_THREADS   2048                /* the whole system (Firefox with a video alone: 150+); loops stop at thread_top */
#define KSTACK_SIZE   (32 * 1024)
#define U_PROGRAM     0x0000400000000000ull
#define U_MMAP        0x0000500000000000ull
#define U_WINDOWS     0x0000600000000000ull
#define U_STACK_TOP   0x00007FFFFFF00000ull
#define U_STACK_SIZE  (1024 * 1024)
#define U_END         0x0000800000000000ull

#define PTE_PRESENT 1ull
#define PTE_WRITE   2ull
#define PTE_USER    4ull
#define PTE_OWNED   0x200ull            /* page belongs to the program (free it at the end) */
#define PTE_COW     0x400ull            /* ... shared with a fork: read-only until a write copies it (vm.c) */
#define PTE_ZIP     0x800ull            /* not there: packed while memory was short; the address bits hold its number (zip.c) */
#define PTE_ACCESSED 0x20ull            /* the processor sets it at every use (memory_squeeze looks for pages without) */
#define PTE_NX      (1ull << 63)
#define PTE_PWT     0x08ull             /* memory type: with the PAT of memory.c, PWT alone = write-combining */
#define PTE_PCD     0x10ull             /* PWT + PCD = uncached (device registers) */
#define PTE_ADDR    0x000FFFFFFFFFF000ull   /* the physical address in an entry */

enum { PS_FREE, PS_READY, PS_WAITING, PS_DEAD };     /* a process: PS_READY = alive */
enum { TS_FREE, TS_READY, TS_WAITING, TS_DEAD };

struct CharOpen;
typedef struct Sock Sock;
typedef struct { Node *node; u64 pos; int flags; int used; Node *list; Pipe *pipe; int wend; int dev; struct CharOpen *chr; Sock *sock; struct Epoll *ep; int events; } OpenFile;   /* pipe: one end of a pipe (wend = the write end); dev: a DEV_* device; chr: a driver's device (chardev.c); sock: a network socket (sock.c); events: readable while a window event waits (SYS_EVENT_FD) */
enum { FDEV_NONE, FDEV_NULL, FDEV_ZERO, FDEV_RANDOM };
#define O_NONBLOCK_ 0x800                   /* Linux O_NONBLOCK: a read/write that would wait returns -C_EAGAIN */

#define MAX_FILES 1024                  /* open files per program (0-2: in, out, errors); Linux gives 1024 too -- Firefox, Java expect more than 128 */
typedef struct Process {
    int pid, state, kernel;             /* kernel = 1: runs in the kernel (ring 0) */
    char name[32];
    char app[32];                       /* the app it belongs to: an app's own program, or started by one
                                           (Firefox, started by the Firefox app: "firefox"); "" = none */
    char path[128];
    u64 *pml4;
    struct Vm *vm;                      /* its memory regions (vm.c) */
    u64 window_next;
    int threads;                        /* threads still alive */
    u64 pages;
    u64 cpu_time, start_tick;
    u64 sudo_until;                     /* may do sudo things until then */
    u64 sudo_ticket;                    /* (a session leader, e.g. a Terminal window) sudo said yes until then:
                                           the sudo command in this window asks no password until then */
    int parent;                         /* who started it (0 = the system) */
    int session;                        /* the window it belongs to: pid of the Terminal etc. (0 = itself) */
    int exit_code, exited;              /* exit(code) was called */
    char cwd[256];                      /* the folder it works in (relative paths start here) */
    int user;                           /* who was signed in when it started (users.c), -1 = nobody yet */
    int confined;                       /* may only compute, read near its file and answer its starter: the C_SPAWN_... flags, 0 = not */
    CEvent q[64];
    int q_head, q_tail;
    OpenFile files[MAX_FILES];
    u64 net_deadline;                   /* a network call waits until then (0 = not waiting) */
    int net_pending;
    int core;                           /* its home core (the core manager picks it) */
    u64 cpu_seen;                       /* cpu_time at the last count (how busy it is) */
    int borrowed;                       /* uses the memory of this program (its parent, vfork) until execve or
                                           its end; 0 = its own memory */
    int linux;                          /* a Linux program (it came with a loader, ld-linux) */
    u64 mem_wait;                       /* waited for memory then (ms, 0 = never): the force-quit window shows it */
    u64 squeeze_at;                     /* memory_squeeze goes on here next time (vm.c: its clock hand) */
} Process;

/* One worker of a program (or of the kernel) */
typedef struct Thread {
    u8 fpu[512] __attribute__((aligned(16)));
    int tid, state;
    int again;                          /* its system call runs again a moment later (syscall_again) */
    Process *proc;
    u64 kstack;                         /* lower end of the kernel stack */
    u64 krsp;                           /* saved state (pointer to Frame) */
    u64 wake;                           /* sleeps until when (0 = not) */
    int waits_event;
    u64 cpu_time;
    u64 fs_base;                        /* its thread-local storage (FS register base) */
    u64 gs_base;                        /* its GS register base (Linux arch_prctl ARCH_SET_GS; while in the kernel it
                                           waits in MSR_KERNEL_GS_BASE, swapgs brings it back) */
    u64 clear_tid;                      /* at its end: write 0 there and wake who waits on it */
    u64 wait_addr;                      /* waits on this address (wait_on_address); 0 = not */
    u64 sig_mask, sig_pending;          /* signals (signal.c) */
    u64 alt_sp, alt_size;               /* its own stack for signals (0 = none) */
    int running;                        /* runs on core running-1 right now (0 = not) */
    int idle;                           /* a core's "nothing to do" thread */
    int pin;                            /* only on core pin-1 (0 = any) */
    void (*look)(Frame *f);             /* worker_look: called once at its next switch */
    int vfork_child;                    /* waits until this child has its own memory (vfork, linux.c) */
    ModuleRun *guard;                   /* it is inside a driver module: a fault there ends in module_catch */
} Thread;

static Process *procs;
static Thread *threads;
static int thread_top = 1;          /* slots from here on were never used: every loop over threads stops here */
/* What runs on THIS core (every core has its own, see kernel.h) */
#define cur (this_cpu()->thread)        /* the running thread */
#define current (this_cpu()->proc)      /* its program (= cur->proc) */
static Thread *kernel_thread, *idle_thread;   /* the kernel's own loop (core 0) and core 0's idle thread */

/* The core pieces that live in their own files (all.c puts them after this one) */
struct Vm *vm_new(u64 *pml4);
void vm_free(struct Vm *v);
u64 vm_pages(struct Vm *v);
int vm_fault(struct Vm *v, u64 addr, u64 err);
void vm_limit(struct Vm *v, u64 bytes);
static int loader_start(Process *p, Node *node, const char *path, int argc, const char *const *argv, u64 *entry, u64 *sp);
static Frame *linux_syscall(Frame *f);
static Frame *thread_exit(Frame *f, int code);
static Frame *signal_deliver(Frame *f);
static int signal_fault(Frame *f, u64 addr);
static void signal_reset(Process *p);
static int signal_ignored(Process *p, int sig);
static void linux_path(char *path, int max);
static i64 dev_read(int dev, u64 buf, u64 n);
static void stat_fill(Node *node, OpenFile *o, u64 buf);
static int next_pid = 1;
static u8 fpu_template[512] __attribute__((aligned(16)));
static volatile int kernel_work;

/* --- Page tables for programs -------------------------------------------- */
static u64 *pt_entry(u64 *pml4, u64 virt, int create) {
    u64 *t = pml4;
    int level;
    for (level = 3; level > 0; level--) {
        int i = (virt >> (12 + 9 * level)) & 511;
        if (!(t[i] & PTE_PRESENT)) {
            u64 fresh;
            if (!create) return 0;
            fresh = page_alloc();
            if (!fresh) return 0;
            memset((void *)fresh, 0, PAGE_SIZE);
            t[i] = fresh | PTE_PRESENT | PTE_WRITE | PTE_USER;
        }
        t = (u64 *)(t[i] & 0x000FFFFFFFFFF000ull);
    }
    return &t[(virt >> 12) & 511];
}

/* Physical address behind a program address (0 = not mapped) */
static u64 user_phys(u64 *pml4, u64 virt) {
    u64 *e = pt_entry(pml4, virt, 0);
    if (!e || !(*e & PTE_PRESENT)) return 0;
    return (*e & 0x000FFFFFFFFFF000ull) | (virt & 0xFFF);
}

u64 user_map(u64 *pml4, u64 virt, u64 pages, int executable) {
    u64 i;
    for (i = 0; i < pages; i++) {
        u64 *e = pt_entry(pml4, virt + i * PAGE_SIZE, 1), s;
        if (!e) return 0;
        if (*e & PTE_PRESENT) continue;
        s = page_alloc_user();
        if (!s) return 0;
        memset((void *)s, 0, PAGE_SIZE);
        *e = s | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_OWNED | (executable ? 0 : PTE_NX);
    }
    return virt;
}

/* Map existing pages (e.g. a window image) into a program */
static int proc_map_phys(u64 *pml4, u64 virt, u64 p, u64 pages) {
    u64 i;
    for (i = 0; i < pages; i++) {
        u64 *e = pt_entry(pml4, virt + i * PAGE_SIZE, 1);
        if (!e) return 0;
        *e = (p + i * PAGE_SIZE) | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX;
    }
    return 1;
}

void user_unmap(u64 *pml4, u64 virt, u64 pages) {
    u64 i;
    for (i = 0; i < pages; i++) {
        u64 *e = pt_entry(pml4, virt + i * PAGE_SIZE, 0);
        if (!e || !(*e & PTE_PRESENT)) continue;
        if (*e & PTE_OWNED) page_release(*e & 0x000FFFFFFFFFF000ull);
        *e = 0;
    }
    smp_tlb_flush(pml4, virt, pages * PAGE_SIZE);      /* here and on every core that runs this program */
}

/* Release the whole program memory (PML4 entries 128..255) */
int running_program(void) { return current && !current->kernel; }

/* The programs for the force-quit window: those a person started (not the kernel's, not the
   system's own in /system/core). -> how many */
int process_memory_list(int *pid, char (*name)[32], u64 *bytes, int *waiting, int max) {
    int n = 0;
    for (int i = 0; i < MAX_PROCS && n < max; i++) {
        Process *p = &procs[i];
        if (p->state == PS_FREE || p->state == PS_DEAD || p->kernel || !p->vm || p->borrowed) continue;
        if (path_starts(p->path, "/system/core")) continue;
        pid[n] = p->pid;
        memcpy(name[n], p->name, 32);
        name[n][31] = 0;
        bytes[n] = (p->pages + vm_pages(p->vm)) * PAGE_SIZE;
        waiting[n] = p->mem_wait && ticks - p->mem_wait < 1500;
        n++;
    }
    return n;
}

static void free_address_space(u64 *pml4) {
    int a, b, c, d;
    for (a = 128; a < 256; a++) {
        u64 *pdpt;
        if (!(pml4[a] & PTE_PRESENT)) continue;
        pdpt = (u64 *)(pml4[a] & 0x000FFFFFFFFFF000ull);
        for (b = 0; b < 512; b++) {
            u64 *pd;
            if (!(pdpt[b] & PTE_PRESENT)) continue;
            pd = (u64 *)(pdpt[b] & 0x000FFFFFFFFFF000ull);
            for (c = 0; c < 512; c++) {
                u64 *pt;
                if (!(pd[c] & PTE_PRESENT)) continue;
                pt = (u64 *)(pd[c] & 0x000FFFFFFFFFF000ull);
                for (d = 0; d < 512; d++)
                    if ((pt[d] & PTE_PRESENT) && (pt[d] & PTE_OWNED))
                        page_release(pt[d] & 0x000FFFFFFFFFF000ull);   /* (a page shared with a fork: the other keeps it) */
                    else if (!(pt[d] & PTE_PRESENT) && (pt[d] & PTE_ZIP)) zip_forget((pt[d] & PTE_ADDR) >> 12);
                pages_free((u64)pt, 1);
            }
            pages_free((u64)pd, 1);
        }
        pages_free((u64)pdpt, 1);
    }
    pages_free((u64)pml4, 1);
}

/* Write bytes into a program's memory (through the real addresses) */
static int copy_to_user(u64 *pml4, u64 dst, const u8 *src, u64 n) {
    while (n) {
        u64 p = user_phys(pml4, dst), chunk = PAGE_SIZE - (dst & 0xFFF);
        if (!p) return 0;
        if (chunk > n) chunk = n;
        memcpy((void *)p, src, chunk);
        dst += chunk; src += chunk; n -= chunk;
    }
    return 1;
}

static int copy_from_user(u64 *pml4, u64 src, u8 *dst, u64 n) {
    while (n) {
        u64 p = user_phys(pml4, src), chunk = PAGE_SIZE - (src & 0xFFF);
        if (!p) return 0;
        if (chunk > n) chunk = n;
        memcpy(dst, (void *)p, chunk);
        src += chunk; dst += chunk; n -= chunk;
    }
    return 1;
}

/* --- Management ----------------------------------------------------------- */
static Process *proc_find(int pid) {
    int i;
    for (i = 0; i < MAX_PROCS; i++)
        if (procs[i].state != PS_FREE && procs[i].pid == pid) return &procs[i];
    return 0;
}

/* May the running program use sudo now? It typed the password lately -- or there is none to type: the person
   signed in may use sudo and no such user has a password ("nothing to protect", kernel/sudo.c). Every check of
   sudo asks this, so a passwordless administrator is never asked for a password that does not exist. */
int process_sudo_now(void) { return current && (current->sudo_until > ticks || !sudo_has_password()); }

/* The kernel's own trust for a program it started itself: sudo for ms (services.c: the packages Colibri brings) */
void process_allow_sudo(int pid, u64 ms) {
    Process *p = proc_find(pid);
    if (p) p->sudo_until = ticks + ms;
}

/* Programs that ended: their exit code waits here until the starter asks (wait4) */
static struct { int pid, parent, code; } exits[32];
static int exits_next;

static void exit_record(Process *p, int code) {
    exits[exits_next].pid = p->pid;
    exits[exits_next].parent = p->parent;
    exits[exits_next].code = code;
    exits_next = (exits_next + 1) % 32;
}

static void chardev_ref(struct CharOpen *c);
static void chardev_unref(struct CharOpen *c);
static i64 chardev_open(const char *path, int flags, struct CharOpen **out);
static i64 chardev_read(struct CharOpen *c, u64 buf, u64 n);
static i64 chardev_write(struct CharOpen *c, u64 buf, u64 n);
static i64 chardev_rw_at(struct CharOpen *c, u64 buf, u64 n, u64 *pos, int write);
static i64 shm_unlink_path(const char *path);              /* shm.c: /dev/shm */
static int chardev_seekable(struct CharOpen *c);
static u64 chardev_size(struct CharOpen *c);
static i64 chardev_ioctl(struct CharOpen *c, u64 cmd, u64 arg);
static void sock_ref(Sock *s);                              /* (sock.c) */
static void sock_unref(Sock *s);
static i64 sock_send(Sock *s, const u8 *buf, u64 n, u32 ip, u16 port, int have_to);
static i64 sock_recv(Sock *s, u8 *buf, u64 n, u32 *from_ip, u16 *from_port);
int net_allowed(const char *path);
struct Epoll;
static void ep_ref(struct Epoll *e);                        /* (epoll.c) */
static void ep_unref(struct Epoll *e);

static void file_close(OpenFile *o) {
    if (o->pipe) pipe_unref(o->pipe, o->wend);
    if (o->chr) chardev_unref(o->chr);
    if (o->sock) sock_unref(o->sock);
    if (o->ep) ep_unref(o->ep);
    memset(o, 0, sizeof(*o));
}

/* one more owner of what o has open (a copy: dup, fcntl, into a new program) */
static void file_ref(OpenFile *o) {
    if (o->pipe) pipe_ref(o->pipe, o->wend);
    if (o->chr) chardev_ref(o->chr);
    if (o->sock) sock_ref(o->sock);
    if (o->ep) ep_ref(o->ep);
}

static int session_of(Process *p) { return p->session ? p->session : p->pid; }
static int started_by(const Process *p, int pid);

static Process *proc_alloc_slot(void) {
    int i;
    for (i = 0; i < MAX_PROCS; i++)
        if (procs[i].state == PS_FREE) {
            memset(&procs[i], 0, sizeof(Process));
            return &procs[i];
        }
    return 0;
}

static Thread *thread_alloc_slot(void) {
    int i;
    for (i = 0; i < MAX_THREADS; i++)
        if (threads[i].state == TS_FREE) {
            memset(&threads[i], 0, sizeof(Thread));
            if (i + 1 > thread_top) thread_top = i + 1;
            return &threads[i];
        }
    return 0;
}

/* A new thread for process p, with its own kernel stack. Not running yet (TS_DEAD) */
static Thread *thread_new(Process *p, int tid) {
    Thread *t = thread_alloc_slot();
    if (!t) return 0;
    t->state = TS_DEAD;
    t->kstack = pages_alloc(KSTACK_SIZE / PAGE_SIZE);
    if (!t->kstack) { t->state = TS_FREE; return 0; }
    t->proc = p;
    t->tid = tid;
    memcpy(t->fpu, fpu_template, 512);
    p->threads++;
    return t;
}

static void proc_set_name(Process *p, const char *n) {
    int i = 0;
    while (n[i] && i < 31) { p->name[i] = n[i]; i++; }
    p->name[i] = 0;
}

/* Put the first "state" on the kernel stack: as if the program had just
   been interrupted. schedule() then simply jumps into it. */
static void first_frame(Thread *p, u64 rip, u64 rsp, int ring3) {
    Frame *f = (Frame *)(p->kstack + KSTACK_SIZE - sizeof(Frame));
    memset(f, 0, sizeof(Frame));
    f->rip = rip;
    f->cs = ring3 ? 0x23 : 0x08;
    f->ss = ring3 ? 0x1B : 0x10;
    f->rflags = 0x202;
    f->rsp = rsp;
    p->krsp = (u64)f;
}

int process_path_is(int pid, const char *path) {
    Process *p = proc_find(pid);
    int i;
    if (!p || p->state == PS_DEAD) return 0;
    for (i = 0; i < 127 && path[i] == p->path[i]; i++) if (!path[i]) return 1;
    return 0;
}

int process_path_starts(int pid, const char *prefix) {
    Process *p = proc_find(pid);
    return p && p->state != PS_DEAD && path_starts(p->path, prefix);
}

/* the app a program belongs to (its own name if none) */
int process_app(int pid, char *out, int max) {
    Process *p = proc_find(pid);
    if (!p) { out[0] = 0; return -1; }
    format(out, max, "%s", p->app[0] ? p->app : p->name);
    return 0;
}

int process_name(int pid, char *out, int max) {
    Process *p = proc_find(pid);
    int i;
    out[0] = 0;
    if (!p) return -1;
    for (i = 0; p->name[i] && i < max - 1; i++) out[i] = p->name[i];
    out[i] = 0;
    return 0;
}

u64 user_map_phys(int pid, u64 p, u64 pages) {
    Process *q = proc_find(pid);
    u64 v;
    if (!q || q->kernel) return 0;
    v = q->window_next;
    if (!proc_map_phys(q->pml4, v, p, pages)) return 0;
    q->window_next += (pages + 1) * PAGE_SIZE;
    return v;
}

void user_unmap_phys(int pid, u64 v, u64 pages) {
    Process *q = proc_find(pid);
    if (!q || q->kernel) return;
    user_unmap(q->pml4, v, pages);      /* not owned: only unmap */
}

/* where a page of the running program really is (0: not there) */
u64 current_user_phys(u64 va) {
    u64 *e = current && current->pml4 ? pt_entry(current->pml4, va, 0) : 0;
    return e && (*e & PTE_PRESENT) ? (*e & PTE_ADDR) | (va & 0xFFF) : 0;
}

u64 *process_pml4(int pid) {
    Process *p = proc_find(pid);
    return p ? p->pml4 : 0;
}

/* Kernel thread (runs in the kernel, but takes turns like a program) */
static Thread *kthread_start(const char *name, void (*fn)(void)) {    /* 0 = no room */
    Process *p = proc_alloc_slot();
    Thread *t;
    if (!p) return 0;
    p->pid = next_pid++;
    p->kernel = 1;
    proc_set_name(p, name);
    p->pml4 = kernel_pml4();
    t = thread_new(p, p->pid);
    if (!t) return 0;                           /* (the slot is still free: PS_FREE) */
    first_frame(t, (u64)fn, t->kstack + KSTACK_SIZE - sizeof(Frame) - 8, 0);
    p->state = PS_READY;
    t->state = TS_READY;
    return t;
}

static void idle_loop(void) {
    for (;;) __asm__ volatile("sti; hlt");
}

void processes_init(void) {
    u64 cr0, cr4;
    u64 lstar;
    extern char syscall_entry[];

    /* Floating-point unit (programs may use it) */
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 = (cr0 & ~(4ull | 8ull)) | 2ull;
    __asm__ volatile("mov %0, %%cr0" ::"r"(cr0));
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1 << 9) | (1 << 10);
    __asm__ volatile("mov %0, %%cr4" ::"r"(cr4));
    __asm__ volatile("fninit; fxsave %0" : "=m"(fpu_template));
    *(u32 *)(fpu_template + 24) = 0x1F80;       /* MXCSR: all exceptions masked */

    procs = kmalloc(sizeof(Process) * MAX_PROCS);
    threads = kmalloc(sizeof(Thread) * MAX_THREADS);

    /* Process 0 = the kernel itself (windows, mouse, keyboard) */
    current = &procs[0];
    current->pid = 0;
    current->kernel = 1;
    current->state = PS_READY;
    proc_set_name(current, "Colibri kernel");
    current->pml4 = kernel_pml4();
    current->threads = 1;
    cur = kernel_thread = &threads[0];
    cur->proc = current;
    cur->state = TS_READY;
    cur->running = 1;
    cur->pin = 1;                               /* the kernel's loop: always core 0 (screen, devices) */
    memcpy(cur->fpu, fpu_template, 512);
    current_pid = 0;
    {
        Cpu *c = this_cpu();
        u64 r;
        c->rsp0 = tss_rsp0_ptr();
        __asm__ volatile("mov %%cr3, %0" : "=r"(r));
        c->cr3 = r;
        c->last_switch = ticks;
    }

    idle_thread = kthread_start("Idle", idle_loop);
    if (!idle_thread) panic("No room for the first thread");
    idle_thread->idle = 1;
    idle_thread->pin = 1;
    this_cpu()->idle = idle_thread;
    (void)lstar;
    (void)syscall_entry;
    syscall_msrs_init();
}

/* System calls through "syscall": these registers belong to each core (smp.c calls it on the others) */
void syscall_msrs_init(void) {
    extern char syscall_entry[];
    wrmsr(MSR_EFER, rdmsr(MSR_EFER) | 1);                      /* SCE */
    wrmsr(MSR_STAR, (0x10ull << 48) | (0x08ull << 32));
    wrmsr(MSR_LSTAR, (u64)syscall_entry);
    wrmsr(MSR_FMASK, 0x200 | 0x400 | 0x100);                   /* IF, DF, TF off */
}

/* --- Taking turns --------------------------------------------------------- */
static int runnable(Thread *t) {
    if (t->state == TS_READY) return 1;
    if (t->state != TS_WAITING) return 0;
    if (t == kernel_thread && kernel_work) return 1;
    if (t->wake && ticks >= t->wake) return 1;
    if (t->waits_event && t->proc->q_head != t->proc->q_tail) return 1;
    if (t->sig_pending & ~t->sig_mask) return 1;    /* a signal wakes it (the call ends with "interrupted") */
    return 0;
}

/* --- Several cores: who runs where ---------------------------------------------
   Every program has a home core. The core manager (cores_rebalance, once a
   second) picks it: Colibri's own programs (desktop, taskbar, the commands)
   live on core 0 next to the kernel; the busiest programs each get a core of
   their own. A core with nothing of its own to do helps out: it takes threads
   whose home core is busy (so a program with many threads uses many cores).
   A program can also ask for cores of its own (SYS_CORES): nobody else runs
   there. Power saving: only cores 0 and 1 work, the others sleep. */
static int core_owner[MAX_CPUS];          /* the program (pid) that asked for this core; 0 = shared */
static int process_is_system(Process *p);
#define MAX_SYSCALL_TEXT 65536      /* the largest text or buffer a program may pass to one syscall */

static int cores_active(void) {
    int n = smp_online;
    if (n > 2 && setting_get(SET_POWER_SAVE) && !game_mode_pid()) n = 2;   /* game mode: all of them */
    return n;
}

/* May thread t run on core c? help = 0: only threads that live there;
   1: also those whose home core is busy; 2: anything allowed here at all */
static int fits(Thread *t, Cpu *c, int help) {
    Process *p = t->proc;
    int home;
    if (t->running || t->idle || !runnable(t)) return 0;
    if (t->pin) return t->pin == c->id + 1;
    if (p->kernel) return c->id == 0;
    if (c->id >= cores_active()) return 0;                       /* this core sleeps (power saving) */
    if (core_owner[c->id] && core_owner[c->id] != p->pid) return 0;   /* someone else's core */
    home = p->core < cores_active() ? p->core : 0;
    if (home == c->id || help == 2) return 1;
    if (!help) return 0;
    return cpus[home].thread && !cpus[home].thread->idle;      /* its own core is busy: help */
}

static Thread *pick(Cpu *c) {
    for (int help = 0; help < 2; help++)
        for (int i = 1; i <= thread_top; i++) {
            int k = (c->rr + i) % thread_top;
            if (fits(&threads[k], c, help)) { c->rr = k; return &threads[k]; }
        }
    return 0;
}

Frame *schedule(Frame *f) {
    static u64 next_balance;
    Cpu *c = this_cpu();
    Thread *prev = cur, *next = 0;
    u64 spent;
    ticks_update();                     /* even if a timer interrupt got lost */
    prev->krsp = (u64)f;
    spent = ticks - c->last_switch;
    prev->cpu_time += spent;
    prev->proc->cpu_time += spent;
    if (!prev->idle) c->busy += spent;
    c->last_switch = ticks;
    prev->running = 0;                  /* (we hold the kernel lock: nobody takes it before we leave its stack) */
    if (prev->look) {                   /* someone wants to know where it stands (worker_look) */
        void (*look)(Frame *) = prev->look;
        prev->look = 0;
        look(f);
    }

    if (c->id == 0) {
        if (ticks >= next_balance) { next_balance = ticks + 1000; cores_rebalance(); }
        if (runnable(kernel_thread) && prev != kernel_thread && kernel_work) next = kernel_thread;
    }
    if (!next) next = pick(c);
    if (!next && !prev->idle && fits(prev, c, 2)) next = prev;     /* nothing else: go on */
    if (!next) next = c->idle;
    if (next->state == TS_WAITING) {
        if (next->wait_addr && !(next->wake && ticks >= next->wake))
            ((Frame *)next->krsp)->rax = -4;        /* woken by a signal: Linux EINTR */
        next->state = TS_READY;
        next->wait_addr = 0;                        /* no longer waits on an address */
    }
    if (next == kernel_thread) kernel_work = 0;
    if (next != prev) {
        __asm__ volatile("fxsave %0" : "=m"(prev->fpu));
        __asm__ volatile("fxrstor %0" ::"m"(next->fpu));
        if ((u64)next->proc->pml4 != c->cr3) {
            c->cr3 = (u64)next->proc->pml4;
            __asm__ volatile("mov %0, %%cr3" ::"r"(c->cr3) : "memory");
        }
        if (next->fs_base != prev->fs_base) wrmsr(MSR_FS_BASE, next->fs_base);   /* thread-local storage */
        if (next->gs_base != prev->gs_base) wrmsr(MSR_KERNEL_GS_BASE, next->gs_base);   /* (the program's GS: swapgs at the way out) */
        if (!next->proc->kernel) {
            *c->rsp0 = next->kstack + KSTACK_SIZE;  /* interrupts from the program land here */
            c->kstack_top = next->kstack + KSTACK_SIZE;   /* and system calls (syscall_entry) */
        }
        cur = next;
        current = next->proc;
        current_pid = current->pid;
    }
    next->running = c->id + 1;
    if (!next->proc->kernel && next->sig_pending) return signal_deliver((Frame *)next->krsp);
    return (Frame *)next->krsp;
}

/* Should the timer switch right now? (instead of only after 10 ms) */
int schedule_needed(void) {
    Cpu *c = this_cpu();
    int i;
    if (c->id == 0 && kernel_work && cur != kernel_thread) return 1;
    if (cur->idle || cur->state != TS_READY) {
        for (i = 0; i < thread_top; i++) if (fits(&threads[i], c, 1)) return 1;
        if (cur->state == TS_DEAD) return 1;
    }
    return 0;
}

/* A new program's home core: Colibri's own share core 0, the others go where the fewest live */
static int core_pick(Process *p) {
    int n = cores_active(), best = 0, best_n = 1 << 30;
    if (n < 2 || p->kernel || process_is_system(p)) return 0;
    for (int k = 1; k < n; k++) {
        int cnt = 0;
        if (core_owner[k]) continue;
        for (int i = 0; i < MAX_PROCS; i++)
            if ((procs[i].state == PS_READY || procs[i].state == PS_WAITING) && procs[i].core == k) cnt++;
        if (cnt < best_n) { best = k; best_n = cnt; }
    }
    return best;
}

/* Once a second (core 0): how busy was every core, and who gets which core.
   The busiest program gets the first free core, the next one the next ... */
void cores_rebalance(void) {
    int n = cores_active(), order[MAX_PROCS], m = 0, free_c[MAX_CPUS], nf = 0, i, j;
    u64 used[MAX_PROCS];
    for (i = 0; i < smp_online; i++) {
        Cpu *c = &cpus[i];
        u64 b = c->busy - c->busy_seen;
        c->busy_seen = c->busy;
        c->load = b >= 1000 ? 100 : (int)(b / 10);
    }
    for (i = 1; i < MAX_CPUS; i++)
        if (core_owner[i]) {
            Process *p = proc_find(core_owner[i]);
            if (!p || p->state == PS_DEAD || i >= n) core_owner[i] = 0;    /* gone, or the core sleeps now */
        }
    for (i = 1; i < n; i++) if (!core_owner[i]) free_c[nf++] = i;
    for (i = 0; i < MAX_PROCS; i++) {
        Process *p = &procs[i];
        int own = 0;
        if (p->state == PS_FREE || p->state == PS_DEAD) continue;
        used[i] = p->cpu_time - p->cpu_seen;
        p->cpu_seen = p->cpu_time;
        if (p->kernel || process_is_system(p) || n < 2) { p->core = 0; continue; }
        for (j = 1; j < n; j++) if (core_owner[j] == p->pid) { p->core = j; own = 1; break; }
        if (own) continue;
        for (j = m; j > 0 && used[order[j - 1]] < used[i]; j--) order[j] = order[j - 1];   /* busiest first */
        order[j] = i;
        m++;
    }
    for (i = 0; i < m; i++) procs[order[i]].core = nf ? free_c[i % nf] : 0;
}

/* Game mode (Win+G): the game gets every core but core 0 for itself
   (cores another program asked for stay its own). 0 = give them back.
   -> how many it got; -1 = no game (Colibri's own programs cannot have it) */
int cores_game(int pid) {
    static int game;
    Process *p = pid ? proc_find(pid) : 0;
    int i, got = 0;
    for (i = 1; i < MAX_CPUS; i++) if (game && core_owner[i] == game) core_owner[i] = 0;
    game = 0;
    if (!pid) return 0;
    if (!p || p->kernel || process_is_system(p)) return -1;
    for (i = 1; i < smp_online; i++) {
        Process *o = core_owner[i] ? proc_find(core_owner[i]) : 0;
        if (!o || o->state == PS_DEAD || o == p) { core_owner[i] = pid; got++; if (got == 1) p->core = i; }
    }
    game = pid;
    return got;
}

/* SYS_CORES: what 0 = tell (into CCoreInfo at a), 1 = I want a cores of my own
   (0 = give them back), 2 = sudo: several cores on/off from the next start */
int cores_syscall(int what, u64 a, u64 b) {
    (void)b;
    if (what == 0) {
        CCoreInfo *ci = (CCoreInfo *)a;
        int i;
        memset(ci, 0, sizeof(*ci));
        ci->online = smp_online;
        ci->active = cores_active();
        ci->multicore = (int)prefs_get_int("system.multicore", 1);
        for (i = 0; i < smp_online && i < 64; i++) {
            Thread *t = cpus[i].thread;
            ci->core[i].load = cpus[i].load;
            ci->core[i].pid = t && !t->idle && t->proc ? t->proc->pid : 0;
            ci->core[i].owner = core_owner[i];
            if (core_owner[i] == current->pid) ci->mine++;
        }
        return smp_online;
    }
    if (what == 1) {
        int n = (int)a, got = 0, act = cores_active();
        for (int i = 1; i < MAX_CPUS; i++) if (core_owner[i] == current->pid) core_owner[i] = 0;
        if (current->kernel) return -C_EPERM;
        if (n > act - 1) n = act - 1;                   /* core 0 stays for Colibri itself */
        for (int i = act - 1; i >= 1 && got < n; i--)
            if (!core_owner[i]) { core_owner[i] = current->pid; current->core = i; got++; }
        if (got) klog("Cores: %s got %d core(s) of its own", current->name, got);
        return got;
    }
    if (what == 2) {
        if (!process_sudo_now()) return -C_EPERM;
        prefs_set_int("system.multicore", C_PREF_BOOL, a ? 1 : 0);
        klog("Cores: several cores %s from the next start", a ? "on" : "off");
        return 0;
    }
    return -C_EINVAL;
}

/* The idle thread of another core: it stands on that core's start stack */
Thread *smp_idle_thread(int cpu, u64 stack) {
    Thread *t = thread_alloc_slot();
    if (!t) return 0;
    t->proc = idle_thread->proc;
    t->tid = idle_thread->tid;
    t->kstack = stack;
    t->state = TS_READY;
    t->idle = 1;
    t->pin = cpu + 1;
    t->running = cpu + 1;
    memcpy(t->fpu, fpu_template, 512);
    idle_thread->proc->threads++;
    return t;
}

/* A system call of a thread whose program was ended while it waited for the kernel lock */
static int thread_gone(void) { return cur->state == TS_DEAD; }

static void yield_cpu(void) { __asm__ volatile("int $0x80" ::: "memory"); }

/* The kernel thread sleeps until "until" or until someone calls kernel_wake() */
void kernel_wait(u64 until) {
    kernel_thread->wake = until;
    kernel_thread->state = TS_WAITING;
    yield_cpu();
}

void kernel_wake(void) { kernel_work = 1; }

/* --- A driver's worker (see kernel.h) ------------------------------------------- */
ModuleRun **thread_guard(void) {
    static ModuleRun *early;                    /* before there are threads: never set */
    return cur ? &cur->guard : &early;
}
struct Thread *worker_start(const char *name, void (*fn)(void)) {
    u64 f = irq_save();
    Thread *t = kthread_start(name, fn);
    if (t) {                                    /* each driver its own core, from the last one down (pin = core + 1), never
                                                   core 0 (the screen) while there are others: a busy driver (Nvidia starting
                                                   its card) must not stop another (the WiFi: the network) */
        static int given;
        t->pin = smp_online > 1 ? smp_online - given % (smp_online - 1) : 0;   /* (before the other cores wake: any) */
        given++;
    }
    irq_restore(f);
    return t;
}
void worker_sleep(u64 ms) {
    u64 f = irq_save();
    cur->wake = ms ? ticks + ms : 0;
    cur->state = TS_WAITING;
    yield_cpu();
    irq_restore(f);
}
void worker_wake(struct Thread *t) {
    u64 f = irq_save();
    t->state = TS_READY;
    smp_wake(t->pin - 1);
    irq_restore(f);
}
void worker_wake_waiting(struct Thread *t) { if (t->state == TS_WAITING) worker_wake(t); }
void worker_look(struct Thread *t, void (*fn)(Frame *f)) { t->look = fn; }
void worker_stop(struct Thread *t) {
    u64 f = irq_save();
    t->wake = 0;
    t->state = TS_WAITING;                      /* (nobody wakes it; its stack stays, the driver may point into it) */
    smp_wake(t->pin - 1);
    irq_restore(f);
}

int process_post_event(int pid, CEvent *e) {
    Process *p = proc_find(pid);
    int n;
    if (!p || p->kernel) return 0;
    /* a mouse move right after another one for the same window replaces it:
       programs draw once per event, and 60 small steps of one fast movement
       would mean 60 pictures before the click behind them gets its turn
       (on a slow PC: seconds of delay, clicks seemed lost) */
    if (e->type == EV_MOUSE_MOVE && p->q_head != p->q_tail) {
        CEvent *last = &p->q[(p->q_tail + 63) % 64];
        if (last->type == EV_MOUSE_MOVE && last->window == e->window) { *last = *e; return 1; }
    }
    /* wheel steps the program has not taken yet join into one (none is lost; a busy program -- Firefox drawing a
       video -- scrolls the whole way at once instead of step by step behind) */
    if (e->type == EV_WHEEL && p->q_head != p->q_tail) {
        CEvent *last = &p->q[(p->q_tail + 63) % 64];
        if (last->type == EV_WHEEL && last->window == e->window && last->mods == e->mods &&
            (last->wheel > 0) == (e->wheel > 0)) { last->wheel += e->wheel; last->x = e->x; last->y = e->y; return 1; }
    }
    n = (p->q_tail + 1) % 64;
    if (n == p->q_head) {
        /* full: drop old mouse moves rather than lose new keys */
        if (e->type == EV_MOUSE_MOVE) return 0;
        p->q_head = (p->q_head + 1) % 64;
    }
    p->q[p->q_tail] = *e;
    p->q_tail = n;
    return 1;
}

int process_count(void) {
    int i, n = 0;
    for (i = 0; i < MAX_PROCS; i++) if (procs[i].state != PS_FREE && procs[i].state != PS_DEAD) n++;
    return n;
}

/* Part of Colibri itself: a kernel task, or a program from /system (taskbar, desktop,
   the commands). Ending one of those needs sudo: without them the screen stops working. */
/* did this program start p, or the one that started it ...? (its own it may always end) */
static int started_by(const Process *p, int pid) {
    for (int k = 0; p && p->parent && k < 16; k++) {
        if (p->parent == pid) return 1;
        p = proc_find(p->parent);
    }
    return 0;
}

static int process_is_system(Process *p) {
    return p->kernel || path_starts(p->path, "/system/");
}
/* the system program in /system/core/<name>/ -- used for "who may do this" checks */
static int is_core_program(const Process *p, const char *name) {
    static const char core[] = "/system/core/";
    const char *rest = p->path + sizeof(core) - 1;
    if (!path_starts(p->path, core)) return 0;
    for (; *name; rest++, name++) if (*rest != *name) return 0;
    return *rest == '/';
}

/* All its threads wait (for the task manager) */
static int proc_waiting(Process *p) {
    for (int i = 0; i < thread_top; i++)
        if (threads[i].proc == p && threads[i].state == TS_READY) return 0;
    return 1;
}

int process_list(CProcess *list, int max) {
    int i, n = 0;
    for (i = 0; i < MAX_PROCS && n < max; i++) {
        Process *p = &procs[i];
        if (p->state == PS_FREE || p->state == PS_DEAD) continue;
        list[n].pid = p->pid;
        list[n].state = proc_waiting(p) ? 2 : 1;
        list[n].memory = (p->pages + vm_pages(p->vm)) * PAGE_SIZE + (u64)p->threads * KSTACK_SIZE;
        list[n].cpu_ms = p->cpu_time;
        memcpy(list[n].name, p->name, 32);
        list[n].parent = p->parent;
        list[n].system = process_is_system(p);
        list[n].started_ms = p->start_tick;
        memset(list[n].path, 0, sizeof(list[n].path));
        {
            size_t len = strlen(p->path);                  /* only the name: no old bytes behind it */
            if (len > sizeof(list[n].path) - 1) len = sizeof(list[n].path) - 1;
            memcpy(list[n].path, p->path, len);
        }
        n++;
    }
    return n;
}

#define MAX_ARGS 32

int process_start(const char *path) { return process_start_with(path, 0); }

int process_start_with(const char *path, const char *arg) {
    const char *argv[2] = {path, arg};
    return process_start_args(path, arg ? 2 : 1, argv, 0);
}

/* What a program that starts another one hands over (SYS_SPAWN_EX) */
typedef struct {
    Process *from;                      /* the starter */
    int fds[3];                         /* its files that become 0, 1, 2 (-1 = none) */
    int sudo;                           /* the starter's sudo goes along */
    int confined;                       /* its flags when C_SPAWN_CONFINED is among them, else 0 ... */
    u64 memory;                         /* ... with at most so many bytes */
    const char *cwd;
    Sock *extra[2];                     /* (a service, kernel/services.c) connections it takes: its files 3, 4 */
} StartSetup;

int process_start_args(const char *path, int argc, const char *const *argv, const void *setup_) {
    const StartSetup *setup = (const StartSetup *)setup_;
    Node *node = node_find(path);
    Process *p;
    Thread *t;
    u64 entry, sp, f;
    int i, err;
    const char *n;
    if (!node || node->is_dir) return -C_ENOENT;
    services_needed(path);                          /* what its package needs runs first (kernel/services.c) */
    f = (u64)irq_save();
    p = proc_alloc_slot();
    if (!p) { irq_restore(f); return -C_ENOMEM; }
    p->state = PS_DEAD;                             /* reserved, but not running yet */
    irq_restore(f);

    p->pid = next_pid++;
    for (i = 0; path[i] && i < 127; i++) p->path[i] = path[i];
    p->path[i] = 0;
    /* Name: for an app's program (/apps/<name>/PowerBird.app, older ones .../program)
       the folder name, otherwise the file name without ".app" */
    {
        const char *file = path, *folder = 0;
        for (i = 0; path[i]; i++) if (path[i] == '/' && path[i + 1]) { folder = file; file = path + i + 1; }
        n = (((folder == path + 6 && !memcmp(path, "/apps/", 6)) || (folder == path + 13 && !memcmp(path, "/system/core/", 13)))
             && (is_app_file(file) || !strcmp(file, "program"))) ? folder : file;
        proc_set_name(p, n);
        for (i = 0; p->name[i]; i++) if (p->name[i] == '/') p->name[i] = 0;
        if (is_app_file(p->name)) p->name[strlen(p->name) - 4] = 0;
        p->app[0] = 0;
        if (n == folder && !memcmp(path, "/apps/", 6)) format(p->app, sizeof(p->app), "%s", p->name);
    }
    p->pml4 = (u64 *)page_alloc();
    if (!p->pml4) { p->state = PS_FREE; return -C_ENOMEM; }
    memset(p->pml4, 0, PAGE_SIZE);
    memcpy(p->pml4, kernel_pml4(), 128 * 8);        /* kernel visible (but only for ring 0) */
    p->vm = vm_new(p->pml4);
    p->core = core_pick(p);
    t = thread_new(p, p->pid);
    if (!p->vm || !t) {
        if (t) { pages_free(t->kstack, KSTACK_SIZE / PAGE_SIZE); t->state = TS_FREE; }
        vm_free(p->vm);
        pages_free((u64)p->pml4, 1);
        p->state = PS_FREE;
        return -C_ENOMEM;
    }
    p->window_next = U_WINDOWS;
    signal_reset(p);
    for (i = 0; i < 3; i++) p->files[i].used = 1;   /* 0, 1, 2: input/output */
    format(p->cwd, sizeof(p->cwd), "%s", setup && setup->cwd && setup->cwd[0] ? setup->cwd : setup && setup->from ? setup->from->cwd : "/");
    if (!p->cwd[0]) format(p->cwd, sizeof(p->cwd), "/");

    err = loader_start(p, node, path, argc, argv, &entry, &sp);
    if (err) {
        klog("Starting %s failed (%d)", path, err);
        free_address_space(p->pml4);
        vm_free(p->vm);
        pages_free(t->kstack, KSTACK_SIZE / PAGE_SIZE);
        t->state = TS_FREE;
        p->state = PS_FREE;
        return err == -2 ? -C_EINVAL : -C_ENOMEM;
    }
    for (i = 0; setup && i < 2; i++)
        if (setup->extra[i]) {
            memset(&p->files[3 + i], 0, sizeof(OpenFile));
            p->files[3 + i].used = 1;
            p->files[3 + i].sock = setup->extra[i];
            sock_ref(setup->extra[i]);
        }
    if (setup && setup->from) {
        Process *from = setup->from;
        p->parent = from->pid;
        if (!p->app[0]) memcpy(p->app, from->app, sizeof(p->app));     /* started by an app: belongs to it */
        p->session = ssh_is_service(from->pid) ? 0 : session_of(from);   /* each SSH sign-in is a session of its own (sudo) */
        for (i = 0; i < 3; i++) {
            int fd = setup->fds[i];
            if (fd < 0 || fd >= MAX_FILES || !from->files[fd].used) continue;
            p->files[i] = from->files[fd];
            p->files[i].flags &= ~O_NONBLOCK_;          /* the starter may not wait, the program does */
            file_ref(&p->files[i]);
        }
        if (setup->sudo && !setup->confined && from->sudo_until > ticks) p->sudo_until = from->sudo_until;
        p->confined = setup->confined;
        if (setup->confined) vm_limit(p->vm, setup->memory);
    }
    first_frame(t, entry, sp, 1);
    p->start_tick = ticks;
    p->user = users_current();
    klog("Program %s started (pid %d)", p->name, p->pid);
    p->state = PS_READY;
    t->state = TS_READY;
    return p->pid;
}

/* End of a program: windows gone, state PS_DEAD. The kernel thread frees
   the memory later (process_reap), because at this moment the program may
   still be standing on its own kernel stack. */
void process_kill(int pid, const char *reason) {
    Process *p = proc_find(pid);
    if (!p || p->kernel || p->state == PS_DEAD) return;
    if (reason) {
        char t[160];
        format(t, sizeof(t), "“%s” was closed: %s", p->name, reason);
        klog("%s (user %s)", t, users_name(p->user));
        if (!strcmp(reason, "it was deleted") || !strcmp(reason, "ended in the emergency console") ||    /* (says it plainly already) */
            !strcmp(reason, "you ended it") || !strcmp(reason, "the memory was full"))
            format(t, sizeof(t), tr("“%s” was closed: %s"), p->name, tr(reason));
        else format(t, sizeof(t), tr("“%s” ran into a problem and was closed. Everything else keeps running."), p->name);
        if (!p->confined) toast(t);                         /* (its starter sees the pipes end and says it better) */
    }
    exit_record(p, p->exited ? p->exit_code : 137);         /* 137: ended from outside (like kill -9) */
    gfx_glass_gone(pid);                                    /* (the glass helper: the screen back first, then its files) */
    for (int i = 0; i < MAX_FILES; i++) if (p->files[i].used) file_close(&p->files[i]);   /* pipes: the other side sees "the end" */
    for (int i = 0; i < thread_top; i++)
        if (threads[i].proc == p && threads[i].state != TS_FREE) {
            threads[i].state = TS_DEAD;
            threads[i].wait_addr = 0;
            if (threads[i].running) smp_wake(threads[i].running - 1);   /* it runs on another core: stop now */
        }
    p->threads = 0;
    for (int k = 1; k < MAX_CPUS; k++) if (core_owner[k] == pid) core_owner[k] = 0;
    p->state = PS_DEAD;
    net_process_gone(pid);
    windows_remove_process(pid);
    capture_process_gone(pid);
    for (int i = 0; i < MAX_PROCS; i++)                     /* confined programs work for it alone */
        if (procs[i].confined && procs[i].parent == pid && procs[i].state != PS_FREE) process_kill(procs[i].pid, 0);
    kernel_wake();
}

/* Signing out: every program ends (not the kernel's own work) */
void process_kill_all_programs(void) {
    for (int i = 0; i < MAX_PROCS; i++)
        if (procs[i].state != PS_FREE && procs[i].state != PS_DEAD && !procs[i].kernel) process_kill(procs[i].pid, 0);
    clipboard_clear();                                      /* the next one does not see it */
}
/* Before the PC is reset: every program ends but the one asking (it stands in this system call until the restart).
   Nothing uses the files that are erased then -- a program that had them open or mapped (the glass helper with the
   card maker's libraries) gives everything back first, the screen too. */
void process_kill_others(void) {
    for (int i = 0; i < MAX_PROCS; i++)
        if (procs[i].state != PS_FREE && procs[i].state != PS_DEAD && !procs[i].kernel && &procs[i] != current)
            process_kill(procs[i].pid, 0);
    clipboard_clear();
}

int process_user(int pid) {
    Process *p = proc_find(pid);
    return p ? p->user : -1;
}

/* Deleting a program (a file in /apps/<name>/ or /system/core/<name>/):
   every running copy of it is closed at once and its memory freed. */
static int lower_eq_n(const char *a, const char *b, int n) {
    for (int i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
        if (!x) return 1;
    }
    return 1;
}
/* Running programs started from this path: the file itself, or (in /apps and
   /system/core) anything in the same app folder. kill = 1: close them. */
int programs_using(const char *path, int kill) {
    char folder[160];
    const char *base = lower_eq_n(path, "/apps/", 6) ? "/apps/" : lower_eq_n(path, "/system/core/", 13) ? "/system/core/" : 0;
    int n = 0, i, found = 0, len = (int)strlen(path);
    if (base) {
        n = (int)strlen(base);
        while (path[n] && path[n] != '/' && n < (int)sizeof(folder) - 2) n++;   /* /apps/<name> */
        if (n == (int)strlen(base)) n = 0;
        else { memcpy(folder, path, n); folder[n++] = '/'; folder[n] = 0; }
    }
    for (i = 0; i < MAX_PROCS; i++) {
        Process *p = &procs[i];
        if (p->state == PS_FREE || p->state == PS_DEAD || p->kernel || p == current) continue;
        if (!(n && lower_eq_n(p->path, folder, n)) && !(lower_eq_n(p->path, path, len + 1))) continue;
        found++;
        if (kill) {
            klog("Program %s is being deleted: closed", p->name);
            process_kill(p->pid, "it was deleted");
        }
    }
    return found;
}

void process_reap(void) {
    int i;
    for (i = 0; i < thread_top; i++) {         /* ended threads: their kernel stack (not the one we stand on) */
        Thread *t = &threads[i];
        if (t->state != TS_DEAD || t->running || !t->krsp) continue;     /* (running: a core still stands on its stack) */
        pages_free(t->kstack, KSTACK_SIZE / PAGE_SIZE);
        t->state = TS_FREE;
        t->proc = 0;
    }
    for (i = 2; i < MAX_PROCS; i++) {
        Process *p = &procs[i];
        if (p->state != PS_DEAD || p == current) continue;
        if (p->borrowed) {                  /* ended before execve: the memory is its parent's, it stays */
            for (int k = 0; k < smp_online; k++) if (cpus[k].proc == p) goto next;
            p->vm = 0;
            p->pml4 = 0;
            klog("Program %s cleaned up", p->name);
            p->state = PS_FREE;
            continue;
        }
        {
            int busy = 0;                   /* still on a core (its page tables in use there)? Next time */
            for (int k = 0; k < smp_online; k++) if (cpus[k].proc == p || cpus[k].cr3 == (u64)p->pml4) busy = 1;
            if (busy) continue;
        }
        free_address_space(p->pml4);
        vm_free(p->vm);
        p->vm = 0;
        klog("Program %s cleaned up", p->name);
        p->state = PS_FREE;
    next:;
    }
}

/* Which program was running (0 = the kernel itself) */
int process_current(char *name, int max) {
    if (!current || current->kernel) return 0;
    format(name, max, "%s", current->name);
    return current->pid;
}

/* Fault in a program (ring 3) or while accessing its memory:
   2 = repaired (go on where it was), 1 = the program was ended, 0 = real kernel fault */
int user_fault(Frame *f) {
    u64 cr2;
    const char *what = "error";
    __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
    if (f->vector == 14 && (f->cs & 3) == 0 && fa_is((void *)cr2) && files_fault(cr2)) return 2;   /* a missing piece of a big file */
    if (current->kernel) return 0;
    if ((f->cs & 3) != 3 && !(f->vector == 14 && cr2 >= U_PROGRAM && cr2 < U_END)) return 0;
    if (f->vector == 14) {
        int r = vm_fault(current->vm, cr2, f->error);
        if (r == 1) return 2;                                                /* promised memory: the page is there now */
        if (r == 3 && (f->cs & 3) == 3) {       /* memory is full: the program waits (the force-quit window lets you end another) */
            current->mem_wait = ticks ? ticks : 1;
            cur->wake = ticks + 250;            /* then it tries the same instruction again */
            cur->state = TS_WAITING;
            return 1;
        }
        if (r == 3) {                           /* full while the kernel worked for it: it cannot wait there */
            klog("Program %s: no memory left (address %p)", current->name, cr2);
            process_kill(current->pid, "the memory was full");
            return 1;
        }
    }
    if ((f->cs & 3) == 3 && signal_fault(f, cr2)) return 2;                 /* the program handles it itself */
    if (f->vector == 14) what = "accessed memory it does not own";
    else if (f->vector == 0) what = "division by zero";
    else if (f->vector == 6) what = "unknown instruction";
    else if (f->vector == 13) what = "forbidden instruction";
    klog("Program %s: exception %lu at %p (address %p)", current->name, f->vector, f->rip, cr2);
    process_kill(current->pid, what);
    return 1;
}

/* --- System calls ----------------------------------------------------------- */
__asm__(
    ".globl syscall_entry\n"
    "syscall_entry:\n"
    "    swapgs\n"                         /* GS: this core's data (kernel.h, Cpu) */
    "    mov %rsp, %gs:0\n"
    "    mov %gs:8, %rsp\n"                /* the running thread's kernel stack */
    "    pushq $0x1B\n"                     /* ss */
    "    pushq %gs:0\n"
    "    push %r11\n"                       /* rflags */
    "    pushq $0x23\n"                     /* cs */
    "    push %rcx\n"                       /* rip */
    "    pushq $0\n"
    "    pushq $0x100\n"
    "    push %rax\n push %rbx\n push %rcx\n push %rdx\n push %rsi\n push %rdi\n push %rbp\n"
    "    push %r8\n push %r9\n push %r10\n push %r11\n push %r12\n push %r13\n push %r14\n push %r15\n"
    "    cld\n"
    "    mov %rsp, %rcx\n"
    "    sub $32, %rsp\n"
    "    call syscall_dispatch\n"
    "    mov %rax, %rsp\n"
    "    mov %rsp, %rcx\n"
    "    sub $32, %rsp\n"
    "    call cpu_leave\n"                 /* several cores: give back the kernel lock */
    "    add $32, %rsp\n"
    "    pop %r15\n pop %r14\n pop %r13\n pop %r12\n pop %r11\n pop %r10\n pop %r9\n pop %r8\n"
    "    pop %rbp\n pop %rdi\n pop %rsi\n pop %rdx\n pop %rcx\n pop %rbx\n pop %rax\n"
    "    add $16, %rsp\n"
    "    testb $3, 8(%rsp)\n"              /* back into a program (not into the kernel's loop): its GS */
    "    jz 1f\n"
    "    swapgs\n"
    "1:  iretq\n");

static int user_ok(u64 a, u64 n) { return a >= U_PROGRAM && a + n >= a && a + n <= U_END; }
/* the setup on the PC's first start (before that there is nothing to protect) */
static int setup_first_run(void) {
    return is_core_program(current, "setup") && !prefs_get_int("system.setup_done", 0);
}

/* Fetch a string from the program (at most max-1 characters) */
static int fetch_string(u64 a, char *dst, int max) {
    int i;
    if (!user_ok(a, 1)) return 0;
    for (i = 0; i < max - 1; i++) {
        if (!user_ok(a + i, 1)) return 0;
        dst[i] = *(volatile char *)(a + i);
        if (!dst[i]) return 1;
    }
    dst[i] = 0;
    return 1;
}

int user_string(u64 a, char *dst, int max) { return fetch_string(a, dst, max); }   /* (for other parts of the kernel) */

/* A path from a program: relative ones start at its folder (cwd); "." and ".." are worked out */
/* A path from a program: made whole (relative to its folder, . and ..).
   1 = fine, 0 = bad address, -1 = not allowed (another user's folder) */
static int path_resolve(const char *raw, const char *base, char *dst, int max);

/* --- Confined programs (C_SPAWN_CONFINED) ------------------------------------------
   For code that reads files from strangers: a hole in it must lead nowhere. Such a
   program computes, reads in three places and talks through the files it was given.
   Everything else is refused here, before any system call sees it. */
static int below(const char *path, const char *folder);
static int confined_reads(const char *path) {          /* the fonts and texts, the commands, what lies next to the program, and files in the folder it was given */
    const char *cwd = current->cwd;
    int l = (int)strlen(cwd);
    char own[128];
    int n = (int)strlen(current->path);
    while (n > 0 && current->path[n] != '/') n--;
    memcpy(own, current->path, n);
    own[n] = 0;
    if (below(path, "/system/fonts") || below(path, "/system/lang") || below(path, "/system/bin")) return 1;      /* (the commands: to start the file reader) */
    if ((below(own, "/system") || below(own, "/apps")) && below(path, own)) return 1;
    if (!(current->confined & C_SPAWN_FILES_HERE)) return 0;                /* no folder was given */
    if (l == 1) l = 0;                                                      /* "/": the files right in it */
    if (!lower_eq_n(path, cwd, l) || path[l] != '/' || !path[l + 1]) return 0;
    for (n = l + 1; path[n]; n++) if (path[n] == '/') return (current->confined & C_SPAWN_FOLDERS) != 0;
    return 1;
}
static int confined_may(u64 nr, u64 flags) {
    switch (nr) {
    case SYS_OPEN: return (flags & 3) == C_O_RDONLY && !(flags & (C_O_CREAT | C_O_TRUNC));
    case SYS_READ: case SYS_WRITE: case SYS_CLOSE: case SYS_FSTAT: case SYS_LSEEK: case SYS_GETDENTS64:
    case SYS_FCNTL: case SYS_DUP: case SYS_DUP2: case SYS_GETCWD: case SYS_MMAP: case SYS_MUNMAP: case SYS_BRK: case SYS_NANOSLEEP:
    case SYS_GETPID: case SYS_EXIT: case SYS_EXIT_GROUP: case SYS_UNAME: case SYS_GETTIMEOFDAY: case SYS_CLOCK_GETTIME:
    case SYS_SETTING_GET: case SYS_SYSINFO: case SYS_MEMINFO: case SYS_RANDOM: case SYS_READLINK: return 1;
    /* asking the system's commands (the file reader, /system/bin/open): it may start one confined like itself
       (see SYS_SPAWN_EX), talk to it through pipes and shared memory, wait for it and end it */
    case SYS_SPAWN_EX: case SYS_PIPE: case SYS_PIPE2: case SYS_WAIT4: case SYS_KILL: case SYS_SIGACTION: case SYS_FTRUNCATE: return 1;
    /* new shared memory: not for one a confined program started (the file reader): it only uses the memory it was
       given (it is not counted in its limit: a taken-over one could make memory for ever) */
    case SYS_MEMFD_CREATE: return !(current->confined & C_SPAWN_STARTED_CONFINED);
    }
    return 0;
}

/* Devices every Linux program expects: 0 = not one */
static int dev_kind(const char *path) {
    if (!strcmp(path, "/dev/null")) return FDEV_NULL;
    if (!strcmp(path, "/dev/zero")) return FDEV_ZERO;
    if (!strcmp(path, "/dev/urandom") || !strcmp(path, "/dev/random")) return FDEV_RANDOM;
    return 0;
}
static int fetch_path(u64 a, char *dst, int max) {
    char raw[256];
    if (!fetch_string(a, raw, sizeof(raw))) return 0;
    return path_resolve(raw, current->cwd[0] ? current->cwd : "/", dst, max);
}

/* The same for a path the kernel already has; relative ones start at base */
static int path_resolve(const char *raw, const char *base, char *dst, int max) {
    char t[400], *parts[48];
    int n = 0, k = 0, i = 0;
    if (raw[0] == '/') format(t, sizeof(t), "%s", raw);
    else format(t, sizeof(t), "%s/%s", base, raw);
    while (t[i]) {
        char *part;
        while (t[i] == '/') i++;
        if (!t[i]) break;
        part = t + i;
        while (t[i] && t[i] != '/') i++;
        if (t[i]) t[i++] = 0;
        if (!strcmp(part, ".")) continue;
        if (!strcmp(part, "..")) { if (n) n--; continue; }
        if (n < 48) parts[n++] = part;
    }
    if (!n) { format(dst, max, "/"); return !current->confined || confined_reads(dst) ? 1 : -1; }
    dst[0] = 0;
    for (i = 0; i < n && k < max - 2; i++) k += format(dst + k, max - k, "/%s", parts[i]);
    users_translate(dst, max);                          /* /documents: the signed-in user's own */
    linux_path(dst, max);                               /* /lib, /usr, /etc of Linux programs (linux.c) */
    if (users_denied(dst, process_sudo_now())) return -1;   /* someone else's folder */
    if (current->confined && !confined_reads(dst)) return -1;
    return 1;
}

static OpenFile *fd_get(int fd) { return fd >= 0 && fd < MAX_FILES && current->files[fd].used ? &current->files[fd] : 0; }
static int fd_free(void) {                              /* a free number for a new file, MAX_FILES = none */
    int fd = 3;
    while (fd < MAX_FILES && current->files[fd].used) fd++;
    return fd;
}
static int fd_nonblock(int fd) { OpenFile *o = fd_get(fd); return o && (o->flags & O_NONBLOCK_); }

static i64 sys_write(int fd, u64 buf, u64 n) {
    OpenFile *o;
    if (!user_ok(buf, n)) return -C_EFAULT;
    if ((o = fd_get(fd)) && o->pipe) return o->wend ? pipe_write(o->pipe, (const u8 *)buf, n) : -C_EBADF;
    if (o && o->dev) return n;                              /* /dev/null and friends swallow everything */
    if (o && o->chr) return chardev_rw_at(o->chr, buf, n, &o->pos, 1);
    if (o && o->sock) return sock_send(o->sock, (const u8 *)buf, n, 0, 0, 0);
    if ((fd == 1 || fd == 2) && !(o && o->node)) {        /* nothing given: into the system log */
        if (current->confined) return n;                    /* (but it could fill it: thrown away) */
        char line[200];
        u64 i = 0;
        while (i < n) {
            int k = 0;
            while (i < n && k < 190) {
                char c = *(volatile char *)(buf + i++);
                if (c == '\n') break;
                line[k++] = c;
            }
            line[k] = 0;
            if (k) klog("[%s] %s", current->name, line);
        }
        return n;
    }
    if (fd < 0 || fd >= MAX_FILES || !current->files[fd].used || !current->files[fd].node) return -C_EBADF;
    o = &current->files[fd];
    if (o->node->is_dir) return -C_EISDIR;
    if ((o->flags & 3) == C_O_RDONLY) return -C_EBADF;
    if (o->flags & C_O_APPEND) o->pos = o->node->size;
    if (node_write(o->node, o->pos, (const u8 *)buf, n) < 0) return -C_ENOMEM;
    o->pos += n;
    return n;
}

static i64 sys_read(int fd, u64 buf, u64 n) {
    OpenFile *o;
    if (!user_ok(buf, n)) return -C_EFAULT;
    if ((o = fd_get(fd)) && o->pipe) return o->wend ? -C_EBADF : pipe_read(o->pipe, (u8 *)buf, n);
    if (o && o->dev) return dev_read(o->dev, buf, n);
    if (o && o->chr) return chardev_rw_at(o->chr, buf, n, &o->pos, 0);
    if (o && o->sock) return sock_recv(o->sock, (u8 *)buf, n, 0, 0);
    if (fd == 0 && !(o && o->node)) return 0;
    if (fd < 0 || fd >= MAX_FILES || !current->files[fd].used || !current->files[fd].node) return -C_EBADF;
    o = &current->files[fd];
    if (o->node->is_dir) return -C_EISDIR;
    if (o->pos >= o->node->size) return 0;
    if (n > o->node->size - o->pos) n = o->node->size - o->pos;
    if (!node_load(o->node, o->pos, n)) return -C_EIO;   /* a big file read piece by piece: these pieces from the stick (busy: runs again) */
    memcpy((void *)buf, o->node->data + o->pos, n);
    o->pos += n;
    return n;
}

/* --- What programs may not touch --------------------------------------------------
   Everything asks here before it opens, writes, moves or deletes a file (path: whole, as
   fetch_path makes it).
   1. The system -- /system, /apps and /drivers with all in them, and the folders /users and
      /users/<name> themselves -- changes only with sudo. Reading is free.
   2. Secrets (passwords, keys) no program even opens, not with sudo either: the kernel uses
      them itself; the SSH keys only the SSH programs.
   3. /system/ssh belongs to the SSH service alone. */
static int below(const char *path, const char *folder) {   /* path is this folder or in it */
    int l = (int)strlen(folder);
    return lower_eq_n(path, folder, l) && (!path[l] || path[l] == '/');
}
static int path_system(const char *path) {               /* (the SDK's c_is_system_path says the same: change both) */
    const char *p;
    if (below(path, "/system") || below(path, "/apps") || below(path, "/drivers")) return 1;
    if (!below(path, "/users")) return 0;
    p = path + 6;                                       /* "/users", "/users/name" -- but not what is in it */
    if (*p) for (p++; *p && *p != '/'; p++) ;
    return !*p;
}

/* the person's own SSH key (and its ".tmp" while it is written): for signing in elsewhere */
static const char *user_key(int i, char *out, int max) {
    format(out, max, "/users/%s" C_SSH_USER_KEY, users_name(i));
    return out;
}
static int path_secret(const char *path) {
    static const char *const secret[] = {PREFS_FILE, PREFS_BACKUP, USERS_FILE, OLD_KEY_FILE, WIFI_FILE, 0};
    char key[96];
    for (int i = 0; secret[i]; i++) if (below(path, secret[i])) return 1;
    if (lower_eq_n(path, C_SSH_KEY_FILE, sizeof(C_SSH_KEY_FILE) - 1)) return !ssh_is_service(current->pid);
    for (int i = 0; i < users_count(); i++) {
        int l = (int)strlen(user_key(i, key, sizeof(key)));
        if (lower_eq_n(path, key, l) && strcmp(path + l, ".pub"))
            return strcmp(current->path, "/system/bin/ssh") && strcmp(current->path, "/system/bin/ssh-keygen") &&
                   strcmp(current->path, "/system/bin/scp") && strcmp(current->path, "/system/bin/ssh-copy-id");
    }
    return 0;
}
static int path_locked(const char *path) {               /* writing, making, deleting: not here */
    if (path_secret(path)) return 1;
    if (below(path, "/system/ssh")) return !ssh_is_service(current->pid);
    return path_system(path) && !process_sudo_now();
}
/* moving: a folder must not take a secret along to a place where nobody looks after it (so a
   person's documents stay where they are, with or without a key in them) */
static int path_fixed(const char *path) {
    char key[96];
    if (path_locked(path) || below("/system", path) || below("/users", path)) return 1;
    for (int i = 0; i < users_count(); i++) if (below(user_key(i, key, sizeof(key)), path)) return 1;
    return 0;
}

static i64 file_open(const char *path, int flags);
static i64 sys_open(u64 path_addr, int flags) {
    char path[256];
    { int fr = fetch_path(path_addr, path, sizeof(path)); if (fr <= 0) return fr < 0 ? -C_EACCES : -C_EFAULT; }
    return file_open(path, flags);
}

/* Open a whole path (already checked) -> fd */
static i64 file_open(const char *path, int flags) {
    Node *node;
    int fd, dev = dev_kind(path);
    if (dev) {                                          /* /dev/null, /dev/zero, /dev/urandom */
        fd = fd_free();
        if (fd == MAX_FILES) return -C_EMFILE;
        memset(&current->files[fd], 0, sizeof(OpenFile));
        current->files[fd].used = 1;
        current->files[fd].dev = dev;
        current->files[fd].flags = flags;
        return fd;
    }
    if (!memcmp(path, "/dev/", 5)) {                    /* a driver's device (chardev.c) */
        struct CharOpen *c;
        i64 r;
        fd = fd_free();
        if (fd == MAX_FILES) return -C_EMFILE;
        r = chardev_open(path, flags, &c);
        if (r == 0) {
            memset(&current->files[fd], 0, sizeof(OpenFile));
            current->files[fd].used = 1;
            current->files[fd].chr = c;
            current->files[fd].flags = flags;
            return fd;
        }
        if (r != -C_ENOENT) return r;
    }
    if ((flags & 0xC0) == 0xC0 && node_find(path)) return -C_EEXIST;   /* O_CREAT | O_EXCL */
    if (path_secret(path)) return -C_EACCES;
    if (((flags & 3) != C_O_RDONLY || (flags & (C_O_CREAT | C_O_TRUNC))) && path_locked(path)) return -C_EPERM;
    node = node_find(path);
    if (!node && (flags & C_O_CREAT)) node = node_create(path, 0);
    if (!node) return -C_ENOENT;
    if ((flags & C_O_DIRECTORY) && !node->is_dir) return -C_ENOTDIR;
    if (node->is_dir && (flags & 3) != C_O_RDONLY) return -C_EISDIR;
    if (!(flags & C_O_TRUNC) && !node_open_ready(node)) return -C_EIO;   /* (a big file: only ready to be read piece by piece) */   /* still on the stick: read it now (emptying needs no reading) */
    fd = fd_free();
    if (fd == MAX_FILES) return -C_EMFILE;
    if ((flags & C_O_TRUNC) && !node->is_dir) node_truncate(node, 0);
    current->files[fd].used = 1;
    current->files[fd].node = node;
    current->files[fd].pos = 0;
    current->files[fd].flags = flags;
    current->files[fd].list = node->is_dir ? node->child : 0;
    return fd;
}

/* Linux format: d_ino (8), d_off (8), d_reclen (2), d_type (1), d_name */
static i64 sys_getdents(int fd, u64 buf, u64 n) {
    OpenFile *o;
    u64 pos = 0;
    if (!user_ok(buf, n)) return -C_EFAULT;
    if (fd < 3 || fd >= MAX_FILES || !current->files[fd].used) return -C_EBADF;
    o = &current->files[fd];
    if (!o->node->is_dir) return -C_ENOTDIR;
    while (o->list) {
        int l = strlen(o->list->name);
        u64 size = (19 + l + 1 + 7) & ~7ull;
        u8 *d = (u8 *)buf + pos;
        if (pos + size > n) break;
        memset(d, 0, size);
        *(u64 *)d = (u64)o->list;
        *(u64 *)(d + 8) = pos + size;
        *(u16 *)(d + 16) = size;
        d[18] = o->list->is_dir ? 4 : 8;
        memcpy(d + 19, o->list->name, l);
        pos += size;
        o->list = o->list->next;
    }
    if (pos == 0 && o->list) return -C_EINVAL;
    return pos;
}

/* A network call that has to wait: sleep 2 ms, then run the same call again
   (its progress is kept in net_deadline / net_pending) */
static Frame *net_wait(Frame *f, u64 nr) {
    cur->wake = ticks + 2;
    cur->state = TS_WAITING;
    f->rip -= 2;
    f->rax = nr;
    return schedule(f);
}

/* Whose settings are "its own"? Only where the program lies counts, never its name (execve changes
   the path, not the name): /apps/<x>/... and /system/core/<x>/... own "x". Any other program gets
   "~<file>", which no app and not "system" can be: it keeps its own settings and touches no one's. */
static const char *prefs_owner(void) {
    static char own[40];
    static const char *const folders[] = {"/apps/", "/system/core/"};
    const char *path = current->path, *file = path;
    int i = 0;
    for (int k = 0; k < 2; k++) {
        int n = (int)strlen(folders[k]);
        if (memcmp(path, folders[k], n)) continue;
        for (path += n; path[i] && path[i] != '/' && path[i] != '.' && i < 31; i++) own[i] = path[i];
        own[i] = 0;
        if (path[i] == '/' && i > 0 && own[0] != '~' && strcmp(own, "system")) return own;    /* (those two are no app's) */
        break;                                              /* (a file right in /apps: no app's) */
    }
    for (const char *s = current->path; *s; s++) if (*s == '/' && s[1]) file = s + 1;
    own[0] = '~';
    for (i = 0; file[i] && file[i] != '.' && file[i] != '/' && i < 30; i++) own[i + 1] = file[i];
    own[i + 1] = 0;
    return own;
}

/* ---- syscall_dispatch's helpers: one larger call each, giving back what the call returns.
   fetch_path answers 1 fine, 0 bad address, -1 not allowed. A call that has to wait sets *wait
   (the dispatcher then puts the thread to sleep and runs the same call again later). ---- */

/* fstat(fd, stat*) */
static i64 sys_fstat(u64 a, u64 b) {
    if (a >= MAX_FILES || !current->files[a].used) return -C_EBADF;
    if (!user_ok(b, 144)) return -C_EFAULT;
    stat_fill(current->files[a].node, &current->files[a], b);
    return 0;
}

/* lseek(fd, offset, whence) */
static i64 sys_lseek(u64 a, u64 b, u64 c) {
    OpenFile *o = a < MAX_FILES ? fd_get((int)a) : 0;
    int memfile = o && o->chr && chardev_seekable(o->chr);     /* memory as a file (memfd) */
    if (a < 3 && !memfile) return -C_EBADF;
    if (!o || (!o->node && !memfile)) return o ? -29 /* ESPIPE */ : -C_EBADF;
    if (c == 0) o->pos = b;
    else if (c == 1) o->pos += b;
    else if (c == 2) o->pos = (memfile ? chardev_size(o->chr) : o->node->size) + b;
    return o->pos;
}

/* uname(utsname*): the system's name and version */
/* uname: Colibri apps hear "Colibri 0.7 ..."; a Linux program hears "Linux", with a kernel version whose
   calls Colibri's Linux layer has (pip, Python's platform, Java's os.name go by it: a Linux program
   runs here, and "Colibri" would make pip build every package from its source). The Colibri version
   stays in "version". */
static i64 sys_uname(u64 a) {
    static const char linux_release[] = "5.15.0-colibri";
    if (!user_ok(a, 390)) return -C_EFAULT;
    memset((void *)a, 0, 390);
    memcpy((void *)a, current->linux ? "Linux" : "Colibri", current->linux ? 6 : 8);
    memcpy((void *)(a + 65), "colibri", 8);
    if (current->linux) memcpy((void *)(a + 130), linux_release, sizeof(linux_release));
    else memcpy((void *)(a + 130), VERSION, sizeof(VERSION));
    if (current->linux) format((char *)(a + 195), 65, "#1 Colibri %s", VERSION);
    else memcpy((void *)(a + 195), VERSION, sizeof(VERSION));
    memcpy((void *)(a + 260), "x86_64", 7);
    return 0;
}

/* mkdir(path) */
static i64 sys_mkdir(u64 a) {
    char path[256];
    int fp_r;
    if ((fp_r = fetch_path(a, path, sizeof(path))) <= 0) return fp_r < 0 ? -C_EACCES : -C_EFAULT;
    if (node_find(path)) return -C_EEXIST;
    if (path_locked(path)) return -C_EPERM;
    return node_create(path, 1) ? 0 : -C_ENOENT;
}

/* unlink(path) */
static i64 sys_unlink(u64 a) {
    char path[256];
    Node *node;
    int fp_r;
    if ((fp_r = fetch_path(a, path, sizeof(path))) <= 0) return fp_r < 0 ? -C_EACCES : -C_EFAULT;
    if ((fp_r = (int)shm_unlink_path(path)) != 1) return fp_r;     /* /dev/shm: shared memory by name (shm.c) */
    node = node_find(path);
    if (node && path_locked(path)) return -C_EPERM;
    if (node && programs_using(path, 0)) {      /* a program that is open: */
        if (!process_sudo_now()) return -C_EBUSY;    /* without sudo: close it first */
        programs_using(path, 1);                /* with sudo: closed at once, out of memory */
    }
    return node ? node_delete(node) : -C_ENOENT;
}

/* gettimeofday / clock_gettime (realtime or monotonic): the time into dst, two u64 */
/* The programs' clocks without the kernel lock: asked all the time (a graphics driver ten times for each piece of
   work, browsers, games), and a call that waits for the lock waits for whatever holds it. Linux answers them
   without entering the kernel at all (vDSO); here they enter, but take no lock. Monotonic: from the processor
   counter, in ns. The date: the last one read with the lock (clock_fill), moved on by the monotonic clock. */
static volatile i64 wall_minus_mono_ns;         /* the date (ns since 1970) minus the monotonic clock; 0 = not known yet */
static int clock_fast(u64 nr, u64 a, u64 dst) {
    u64 ns;
    if (nr == SYS_CLOCK_GETTIME) {
        if (a != 0 && a != 1 && a != 4 && a != 5 && a != 6 && a != 7) return 0;   /* (REALTIME, MONOTONIC, _RAW, _COARSE x2, BOOTTIME) */
        if (!user_ok(dst, 16)) return 0;
        ns = time_ns();
        if (a == 0 || a == 5) { if (!wall_minus_mono_ns) return 0; ns += (u64)wall_minus_mono_ns; }
        ((u64 *)dst)[0] = ns / 1000000000ull;
        ((u64 *)dst)[1] = ns % 1000000000ull;
        return 1;
    }
    if (nr == SYS_GETTIMEOFDAY) {
        if (!a || !user_ok(a, 16) || !wall_minus_mono_ns) return 0;
        ns = time_ns() + (u64)wall_minus_mono_ns;
        ((u64 *)a)[0] = ns / 1000000000ull;
        ((u64 *)a)[1] = ns % 1000000000ull / 1000;
        return 1;
    }
    return 0;
}

static i64 clock_fill(u64 nr, u64 a, u64 dst) {
    Time t;
    u64 s;
    int y, m, day;
    if (nr == SYS_CLOCK_GETTIME && a == 1) {        /* CLOCK_MONOTONIC (the same as clock_fast) */
        u64 ns = time_ns();
        ((u64 *)dst)[0] = ns / 1000000000ull;
        ((u64 *)dst)[1] = ns % 1000000000ull;
        return 0;
    }
    clock_read(&t);                             /* local time */
    /* days since 1970 */
    y = t.year; m = t.month; day = t.day;
    if (m <= 2) { y--; m += 12; }
    s = (u64)(365 * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + day - 719469);
    s = s * 86400 + t.hour * 3600 + t.minute * 60 + t.second;
    {   /* (the date for clock_fast: whole seconds from the PC clock; kept steady unless it is off by more than 2 s) */
        i64 d = (i64)(s * 1000000000ull) - (i64)time_ns(), had = wall_minus_mono_ns;
        if (!had || d - had > 2000000000ll || had - d > 2000000000ll) wall_minus_mono_ns = d;
    }
    ((u64 *)dst)[0] = s;
    ((u64 *)dst)[1] = nr == SYS_CLOCK_GETTIME ? (ticks % 1000) * 1000000 : (ticks % 1000) * 1000;
    return 0;
}

/* pipe(fds*) / pipe2(fds*, flags) */
static i64 sys_pipe(u64 nr, u64 a, u64 b) {
    int fds[2] = {-1, -1}, k = 0;
    Pipe *pp;
    if (!user_ok(a, 8)) return -C_EFAULT;
    for (int fd = 3; fd < MAX_FILES && k < 2; fd++) if (!current->files[fd].used) fds[k++] = fd;
    if (k < 2) return -C_EMFILE;
    if (!(pp = pipe_new(PIPE_SIZE))) return -C_ENOMEM;
    for (k = 0; k < 2; k++) {
        OpenFile *o = &current->files[fds[k]];
        memset(o, 0, sizeof(*o));
        o->used = 1;
        o->pipe = pp;
        o->wend = k;
        o->flags = (nr == SYS_PIPE2 ? (int)b : 0) & (O_NONBLOCK_ | 0x80000);   /* (and O_CLOEXEC: kept as LX_O_CLOEXEC, loader.c) */
    }
    ((int *)a)[0] = fds[0];
    ((int *)a)[1] = fds[1];
    return 0;
}

/* dup(fd) / dup2(fd, to) */
static i64 sys_dup(u64 nr, u64 a, u64 b) {
    int to = -1;
    OpenFile *o = fd_get(a);
    if (!o) return -C_EBADF;
    if (nr == SYS_DUP) { for (int fd = 0; fd < MAX_FILES; fd++) if (!current->files[fd].used) { to = fd; break; } }
    else to = (int)b;
    if (to < 0 || to >= MAX_FILES) return to < 0 ? -C_EMFILE : -C_EBADF;
    if (to == (int)a) return to;
    if (current->files[to].used) file_close(&current->files[to]);
    current->files[to] = *o;
    current->files[to].flags &= ~0x80000;           /* the copy stays open at execve (as Linux: FD_CLOEXEC is the fd's, not the file's) */
    file_ref(o);
    return to;
}

/* fcntl(fd, cmd, arg): only what commands need, the O_NONBLOCK flag */
static i64 sys_fcntl(u64 a, u64 b, u64 c) {
    OpenFile *o = fd_get(a);
    if (!o) return -C_EBADF;
    if (b == 3) {                                   /* F_GETFL (close-at-exec is no file flag) */
        int mode = o->pipe ? (o->wend ? C_O_WRONLY : C_O_RDONLY) : o->sock || o->chr ? C_O_RDWR : o->flags & 3;
        return (o->flags & ~0x80000 & ~3) | mode;   /* (a pipe's end, a socket: how it may be used; fdopen asks) */
    }
    if (b == 4) { o->flags = (o->flags & ~O_NONBLOCK_) | ((int)c & O_NONBLOCK_); return 0; }   /* F_SETFL */
    if (b == 1) return (o->flags & 0x80000) ? 1 : 0;   /* F_GETFD: FD_CLOEXEC (kept as LX_O_CLOEXEC, loader.c) */
    if (b == 2) { o->flags = c & 1 ? o->flags | 0x80000 : o->flags & ~0x80000; return 0; }   /* F_SETFD */
    if (b == 0 || b == 1030) {                      /* F_DUPFD, F_DUPFD_CLOEXEC: a copy at the lowest free number >= c */
        int to = (int)c;
        while (to < MAX_FILES && current->files[to].used) to++;
        if (to >= MAX_FILES) return -C_EMFILE;
        current->files[to] = *o;
        file_ref(o);
        current->files[to].flags = b == 1030 ? o->flags | 0x80000 : o->flags & ~0x80000;
        return to;
    }
    if (b == 5 || b == 36) {                        /* F_GETLK, F_OFD_GETLK: nobody else holds a lock (SQLite asks) */
        if (!user_ok(c, 32)) return -C_EFAULT;
        *(short *)c = 2;                            /* l_type = F_UNLCK */
        return 0;
    }
    return 0;                                       /* locks (F_SETLK ...) and the rest: one program a file, nothing to do */
}

/* ioctl(fd, request, arg): the terminal calls on a Terminal pipe */
static i64 sock_ioctl(Sock *s, u64 cmd, u64 arg);     /* sock.c */

static i64 sys_ioctl(u64 a, u64 b, u64 c) {
    OpenFile *o = fd_get(a);
    Pipe *pp = o ? o->pipe : 0;
    if (!o) return -C_EBADF;
    if (b == 0x5421) {                              /* FIONBIO: wait or not, for any file (Python sets it on sockets) */
        if (!user_ok(c, 4)) return -C_EFAULT;
        o->flags = *(int *)c ? o->flags | O_NONBLOCK_ : o->flags & ~O_NONBLOCK_;
        return 0;
    }
    if (b == 0x5451 || b == 0x5450) {               /* FIOCLEX, FIONCLEX: close at execve or not */
        o->flags = b == 0x5451 ? o->flags | 0x80000 : o->flags & ~0x80000;   /* (LX_O_CLOEXEC, loader.c) */
        return 0;
    }
    if (o->sock) return sock_ioctl(o->sock, b, c);  /* FIONREAD & co (sock.c) */
    if (b == 0x541B && pp) {                        /* FIONREAD: bytes waiting in a pipe */
        if (!user_ok(c, 4)) return -C_EFAULT;
        *(int *)c = (int)pp->count;
        return 0;
    }
    if (o->chr) return chardev_ioctl(o->chr, b, c);    /* a driver's device */
    if (b == 0x5490 && pp) { pp->tty = 1; return 0; }  /* Colibri: "this pipe is a terminal" (the Terminal says so) */
    if (!pp || !pp->tty) return -C_ENOTTY;
    if (b == 0x5401) {                              /* TCGETS: the kernel's struct termios is 36 bytes (glibc */
        if (!user_ok(c, 36)) return -C_EFAULT;      /* keeps exactly that much room: more breaks its stack) */
        memset((void *)c, 0, 36);
        ((u32 *)c)[3] = pp->lflag;
        return 0;
    }
    if (b == 0x5402 || b == 0x5403 || b == 0x5404) {   /* TCSETS(W/F) */
        if (!user_ok(c, 16)) return -C_EFAULT;
        pp->lflag = ((u32 *)c)[3];
        return 0;
    }
    if (b == 0x5413) {                              /* TIOCGWINSZ */
        if (!user_ok(c, 8)) return -C_EFAULT;
        ((u16 *)c)[0] = pp->rows;
        ((u16 *)c)[1] = pp->cols;
        ((u16 *)c)[2] = ((u16 *)c)[3] = 0;
        return 0;
    }
    if (b == 0x5414) {                              /* TIOCSWINSZ */
        if (!user_ok(c, 8)) return -C_EFAULT;
        pp->rows = ((u16 *)c)[0];
        pp->cols = ((u16 *)c)[1];
        return 0;
    }
    return -C_EINVAL;
}

/* A program this one started that has ended: that one (pid > 0) or any (pid 0 and below: Colibri has no
   process groups). Its pid (and exit code), forgotten when reap; 0 = none ended yet, but one still runs;
   -ECHILD = there is none. For wait4 here and waitid (linux.c). */
static int child_ended(int pid, int reap, int *code) {
    for (int k = 0; k < 32; k++)
        if (exits[k].pid && exits[k].parent == current->pid && (pid <= 0 || exits[k].pid == pid)) {
            int got = exits[k].pid;
            *code = exits[k].code;
            if (reap) exits[k].pid = 0;
            return got;
        }
    for (int i = 0; i < MAX_PROCS; i++)
        if (procs[i].state != PS_FREE && procs[i].state != PS_DEAD && procs[i].parent == current->pid &&
            (pid <= 0 || procs[i].pid == pid)) return 0;
    return -C_ECHILD;
}

/* wait4(pid, status*, options): wait for a program it started (child_ended). WNOHANG: 0 when none ended yet. */
static i64 sys_wait4(u64 a, u64 b, u64 c, int *wait) {
    int code, got;
    if (b && !user_ok(b, 4)) return -C_EFAULT;
    got = child_ended((int)a, 1, &code);
    if (got > 0 && b) *(int *)b = (code & 0xFF) << 8;
    if (!got && !(c & 1)) *wait = 1;                /* (not WNOHANG: look again soon) */
    return got;
}

/* getcwd(buf, size) */
static i64 sys_getcwd(u64 a, u64 b) {
    int n = strlen(current->cwd[0] ? current->cwd : "/") + 1;
    if (!user_ok(a, b) || (u64)n > b) return -C_EFAULT;
    memcpy((void *)a, current->cwd[0] ? current->cwd : "/", n);
    return n;
}

/* chdir(path) */
static i64 sys_chdir(u64 a) {
    char path[256];
    Node *node;
    int fp_r;
    if ((fp_r = fetch_path(a, path, sizeof(path))) <= 0) return fp_r < 0 ? -C_EACCES : -C_EFAULT;
    node = node_find(path);
    if (!node) return -C_ENOENT;
    if (!node->is_dir) return -C_ENOTDIR;
    format(current->cwd, sizeof(current->cwd), "%s", path);
    return 0;
}

/* rename(from, to) */
static i64 sys_rename(u64 a, u64 b) {
    char from[256], to[256];
    Node *node;
    int fp_r;
    if ((fp_r = fetch_path(a, from, sizeof(from))) <= 0 || (fp_r = fetch_path(b, to, sizeof(to))) <= 0) return fp_r < 0 ? -C_EACCES : -C_EFAULT;
    if (!(node = node_find(from))) return -C_ENOENT;
    if (path_fixed(from) || path_locked(to)) return -C_EPERM;
    return node_rename(node, to);
}

/* kill(pid): end a program, if this one may */
static i64 sys_kill(u64 a) {
    if (!proc_find(a) || proc_find(a)->kernel) return -C_EINVAL;
    if (current->confined && proc_find(a)->parent != current->pid) return -C_EPERM;   /* only what it started itself */
    if ((int)a != current->pid && process_is_system(proc_find(a)) && !started_by(proc_find(a), current->pid) &&
        !process_sudo_now()) return -C_EPERM;   /* Colibri's own: only with the password */
    klog("%s ends %s (%d)", current->name, proc_find(a)->name, (int)a);
    process_kill(a, 0);
    return 0;
}

/* window_new(w, h, title, buffer*) */
static i64 sys_window_new(u64 a, u64 b, u64 c, u64 d) {
    char title[64];
    u64 buf = 0;
    i64 ret;
    if (!fetch_string(c, title, sizeof(title)) || !user_ok(d, 8)) return -C_EFAULT;
    ret = window_create(current->pid, a, b, title, &buf);
    if (ret >= 0) *(u64 *)d = buf;
    return ret;
}

/* window_resize(id, w, h, buffer*) */
static i64 sys_window_resize(u64 a, u64 b, u64 c, u64 d) {
    u64 buf = 0;
    i64 ret;
    if (!user_ok(d, 8)) return -C_EFAULT;
    ret = window_resize(current->pid, a, b, c, &buf);
    if (ret >= 0) *(u64 *)d = buf;
    return ret;
}

/* event(CEvent*, timeout): the next input event, 1 if there was one */
static i64 sys_event(u64 a, u64 b, int *wait) {
    if (!user_ok(a, sizeof(CEvent))) return -C_EFAULT;
    if (cur->waits_event && cur->wake && ticks >= cur->wake) b = 0;  /* timeout over */
    if (current->q_head == current->q_tail && b) {
        /* wait: put to sleep and continue exactly here later */
        cur->waits_event = 1;
        cur->wake = b == (u64)-1 ? 0 : ticks + b;
        cur->state = TS_WAITING;
        *wait = 1;
        return 0;
    }
    cur->waits_event = 0;
    cur->wake = 0;
    if (current->q_head == current->q_tail) return 0;
    *(CEvent *)a = current->q[current->q_head];
    current->q_head = (current->q_head + 1) % 64;
    return 1;
}

/* capture(what, id, CCapture*): seeing the screen (capture.c) */
static i64 sys_capture(u64 a, u64 b, u64 c) {
    char text[48] = "";
    int bar = is_core_program(current, "capture"), core = path_starts(current->path, "/system/core/");
    CCapture *c_ = (CCapture *)c;
    if (a == C_CAP_LIST) return user_ok(c, C_CAPTURES * sizeof(CCaptureUse)) ? capture_list((CCaptureUse *)c) : -C_EFAULT;
    if (a == C_CAP_ASK) return fetch_string(b, text, sizeof(text)) ? capture_ask(current->pid, text, bar) : -C_EFAULT;
    if ((a == C_CAP_STATE || a == C_CAP_FRAME || a == C_CAP_AREA || (a == C_CAP_ANSWER && b)) && !user_ok(c, sizeof(CCapture))) return -C_EFAULT;
    if (a == C_CAP_FRAME) {
        CCapture now;
        i64 ret = capture_syscall(current->pid, C_CAP_STATE, (int)b, text, &now, bar, core);
        if (ret < 0) return ret;
        if (ret == C_CAPTURE_ON && !user_ok((u64)c_->pixels, (u64)now.w * now.h * 4)) return -C_EFAULT;
    }
    return capture_syscall(current->pid, (int)a, (int)b, text, c_, bar, core);
}

/* notify(text, length): a message box from a program */
static i64 sys_notify(u64 a, u64 b) {
    char t[256];
    if (b == 0 || b > 255 || !user_ok(a, b)) return -C_EFAULT;
    memcpy(t, (void *)a, b);
    t[b] = 0;
    notify_from_program(current->path, current->name, t);
    return 0;
}

/* dns(name, ip*, timeout) */
static i64 sys_dns(u64 a, u64 b, u64 c, int *wait) {
    char name[128];
    u32 ip = 0;
    int r;
    if (!net_allowed(current->path)) return -C_EACCES;         /* Privacy: no network for it */
    if (!fetch_string(a, name, sizeof(name)) || !user_ok(b, 4)) { current->net_deadline = 0; return -C_EFAULT; }
    net_service();
    if (!current->net_deadline) current->net_deadline = ticks + (c ? c : 5000);
    r = net_dns(name, &ip);
    if (r == 0 && ticks < current->net_deadline) { *wait = 1; return 0; }
    current->net_deadline = 0;
    if (r > 0) { *(u32 *)b = ip; return 0; }
    return r < 0 ? r : -C_ETIMEDOUT;
}

/* tcp_connect(ip, port, timeout): the connection's handle */
static i64 sys_tcp_connect(u64 a, u64 b, u64 c, int *wait) {
    int st;
    if (!net_allowed(current->path)) return -C_EACCES;         /* Privacy: no network for it */
    net_service();
    if (!current->net_deadline) {
        int h = net_tcp_open(current->pid, (u32)a, (int)b);
        if (h < 0) return h;
        current->net_pending = h;
        current->net_deadline = ticks + (c ? c : 10000);
    }
    st = net_tcp_status(current->pid, current->net_pending);
    if (st == 0 && ticks < current->net_deadline) { *wait = 1; return 0; }
    current->net_deadline = 0;
    if (st == 1) return current->net_pending;
    net_tcp_close(current->pid, current->net_pending);
    return st < 0 ? st : -C_ETIMEDOUT;
}

/* tcp_send(handle, data, length, no_wait) */
static i64 sys_tcp_send(u64 a, u64 b, u64 c, u64 d, int *wait) {
    int n = c > MAX_SYSCALL_TEXT ? MAX_SYSCALL_TEXT : (int)c;
    i64 ret;
    if (!user_ok(b, (u64)n)) return -C_EFAULT;
    net_service();
    ret = net_tcp_send(current->pid, (int)a, (const u8 *)b, n);
    if (ret == 0 && n > 0 && !d) {                  /* buffer full: wait a bit */
        if (!current->net_deadline) current->net_deadline = ticks + 30000;
        if (ticks < current->net_deadline) { *wait = 1; return 0; }
        ret = -C_ETIMEDOUT;
    }
    current->net_deadline = 0;
    return ret;
}

/* tcp_recv(handle, buffer, size, timeout) */
static i64 sys_tcp_recv(u64 a, u64 b, u64 c, u64 d, int *wait) {
    int n = c > MAX_SYSCALL_TEXT ? MAX_SYSCALL_TEXT : (int)c;
    i64 ret;
    if (!user_ok(b, (u64)n)) return -C_EFAULT;
    net_service();
    ret = net_tcp_recv(current->pid, (int)a, (u8 *)b, n);
    if (ret == 0 && d) {
        if (!current->net_deadline) current->net_deadline = ticks + d;
        if (ticks < current->net_deadline) { *wait = 1; return 0; }
    }
    current->net_deadline = 0;
    return ret;
}

/* ssh(what, CSsh* or code) */
static i64 sys_ssh(u64 a, u64 b) {
    char code[80] = "";                             /* (or a key, C_SSH_FORGET) */
    if (a == C_SSH_INFO && !user_ok(b, sizeof(CSsh))) return -C_EFAULT;
    if ((a == C_SSH_CHECK_CODE || a == C_SSH_FORGET) && !fetch_string(b, code, sizeof(code))) return -C_EFAULT;
    return ssh_syscall(current->pid, (int)a, (CSsh *)b, code, process_sudo_now());
}

/* ping(ip, timeout, ttl, CPingResult*): the time in ms */
static i64 sys_ping(u64 a, u64 b, u64 c, u64 d, int *wait) {
    u32 from = 0;
    int kind = 0, r;
    if (!net_allowed(current->path)) return -C_EACCES;         /* Privacy: no network for it */
    net_service();
    if (d && !user_ok(d, sizeof(CPingResult))) return -C_EFAULT;
    if (!current->net_deadline) {
        int s = net_ping_start_ttl((u32)a, (int)c);            /* c: ttl (traceroute), 0 = normal */
        if (s < 0) return -C_ENETUNREACH;
        current->net_pending = s;
        current->net_deadline = ticks + (b ? b : 2000);
    }
    r = net_ping_result_ex(current->net_pending, &from, &kind);
    if (r < 0 && ticks < current->net_deadline) { *wait = 1; return 0; }
    current->net_deadline = 0;
    if (r >= 0 && d) { ((CPingResult *)d)->from = from; ((CPingResult *)d)->kind = kind; }
    return r < 0 ? -C_ETIMEDOUT : r;
}

/* spawn(path, argument) */
static i64 sys_spawn(u64 a, u64 b) {
    char path[256], arg[256];
    int fp_r;
    if ((fp_r = fetch_path(a, path, sizeof(path))) <= 0) return fp_r < 0 ? -C_EACCES : -C_EFAULT;
    if (b && !fetch_string(b, arg, sizeof(arg))) return -C_EFAULT;
    return process_start_with(path, b ? arg : 0);
}

/* sysinfo(CSysInfo*) */
static i64 sys_sysinfo(u64 a) {
    CSysInfo *i = (CSysInfo *)a;
    if (!user_ok(a, sizeof(CSysInfo))) return -C_EFAULT;
    memset(i, 0, sizeof(*i));
    i->mem_total = memory_total();
    i->mem_free = memory_free();
    i->uptime_ms = ticks;
    i->screen_w = screen_w;
    i->screen_h = screen_h;
    i->processes = process_count();
    memcpy(i->cpu, cpu_name, 49);
    memcpy(i->version, VERSION, sizeof(VERSION));
    return 0;
}

/* meminfo(CMemInfo*): where the working memory goes */
static i64 sys_meminfo(u64 a) {
    CMemInfo *m = (CMemInfo *)a;
    u64 used;
    if (!user_ok(a, sizeof(CMemInfo))) return -C_EFAULT;
    memset(m, 0, sizeof(*m));
    m->total = memory_total();
    m->free = memory_free();
    m->files = files_memory();
    {                                                   /* files read at the start lie where the firmware put them,
                                                           outside the memory Colibri hands out: count them in */
        u64 fa = fa_used();
        if (m->files > fa) m->total += m->files - fa;
    }
    for (int i = 0; i < MAX_PROCS; i++)
        if (procs[i].state != PS_FREE && !procs[i].kernel) m->programs += (procs[i].pages + vm_pages(procs[i].vm)) * PAGE_SIZE;
    m->shared = memory_shared();
    m->zipped = zip_pages() * PAGE_SIZE;
    m->zipped_size = zip_bytes();
    used = m->total - m->free;
    m->system = used > m->programs + m->files + m->zipped_size ? used - m->programs - m->files - m->zipped_size : 0;
    return 0;
}

/* update(what, CUpdate*): looking is for everyone, updating needs sudo (or the setup on its first run) */
static i64 sys_update(u64 a, u64 b) {
    static CUpdate u;
    i64 ret;
    if (!user_ok(b, sizeof(CUpdate))) return -C_EFAULT;
    if (a && !process_sudo_now() && !setup_first_run()) return -C_EPERM;
    ret = a ? update_run(&u) : update_look(&u);
    if (ret != -C_EAGAIN) memcpy((void *)b, &u, sizeof(u));
    return ret;
}

/* user_add / user_delete / user_rights / user_password (name, ...): only with sudo */
static i64 sys_user_change(u64 nr, u64 a, u64 b, u64 c) {
    char name[40], pw[130];
    i64 ret;
    if (!process_sudo_now()) return -C_EPERM;   /* only with sudo */
    if (!fetch_string(a, name, sizeof(name))) return -C_EFAULT;
    pw[0] = 0;
    if ((nr == SYS_USER_ADD || nr == SYS_USER_PASSWORD) && b && !fetch_string(b, pw, sizeof(pw))) return -C_EFAULT;
    if (nr == SYS_USER_ADD) ret = users_add(name, pw[0] ? pw : 0, (u32)c);
    else if (nr == SYS_USER_DELETE) ret = users_delete(name, (int)b);
    else if (nr == SYS_USER_RIGHTS) ret = users_set_rights(name, (u32)b);
    else ret = users_set_password(name, pw[0] ? pw : 0);
    memset(pw, 0, sizeof(pw));
    return ret;
}

/* sudo(password, new password) */
static i64 sys_sudo(u64 a, u64 b) {
    char pw[130], npw[130];
    int has_pw = a && fetch_string(a, pw, sizeof(pw)), has_new = b && fetch_string(b, npw, sizeof(npw));
    i64 ret = sudo_call(&current->sudo_until, has_pw ? pw : 0, has_new ? npw : 0);
    memset(pw, 0, sizeof(pw));
    memset(npw, 0, sizeof(npw));
    return ret;
}

/* pref_get(key, buffer, size): one of the program's own settings */
static i64 sys_pref_get(u64 a, u64 b, u64 c) {
    char key[48];
    if (!fetch_string(a, key, sizeof(key)) || c > 256 || !user_ok(b, c)) return -C_EFAULT;
    return prefs_syscall_get(prefs_owner(), key, (void *)b, (int)c);
}

/* pref_set(key, type, data, length) */
static i64 sys_pref_set(u64 a, u64 b, u64 c, u64 d) {
    char key[48];
    i64 ret;
    if (!fetch_string(a, key, sizeof(key)) || d > 256 || !user_ok(c, d)) return -C_EFAULT;
    /* the first-start setup may set up the system (before that there is nothing to protect) */
    ret = prefs_syscall_set(prefs_owner(), process_sudo_now() ||
                            setup_first_run(),
                            key, (int)b, (const void *)c, (int)d);
    if (ret >= 0 && !strcmp(key, "system.setup_done")) users_ensure();   /* the setup is done: the first user */
    return ret;
}

/* pref_list(index, name*): the setting's type */
static i64 sys_pref_list(u64 a, u64 b) {
    int type;
    i64 ret;
    if (!user_ok(b, 48)) return -C_EFAULT;
    ret = prefs_entry((int)a, (char *)b, &type);
    if (ret == 0) ret = type;
    return ret;
}

/* spawn_ex(CSpawn*): start a command: arguments, its 0/1/2, sudo, folder */
static i64 sys_spawn_ex(u64 a) {
    CSpawn sp;
    StartSetup st;
    char path[256], cwd[256], strs[2048];
    const char *argv[MAX_ARGS];
    int argc = 0, used = 0, fp_r;
    if (!user_ok(a, sizeof(CSpawn))) return -C_EFAULT;
    memset(&st, 0, sizeof(st));                         /* (fields it does not set, e.g. extra, are empty) */
    sp = *(CSpawn *)a;
    if ((fp_r = fetch_path((u64)sp.path, path, sizeof(path))) <= 0) return fp_r < 0 ? -C_EACCES : -C_EFAULT;
    if (sp.argc < 0 || sp.argc > MAX_ARGS || (sp.argc && !user_ok((u64)sp.argv, sp.argc * 8ull))) return -C_EINVAL;
    for (; argc < sp.argc; argc++) {
        u64 s = (u64)sp.argv[argc];
        if (used >= (int)sizeof(strs) - 1 || !fetch_string(s, strs + used, sizeof(strs) - used)) break;
        argv[argc] = strs + used;
        used += strlen(strs + used) + 1;
    }
    if (argc < sp.argc) return -C_E2BIG;
    if (!argc) { argv[0] = path; argc = 1; }
    if (current->confined) {
        /* A confined program may start a command of the system's (/system/bin), confined like itself: the
           same folder, never more rights, never sudo. That one may start nothing more, and three at a time at most
           (a viewer: the reader of its file, the one every program has for c_file_type, one more) */
        int mine = 0;
        for (int i = 0; i < MAX_PROCS; i++) if (procs[i].parent == current->pid && procs[i].state != PS_FREE && procs[i].state != PS_DEAD) mine++;
        if (!below(path, "/system/bin") || (current->confined & C_SPAWN_STARTED_CONFINED) || mine >= 3) return -C_EPERM;
        sp.flags = C_SPAWN_CONFINED | (sp.flags & current->confined & C_SPAWN_FOLDERS);
        sp.cwd = 0;
        if (sp.memory_mb <= 0 || sp.memory_mb > 1024) sp.memory_mb = 1024;
    }
    st.from = current;
    st.fds[0] = sp.fd_in;
    st.fds[1] = sp.fd_out;
    st.fds[2] = sp.fd_err;
    st.sudo = sp.flags & C_SPAWN_SUDO;
    st.confined = sp.flags & C_SPAWN_CONFINED ? sp.flags & (C_SPAWN_CONFINED | C_SPAWN_FOLDERS) : 0;
    st.memory = (u64)(sp.memory_mb > 0 && sp.memory_mb < 1 << 20 ? sp.memory_mb : 256) << 20;
    st.cwd = 0;
    if (current->confined) st.confined |= C_SPAWN_STARTED_CONFINED | (current->confined & C_SPAWN_FILES_HERE);   /* (its folder: the starter's) */
    if (sp.cwd) {
        if ((fp_r = fetch_path((u64)sp.cwd, cwd, sizeof(cwd))) <= 0) return fp_r < 0 ? -C_EACCES : -C_EFAULT;
        st.cwd = cwd;
        if (st.confined) st.confined |= C_SPAWN_FILES_HERE;
    }
    return process_start_args(path, argc, argv, &st);
}

/* sudo_ticket(0 or password or -1): the sudo command. (0) = does this window still have a yes?
   (password) = check it. A yes counts 5 minutes for this window only (its session). */
static i64 sys_sudo_ticket(u64 a) {
    Process *leader = proc_find(session_of(current));
    int is_sudo = !strcmp(current->path, "/system/bin/sudo"), is_leader = leader == current;
    char pw[130];
    i64 ret;
    if (!is_sudo && !is_leader) return -C_EPERM;
    if (a == (u64)-1) { if (leader) leader->sudo_ticket = 0; current->sudo_until = 0; return 0; }   /* sudo -k */
    if (!sudo_has_password()) { current->sudo_until = ticks + 5 * 60 * 1000; return 0; }       /* none set: nothing to protect */
    if (!a) {
        if (leader && leader->sudo_ticket > ticks) { current->sudo_until = leader->sudo_ticket; return 0; }
        return -C_EPERM;
    }
    if (!fetch_string(a, pw, sizeof(pw))) return -C_EFAULT;
    current->sudo_until = 0;
    ret = sudo_call(&current->sudo_until, pw, 0);
    memset(pw, 0, sizeof(pw));
    if (ret == 0 && leader) leader->sudo_ticket = current->sudo_until;
    return ret;
}

/* ---- The calls by group. syscall_dispatch handles the POSIX-like file and program calls and hands
   the rest to other_calls (windows and desktop, network, system, administration), then to linux.c.
   Each group gives back 0 for a call that is not one of its own. ---- */

/* Administration: disks, installing, updates, hardware, users, power, sudo */
static Frame *admin_calls(Frame *f, u64 nr, u64 a, u64 b, u64 c, u64 d) {
    i64 ret = -C_ENOSYS;
    switch (nr) {
    case SYS_DISKS:
        if (d <= 0 || d > 262144 || !user_ok(c, d)) { ret = -C_EFAULT; break; }
        ret = disks_syscall((int)(a & 0xFF), (int)(a >> 8), b, (char *)c, (int)d, process_sudo_now());
        break;
    case SYS_INSTALL:              /* only the setup on its first run, or with sudo: it changes the SSD */
        if (d < 0 || d > MAX_SYSCALL_TEXT || (d && !user_ok(c, d))) { ret = -C_EFAULT; break; }
        if (!process_sudo_now() && !setup_first_run()) { ret = -C_EPERM; break; }
        ret = install_syscall((int)(a & 0xFF), (int)(a >> 8), b, (char *)c, (int)d);
        break;
    case SYS_UPDATE: ret = sys_update(a, b); break;
    case SYS_CORES:
        if (a == 0 && !user_ok(b, sizeof(CCoreInfo))) { ret = -C_EFAULT; break; }
        ret = cores_syscall((int)a, b, c);
        break;
    case SYS_DEVICES:
        if (c <= 0 || c > MAX_SYSCALL_TEXT || !user_ok(b, c)) { ret = -C_EFAULT; break; }
        ret = usb_devices_syscall((int)a, (char *)b, (int)c, process_sudo_now() ||
                                  setup_first_run());
        break;
    case SYS_POWER_LATER:
        if ((long)a != -1 && !process_sudo_now()) { ret = -C_EPERM; break; }
        ret = compositor_power_later((int)(long)a, (int)b);
        break;
    case SYS_HARDWARE:
        if (b <= 0 || b > 64 || !user_ok(a, (u64)b * sizeof(CHwDevice))) { ret = -C_EFAULT; break; }
        ret = hardware_list((CHwDevice *)a, (int)b);
        break;
    case SYS_USERS:
        if (b <= 0 || b > 16 || !user_ok(a, (u64)b * sizeof(CUser))) { ret = -C_EFAULT; break; }
        ret = users_list((CUser *)a, (int)b);
        break;
    case SYS_USER_ADD: case SYS_USER_DELETE: case SYS_USER_RIGHTS: case SYS_USER_PASSWORD:
        ret = sys_user_change(nr, a, b, c);
        break;
    case SYS_RESET_PC:
        if (!process_sudo_now()) { ret = -C_EPERM; break; }   /* no password set: nothing to protect */
        klog("%s resets the PC", current->name);
        system_reset();
        break;
    case SYS_BATTERY:
        if (!a) { battery_retry(); ret = 0; break; }
        if (!user_ok(a, sizeof(CBattery))) { ret = -C_EFAULT; break; }
        battery_get((CBattery *)a);
        ret = 0;
        break;
    case SYS_SOUND: ret = sound_syscall(a, b, c); break;
    case SYS_HW_SENSORS:
        if (b <= 0 || b > 32 || !user_ok(a, (u64)b * sizeof(CHwSensor))) { ret = -C_EFAULT; break; }
        ret = hardware_sensors((CHwSensor *)a, (int)b);
        break;
    case SYS_GPU:
        if (c <= 0 || c > MAX_SYSCALL_TEXT || !user_ok(b, c)) { ret = -C_EFAULT; break; }
        ret = gpu_syscall((int)a, (char *)b, (int)c, process_sudo_now());
        break;
    case SYS_REBOOT:
        /* only the taskbar may restart the PC -- or a program after sudo, or the setup (after installing) */
        if (!is_core_program(current, "taskbar") && !process_sudo_now() && !setup_first_run()) { ret = -C_EPERM; break; }
        power_down(1);
        break;
    case SYS_SUDO: ret = sys_sudo(a, b); break;
    case SYS_POWEROFF:
        /* the taskbar (its menu) may switch off -- other programs only after sudo */
        if (!is_core_program(current, "taskbar") && !process_sudo_now()) { ret = -C_EPERM; break; }
        klog("%s switches the PC off", current->name);
        power_down(0);
        break;
    case SYS_CRASH:                                 /* a: 0 kernel, 1 hang, 2 mce, 3 ram, 4 gpu, 5 corrected, 6 nmi */
        if (!process_sudo_now()) { ret = -C_EPERM; break; }
        ret = guard_simulate((int)a, current->name);    /* guard.c: the fault simulator */
        break;
    case SYS_DISK_INFO:
        if (!user_ok(a, sizeof(CDiskInfo))) { ret = -C_EFAULT; break; }
        ret = guard_disk_info((CDiskInfo *)a);
        break;
    case SYS_SUDO_TICKET: ret = sys_sudo_ticket(a); break;
    default:
        return 0;
    }
    f->rax = ret;
    return f;
}

/* System: starting programs, settings, system info */
static Frame *system_calls(Frame *f, u64 nr, u64 a, u64 b, u64 c, u64 d) {
    i64 ret = -C_ENOSYS;
    switch (nr) {
    case SYS_SPAWN: ret = sys_spawn(a, b); break;
    case SYS_SETTING_GET: ret = setting_get(a); break;
    case SYS_SETTING_SET: setting_set(a, b); ret = 0; break;
    case SYS_SYSINFO: ret = sys_sysinfo(a); break;
    case SYS_MEMINFO: ret = sys_meminfo(a); break;
    case SYS_PROCESSES:
        if (b > 64 || !user_ok(a, b * sizeof(CProcess))) { ret = -C_EFAULT; break; }
        ret = process_list((CProcess *)a, b);
        break;
    case SYS_RANDOM:
        if (b > 4096 || (b && !user_ok(a, b))) { ret = -C_EFAULT; break; }
        random_bytes((void *)a, b);
        ret = 0;
        break;
    case SYS_GAME_MODE:
        ret = game_mode_syscall(current->pid, (int)(long)a, process_sudo_now());
        break;
    case SYS_PREF_GET: ret = sys_pref_get(a, b, c); break;
    case SYS_PREF_SET: ret = sys_pref_set(a, b, c, d); break;
    case SYS_PREF_LIST: ret = sys_pref_list(a, b); break;
    case SYS_SPAWN_EX: ret = sys_spawn_ex(a); break;
    default:
        return 0;
    }
    f->rax = ret;
    return f;
}

/* Network: DNS, TCP, ping, SSH, Wi-Fi. A call that has to wait runs again later (net_wait). */
static Frame *net_calls(Frame *f, u64 nr, u64 a, u64 b, u64 c, u64 d) {
    i64 ret = -C_ENOSYS;
    int wait = 0;
    switch (nr) {
    case SYS_NET_INFO:
        if (!user_ok(a, sizeof(CNetInfo))) { ret = -C_EFAULT; break; }
        net_service();
        net_info((CNetInfo *)a);
        ret = 0;
        break;
    case SYS_DNS: ret = sys_dns(a, b, c, &wait); break;
    case SYS_TCP_CONNECT: ret = sys_tcp_connect(a, b, c, &wait); break;
    case SYS_TCP_SEND: ret = sys_tcp_send(a, b, c, d, &wait); break;
    case SYS_TCP_RECV: ret = sys_tcp_recv(a, b, c, d, &wait); break;
    case SYS_TCP_CLOSE:
        net_service();
        net_tcp_close(current->pid, (int)a);
        ret = 0;
        break;
    case SYS_TCP_LISTEN:
        if (!ssh_is_service(current->pid) && !process_sudo_now()) { ret = -C_EPERM; break; }
        ret = net_tcp_listen(current->pid, (int)a);
        break;
    case SYS_TCP_ACCEPT:
        if (!user_ok(b, 8)) { ret = -C_EFAULT; break; }
        net_service();
        ret = net_tcp_accept(current->pid, (int)a, (u32 *)b, (u32 *)b + 1);
        break;
    case SYS_TCP_UNLISTEN: net_tcp_unlisten(current->pid, (int)a); ret = 0; break;
    case SYS_SSH: ret = sys_ssh(a, b); break;
    case SYS_PING: ret = sys_ping(a, b, c, d, &wait); break;
    case SYS_WIFI:
        if (c <= 0 || c > MAX_SYSCALL_TEXT || !user_ok(b, c)) { ret = -C_EFAULT; break; }
        ret = wifi_syscall((int)a, (char *)b, (int)c, &wait);      /* (wait: the WiFi worker is still on it) */
        break;
    case SYS_NET_DEVICES:
        if (b > 8 || !user_ok(a, b * 8)) { ret = -C_EFAULT; break; }
        ret = net_devices((u32 *)a, (int)b);
        break;
    default:
        return 0;
    }
    if (wait) return net_wait(f, nr);
    f->rax = ret;
    return f;
}

/* Windows and the desktop: windows, events, drag and drop, menus, screen capture */
static Frame *desktop_calls(Frame *f, u64 nr, u64 a, u64 b, u64 c, u64 d) {
    i64 ret = -C_ENOSYS;
    int wait = 0;
    switch (nr) {
    case SYS_WINDOW_NEW: ret = sys_window_new(a, b, c, d); break;
    case SYS_WINDOW_PRESENT: ret = window_present(current->pid, a, b, c, d, f->r8); break;
    case SYS_WINDOW_CLOSE: ret = window_close(current->pid, a); break;
    case SYS_WINDOW_TITLE: {
        char title[64];
        if (!fetch_string(b, title, sizeof(title))) { ret = -C_EFAULT; break; }
        ret = window_set_title(current->pid, a, title);
        break;
    }
    case SYS_WINDOW_RESIZE: ret = sys_window_resize(a, b, c, d); break;
    case SYS_EVENT:
        ret = sys_event(a, b, &wait);
        if (wait) {
            f->rip -= 2;                                /* run "syscall" again */
            f->rax = nr;
            return schedule(f);
        }
        break;
    case SYS_WINDOW_MOVE: ret = window_move(current->pid, a, b, c); break;
    case SYS_WINDOWS:
        if (b > 64 || !user_ok(a, b * sizeof(CWindowInfo))) { ret = -C_EFAULT; break; }
        ret = windows_list((CWindowInfo *)a, b);
        break;
    case SYS_WINDOW_ACTION: ret = b == WA_FULLSCREEN || b == WA_WINDOWED ? window_fullscreen_ask(current->pid, a, b == WA_FULLSCREEN) : window_action(a, b); break;
    case SYS_WINDOW_GLASS_TOP: ret = window_glass_top(current->pid, a, b); break;
    case SYS_DRAG_START:                                /* text and picture are copied now: the program may go on */
        if (c >= C_DRAG_TEXT || (c && !user_ok(b, c)) || f->r8 > C_DRAG_PICTURE || (d && !user_ok(d, dnd_image_bytes((int)f->r8)))) { ret = -C_EFAULT; break; }
        ret = dnd_start(current->pid, (int)a, (const char *)b, (int)c, (const u32 *)d, (int)f->r8);
        break;
    case SYS_DRAG_GET:
        if ((a && !user_ok(a, 4)) || c <= 0 || c > MAX_SYSCALL_TEXT || !user_ok(b, c)) { ret = -C_EFAULT; break; }
        ret = dnd_get(current->pid, (int *)a, (char *)b, (int)c);
        break;
    case SYS_DRAG_ACCEPT: ret = dnd_accept(current->pid, (int)a); break;
    case SYS_CAPTURE: ret = sys_capture(a, b, c); break;
    case SYS_CURSOR: ret = window_cursor_show(current->pid, (int)a); break;
    case SYS_WINDOW_TITLE_COLOR: ret = window_title_color(current->pid, a, (u32)b); break;
    case SYS_WINDOW_MIN_SIZE: ret = window_min_size(current->pid, a, b, c); break;
    case SYS_CURSOR_IMAGE: {                                    /* (the picture is copied: at most 64 x 64 points) */
        int w = (int)(c & 0xFFFF), h = (int)(c >> 16 & 0xFFFF);
        if (b && (w > 64 || h > 64 || !user_ok(b, (u64)w * h * 4))) { ret = -C_EFAULT; break; }
        ret = window_cursor_image(current->pid, (int)a, b ? (const u32 *)b : 0, w, h, (int)(d & 0xFFFF), (int)(d >> 16 & 0xFFFF));
        break;
    }
    case SYS_WINDOW_FOR: ret = window_shown_for(current->pid, (int)a, (int)b); break;
    case SYS_MENU_SET:
        if (c > 4096 || (c && !user_ok(b, c))) { ret = -C_EFAULT; break; }
        ret = window_menu_set(current->pid, a, (const char *)b, (int)c);
        break;
    case SYS_MENU_GET:
        if (c <= 0 || c > MAX_SYSCALL_TEXT || !user_ok(b, c)) { ret = -C_EFAULT; break; }
        ret = window_menu_get(a, (char *)b, (int)c);
        break;
    case SYS_MENU_PICK:
        if (!is_core_program(current, "taskbar")) { ret = -C_EPERM; break; }
        ret = window_menu_pick(a, b);
        break;
    case SYS_LOCK: ret = compositor_lock(); break;
    case SYS_NOTIFY: ret = sys_notify(a, b); break;
    case SYS_CLIPBOARD: ret = a == C_CLIPBOARD_SET ? clipboard_set(b, c) : clipboard_get(b, c); break;
    case SYS_SERVICES: {                                /* the list; start, stop, off, on (sudo) */
        char name[32] = "";
        if (a == C_SERVICES_GET ? !user_ok(d, sizeof(CService)) : !fetch_string(c, name, sizeof(name))) { ret = -C_EFAULT; break; }
        ret = services_syscall((int)a, (int)b, name, (CService *)d, process_sudo_now());
        break;
    }
    case SYS_EVENT_FD: {                                /* wait for windows and files (connections, pipes) at once with poll */
        int fd = fd_free();
        if (fd >= MAX_FILES) { ret = -C_EMFILE; break; }
        memset(&current->files[fd], 0, sizeof(OpenFile));
        current->files[fd].used = 1;
        current->files[fd].events = 1;
        ret = fd;
        break;
    }
    default:
        return 0;
    }
    f->rax = ret;
    return f;
}

/* The Colibri calls group by group; 0 if it is none of them */
static Frame *other_calls(Frame *f, u64 nr, u64 a, u64 b, u64 c, u64 d) {
    Frame *r = desktop_calls(f, nr, a, b, c, d);
    if (!r) r = net_calls(f, nr, a, b, c, d);
    if (!r) r = system_calls(f, nr, a, b, c, d);
    if (!r) r = admin_calls(f, nr, a, b, c, d);
    return r;
}

static Frame *syscall_work(Frame *f);
/* Every system call. One that cannot go on right now (a file still on the stick while the stick is busy:
   node_ready -> syscall_again) waits a moment and runs again. The mark is the calling thread's own, so
   several cores never mix up whose call it was. */
void syscall_again(void) { if (cur) cur->again = 1; }
void syscall_again_soon(void) { if (cur) cur->again = 2; }   /* (not waiting for anything: the others run once, then it goes on) */
void process_name_now(char *out, int max) { format(out, max, "%s", current ? current->name : "kernel"); }
Frame *syscall_dispatch(Frame *f) {
    u64 nr = f->rax, rip = f->rip;
    Thread *me = cur;
    Frame *r;
    if (me) me->again = 0;
    bkl_call[this_cpu()->id] = (int)nr + 1;             /* (smp.c: which call held the kernel lock long; 0 = none) */
    r = syscall_work(f);
    if (me && me->again) {
        int soon = me->again == 2;
        me->again = 0;
        if (r == f && cur == me) {                      /* (it went on to another thread meanwhile: leave it) */
            f->rip = rip - 2;                           /* "syscall" is 2 bytes */
            f->rax = nr;
            if (soon) me->state = TS_READY;             /* (only let the others run once: it goes on at once) */
            else { me->wake = ticks + 10; me->state = TS_WAITING; }
            return schedule(f);
        }
    }
    return r;
}

static Frame *syscall_work(Frame *f) {
    u64 nr = f->rax, a = f->rdi, b = f->rsi, c = f->rdx, d = f->r10;
    i64 ret = -C_ENOSYS;
    int wait = 0;
    if ((nr == SYS_CLOCK_GETTIME || nr == SYS_GETTIMEOFDAY) && clock_fast(nr, a, nr == SYS_CLOCK_GETTIME ? b : a)) {
        f->rax = 0;                                     /* (no lock: clock_fast) */
        return f;
    }
    if (smp_lock_on) {
        bkl_take();                                     /* only one core works in the kernel at a time */
        if (thread_gone()) return schedule(f);          /* its program was ended meanwhile */
    }
    if (current->confined && !confined_may(nr, b)) { f->rax = (u64)-C_EPERM; return f; }
    switch (nr) {
    case SYS_READ:
        ret = sys_read(a, b, c);
        if (ret == -C_EAGAIN && !fd_nonblock(a)) return net_wait(f, nr);     /* an empty pipe: wait for bytes */
        break;
    case SYS_WRITE:
        ret = sys_write(a, b, c);
        if (ret == -C_EAGAIN && !fd_nonblock(a)) return net_wait(f, nr);     /* a full pipe: wait for the reader */
        if (ret == -C_EPIPE && !signal_ignored(current, 13)) {   /* nobody reads any more: end it (Linux: SIGPIPE) */
            current->exit_code = 141;
            current->exited = 1;
            process_kill(current->pid, 0);
            return schedule(f);
        }
        break;
    case SYS_OPEN: ret = sys_open(a, b); break;
    case SYS_CLOSE:
        if (!fd_get(a)) ret = -C_EBADF;
        else { file_close(&current->files[a]); ret = 0; }
        break;
    case SYS_FSTAT: ret = sys_fstat(a, b); break;
    case SYS_LSEEK: ret = sys_lseek(a, b, c); break;
    case SYS_NANOSLEEP: {
        u64 ms;
        if (!user_ok(a, 16)) { ret = -C_EFAULT; break; }
        ms = ((u64 *)a)[0] * 1000 + ((u64 *)a)[1] / 1000000;
        cur->wake = ticks + (ms ? ms : 1);
        cur->state = TS_WAITING;
        f->rax = 0;
        return schedule(f);
    }
    case SYS_GETPID: ret = current->pid; break;
    case SYS_EXIT:
        if (current->threads > 1) return thread_exit(f, (int)a);   /* only this thread (Linux: exit) */
        /* fall through: the last thread ends the program */
    case SYS_EXIT_GROUP:
        current->exit_code = (int)(a & 0xFF);
        current->exited = 1;
        if (!current->parent || a) klog("Program %s exits (%ld)", current->name, (i64)a);   /* commands that went fine: not worth a line */
        process_kill(current->pid, 0);
        return schedule(f);
    case SYS_UNAME: ret = sys_uname(a); break;
    case SYS_MKDIR: ret = sys_mkdir(a); break;
    case SYS_UNLINK: ret = sys_unlink(a); break;
    case SYS_GETTIMEOFDAY:
    case SYS_CLOCK_GETTIME: {
        u64 dst = nr == SYS_CLOCK_GETTIME ? b : a;
        if (!user_ok(dst, 16)) { ret = -C_EFAULT; break; }
        if (nr == SYS_CLOCK_GETTIME && a > 1) return linux_syscall(f);   /* CPU-time clocks etc.: linux.c */
        ret = clock_fill(nr, a, dst);
        break;
    }
    case 201: {                                 /* time(where): Linux's oldest clock call; glibc uses it (Python, OpenSSL) */
        u64 now[2];
        clock_fill(SYS_GETTIMEOFDAY, 0, (u64)now);
        if (a) { if (!user_ok(a, 8)) { ret = -C_EFAULT; break; } *(u64 *)a = now[0]; }
        ret = (i64)now[0];
        break;
    }
    case SYS_GETDENTS64: ret = sys_getdents(a, b, c); break;
    case SYS_PIPE:
    case SYS_PIPE2: ret = sys_pipe(nr, a, b); break;
    case SYS_DUP:
    case SYS_DUP2: ret = sys_dup(nr, a, b); break;
    case SYS_FCNTL: ret = sys_fcntl(a, b, c); break;
    case SYS_IOCTL: ret = sys_ioctl(a, b, c); break;
    case SYS_WAIT4:
        ret = sys_wait4(a, b, c, &wait);
        if (wait) return net_wait(f, nr);
        break;
    case SYS_GETPPID: ret = current->parent; break;
    case SYS_GETCWD: ret = sys_getcwd(a, b); break;
    case SYS_CHDIR: ret = sys_chdir(a); break;
    case SYS_RENAME: ret = sys_rename(a, b); break;
    case SYS_KILL:
        ret = sys_kill(a);
        if (ret == 0 && (int)a == current->pid) return schedule(f);   /* it ended itself */
        break;
    default: {
        Frame *r = other_calls(f, nr, a, b, c, d);      /* the Colibri calls */
        return r ? r : linux_syscall(f);                /* the rest: the Linux translator (linux.c) */
    }
    }
    f->rax = ret;
    return f;
}
