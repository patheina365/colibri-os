/* Colibri OS -- /proc for Linux programs: files the kernel writes when they are opened.

   Linux programs read about themselves and the computer in /proc. Colibri has no such folder; when a
   program opens one of these files, the kernel writes its text right then into a file that is only
   memory (a device without a name, chardev.c), which the program reads like any file.

   One table says which files there are and who writes them: a new one is one line (and a writer).
     "pid/..."  about the program itself: /proc/self/..., /proc/<its pid>/..., /proc/thread-self/...,
                /proc/self/task/<thread>/... all mean the program asking
     the rest   about the computer: /proc/cpuinfo, /proc/meminfo ...
   /proc/self/fd/<n> opens the program's own file n again (as Linux does).
   A few files elsewhere come from here too: /sys/devices/system/cpu/... (the cores) and /etc/machine-id
   (linux.c sends it to /proc/colibri/machine-id).
   Anything else under /proc or /sys that a program asks for is written to the log once ("... which is not
   there yet"), so one sees what to add next. */

typedef struct { char *text; u64 len; int sink; } ProcText;   /* sink: writes are taken and dropped */

static i64 proc_rw_at(CharDev *d, void *ctx, u8 *buf, u64 n, u64 pos, int write) {
    ProcText *t = (ProcText *)ctx;
    if (write) return t->sink ? (i64)n : -C_EBADF;
    if (pos >= t->len) return 0;
    if (n > t->len - pos) n = t->len - pos;
    memcpy(buf, t->text + pos, n);
    return (i64)n;
}
static u64 proc_size(CharDev *d, void *ctx) { return 0; }      /* (like Linux: /proc files say 0 bytes) */
static void proc_close(CharDev *d, void *ctx) { kfree(((ProcText *)ctx)->text); kfree(ctx); }

static CharDev proc_dev = {.name = "proc", .rw_at = proc_rw_at, .size = proc_size, .close = proc_close};

#define PUT(...) (n += (u64)format(out + n, n < max ? (int)(max - n) : 0, __VA_ARGS__))

/* --- about the program itself ------------------------------------------------------------- */

/* maps: "start-end rwxp offset 00:00 inode path" for every region (glibc's pthread_getattr_np finds
   the main thread's stack here) */
static u64 proc_maps(char *out, u64 max) {
    Vm *v = current->vm;
    Node *root = node_find("/");
    u64 n = 0;
    for (int i = 0; i < v->n && n + 400 < max; i++) {
        VmRegion *r = &v->r[i];
        char name[300] = "";
        u64 off = 0;
        if (r->kind == VMK_FILE && r->fm && root) {
            Node *f = where_node(root->child, r->fm, 0);       /* (signal.c) */
            if (f) { full_path(f, name, sizeof(name)); off = r->off; }
        } else if (r->kind == VMK_STACK && r->end == U_STACK_TOP) format(name, sizeof(name), "[stack]");
        else if (r->kind == VMK_HEAP) format(name, sizeof(name), "[heap]");
        else if (r->kind == VMK_PROGRAM && r->start < LD_LOADER) format(name, sizeof(name), "%s", current->path);
        PUT("%lx-%lx %c%c%c%c %08lx 00:00 %d", r->start, r->end, r->prot & VM_R ? 'r' : '-', r->prot & VM_W ? 'w' : '-',
            r->prot & VM_X ? 'x' : '-', r->kind == VMK_DEVICE ? 's' : 'p', off, name[0] ? 1 : 0);
        PUT(name[0] ? "                          %s\n" : "\n", name);
    }
    return n;
}

static u64 proc_mem_size(void) {
    u64 sum = 0;
    for (int i = 0; i < current->vm->n; i++) sum += current->vm->r[i].end - current->vm->r[i].start;
    return sum;
}

