/* Colibri OS -- the Linux translator (see docs/SYSTEM-LAYER.md).

   Linux programs call the kernel with Linux numbers and Linux structs.
   Colibri's own calls below 500 already are Linux calls (process.c). This
   file adds the rest -- and does as little as possible itself: every call
   is turned into the core's own services (vm.c memory, thread.c threads and
   waiting, signal.c signals, files.c files). No Linux code is used; only how
   the calls are documented to behave.

   Paths: a Linux program looks for /lib, /usr, /etc ... Colibri has no such
   folders; they are taken from the Linux base runtime (LINUX_ROOT). */
#include "kernel.h"

#define L_EINTR      4
#define L_ESRCH      3
#define L_ENOTSUP    95
#define L_AT_FDCWD   (-100)

/* Linux flag bits (the numbers come from the Linux headers) */
#define LX_MAP_SHARED           0x01
#define LX_MAP_FIXED            0x10
#define LX_MAP_ANONYMOUS        0x20
#define LX_MAP_POPULATE         0x8000
#define LX_MAP_FIXED_NOREPLACE  0x100000
#define LX_CLONE_VM             0x100
#define LX_CLONE_SIGHAND        0x800
#define LX_CLONE_VFORK          0x4000
#define LX_CLONE_THREAD         0x10000
#define LX_CLONE_SETTLS         0x80000
#define LX_CLONE_PARENT_SETTID  0x100000
#define LX_CLONE_CHILD_CLEARTID 0x200000
#define LX_CLONE_CHILD_SETTID   0x1000000
#define LX_ARCH_SET_FS          0x1002
#define LX_ARCH_GET_FS          0x1003
#define LX_ARCH_SET_GS          0x1001
#define LX_ARCH_GET_GS          0x1004
#define LX_FUTEX_CMD_MASK       0x7F         /* without PRIVATE (128) and CLOCK_REALTIME (256) */
#define LX_AT_EMPTY_PATH        0x1000
#define LX_POLLIN               1
#define LX_POLLOUT              4
#define LX_POLLNVAL             0x20
#define LX_MSDOS_SUPER_MAGIC    0x4d44       /* statfs f_type: FAT */

/* --- paths ------------------------------------------------------------------ */

/* /lib/x, /usr/x, /etc/x ... -> LINUX_ROOT/lib/x when Colibri has no such file; or the same place in
   another runtime that brings it (X11: /usr/bin/Xwayland, /usr/lib/x86_64-linux-gnu/libX11.so.6).
   A few places are Colibri's own file (the shell, the root certificates in /system/certs). */
static void linux_path_map(char *path, int max) {
    static const char *const roots[] = {"/lib", "/lib64", "/usr", "/etc", "/bin", "/sbin", "/opt", "/var", 0};
    static const char *const same[][2] = {
        {"/bin/sh", "/system/bin/sh"},                                  /* the shell (system(), popen) */
        {"/etc/ssl/cert.pem", "/system/certs/roots.pem"},              /* the trusted root certificates (HTTPS): */
        {"/etc/ssl/certs/ca-certificates.crt", "/system/certs/roots.pem"},   /* OpenSSL, Debian's programs, */
        {"/etc/pki/tls/certs/ca-bundle.crt", "/system/certs/roots.pem"},     /* Fedora-built ones -- one file */
        {"/etc/machine-id", "/proc/colibri/machine-id"},                 /* the computer's lasting number (procfs.c) */
        {"/var/lib/dbus/machine-id", "/proc/colibri/machine-id"},
        {"", ""}};
    char t[300];
    for (int i = 0; roots[i]; i++) {
        int n = strlen(roots[i]);
        Node *r;
        if (memcmp(path, roots[i], n) || (path[n] && path[n] != '/')) continue;
        if (node_find(path)) return;                        /* Colibri has it itself */
        for (int k = 0; same[k][0][0]; k++)                  /* a place Linux programs look for something Colibri has itself */
            if (!strcmp(path, same[k][0])) { format(path, max, "%s", same[k][1]); return; }
        format(t, sizeof(t), "%s%s", LINUX_ROOT, path);
        if (!node_find(t) && (r = node_find("/system/runtimes")))
            for (Node *k = r->child; k; k = k->next) {
                char o[300];
                if (!k->is_dir) continue;
                format(o, sizeof(o), "/system/runtimes/%s%s", k->name, path);
                if (node_find(o)) { format(t, sizeof(t), "%s", o); break; }
            }
        if ((int)strlen(t) < max) format(path, max, "%s", t);
        return;
    }
}

/* Which files of the runtimes programs really use: with the setting "system.runtime_trace" on
   (sudo settings set system.runtime_trace on), every file in /system/runtimes that a program opens,
   looks at or starts is written to the kernel log once ("Runtime file: /system/runtimes/..."). From such
   logs tools/slim_runtime.py makes a runtime smaller -- for every runtime, not one program. */
#define TRACE_SLOTS 16384
static u64 trace_seen[TRACE_SLOTS];             /* hashes of the paths already written (0 = free) */
static int trace_on;
static u64 trace_checked;

static void runtime_trace(const char *path) {
    u64 h = 1469598103934665603ull;
    if (ticks - trace_checked > 1000 || !trace_checked) {          /* the setting: looked up about once a second */
        trace_checked = ticks | 1;
        trace_on = prefs_get_int("system.runtime_trace", 0) != 0;
    }
    if (!trace_on || memcmp(path, "/system/runtimes/", 17)) return;
    for (const char *c = path; *c; c++) h = (h ^ (u8)*c) * 1099511628211ull;
    if (!h) h = 1;
    for (u32 i = 0, k = (u32)h % TRACE_SLOTS; i < TRACE_SLOTS; i++, k = (k + 1) % TRACE_SLOTS) {
        if (trace_seen[k] == h) return;                           /* written before */
        if (!trace_seen[k]) { trace_seen[k] = h; break; }
    }                                                             /* (table full: written again, never left out) */
    if (node_find(path)) klog("Runtime file: %s", path);
}

static void linux_path(char *path, int max) {
    linux_path_map(path, max);
    runtime_trace(path);
}

/* Full path of a file in the tree (fat.c's node_path, "/" for the top) */
static void full_path(Node *n, char *out, int max) {
    if (!n || !n->parent) { format(out, max, "/"); return; }
    node_path(n, out, max);
}

/* A path relative to dirfd (openat & co). 1 fine, 0 bad address, -1 not allowed, -2 bad fd */
static int at_path(int dirfd, u64 upath, char *out, int max) {
    char raw[256], base[256];
    int r;
    if (!fetch_string(upath, raw, sizeof(raw))) return 0;
    if (raw[0] == '/' || dirfd == L_AT_FDCWD) base[0] = 0;
    else {
        OpenFile *o = fd_get(dirfd);
        if (!o || !o->node || !o->node->is_dir) return -2;
        full_path(o->node, base, sizeof(base));
    }
    if (!base[0]) format(base, sizeof(base), "%s", current->cwd[0] ? current->cwd : "/");
    if (raw[0] && (r = path_resolve(raw, base, out, max)) <= 0) return r;
    if (!raw[0]) format(out, max, "%s", base);
    return users_denied(out, current->sudo_until > ticks) ? -1 : 1;
}

static i64 path_err(int r) { return r == -2 ? -C_EBADF : r < 0 ? -C_EACCES : -C_EFAULT; }

/* --- devices and stat ----------------------------------------------------------- */

static i64 dev_read(int dev, u64 buf, u64 n) {
    if (!user_ok(buf, n)) return -C_EFAULT;
    if (dev == FDEV_NULL) return 0;
    if (dev == FDEV_ZERO) { memset((void *)buf, 0, n); return n; }
    for (u64 i = 0; i < n; i += 8) {                        /* FDEV_RANDOM */
        u64 r = random_u64();
        memcpy((void *)(buf + i), &r, n - i < 8 ? n - i : 8);
    }
    return n;
}

/* Linux struct stat (144 bytes) for a file, a pipe, a device or a terminal */
static CharDev *chardev_find(const char *path);                 /* chardev.c: the devices of drivers */
static u64 chardev_rdev(CharDev *d);
static CharDev *chardev_of(struct CharOpen *c);
static i64 chardev_mmap(struct CharOpen *c, u64 addr, u64 len, u32 prot, int fixed, u64 off);
static int chardev_poll(struct CharOpen *c, int want);
static i64 chardev_resize(struct CharOpen *c, u64 size);
static i64 shared_new(void);                                    /* shared.c */

static int proc_known(const char *path);                       /* procfs.c */
static void stat_fill(Node *node, OpenFile *o, u64 b) {
    memset((void *)b, 0, 144);
    *(u64 *)(b + 0) = 1;                                    /* st_dev */
    *(u64 *)(b + 16) = 1;                                   /* st_nlink */
    *(u64 *)(b + 56) = 4096;                                /* st_blksize */
    if (node) {
        *(u64 *)(b + 8) = (u64)node;                        /* st_ino: unique while it exists */
        *(u32 *)(b + 24) = node->is_dir ? 0040755 : 0100755;   /* no "may run" bit kept per file: every file may */
        *(u64 *)(b + 48) = node->size;
        *(u64 *)(b + 64) = (node->size + 511) / 512;        /* st_blocks */
        *(u64 *)(b + 72) = *(u64 *)(b + 88) = *(u64 *)(b + 104) = 1700000000ull;   /* no times kept per file */
    } else if (o && o->pipe && !o->pipe->tty) *(u32 *)(b + 24) = 0010600;           /* a pipe */
    else if (o && o->sock) *(u32 *)(b + 24) = 0140777;                               /* a socket */
    else *(u32 *)(b + 24) = 0020666;                                                 /* a device or a terminal */
    if (o && o->chr) *(u64 *)(b + 40) = chardev_rdev(chardev_of(o->chr));            /* st_rdev: which device */
}

/* stat by path */
static i64 linux_stat(const char *path, u64 buf) {
    Node *n = node_find(path);
    CharDev *d = n ? 0 : chardev_find(path);
    if (!user_ok(buf, 144)) return -C_EFAULT;
    if (!n && !d && !dev_kind(path)) {
        if (!proc_known(path)) return -C_ENOENT;
        stat_fill(0, 0, buf);                                   /* a /proc or /sys file: written when it is opened */
        *(u32 *)(buf + 24) = 0100444;
        return 0;
    }
    stat_fill(n, 0, buf);
    if (d) *(u64 *)(buf + 40) = chardev_rdev(d);
    return 0;
}

/* --- memory ----------------------------------------------------------------- */

/* mmap(addr, len, prot, flags, fd, offset) */
static i64 lx_mmap(u64 addr, u64 len, u64 prot, u64 flags, int fd, u64 off) {
    Vm *v = current->vm;
    int fixed = (flags & LX_MAP_FIXED) != 0;
    OpenFile *o = 0;
    u64 a;
    if (flags & LX_MAP_ANONYMOUS) off = 0;                  /* anonymous: no offset (Colibri apps leave it unset) */
    if (!len || (off & 0xFFF)) return -C_EINVAL;
    if (!(flags & LX_MAP_ANONYMOUS)) {                      /* a file */
        o = fd_get(fd);
        if (!o) return -C_EBADF;
        if (o->chr) {                                       /* a driver's device: its own pages */
            if ((flags & LX_MAP_FIXED_NOREPLACE) && addr && !vm_is_free(v, addr, addr + len)) return -C_EEXIST;
            return chardev_mmap(o->chr, addr, len, prot, fixed, off);
        }
        if (!o->node || o->node->is_dir) return -C_EINVAL;   /* /dev/zero etc. would come here: not needed yet */
        if (!node_open_ready(o->node)) return -C_EIO;       /* (still on the stick and not readable now: never a copy of data 0;
                                                               a big file is only made ready to be read piece by piece) */
    }
    if ((flags & LX_MAP_FIXED_NOREPLACE) && addr && !vm_is_free(v, addr, addr + len)) return -C_EEXIST;
    if (o && off < o->node->size) {
        /* A file: the program sees the file's own pages (shared with every other program that maps it, like
           libpython for each Python). Private: a page is copied when the program writes to it. Shared and
           writable (SQLite's -shm, LMDB, caches): the writes go into the file itself, every mapping and read()
           see them, and the file is saved like after a write() */
        int shared = (flags & LX_MAP_SHARED) && (prot & 2);
        FileMem *fm = shared && o->node->paged && !node_ready(o->node) ? 0 : node_share(o->node);   /* (a big file: whole first) */
        if (fm) {
            a = vm_reserve(v, addr, len, prot & 7, fixed, VMK_FILE);
            if (!a) { fm_unref(fm); return -C_ENOMEM; }
            vm_set_file(v, a, fm, off, shared);
            if (flags & LX_MAP_POPULATE) vm_commit(v, a, len);
            return a;
        }
    }
    a = vm_reserve(v, addr, len, prot & 7, fixed, VMK_MEMORY);
    if (!a) return -C_ENOMEM;
    if (o && off < o->node->size) {
        /* a copy of the file's bytes (files live in memory anyway). MAP_SHARED
           writes stay in this copy: enough for reading libraries and archives */
        u64 n = o->node->size - off;
        if (n > len) n = len;
        if (!node_load(o->node, off, n)) { vm_release(v, a, len); return -C_EIO; }   /* (a big file: these pieces from the stick) */
        if (!vm_fill(v, a, o->node->data + off, n)) { vm_release(v, a, len); return -C_ENOMEM; }
    }
    if (flags & LX_MAP_POPULATE) vm_commit(v, a, len);
    return a;
}

/* brk(new end): the old style heap right after the program */
static i64 lx_brk(u64 want) {
    Vm *v = current->vm;
    u64 now = (v->brk_now + 0xFFF) & ~0xFFFull, to = (want + 0xFFF) & ~0xFFFull;
    if (!want || want < v->brk_base || want > v->brk_base + 0x40000000ull) return v->brk_now;
    if (to > now) {
        if (!vm_is_free(v, now, to) || !vm_reserve(v, now, to - now, VM_R | VM_W, 1, VMK_HEAP)) return v->brk_now;
    } else if (to < now) vm_release(v, to, now - to);
    v->brk_now = want;
    return want;
}

/* --- time ------------------------------------------------------------------- */

static i64 lx_clock(int clock, u64 ts) {
    u64 ns;
    if (!user_ok(ts, 16)) return -C_EFAULT;
    if (clock == 2) ns = current->cpu_time * 1000000ull;                /* CLOCK_PROCESS_CPUTIME_ID */
    else if (clock == 3) ns = cur->cpu_time * 1000000ull;               /* CLOCK_THREAD_CPUTIME_ID */
    else if (clock < 0) {                                               /* another thread's CPU clock (pthread_getcpuclockid) */
        int tid = ~(clock >> 3);
        ns = 0;
        for (int i = 0; i < thread_top; i++) if (threads[i].tid == tid && threads[i].state != TS_FREE) ns = threads[i].cpu_time * 1000000ull;
    } else ns = ticks * 1000000ull;                                     /* MONOTONIC kinds and BOOTTIME */
    ((u64 *)ts)[0] = ns / 1000000000ull;
    ((u64 *)ts)[1] = ns % 1000000000ull;
    return 0;
}