/* stat: one line, 52 fields; what Colibri does not count is 0 */
static u64 proc_stat_self(char *out, u64 max) {
    u64 n = 0;
    PUT("%d (%s) R %d %d %d 0 -1 0 0 0 0 0 %lu 0 0 0 20 0 %d 0 0 %lu %lu 18446744073709551615 0 0 0 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n",
        current->pid, current->name, current->parent, current->pid, current->pid, ticks / 10, current->threads,
        proc_mem_size(), current->vm->pages);
    return n;
}

static u64 proc_status(char *out, u64 max) {
    u64 n = 0;
    PUT("Name:\t%s\nState:\tR (running)\nTgid:\t%d\nPid:\t%d\nPPid:\t%d\nUid:\t0\t0\t0\t0\nGid:\t0\t0\t0\t0\n"
        "VmSize:\t%lu kB\nVmRSS:\t%lu kB\nThreads:\t%d\nTracerPid:\t0\n",
        current->name, current->pid, current->pid, current->parent, proc_mem_size() / 1024, current->vm->pages * 4,
        current->threads);
    return n;
}

static u64 proc_statm(char *out, u64 max) {               /* in pages: size resident shared text lib data dt */
    return (u64)format(out, (int)max, "%lu %lu 0 0 0 %lu 0\n", proc_mem_size() / 4096, current->vm->pages, current->vm->pages);
}

static u64 proc_cmdline(char *out, u64 max) {
    u64 n = (u64)format(out, (int)max, "%s", current->path);
    return n + 1 < max ? n + 1 : n;                             /* (ends with a 0, as Linux's) */
}

static u64 proc_cgroup(char *out, u64 max) { return (u64)format(out, (int)max, "0::/\n"); }
static u64 proc_zero(char *out, u64 max) { return (u64)format(out, (int)max, "0\n"); }

/* --- about the computer -------------------------------------------------------------------- */

static u64 proc_cpuinfo(char *out, u64 max) {
    static const struct { u32 leaf, reg, bit; const char *name; } flags[] = {
        {1, 3, 0, "fpu"}, {1, 3, 4, "tsc"}, {1, 3, 15, "cmov"}, {1, 3, 23, "mmx"}, {1, 3, 25, "sse"}, {1, 3, 26, "sse2"},
        {1, 2, 0, "pni"}, {1, 2, 1, "pclmulqdq"}, {1, 2, 9, "ssse3"}, {1, 2, 12, "fma"}, {1, 2, 13, "cx16"},
        {1, 2, 19, "sse4_1"}, {1, 2, 20, "sse4_2"}, {1, 2, 22, "movbe"}, {1, 2, 23, "popcnt"}, {1, 2, 25, "aes"},
        {1, 2, 26, "xsave"}, {1, 2, 28, "avx"}, {1, 2, 29, "f16c"}, {1, 2, 30, "rdrand"},
        {7, 1, 3, "bmi1"}, {7, 1, 5, "avx2"}, {7, 1, 8, "bmi2"}, {7, 1, 16, "avx512f"}, {7, 1, 18, "rdseed"},
        {7, 1, 29, "sha_ni"}, {0, 0, 0, 0}};
    char vendor[13], brand[49];
    u32 r[4], r7[4] = {0}, max_leaf, ext;
    u64 n = 0;
    cpuid(0, &max_leaf, &r[1], &r[2], &r[3]);
    memcpy(vendor, &r[1], 4); memcpy(vendor + 4, &r[3], 4); memcpy(vendor + 8, &r[2], 4); vendor[12] = 0;
    brand[0] = 0;
    cpuid(0x80000000, &ext, &r[1], &r[2], &r[3]);
    if (ext >= 0x80000004) {
        for (u32 k = 0; k < 3; k++) cpuid(0x80000002 + k, (u32 *)(brand + 16 * k), (u32 *)(brand + 16 * k + 4),
                                         (u32 *)(brand + 16 * k + 8), (u32 *)(brand + 16 * k + 12));
        brand[48] = 0;
    }
    cpuid(1, &r[0], &r[1], &r[2], &r[3]);
    if (max_leaf >= 7) { cpuid(7, &r7[0], &r7[1], &r7[2], &r7[3]); }
    for (int c = 0; c < smp_online && n + 1200 < max; c++) {
        PUT("processor\t: %d\nvendor_id\t: %s\ncpu family\t: %u\nmodel\t\t: %u\nmodel name\t: %s\nstepping\t: %u\n"
            "cpu cores\t: %d\nsiblings\t: %d\ncore id\t\t: %d\nphysical id\t: 0\nflags\t\t:",
            c, vendor, (r[0] >> 8) & 15, ((r[0] >> 4) & 15) | ((r[0] >> 12) & 0xF0), brand, r[0] & 15,
            smp_online, smp_online, c);
        for (int k = 0; flags[k].name; k++) {
            u32 reg = flags[k].leaf == 1 ? r[flags[k].reg] : r7[flags[k].reg];
            if (reg >> flags[k].bit & 1) PUT(" %s", flags[k].name);
        }
        PUT("\n\n");
    }
    return n;
}