/* --- system information --------------------------------------------------------- */

static i64 lx_sysinfo(u64 b) {
    if (!user_ok(b, 112)) return -C_EFAULT;
    memset((void *)b, 0, 112);
    *(u64 *)(b + 0) = ticks / 1000;                         /* uptime */
    *(u64 *)(b + 32) = memory_total();                      /* totalram */
    *(u64 *)(b + 40) = memory_free();                       /* freeram */
    *(u16 *)(b + 80) = (u16)process_count();               /* procs */
    *(u32 *)(b + 104) = 1;                                  /* mem_unit */
    return 0;
}

/* prlimit64(pid, resource, new, old): fixed limits */
static i64 lx_rlimit(int res, u64 old) {
    u64 soft = ~0ull, hard = ~0ull;
    if (!old) return 0;
    if (!user_ok(old, 16)) return -C_EFAULT;
    if (res == 3) soft = hard = LD_STACK;                   /* RLIMIT_STACK */
    else if (res == 7) soft = hard = MAX_FILES;             /* RLIMIT_NOFILE: a program has MAX_FILES */
    else if (res == 6) soft = hard = MAX_THREADS;           /* RLIMIT_NPROC */
    ((u64 *)old)[0] = soft;
    ((u64 *)old)[1] = hard;
    return 0;
}

/* --- execve ----------------------------------------------------------------- */

/* Collect a NULL-ended list of strings from the program into buf. -> count, < 0 error */
static int fetch_list(u64 list, const char **out, int max, char *buf, int *used, int size) {
    int n = 0;
    if (!list) return 0;
    for (;; n++) {
        u64 s;
        if (!user_ok(list + n * 8, 8)) return -C_EFAULT;
        s = *(u64 *)(list + n * 8);
        if (!s) return n;
        if (n >= max || *used >= size - 1) return -C_E2BIG;
        if (!fetch_string(s, buf + *used, size - *used)) return -C_EFAULT;
        out[n] = buf + *used;
        *used += strlen(buf + *used) + 1;
        if (*used >= size) return -C_E2BIG;
    }
}

/* execve keeps only the calling thread (like Linux). The page tables can only
   be freed when no other core runs a sibling any more: the siblings end now;
   if one still runs somewhere, the call is repeated a moment later. */
#define LX_AGAIN (-100000)
static int exec_stop_others(void) {
    int busy = 0;
    for (int i = 0; i < thread_top; i++) {
        Thread *t = &threads[i];
        if (t->proc != current || t == cur || t->state == TS_FREE) continue;
        t->state = TS_DEAD;
        t->wait_addr = 0;
        if (t->running) { smp_wake(t->running - 1); busy = 1; }
    }
    current->threads = 1;
    return busy;
}

static i64 lx_execve(Frame *f, int dirfd, u64 upath, u64 uargv, u64 uenvp) {
    char path[256];
    const char *argv[MAX_ARGS], *envp[MAX_ENVS];
    char *buf;
    int r, argc, envc, used = 0;
    i64 ret;
    if ((r = at_path(dirfd, upath, path, sizeof(path))) <= 0) return path_err(r);
    if (!loader_find(path)) return -C_ENOENT;
    if (exec_stop_others()) return LX_AGAIN;                /* they still run on other cores: once more, when they have left */
    buf = (char *)pages_alloc(4);                           /* 16 KB for the strings (not on the small kernel stack) */
    if (!buf) return -C_ENOMEM;
    argc = fetch_list(uargv, argv, MAX_ARGS, buf, &used, 4 * PAGE_SIZE);
    envc = argc < 0 ? 0 : fetch_list(uenvp, envp, MAX_ENVS, buf, &used, 4 * PAGE_SIZE);
    if (argc < 0) ret = argc;
    else if (envc < 0) ret = envc;
    else {
        if (!argc) { argv[0] = path; argc = 1; }
        ret = loader_exec(f, path, argc, argv, envc, envp);
    }
    pages_free((u64)buf, 4);
    return ret;
}

/* --- the translator ----------------------------------------------------------- */

static int lx_uid(void) { return current->sudo_until > ticks ? 0 : 1000; }

/* Every call's answer: into rax; a waiting signal comes first (e.g. raise(): Linux delivers before returning) */
/* Finding out why a Linux program fails: with the setting "system.syscall_trace" = a program's name
   (sudo settings set system.syscall_trace firefox-bin; "*" = every Linux program), every Linux call of it
   that the translator here answers with an error is written to the kernel log: number, first arguments,
   error. Off when the setting is not there. */
static void syscall_trace(u64 nr, const Frame *f, i64 ret) {
    static char who[48];
    static u64 checked;
    if (ticks - checked > 1000 || !checked) {
        int type;
        checked = ticks | 1;
        if (prefs_get("system.syscall_trace", &type, who, sizeof(who)) <= 0 || type != C_PREF_TEXT) who[0] = 0;
    }
    char name[160] = "";
    u64 at = 0;
    if (!who[0] || ret >= 0 || !current->linux || (strcmp(who, "*") && strcmp(who, current->name))) return;
    switch (nr) {                                   /* calls with a path: which one */
    case 2: case 4: case 6: case 21: case 59: case 83: case 84: case 87: case 89: case 137: at = f->rdi; break;
    case 257: case 258: case 262: case 263: case 267: case 269: case 439: at = f->rsi; break;
    }
    if (at && !fetch_string(at, name, sizeof(name))) name[0] = 0;
    klog("Linux call %lu (%lx, %lx, %lx, %lx, %lx) of %s: error %ld %s", nr, f->rdi, f->rsi, f->rdx, f->r10, f->r8,
         current->name, -ret, name);
}

static Frame *lx_answer(Frame *f, i64 ret) {
    syscall_trace(f->rax, f, ret);
    f->rax = ret;
    if (cur->sig_pending & ~cur->sig_mask) return signal_deliver(f);
    return f;
}

/* vfork, clone(CLONE_VM | CLONE_VFORK): a child program that borrows its parent's memory until it calls execve
   (then it gets memory of its own) or ends; its parent waits that long (lx_vfork_wait). This is how glibc
   starts programs: posix_spawn, Python's subprocess, Java's ProcessBuilder. (A real fork, with a copy of the
   memory, is not there.) The child gets the parent's open files, folder and signal handlers. */
/* A child program (vfork, fork): the same files, signals and folder; it goes on where its parent called,
   with 0. vfork: it borrows its parent's memory until it starts another program (the parent waits);
   fork: it gets a copy of the memory and both go on at once. */