static u64 proc_meminfo(char *out, u64 max) {
    u64 n = 0;
    PUT("MemTotal:       %lu kB\nMemFree:        %lu kB\nMemAvailable:   %lu kB\nBuffers:        0 kB\n"
        "Cached:         0 kB\nSwapTotal:      0 kB\nSwapFree:       0 kB\n",
        memory_total() / 1024, memory_free() / 1024, memory_free() / 1024);
    return n;
}

/* stat: time of all cores (in 1/100 s; Colibri does not keep busy and idle apart: all of it "idle") */
static u64 proc_stat_all(char *out, u64 max) {
    u64 n = 0, t = ticks / 10;
    PUT("cpu  0 0 0 %lu 0 0 0 0 0 0\n", t * (u64)smp_online);
    for (int c = 0; c < smp_online; c++) PUT("cpu%d 0 0 0 %lu 0 0 0 0 0 0\n", c, t);
    PUT("ctxt 0\nbtime 0\nprocesses 0\nprocs_running 1\nprocs_blocked 0\n");
    return n;
}

/* The computer's lasting number (D-Bus, systemd's libraries: /etc/machine-id): made once, kept in the settings */
static u64 proc_machine_id(char *out, u64 max) {
    char id[40];
    if (prefs_get("system.machine_id", 0, id, sizeof(id)) != 33 || strlen(id) != 32) {
        u64 a = random_u64(), b = random_u64();
        format(id, sizeof(id), "%016lx%016lx", a, b);
        prefs_set("system.machine_id", C_PREF_TEXT, id, 33);
    }
    return (u64)format(out, (int)max, "%s\n", id);
}

/* /sys/devices/system/cpu/{possible,present,online}: the cores ("0-3"; glibc's get_nprocs, thread pools) */
static u64 proc_cpus(char *out, u64 max) {
    return smp_online > 1 ? (u64)format(out, (int)max, "0-%d\n", smp_online - 1) : (u64)format(out, (int)max, "0\n");
}

static u64 proc_filesystems(char *out, u64 max) { return (u64)format(out, (int)max, "nodev\tproc\nnodev\ttmpfs\n\tvfat\n"); }
static u64 proc_mounts(char *out, u64 max) {
    return (u64)format(out, (int)max, "/dev/root / vfat rw 0 0\nproc /proc proc rw 0 0\ntmpfs /dev/shm tmpfs rw 0 0\n"
                                      "tmpfs /tmp tmpfs rw 0 0\n");
}
static u64 proc_mountinfo(char *out, u64 max) {
    return (u64)format(out, (int)max, "1 0 0:1 / / rw - vfat /dev/root rw\n2 1 0:2 / /proc rw - proc proc rw\n"
                                      "3 1 0:3 / /dev/shm rw - tmpfs tmpfs rw\n4 1 0:4 / /tmp rw - tmpfs tmpfs rw\n");
}