static i64 lx_child(Frame *f, u64 stack, int copy) {
    Process *p, *from = current;
    Thread *t;
    Frame *cf;
    u64 fl = (u64)irq_save();
    p = proc_alloc_slot();
    if (!p) { irq_restore(fl); return -C_EAGAIN; }
    p->state = PS_DEAD;                                     /* reserved, but not running yet */
    p->pid = next_pid++;
    t = thread_new(p, p->pid);
    irq_restore(fl);
    if (!t) { p->state = PS_FREE; return -C_EAGAIN; }
    if (copy) {
        p->pml4 = (u64 *)page_alloc();
        if (p->pml4) {
            memset(p->pml4, 0, PAGE_SIZE);
            memcpy(p->pml4, kernel_pml4(), 128 * 8);
            p->vm = vm_copy(from->vm, p->pml4);
        }
        if (!p->pml4 || !p->vm) {
            if (p->pml4) free_address_space(p->pml4);
            pages_free(t->kstack, KSTACK_SIZE / PAGE_SIZE);
            t->state = TS_FREE;
            p->state = PS_FREE;
            return -C_ENOMEM;
        }
    } else {
        p->pml4 = from->pml4;
        p->vm = from->vm;
        p->borrowed = from->pid;
    }
    memcpy(p->name, from->name, sizeof(p->name));
    memcpy(p->path, from->path, sizeof(p->path));
    memcpy(p->cwd, from->cwd, sizeof(p->cwd));
    p->linux = from->linux;
    p->window_next = U_WINDOWS;
    p->parent = from->pid;
    p->session = session_of(from);
    p->user = from->user;
    p->confined = from->confined;
    p->sudo_until = from->sudo_until;
    p->core = from->core;
    for (int i = 0; i < MAX_FILES; i++)
        if (from->files[i].used) { p->files[i] = from->files[i]; file_ref(&p->files[i]); }
    memcpy(sig_table(p), sig_table(from), sizeof(SigAction) * NSIG_);
    cf = (Frame *)(t->kstack + KSTACK_SIZE - sizeof(Frame));
    *cf = *f;                                               /* goes on where its parent called, with 0 */
    cf->rax = 0;
    if (stack) cf->rsp = stack;
    t->krsp = (u64)cf;
    __asm__ volatile("fxsave %0" : "=m"(t->fpu));
    t->fs_base = cur->fs_base;
    t->gs_base = cur->gs_base;
    t->sig_mask = cur->sig_mask;
    p->start_tick = ticks;
    p->state = PS_READY;
    t->state = TS_READY;
    if (!copy) cur->vfork_child = p->pid;
    return p->pid;
}
static i64 lx_vfork(Frame *f, u64 stack) { return lx_child(f, stack, 0); }

/* The parent after vfork: comes back here (net_wait) until the child has its own memory or has ended */
static Frame *lx_vfork_wait(Frame *f, u64 nr) {
    Process *c = proc_find(cur->vfork_child);
    if (c && c->borrowed == current->pid && c->state != PS_DEAD && c->state != PS_FREE) return net_wait(f, nr);
    f->rax = (u64)cur->vfork_child;
    cur->vfork_child = 0;
    return lx_answer(f, (i64)f->rax);
}

/* clone(flags, stack, ptid, ctid, tls): threads, vfork's kind of child, and fork */
static i64 lx_clone(Frame *f, u64 a, u64 b, u64 c, u64 d, u64 e) {
    i64 ret;
    if ((a & (LX_CLONE_VM | LX_CLONE_VFORK | LX_CLONE_THREAD)) == (LX_CLONE_VM | LX_CLONE_VFORK)) return lx_vfork(f, b);
    if (!(a & (LX_CLONE_VM | LX_CLONE_THREAD))) {                                   /* fork (glibc's fork() comes so) */
        ret = lx_child(f, b, 1);
        if (ret > 0) {
            Process *p = proc_find((int)ret);
            Thread *t = 0;
            for (int i = 0; i < thread_top; i++) if (threads[i].tid == ret) t = &threads[i];
            if ((a & LX_CLONE_PARENT_SETTID) && user_ok(c, 4)) *(u32 *)c = (u32)ret;
            if (p && (a & LX_CLONE_CHILD_SETTID)) { u32 tid = (u32)ret; vm_poke(p->vm, d, (const u8 *)&tid, 4); }
            if (t && (a & LX_CLONE_CHILD_CLEARTID)) t->clear_tid = d;
        }
        return ret;
    }
    if ((a & (LX_CLONE_VM | LX_CLONE_SIGHAND | LX_CLONE_THREAD)) != (LX_CLONE_VM | LX_CLONE_SIGHAND | LX_CLONE_THREAD)) return -C_ENOSYS;
    ret = thread_create(f, b, e, (a & LX_CLONE_SETTLS) != 0);
    if (ret > 0) {
        Thread *t = 0;
        for (int i = 0; i < thread_top; i++) if (threads[i].tid == ret) t = &threads[i];
        if ((a & LX_CLONE_PARENT_SETTID) && user_ok(c, 4)) *(u32 *)c = (u32)ret;
        if (t && (a & LX_CLONE_CHILD_CLEARTID)) t->clear_tid = d;
        if (t && (a & LX_CLONE_CHILD_SETTID) && user_ok(d, 4)) *(u32 *)d = (u32)ret;
    }
    return ret;
}

/* futex(addr, op, val, timeout, addr2, val3): WAIT puts the thread to sleep */
static Frame *lx_futex(Frame *f, u64 a, u64 b, u64 c, u64 d, u64 e, u64 g) {
    int op = a ? (int)(b & LX_FUTEX_CMD_MASK) : -1;
    i64 ms = -1, ret;
    if (op == 0 || op == 9) {                                                   /* WAIT, WAIT_BITSET */
        if (d) {
            u64 s, ns;
            if (!user_ok(d, 16)) return lx_answer(f, -C_EFAULT);
            s = ((u64 *)d)[0]; ns = ((u64 *)d)[1];
            ms = (i64)(s * 1000 + (ns + 999999) / 1000000);
            if (op == 9 && (b & 256)) ms = 10;                                  /* absolute wall clock time: wake early, the caller looks again */
            else if (op == 9) ms = ms > (i64)ticks ? ms - (i64)ticks : 0;       /* absolute monotonic time */
        }
        return wait_on_address(f, a, (u32)c, ms);
    }
    if (op == 1 || op == 10) return lx_answer(f, wake_address(current, a, (int)c));   /* WAKE, WAKE_BITSET */
    if (op == 3 || op == 4) {                                                   /* REQUEUE, CMP_REQUEUE */
        if (op == 4 && *(volatile u32 *)a != (u32)g) return lx_answer(f, -C_EAGAIN);
        ret = wake_address(current, a, (int)c);
        ret += move_waiters(current, a, e, (int)d);
        return lx_answer(f, ret);
    }
    return lx_answer(f, -C_ENOSYS);
}

/* Memory, threads and waiting; 0 if it is none of these */
static Frame *lx_memory_threads(Frame *f) {
    u64 nr = f->rax, a = f->rdi, b = f->rsi, c = f->rdx, d = f->r10, e = f->r8, g = f->r9;
    i64 ret = -C_ENOSYS;
    switch (nr) {
    /* memory */
    case 9:   ret = lx_mmap(a, b, c, d, (int)e, g); break;                          /* mmap */
    case 10:  ret = vm_protect(current->vm, a, b, c & 7); break;                    /* mprotect */
    case 11:  ret = vm_release(current->vm, a, b); break;                           /* munmap */
    case 12:  ret = lx_brk(a); break;                                               /* brk */
    case 25:  ret = vm_covered(current->vm, a, b) ? -C_ENOMEM : -C_EFAULT; break;   /* mremap: no moving yet */
    case 28:  ret = c == 4 ? vm_discard(current->vm, a, b) : 0; break;              /* madvise: DONTNEED, the rest is a hint */
    case 26:  vm_sync(current->vm, a, b); ret = 0; break;                          /* msync: files are in memory; saved soon */
    case 149: case 150: case 151: case 152: ret = 0; break;                         /* mlock & co: nothing is swapped */

    /* threads and waiting */
    case 56:                                                                        /* clone(flags, stack, ptid, ctid, tls) */
        if (cur->vfork_child) return lx_vfork_wait(f, nr);                          /* (vfork's parent, back again) */
        ret = lx_clone(f, a, b, c, d, e);
        if (ret > 0 && cur->vfork_child) return net_wait(f, nr);                    /* wait for the child (lx_vfork_wait) */
        break;
    case 435: ret = -C_ENOSYS; break;                                               /* clone3: libraries fall back to clone */
    case 186: ret = cur->tid; break;                                                /* gettid */
    case 218: cur->clear_tid = a; ret = cur->tid; break;                            /* set_tid_address */
    case 273: case 274: ret = 0; break;                                             /* set/get_robust_list */
    case 334: ret = -C_ENOSYS; break;                                               /* rseq */
    case 324:                                                                       /* membarrier */
        if (a == 0) { ret = 1 | 8 | 16; break; }                                    /* QUERY: GLOBAL, PRIVATE_EXPEDITED (+REGISTER) */
        if (a & (1 | 2 | 8)) smp_tlb_flush(current->vm->pml4, 0, PAGE_SIZE);        /* every other core running this program takes an */
        ret = 0;                                                                    /* interrupt (a full barrier) and answers before we go on */
        break;
    case 158:                                                                       /* arch_prctl */
        if (a == LX_ARCH_SET_FS) { cur->fs_base = b; wrmsr(MSR_FS_BASE, b); ret = 0; }
        else if (a == LX_ARCH_GET_FS) { if (user_ok(b, 8)) { *(u64 *)b = cur->fs_base; ret = 0; } else ret = -C_EFAULT; }
        else if (a == LX_ARCH_SET_GS) {                                             /* GS: the program's while it runs */
            if (b >= U_END) ret = -C_EPERM;                                         /* (as Linux: only its own addresses) */
            else { cur->gs_base = b; wrmsr(MSR_KERNEL_GS_BASE, b); ret = 0; }       /* (in the kernel it waits there: swapgs) */
        }
        else if (a == LX_ARCH_GET_GS) { if (user_ok(b, 8)) { *(u64 *)b = cur->gs_base; ret = 0; } else ret = -C_EFAULT; }
        else ret = -C_EINVAL;
        break;
    case 202: return lx_futex(f, a, b, c, d, e, g);                                 /* futex(addr, op, val, timeout, addr2, val3) */
    case 24: f->rax = 0; return schedule(f);                                        /* sched_yield */
    case 204:                                                                       /* sched_getaffinity: every running core */
        if (b < 8 || !user_ok(c, b > 128 ? 128 : b)) { ret = -C_EINVAL; break; }
        memset((void *)c, 0, b > 128 ? 128 : b);
        for (int i = 0; i < smp_online && i < 64; i++) ((u8 *)c)[i / 8] |= (u8)(1 << (i % 8));
        ret = 8;
        break;
    case 203: ret = 0; break;                                                       /* sched_setaffinity */
    case 309:                                                                       /* getcpu(cpu, node): this core, node 0 */
        if ((a && !user_ok(a, 4)) || (b && !user_ok(b, 4))) { ret = -C_EFAULT; break; }
        if (a) *(u32 *)a = (u32)this_cpu()->id;
        if (b) *(u32 *)b = 0;
        ret = 0;
        break;
    case 141: case 140: ret = 0; break;                                             /* setpriority / getpriority */
    case 143: case 144: case 145: case 146: case 147: case 148: ret = 0; break;     /* sched_*param / scheduler */
    default:
        return 0;
    }
    return lx_answer(f, ret);
}

/* getrusage(who, rusage*): the CPU time */
static i64 lx_rusage(u64 a, u64 b) {
    if (!user_ok(b, 144)) return -C_EFAULT;
    memset((void *)b, 0, 144);
    ((u64 *)b)[0] = (a == 1 ? cur->cpu_time : current->cpu_time) / 1000;       /* ru_utime */
    ((u64 *)b)[1] = (a == 1 ? cur->cpu_time : current->cpu_time) % 1000 * 1000;
    return 0;
}

/* Signals, who am I, limits and time; 0 if it is none of these */
static Frame *lx_signals_ids_time(Frame *f) {
    u64 nr = f->rax, a = f->rdi, b = f->rsi, c = f->rdx, d = f->r10;
    i64 ret = -C_ENOSYS;
    switch (nr) {
    /* signals */
    case 13:  ret = sys_sigaction((int)a, b, c); break;
    case 14:  ret = sys_sigprocmask((int)a, b, c); break;
    case 15:  return sys_sigreturn(f);
    case 131: ret = sys_sigaltstack(a, b); break;
    case 127: if (user_ok(a, 8)) { *(u64 *)a = cur->sig_pending; ret = 0; } else ret = -C_EFAULT; break;   /* rt_sigpending */
    case 62:  ret = signal_send((int)a, 0, (int)b); break;                          /* kill */
    case 200: ret = signal_send(current->pid, (int)a, (int)b); break;               /* tkill */
    case 234: ret = signal_send((int)a, (int)b, (int)c); break;                     /* tgkill */

    /* who am I */
    /* A Linux program is user 1000 (a normal user, as the first user on a Linux PC), 0 (root) only while it
       may do sudo things: pip and others warn or refuse when they think they run as root without reason */
    case 102: case 104: case 107: case 108: ret = lx_uid(); break;                  /* getuid getgid geteuid getegid */
    case 118: case 120:                                                             /* getresuid / getresgid */
        if (user_ok(a, 4) && user_ok(b, 4) && user_ok(c, 4)) { *(u32 *)a = *(u32 *)b = *(u32 *)c = (u32)lx_uid(); ret = 0; } else ret = -C_EFAULT;
        break;
    case 105: case 106: case 113: case 114: case 117: case 119: ret = 0; break;     /* set*id: everyone is the same user here */
    case 111: case 121: case 124: ret = current->pid; break;                        /* getpgrp getpgid getsid */
    case 109: case 112: ret = 0; break;                                             /* setpgid setsid */
    case 95:  ret = 022; break;                                                     /* umask */
    case 157: ret = 0; break;                                                       /* prctl (thread names etc.) */
    case 135: ret = 0; break;                                                       /* personality */
    case 99:  ret = lx_sysinfo(a); break;
    case 97:  ret = lx_rlimit((int)a, b); break;                                    /* getrlimit */
    case 160: ret = 0; break;                                                       /* setrlimit */
    case 302: ret = lx_rlimit((int)b, d); break;                                    /* prlimit64 */
    case 98:  ret = lx_rusage(a, b); break;                                         /* getrusage */
    case 318:                                                                       /* getrandom */
        ret = dev_read(FDEV_RANDOM, a, b);
        break;

    /* time */
    case 228: ret = lx_clock((int)a, b); break;                                     /* clock_gettime (CPU clocks) */
    case 229:                                                                       /* clock_getres: 1 ms */
        if (b) { if (!user_ok(b, 16)) { ret = -C_EFAULT; break; } ((u64 *)b)[0] = 0; ((u64 *)b)[1] = 1000000; }
        ret = 0;
        break;
    case 230: {                                                                     /* clock_nanosleep(clock, flags, req, rem) */
        u64 ms;
        if (!user_ok(c, 16)) { ret = -C_EFAULT; break; }
        ms = ((u64 *)c)[0] * 1000 + (((u64 *)c)[1] + 999999) / 1000000;
        if (b & 1) ms = ms > ticks ? ms - ticks : 0;                                /* TIMER_ABSTIME (monotonic) */
        cur->wake = ticks + (ms ? ms : 1);
        cur->state = TS_WAITING;
        f->rax = 0;
        return schedule(f);
    }
    default:
        return 0;
    }
    return lx_answer(f, ret);
}