/* --- the table ------------------------------------------------------------------------------ */
/* comm: the program's name (what pthread_setname_np and prctl show) */
static u64 proc_comm(char *out, u64 max) { u64 n = 0; PUT("%s\n", current->name); return n; }
/* the memory "block" Linux onlines at once (Nvidia's libraries ask; the usual 128 MB) */
static u64 proc_memory_block(char *out, u64 max) { u64 n = 0; PUT("8000000\n"); return n; }
/* whether added memory comes online by itself: Linux's own default, "offline" (Nvidia's libraries ask -- it matters
   only for cards whose memory joins the system's, which Colibri does not do) */
static u64 proc_memory_auto_online(char *out, u64 max) { u64 n = 0; PUT("offline\n"); return n; }

static const struct ProcFile {
    const char *path;                   /* "pid/<file>" = about the program asking; else below /proc */
    u64 (*write)(char *out, u64 max);
    int sink;                           /* may be opened to write (what is written is dropped) */
} proc_files[] = {
    {"pid/maps", proc_maps, 0},
    {"pid/stat", proc_stat_self, 0},
    {"pid/status", proc_status, 0},
    {"pid/statm", proc_statm, 0},
    {"pid/cmdline", proc_cmdline, 0},
    {"pid/cgroup", proc_cgroup, 0},
    {"pid/mountinfo", proc_mountinfo, 0},
    {"pid/mounts", proc_mounts, 0},
    {"pid/oom_score_adj", proc_zero, 1},
    {"cpuinfo", proc_cpuinfo, 0},
    {"meminfo", proc_meminfo, 0},
    {"stat", proc_stat_all, 0},
    {"filesystems", proc_filesystems, 0},
    {"mounts", proc_mounts, 0},
    {"colibri/machine-id", proc_machine_id, 0},
    {"pid/comm", proc_comm, 0},
    {"driver/nvidia/version", proc_nvidia_version, 0},           /* (nvidia_files.c: once the card runs) */
    {"driver/nvidia/params", proc_nvidia_params, 0},
    {"driver/nvidia/gpus/*/numa_status", proc_nvidia_numa, 0},   /* (* is one name: the card's PCI address) */
    {"driver/nvidia/gpus/*/information", proc_nvidia_info, 0},
    {"/sys/module/nvidia/initstate", proc_nvidia_initstate, 0},
    {"/sys/devices/system/memory/block_size_bytes", proc_memory_block, 0},
    {"/sys/devices/system/memory/auto_online_blocks", proc_memory_auto_online, 1},                  /* (/etc/machine-id leads here: linux.c) */
    {"/sys/devices/system/cpu/possible", proc_cpus, 0},           /* (whole paths: outside /proc) */
    {"/sys/devices/system/cpu/present", proc_cpus, 0},
    {"/sys/devices/system/cpu/online", proc_cpus, 0},
    {0, 0, 0}};

/* a table path with a star: the star stands for one name without a slash (the card's PCI address) */
static int proc_match(const char *pat, const char *s) {
    for (;;) {
        if (*pat == '*') { pat++; while (*s && *s != '/') s++; continue; }
        if (*pat != *s) return 0;
        if (!*pat) return 1;
        pat++; s++;
    }
}

/* Is there such a /proc or /sys file (stat, access)? Only the computer's files and the program's own --
   and only if it has something to say now (/sys/module/nvidia/initstate only while an Nvidia card runs) */
static int proc_has(const struct ProcFile *f) {
    char *t;
    u64 n;
    if (f->sink) return 1;
    if (!(t = (char *)kmalloc(4096))) return 1;
    n = f->write(t, 4096);
    kfree(t);
    return n > 0;
}
static int proc_known(const char *path) {
    const struct ProcFile *f;
    char key[96];
    if (!memcmp(path, "/sys/", 5)) {
        for (f = proc_files; f->path; f++) if (proc_match(f->path, path)) return proc_has(f);
        return 0;
    }
    if (memcmp(path, "/proc/", 6)) return 0;
    if (!memcmp(path + 6, "self/", 5)) format(key, sizeof(key), "pid/%s", path + 11);
    else format(key, sizeof(key), "%s", path + 6);
    for (f = proc_files; f->path; f++) if (proc_match(f->path, key)) return proc_has(f);
    return 0;
}