/* statfs(path, buf) / fstatfs(fd, buf): one disk */
static i64 lx_statfs(u64 nr, u64 a, u64 b) {
    char path[256];
    int r;
    u64 buf = b;
    if (nr == 137 && (r = fetch_path(a, path, sizeof(path))) <= 0) return path_err(r);
    if (nr == 137 && !node_find(path) && strcmp(path, "/dev/shm")) return -C_ENOENT;
    if (nr == 138 && !fd_get((int)a)) return -C_EBADF;
    if (!user_ok(buf, 120)) return -C_EFAULT;
    memset((void *)buf, 0, 120);
    ((u64 *)buf)[0] = nr == 137 && !strcmp(path, "/dev/shm") ? 0x01021994 : LX_MSDOS_SUPER_MAGIC;   /* f_type (/dev/shm: tmpfs, shm.c) */
    ((u64 *)buf)[1] = 4096;                                                     /* f_bsize */
    ((u64 *)buf)[2] = memory_total() / 4096;                                    /* f_blocks */
    ((u64 *)buf)[3] = ((u64 *)buf)[4] = memory_free() / 4096;                   /* f_bfree, f_bavail */
    ((u64 *)buf)[8] = 255;                                                      /* f_namelen */
    ((u64 *)buf)[9] = 4096;                                                     /* f_frsize */
    return 0;
}

/* newfstatat(dirfd, path, buf, flags) */
static i64 lx_fstatat(u64 a, u64 b, u64 c, u64 d) {
    char path[256];
    int r;
    if ((d & LX_AT_EMPTY_PATH) && user_ok(b, 1) && !*(char *)b) {               /* the fd itself */
        OpenFile *o = fd_get((int)a);
        if (!o) return -C_EBADF;
        if (!user_ok(c, 144)) return -C_EFAULT;
        stat_fill(o->node, o, c);
        return 0;
    }
    if ((r = at_path((int)a, b, path, sizeof(path))) <= 0) return path_err(r);
    return linux_stat(path, c);
}

/* readlink(path, buf, max) / readlinkat(dirfd, path, buf, max): only /proc/self/exe */
static i64 lx_readlink(u64 nr, u64 a, u64 b, u64 c, u64 d) {
    u64 up = nr == 89 ? a : b, buf = nr == 89 ? b : c, max = nr == 89 ? c : d;
    char raw[256];
    if (!fetch_string(up, raw, sizeof(raw))) return -C_EFAULT;
    if (!strcmp(raw, "/proc/self/exe")) {
        int n = strlen(current->path);
        if (!user_ok(buf, max)) return -C_EFAULT;
        if ((u64)n > max) n = (int)max;
        memcpy((void *)buf, current->path, n);
        return n;
    }
    return -C_EINVAL;                                                           /* Colibri has no links: "not a link" */
}

/* pread64 / pwrite64(fd, buf, n, pos) */
static i64 lx_pread_write(u64 nr, u64 a, u64 b, u64 c, u64 d) {
    OpenFile *o = fd_get((int)a);
    u64 keep;
    i64 ret;
    if (!o) return -C_EBADF;
    if (!o->node && !(o->chr && chardev_seekable(o->chr))) return -29;          /* ESPIPE (memory files may: memfd) */
    keep = o->pos;
    o->pos = d;
    ret = nr == 17 ? sys_read((int)a, b, c) : sys_write((int)a, b, c);
    o->pos = keep;
    return ret;
}

/* readv / writev(fd, iov, count) */
static i64 lx_readv_writev(u64 nr, u64 a, u64 b, u64 c) {
    i64 total = 0;
    if (c > 1024 || !user_ok(b, c * 16)) return -C_EINVAL;
    for (u64 i = 0; i < c; i++) {
        u64 base = ((u64 *)b)[i * 2], len = ((u64 *)b)[i * 2 + 1];
        i64 n;
        if (!len) continue;
        n = nr == 19 ? sys_read((int)a, base, len) : sys_write((int)a, base, len);
        if (n < 0) { if (!total) total = n; break; }
        total += n;
        if ((u64)n < len) break;
    }
    return total;
}

/* fchdir(fd) */
static i64 lx_fchdir(u64 a) {
    OpenFile *o = fd_get((int)a);
    if (!o || !o->node || !o->node->is_dir) return -C_EBADF;
    full_path(o->node, current->cwd, sizeof(current->cwd));
    return 0;
}

/* mkdirat(dirfd, path, mode) */
static i64 lx_mkdirat(u64 a, u64 b) {
    char path[256];
    int r;
    if ((r = at_path((int)a, b, path, sizeof(path))) <= 0) return path_err(r);
    if (node_find(path)) return -C_EEXIST;
    if (path_locked(path)) return -C_EPERM;
    return node_create(path, 1) ? 0 : -C_ENOENT;
}

/* unlinkat(dirfd, path, flags) */
/* unlink a file / rmdir an empty folder, as Linux does: rmtree and tempfile count on it */
static i64 lx_remove(const char *path, int folder) {
    Node *n = node_find(path);
    if (!n) return -C_ENOENT;
    if (folder && !n->is_dir) return -C_ENOTDIR;
    if (!folder && n->is_dir) return -C_EISDIR;
    if (folder && n->child) return -C_ENOTEMPTY;
    if (path_locked(path) || programs_using(path, 0)) return -C_EPERM;
    return node_delete(n);
}
static i64 lx_unlinkat(u64 a, u64 b, u64 c) {                                    /* c: AT_REMOVEDIR (0x200) = a folder */
    char path[256];
    int r;
    if ((r = at_path((int)a, b, path, sizeof(path))) <= 0) return path_err(r);
    if (!(c & 0x200) && (r = (int)shm_unlink_path(path)) != 1) return r;       /* /dev/shm (shm.c) */
    return lx_remove(path, (c & 0x200) != 0);
}

/* link(old, new): Colibri's files have no second names, so the new name gets a copy of the file (programs
   use it to put a file in place at once: the X server's lock file, mailbox and temp files) */
static i64 lx_link(const char *from, const char *to) {
    Node *n = node_find(from), *t;
    if (!n) return -C_ENOENT;
    if (n->is_dir) return -C_EPERM;
    if (node_find(to)) return -17;                                              /* EEXIST */
    if (path_locked(to)) return -C_EPERM;
    if (!node_ready(n)) return -C_EIO;                                          /* (still on the stick, or read piece by piece) */
    if (!(t = node_create(to, 0))) return -C_ENOENT;
    if (n->size && node_write(t, 0, n->data, n->size) < 0) { node_delete(t); return -C_ENOMEM; }
    files_changed(t);
    return 0;
}

/* fallocate(fd, mode, offset, length): room for that much (memory files and files only grow here; Xwayland's pictures) */
static i64 lx_fallocate(u64 a, u64 b, u64 c, u64 d) {
    OpenFile *o = fd_get((int)a);
    if (!o) return -C_EBADF;
    if (b & ~1ull) return -95;                                                  /* EOPNOTSUPP: punching holes and such */
    if (o->chr && chardev_seekable(o->chr)) return chardev_size(o->chr) >= c + d ? 0 : chardev_resize(o->chr, c + d);
    if (!o->node || o->node->is_dir || (o->flags & 3) == C_O_RDONLY) return -C_EBADF;
    if (!(b & 1) && o->node->size < c + d) { node_truncate(o->node, c + d); files_changed(o->node); }   /* (1 = KEEP_SIZE) */
    return 0;
}

/* ftruncate(fd, length) */
static i64 lx_ftruncate(u64 a, u64 b) {
    OpenFile *o = fd_get((int)a);
    if (o && o->chr) return chardev_resize(o->chr, b);                          /* shared memory (shared.c) */
    if (!o || !o->node || o->node->is_dir || (o->flags & 3) == C_O_RDONLY) return -C_EBADF;     /* (opened for reading only) */
    node_truncate(o->node, b);
    files_changed(o->node);
    return 0;
}

/* poll(fds, n, timeout ms, -1 = for ever): files are always ready, sockets when they are (sock.c). Nothing ready
   and time left: LX_AGAIN, the call comes again (current->net_deadline keeps when it ends) */
static i64 lx_poll(u64 a, u64 b, i64 timeout) {
    u64 n = b, ready = 0;
    if (n > MAX_FILES || !user_ok(a, n * 8)) return -C_EINVAL;
    for (u64 i = 0; i < n; i++) {
        int fd = *(int *)(a + i * 8);
        short ev = *(short *)(a + i * 8 + 4), rev = 0;
        OpenFile *o = fd_get(fd);
        if (fd < 0) { *(short *)(a + i * 8 + 6) = 0; continue; }
        rev = o ? file_ready(o, ev) : LX_POLLNVAL;                                /* (epoll.c: pipes, devices, sockets ...) */
        *(short *)(a + i * 8 + 6) = rev;
        if (rev) ready++;
    }
    if (!ready && timeout) {
        if (!current->net_deadline) current->net_deadline = ticks + (timeout < 0 ? (u64)1 << 62 : (u64)timeout);
        if (ticks < current->net_deadline) return LX_AGAIN;
    }
    current->net_deadline = 0;
    return ready;
}

/* select(n, read, write, except, timeout): the same as poll, with bit sets. The sets change only when
   it answers (a call that waits comes again with them as they were) */
static i64 lx_select(int n, u64 rd, u64 wr, u64 ex, i64 timeout) {
    u64 got[3][MAX_FILES / 64], ready = 0;
    u64 sets[3] = {rd, wr, ex};
    if (n < 0 || n > MAX_FILES) return -C_EINVAL;
    for (int k = 0; k < 3; k++) if (sets[k] && !user_ok(sets[k], (u64)(n + 63) / 64 * 8)) return -C_EFAULT;
    memset(got, 0, sizeof(got));
    for (int fd = 0; fd < n; fd++) {
        short want = 0, rev;
        if (rd && ((u64 *)rd)[fd / 64] >> (fd % 64) & 1) want |= 1;
        if (wr && ((u64 *)wr)[fd / 64] >> (fd % 64) & 1) want |= 4;
        if (!want && !(ex && ((u64 *)ex)[fd / 64] >> (fd % 64) & 1)) continue;
        if (!fd_get(fd)) return -C_EBADF;
        rev = file_ready(fd_get(fd), want);
        if ((want & 1) && (rev & (1 | 8 | 16))) { got[0][fd / 64] |= 1ull << (fd % 64); ready++; }   /* (an end or an error reads too) */
        if ((want & 4) && (rev & (4 | 8))) { got[1][fd / 64] |= 1ull << (fd % 64); ready++; }
    }
    if (!ready && timeout) {
        if (!current->net_deadline) current->net_deadline = ticks + (timeout < 0 ? (u64)1 << 62 : (u64)timeout);
        if (ticks < current->net_deadline) return LX_AGAIN;
    }
    current->net_deadline = 0;
    for (int k = 0; k < 3; k++) if (sets[k]) memcpy((void *)sets[k], got[k], (u64)(n + 63) / 64 * 8);
    return ready;
}

/* waitid(idtype, id, siginfo, options): how a started program ended, like wait4, told as a siginfo.
   P_PID (one program) and P_ALL (any of its own); WNOHANG: do not wait; WNOWAIT: ask again later.
   Waits by looking again soon (net_wait), as wait4 does. */
#define LX_P_ALL   0
#define LX_P_PID   1
#define LX_WNOHANG 1
#define LX_WNOWAIT 0x1000000
static i64 lx_waitid(u64 type, u64 id, u64 info, u64 opts, int *wait) {
    int code, got;
    if (type != LX_P_ALL && type != LX_P_PID) return -C_EINVAL;
    if (info && !user_ok(info, 128)) return -C_EFAULT;
    got = child_ended(type == LX_P_ALL ? -1 : (int)id, !(opts & LX_WNOWAIT), &code);   /* (process.c) */
    if (got < 0) return got;
    if (info) {
        u8 *si = (u8 *)info;
        memset(si, 0, 128);                             /* (none ended yet: si_pid 0) */
        if (got) {
            *(int *)(si + 0) = 17;                      /* si_signo: SIGCHLD */
            *(int *)(si + 8) = 1;                       /* si_code: CLD_EXITED */
            *(int *)(si + 16) = got;                    /* si_pid */
            *(int *)(si + 24) = code & 0xFF;            /* si_status */
        }
    }
    if (!got && !(opts & LX_WNOHANG)) *wait = 1;
    return 0;
}

static i64 eventfd_new(u64 initval, u64 flags);         /* eventfd.c */
static i64 proc_open(const char *path, int flags);      /* procfs.c */
static i64 shm_open_path(const char *path, int flags);  /* shm.c */
static i64 shm_unlink_path(const char *path);