/* Logged once: what programs ask for that is not there yet */
static void proc_missing(const char *path) {
    static u64 told[64];
    u64 h = 1469598103934665603ull;
    for (const char *c = path; *c; c++) h = (h ^ (u8)*c) * 1099511628211ull;
    for (int i = 0; i < 64; i++) {
        if (told[i] == h) return;
        if (!told[i]) { told[i] = h; break; }
    }
    klog("Linux: %s asked for %s, which is not there yet", current->name, path);
}

/* A number at *s (moves on); -1 if none */
static int proc_number(const char **s) {
    int v = 0, any = 0;
    while (**s >= '0' && **s <= '9') { v = v * 10 + (*(*s)++ - '0'); any = 1; }
    return any ? v : -1;
}

/* /proc/self/fd/<n>: the program's own file n, opened once more (a copy, like dup) */
static i64 proc_fd(int n, int flags) {
    OpenFile *o = fd_get(n);
    int to = fd_free();
    if (!o) return -C_ENOENT;
    if (to == MAX_FILES) return -C_EMFILE;
    current->files[to] = *o;
    file_ref(o);
    current->files[to].flags = (o->flags & ~LX_O_CLOEXEC) | (flags & LX_O_CLOEXEC);
    return to;
}

/* Open a /proc file: fd, -error, or 1 = not a /proc path */
static i64 proc_open(const char *path, int flags) {
    char key[64];
    const char *rest;
    const struct ProcFile *f;
    ProcText *t;
    int fd, self = 0;
    u64 max;
    if (!memcmp(path, "/sys/", 5)) {                            /* /sys: whole paths in the table */
        for (f = proc_files; f->path && !proc_match(f->path, path); f++) {}
        if (!f->path) { proc_missing(path); return -C_ENOENT; }
        goto found;
    }
    if (memcmp(path, "/proc/", 6)) return 1;
    rest = path + 6;
    if (!memcmp(rest, "self/", 5)) { rest += 5; self = 1; }
    else if (!memcmp(rest, "thread-self/", 12)) { rest += 12; self = 1; }
    else if (*rest >= '0' && *rest <= '9') {
        int pid = proc_number(&rest);
        if (*rest != '/' || pid != current->pid) { proc_missing(path); return -C_ENOENT; }
        rest++;
        self = 1;
    }
    if (self && !memcmp(rest, "task/", 5)) {                    /* task/<thread>/...: the same program */
        rest += 5;
        if (proc_number(&rest) < 0 || *rest != '/') { proc_missing(path); return -C_ENOENT; }
        rest++;
    }
    if (self && !memcmp(rest, "fd/", 3)) {
        int n;
        rest += 3;
        n = proc_number(&rest);
        return n < 0 || *rest ? -C_ENOENT : proc_fd(n, flags);
    }
    format(key, sizeof(key), "%s%s", self ? "pid/" : "", rest);
    for (f = proc_files; f->path && !proc_match(f->path, key); f++) {}
    if (!f->path) { proc_missing(path); return -C_ENOENT; }
found:
    if ((flags & 3) != C_O_RDONLY && !f->sink) return -C_EACCES;
    max = (u64)current->vm->n * 400 + 16384;                    /* (maps needs a line a region; the rest fits) */
    fd = fd_free();
    if (fd == MAX_FILES) return -C_EMFILE;
    if (!(t = (ProcText *)kmalloc(sizeof(ProcText)))) return -C_ENOMEM;
    if (!(t->text = (char *)kmalloc(max))) { kfree(t); return -C_ENOMEM; }
    t->len = f->write(t->text, max);
    if (t->len > max) t->len = max;
    t->sink = f->sink;
    memset(&current->files[fd], 0, sizeof(OpenFile));
    current->files[fd].chr = chardev_open_nameless(&proc_dev, t);
    if (!current->files[fd].chr) { kfree(t->text); kfree(t); return -C_ENFILE; }
    current->files[fd].used = 1;
    current->files[fd].flags = (flags & 3) | (flags & LX_O_CLOEXEC);
    return fd;
}