/* Files and starting programs; 0 if it is none of these */
static Frame *lx_files(Frame *f) {
    u64 nr = f->rax, a = f->rdi, b = f->rsi, c = f->rdx, d = f->r10;
    i64 ret = -C_ENOSYS;
    char path[256];
    int r;
    switch (nr) {
    case 137: case 138: ret = lx_statfs(nr, a, b); break;                           /* statfs, fstatfs: one disk */
    case 257:                                                                       /* openat(dirfd, path, flags, mode) */
        if ((r = at_path((int)a, b, path, sizeof(path))) <= 0) { ret = path_err(r); break; }
        if ((ret = proc_open(path, (int)c)) != 1) break;                            /* /proc: written now (procfs.c) */
        if ((ret = shm_open_path(path, (int)c)) != 1) break;                        /* /dev/shm: shared memory (shm.c) */
        ret = file_open(path, (int)c);
        break;
    case 4: case 6:                                                                 /* stat, lstat */
        if ((r = fetch_path(a, path, sizeof(path))) <= 0) { ret = path_err(r); break; }
        ret = linux_stat(path, b);
        break;
    case 262: ret = lx_fstatat(a, b, c, d); break;                                  /* newfstatat(dirfd, path, buf, flags) */
    case 332: ret = -C_ENOSYS; break;                                               /* statx: libraries fall back */
    case 21: case 269: case 439:                                                    /* access, faccessat, faccessat2 */
        r = nr == 21 ? fetch_path(a, path, sizeof(path)) : at_path((int)a, b, path, sizeof(path));
        if (r <= 0) { ret = path_err(r); break; }
        ret = node_find(path) || chardev_find(path) || dev_kind(path) || proc_known(path) ? 0 : -C_ENOENT;
        break;
    case SYS_READLINK: case 267: ret = lx_readlink(nr, a, b, c, d); break;          /* readlink, readlinkat */
    case 17: case 18: ret = lx_pread_write(nr, a, b, c, d); break;                  /* pread64, pwrite64(fd, buf, n, pos) */
    case 19: case 20: ret = lx_readv_writev(nr, a, b, c); break;                    /* readv, writev(fd, iov, count) */
    case 81:  ret = lx_fchdir(a); break;                                            /* fchdir */
    case 258: ret = lx_mkdirat(a, b); break;                                        /* mkdirat */
    case 263: ret = lx_unlinkat(a, b, c); break;                                    /* unlinkat */
    case 86: case 265: {                                                            /* link(old, new), linkat(dir, old, dir, new, flags) */
        char to[256];
        r = nr == 86 ? fetch_path(a, path, sizeof(path)) : at_path((int)a, b, path, sizeof(path));
        if (r <= 0) { ret = path_err(r); break; }
        r = nr == 86 ? fetch_path(b, to, sizeof(to)) : at_path((int)c, d, to, sizeof(to));
        if (r <= 0) { ret = path_err(r); break; }
        ret = lx_link(path, to);
        break;
    }
    case 84:                                                                        /* rmdir */
        if ((r = fetch_path(a, path, sizeof(path))) <= 0) { ret = path_err(r); break; }
        ret = lx_remove(path, 1);
        break;
    case 90: case 91: case 268: case 92: case 93: case 94: case 260:               /* chmod, fchmod, fchmodat, chown ...: */
    case 132: case 235: case 261: case 280:                                         /* utime, utimes, futimesat, utimensat: */
        ret = 0;                                                                    /* Colibri keeps no modes, owners or times per file */
        break;
    case 319: ret = shared_new(); break;                                            /* memfd_create(name, flags) */
    case 77:  ret = lx_ftruncate(a, b); break;                                      /* ftruncate */
    case 74: case 75: ret = fd_get((int)a) ? 0 : -C_EBADF; break;                   /* fsync, fdatasync: saved a moment later anyway */
    case 292: {                                                                     /* dup3(old, new, flags) = dup2 + O_CLOEXEC */
        Frame *back;
        if (a == b) { ret = -C_EINVAL; break; }
        f->rax = 33;
        f->rdx = 0;
        back = syscall_dispatch(f);
        if ((i64)f->rax >= 0 && (c & LX_O_CLOEXEC)) current->files[f->rax].flags |= LX_O_CLOEXEC;
        return back;
    }
    case 7: case 271: {                                                             /* poll(fds, n, ms), ppoll(fds, n, timespec*, mask) */
        i64 ms = (int)c;
        if (nr == 271) ms = !c ? -1 : user_ok(c, 16) ? (i64)(((u64 *)c)[0] * 1000 + ((u64 *)c)[1] / 1000000) : 0;
        ret = lx_poll(a, b, ms);
        if (ret == LX_AGAIN) return net_wait(f, nr);                                /* nothing yet: look again soon */
        break;
    }
    case 23: case 270: {                                                            /* select(.., timeval*), pselect6(.., timespec*, mask) */
        u64 t = f->r8;
        i64 ms = -1;
        if (t) {
            if (!user_ok(t, 16)) { ret = -C_EFAULT; break; }
            ms = (i64)(((u64 *)t)[0] * 1000 + (nr == 23 ? ((u64 *)t)[1] / 1000 : ((u64 *)t)[1] / 1000000));
        }
        ret = lx_select((int)a, b, c, d, ms);
        if (ret == LX_AGAIN) return net_wait(f, nr);
        break;
    }
    case 59: case 322:                                                              /* execve, execveat */
        ret = lx_execve(f, nr == 59 ? L_AT_FDCWD : (int)a, nr == 59 ? a : b, nr == 59 ? b : c, nr == 59 ? c : d);
        if (!ret) return f;                                                         /* the new program starts */
        if (ret == LX_AGAIN) { f->rip -= 2; f->rax = nr; return schedule(f); }      /* "syscall" is 2 bytes: run it again */
        break;
    case 57: ret = lx_child(f, 0, 1); break;                                        /* fork: a copy of the memory */
    case 285: ret = lx_fallocate(a, b, c, d); break;                                /* fallocate */
    case 36: case 38: ret = -C_ENOSYS; break;                                       /* getitimer, setitimer: no timer signals yet
                                                                                       (the X server then schedules without them) */
    case 58:                                                                        /* vfork */
        if (cur->vfork_child) return lx_vfork_wait(f, nr);
        ret = lx_vfork(f, 0);
        if (ret > 0) return net_wait(f, nr);
        break;
    case 247: {                                                                     /* waitid(type, id, info, options) */
        int wait = 0;
        ret = lx_waitid(a, b, c, d, &wait);
        if (wait) return net_wait(f, nr);
        break;
    }
    case 284: ret = eventfd_new(a, 0); break;                                       /* eventfd(initval) */
    case 290: ret = eventfd_new(a, b); break;                                       /* eventfd2(initval, flags) */
    case 187: case 221: ret = fd_get((int)a) ? 0 : -C_EBADF; break;                 /* readahead, fadvise64: only hints */
    case 179: ret = -C_ENOSYS; break;                                               /* quotactl: FAT has no quotas (as Linux without them) */
    case 436: {                                                                     /* close_range(first, last, flags) */
        if (c & ~6ull || a > b) { ret = -C_EINVAL; break; }                         /* (UNSHARE 2: files are never shared; CLOEXEC 4) */
        for (u64 fd = a; fd <= b && fd < MAX_FILES; fd++) {
            OpenFile *o = fd_get((int)fd);
            if (!o) continue;
            if (c & 4) o->flags |= LX_O_CLOEXEC;
            else file_close(o);
        }
        ret = 0;
        break;
    }
    case 88: case 266: ret = -C_EPERM; break;                                       /* symlink, symlinkat: FAT has no links
                                                                                       (Linux says the same on FAT) */
    case 213: ret = (int)a > 0 ? ep_create(0) : -C_EINVAL; break;                   /* epoll_create(size) */
    case 291: ret = a & ~(u64)LX_O_CLOEXEC ? -C_EINVAL : ep_create(a != 0); break;  /* epoll_create1(flags) */
    case 233: ret = ep_ctl((int)a, (int)b, (int)c, d); break;                       /* epoll_ctl(epfd, op, fd, event) */
    case 232: case 281: case 441: {                                                 /* epoll_wait, epoll_pwait(.., mask), epoll_pwait2(.., timespec, mask) */
        int wait;
        i64 ms = (int)d;
        if (nr == 441) ms = !d ? -1 : user_ok(d, 16) ? (i64)(((u64 *)d)[0] * 1000 + ((u64 *)d)[1] / 1000000) : 0;
        ret = ep_wait((int)a, b, (int)c, ms, &wait);
        if (wait) return net_wait(f, nr);                                           /* nothing yet: look again soon */
        break;
    }
    default:
        return 0;
    }
    return lx_answer(f, ret);
}

static Frame *linux_syscall(Frame *f) {
    u64 nr = f->rax;
    Frame *r = lx_memory_threads(f);
    if (!r) r = lx_sockets(f);
    if (!r) r = lx_signals_ids_time(f);
    if (!r) r = lx_files(f);
    if (r) return r;
    klog("Linux call %lu not there yet (%s)", nr, current->name);
    return lx_answer(f, -C_ENOSYS);
}
