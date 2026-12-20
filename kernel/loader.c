/* Colibri OS -- starting a program (the core, see docs/SYSTEM-LAYER.md).

   ELF programs (Colibri apps and Linux programs):
   - the program's parts go into its memory as regions (vm.c) with the
     rights the file asks for (read / write / run)
   - a program that names a loader (PT_INTERP, e.g. Linux's
     /lib64/ld-linux-x86-64.so.2) gets that loader too; the loader then
     fetches the program's libraries (.so files) itself through open + mmap
   - a program without a loader (Colibri apps) is fixed up here
   Later: Windows programs (PE) get their own start function here, on the
   same regions. */
#include "kernel.h"

/* Where Linux programs find their system files (/lib, /usr, /etc ...) when
   Colibri itself has no such folder: the Linux base runtime */
#define LINUX_ROOT "/system/runtimes/linux"
#define LX_O_CLOEXEC 0x80000                    /* Linux open flag: close at execve */

#define LD_PROGRAM   U_PROGRAM                  /* the program itself */
#define LD_LOADER    0x00004F0000000000ull      /* its loader (ld-linux), far from the program */
#define LD_STACK     (8ull * 1024 * 1024)       /* stack of the first thread (taken page by page) */

static u64 cpu_features_edx(void) {
    u32 a, b, c, d;
    cpuid(1, &a, &b, &c, &d);
    return d;
}

typedef struct {
    u8 ident[16];
    u16 type, machine;
    u32 version;
    u64 entry, ph_off, sh_off;
    u32 flags;
    u16 header_size, ph_size, ph_count, sh_size, sh_count, sh_names;
} ElfHeader;

typedef struct { u32 type, flags; u64 offset, virt, phys, file_size, mem_size, align; } ElfSegment;

typedef struct {
    u64 base, entry, phdr, end;
    int phnum;
    char interp[128];
} ElfInfo;

static int elf_check(Node *node) {
    ElfHeader *e = (ElfHeader *)node->data;
    if (node->size < sizeof(ElfHeader) || memcmp(e->ident, "\x7f" "ELF", 4) || e->ident[4] != 2 || e->machine != 62)
        return -1;
    if (e->type != 3) return -2;                /* only "PIE" (loadable anywhere): Colibri's kernel lives low */
    if (e->ph_off + (u64)e->ph_count * sizeof(ElfSegment) > node->size) return -1;
    return 0;
}

/* ELF flags (1 run, 2 write, 4 read) -> region rights */
static u32 elf_prot(u32 f) { return ((f & 4) ? VM_R : 0) | ((f & 2) ? VM_W : 0) | ((f & 1) ? VM_X : 0); }

/* Put one ELF file into the memory at base */
static int elf_place(Vm *v, Node *node, u64 base, ElfInfo *out) {
    ElfHeader *e;
    int i, err = node_ready(node) ? elf_check(node) : -1;      /* (a program still on the stick: read it first) */
    e = (ElfHeader *)node->data;
    if (err) return err;
    memset(out, 0, sizeof(*out));
    out->base = base;
    out->entry = base + e->entry;
    out->phnum = e->ph_count;
    for (i = 0; i < e->ph_count; i++) {
        ElfSegment *s = (ElfSegment *)(node->data + e->ph_off + i * sizeof(ElfSegment));
        if (s->type == 1) {                                 /* PT_LOAD */
            u64 from = (base + s->virt) & ~0xFFFull;
            u64 to = (base + s->virt + s->mem_size + 0xFFF) & ~0xFFFull;
            u32 prot = elf_prot(s->flags);
            if (s->offset + s->file_size > node->size || s->mem_size > 0x40000000ull || s->file_size > s->mem_size) return -1;
            if (vm_find(v, from)) {                         /* shares its first page with the part before */
                VmRegion *r = vm_find(v, from);
                if (vm_protect(v, from, PAGE_SIZE, r->prot | prot) < 0) return -3;
                from += PAGE_SIZE;
            }
            if (from < to && !vm_reserve(v, from, to - from, prot, 1, VMK_PROGRAM)) return -3;
            if (s->file_size && !vm_fill(v, base + s->virt, node->data + s->offset, s->file_size)) return -3;
            if (to > out->end) out->end = to;
            if (s->offset == 0 && !out->phdr) out->phdr = base + s->virt + e->ph_off;
        } else if (s->type == 3) {                          /* PT_INTERP: the loader it needs */
            u64 n = s->file_size < sizeof(out->interp) ? s->file_size : sizeof(out->interp) - 1;
            if (s->offset + n > node->size) return -1;
            memcpy(out->interp, node->data + s->offset, n);
            out->interp[n] = 0;
        } else if (s->type == 6) {                          /* PT_PHDR */
            out->phdr = base + s->virt;
        }
    }
    return 0;
}

/* A program without a loader: fix up its own addresses (R_X86_64_RELATIVE) */
static int elf_relocate(Vm *v, Node *node, u64 base) {
    ElfHeader *e = (ElfHeader *)node->data;
    u64 rela = 0, rela_size = 0, rela_ent = 24, j;
    int i;
    for (i = 0; i < e->ph_count; i++) {
        ElfSegment *s = (ElfSegment *)(node->data + e->ph_off + i * sizeof(ElfSegment));
        if (s->type != 2) continue;                         /* PT_DYNAMIC */
        for (j = 0; j + 16 <= s->file_size && s->offset + j + 16 <= node->size; j += 16) {
            u64 *d = (u64 *)(node->data + s->offset + j);
            if (d[0] == 7) rela = d[1];
            if (d[0] == 8) rela_size = d[1];
            if (d[0] == 9) rela_ent = d[1];
            if (d[0] == 0) break;
        }
    }
    if (!rela || rela_ent < 24) return 0;
    for (j = 0; j + rela_ent <= rela_size; j += rela_ent) {
        u64 r[3], value;
        if (!copy_from_user(v->pml4, base + rela + j, (u8 *)r, 24)) return -1;
        if ((r[1] & 0xFFFFFFFF) != 8) continue;
        value = base + r[2];
        if (!copy_to_user(v->pml4, base + r[0], (u8 *)&value, 8)) return -1;
    }
    return 0;
}

/* The loader a program names: as it is, or inside the Linux base runtime */
static Node *loader_find(const char *path) {
    char p[256];
    Node *n = node_find(path);
    if (n && !n->is_dir) return n;
    format(p, sizeof(p), "%s%s", LINUX_ROOT, path);
    n = node_find(p);
    return n && !n->is_dir ? n : 0;
}

/* Text onto the new stack (it grows down); returns its address */
static u64 stack_put(Vm *v, u64 *sp, const void *data, u64 n) {
    *sp -= n;
    vm_fill(v, *sp, (const u8 *)data, n);
    return *sp;
}

/* "java-25" -> its kind's length (4) and number (25); "python" -> 6 and -1 */
static int runtime_kind(const char *id, long *number) {
    int n = (int)strlen(id), i = n;
    while (i > 0 && id[i - 1] >= '0' && id[i - 1] <= '9') i--;
    *number = -1;
    if (i == n || i < 2 || id[i - 1] != '-') return n;
    *number = 0;
    for (int j = i; j < n; j++) *number = *number * 10 + (id[j] - '0');
    return i - 1;
}

/* the newer of two runtimes of one kind comes first (java-25 before java-8): on PATH, "java" is the newest */
static int runtime_before(const char *a, const char *b) {
    long na, nb;
    int la = runtime_kind(a, &na), lb = runtime_kind(b, &nb);
    if (la == lb && !memcmp(a, b, la) && na != nb) return na > nb;
    return strcmp(a, b) < 0;
}

/* PATH: the commands, then each runtime's (python3 -> /system/runtimes/python/bin), then installed apps' (/apps/<x>/bin). Programs such as Python
   find out where they lie by looking for their own name on it. */
static void search_path(char *out, int max) {
    Node *r = node_find("/system/runtimes"), *order[48];
    int count = 0;
    if (!node_find("/tmp")) node_create("/tmp", 1);         /* (their scratch place: in memory only, fat.c) */
    int n = format(out, max, "PATH=/system/bin");
    for (Node *k = r ? r->child : 0; k && count < 48; k = k->next)
        if (k->is_dir) {
            int at = count++;
            while (at > 0 && runtime_before(k->name, order[at - 1]->name)) { order[at] = order[at - 1]; at--; }
            order[at] = k;
        }
    for (int i = 0; i < count && n < max - 1; i++) {
        Node *k = order[i];
        char bin[128];
        Node *b;
        format(bin, sizeof(bin), "/system/runtimes/%s/bin", k->name);
        if (!(b = node_find(bin)) || !b->is_dir || n + (int)strlen(bin) + 2 > max) continue;
        n += format(out + n, max - n, ":%s", bin);
    }
    r = node_find("/apps");                                 /* last: the commands installed apps bring (c_find_command: the same order) */
    for (Node *k = r ? r->child : 0; k && n < max - 1; k = k->next) {
        char bin[128];
        Node *b;
        if (!k->is_dir) continue;
        format(bin, sizeof(bin), "/apps/%s/bin", k->name);
        if (!(b = node_find(bin)) || !b->is_dir || n + (int)strlen(bin) + 2 > max) continue;
        n += format(out + n, max - n, ":%s", bin);
    }
}

/* The new program's stack, like Linux: argc, argv[], 0, envp[], 0, auxv.
   The environment: PATH (where commands are), PWD, HOME, TERM (+ TERMINFO, its description), and where windows are made: Wayland
   (apps/wayland, always there), and X11 when its runtime is installed. */
#define MAX_ENVS 64
static u64 loader_stack(Process *p, int argc, const char *const *argv, int envc, const char *const *envp,
                        ElfInfo *prog, ElfInfo *interp) {
    Vm *v = p->vm;
    u64 sp = U_STACK_TOP, args[MAX_ARGS], envs[MAX_ENVS], rand_addr, platform, w[MAX_ARGS + MAX_ENVS + 48];
    char env[10][160], path_env[1024];                      /* (PATH gets more room: every runtime and app adds to it) */
    int i = 0, ne = 0;
    u64 seed[2];
    if (!vm_reserve(v, U_STACK_TOP - LD_STACK, LD_STACK, VM_R | VM_W, 1, VMK_STACK)) return 0;
    if (argc > MAX_ARGS) argc = MAX_ARGS;
    for (int k = 0; k < argc; k++) {
        const char *word = argv[k], *base = p->path;
        int slash = 0;
        for (const char *c = p->path; *c; c++) if (*c == '/') base = c + 1;
        for (const char *c = word; *c; c++) slash |= *c == '/';
        if (!k && !slash && strcmp(word, base)) word = p->path;               /* started by a second name ("python" for
                                                                                 python3): its own path, so that it finds itself */
        args[k] = stack_put(v, &sp, word, strlen(word) + 1);
    }
    if (envp) {                                             /* given by the program that ran execve */
        if (envc > MAX_ENVS) envc = MAX_ENVS;
        for (ne = 0; ne < envc; ne++) envs[ne] = stack_put(v, &sp, envp[ne], strlen(envp[ne]) + 1);
    } else {
        search_path(path_env, sizeof(path_env));
        format(env[ne++], 160, "PWD=%s", p->cwd[0] ? p->cwd : "/");
        format(env[ne++], 160, "HOME=/documents");
        format(env[ne++], 160, "TERM=colibri");
        format(env[ne++], 160, "TERMINFO=/system/terminfo");    /* what "colibri" can (colours, keys): nano, top, Python's prompt */
        format(env[ne++], 160, "XDG_RUNTIME_DIR=/tmp/run");
        format(env[ne++], 160, "WAYLAND_DISPLAY=wayland-0");
        if (node_find("/system/runtimes/x11")) format(env[ne++], 160, "DISPLAY=:0");
        for (int k = 0; k < ne; k++) envs[k] = stack_put(v, &sp, env[k], strlen(env[k]) + 1);
        envs[ne] = stack_put(v, &sp, path_env, strlen(path_env) + 1);
        ne++;
    }
    platform = stack_put(v, &sp, "x86_64", 7);
    sp &= ~15ull;
    seed[0] = random_u64();
    seed[1] = random_u64();
    rand_addr = stack_put(v, &sp, seed, 16);

    w[i++] = argc;
    for (int k = 0; k < argc; k++) w[i++] = args[k];
    w[i++] = 0;
    for (int k = 0; k < ne; k++) w[i++] = envs[k];
    w[i++] = 0;
    w[i++] = 3;  w[i++] = prog->phdr;                       /* AT_PHDR */
    w[i++] = 4;  w[i++] = sizeof(ElfSegment);               /* AT_PHENT */
    w[i++] = 5;  w[i++] = prog->phnum;                      /* AT_PHNUM */
    w[i++] = 6;  w[i++] = PAGE_SIZE;                        /* AT_PAGESZ */
    w[i++] = 7;  w[i++] = interp ? interp->base : 0;        /* AT_BASE: where the loader is */
    w[i++] = 8;  w[i++] = 0;                                /* AT_FLAGS */
    w[i++] = 9;  w[i++] = prog->entry;                      /* AT_ENTRY: the program's own start */
    w[i++] = 11; w[i++] = 0;                                /* AT_UID ... */
    w[i++] = 12; w[i++] = 0;
    w[i++] = 13; w[i++] = 0;
    w[i++] = 14; w[i++] = 0;                                /* ... AT_EGID */
    w[i++] = 15; w[i++] = platform;                         /* AT_PLATFORM */
    w[i++] = 16; w[i++] = cpu_features_edx();               /* AT_HWCAP */
    w[i++] = 17; w[i++] = 100;                              /* AT_CLKTCK */
    w[i++] = 23; w[i++] = 0;                                /* AT_SECURE */
    w[i++] = 25; w[i++] = rand_addr;                        /* AT_RANDOM */
    w[i++] = 31; w[i++] = argc ? args[0] : 0;               /* AT_EXECFN */
    w[i++] = 0;  w[i++] = 0;                                /* AT_NULL */
    sp = (sp - i * 8) & ~15ull;
    if (!vm_fill(v, sp, (const u8 *)w, i * 8)) return 0;
    return sp;
}

/* Load an ELF program into the new process p: entry point and first stack.
   envp = 0: Colibri's usual environment */
static int loader_start_env(Process *p, Node *node, const char *path, int argc, const char *const *argv,
                            int envc, const char *const *envp, u64 *entry, u64 *sp) {
    ElfInfo prog, interp;
    int err = elf_place(p->vm, node, LD_PROGRAM, &prog);
    if (err) return err;
    p->vm->brk_base = p->vm->brk_now = prog.end + PAGE_SIZE;   /* Linux brk: right after the program */
    p->linux = prog.interp[0] != 0;                         /* (a Colibri app has no loader; uname answers it as such) */
    if (prog.interp[0]) {
        Node *ld = loader_find(prog.interp);
        if (!ld) {
            char t[120];
            klog("%s needs %s, which is not there", path, prog.interp);
            format(t, sizeof(t), tr("“%s” needs the Linux add-on. Install “Linux Base” first."), p->name);
            toast(t);
            return -C_ENOENT;
        }
        err = elf_place(p->vm, ld, LD_LOADER, &interp);
        if (err) return err;
        *entry = interp.entry;
    } else {
        if (elf_relocate(p->vm, node, LD_PROGRAM)) return -1;
        *entry = prog.entry;
    }
    *sp = loader_stack(p, argc, argv, envc, envp, &prog, prog.interp[0] ? &interp : 0);
    return *sp ? 0 : -3;
}

static int loader_start(Process *p, Node *node, const char *path, int argc, const char *const *argv, u64 *entry, u64 *sp) {
    return loader_start_env(p, node, path, argc, argv, 0, 0, entry, sp);
}

static void signal_exec_reset(Process *p);

/* Replace the running program by another one in the same process (Linux
   execve): same pid, same open files, new memory. f = the caller's state,
   set to the new program's start. 0, or < 0 and nothing changed. */
static int loader_exec(Frame *f, const char *path, int argc, const char *const *argv, int envc, const char *const *envp) {
    Node *node = node_find(path);
    u64 *old_pml4 = current->pml4, *pml4, entry, sp;
    Vm *old_vm = current->vm, *v;
    int err, i;
    if (!node) return -C_ENOENT;
    if (node->is_dir) return -C_EACCES;
    pml4 = (u64 *)page_alloc();
    if (!pml4) return -C_ENOMEM;
    memset(pml4, 0, PAGE_SIZE);
    memcpy(pml4, kernel_pml4(), 128 * 8);
    v = vm_new(pml4);
    if (!v) { pages_free((u64)pml4, 1); return -C_ENOMEM; }
    current->pml4 = pml4;
    current->vm = v;
    err = loader_start_env(current, node, path, argc, argv, envc, envp, &entry, &sp);
    if (err) {
        current->pml4 = old_pml4;
        current->vm = old_vm;
        free_address_space(pml4);
        vm_free(v);
        return err == -2 ? -8 : err < 0 && err > -4 ? -C_ENOMEM : err;   /* -8: ENOEXEC */
    }
    __asm__ volatile("mov %0, %%cr3" ::"r"(pml4) : "memory");
    if (current->borrowed) current->borrowed = 0;           /* (vfork: the old memory is its parent's, which goes on now) */
    else {
        free_address_space(old_pml4);
        vm_free(old_vm);
    }

    for (i = 0; i < thread_top; i++)                       /* the other threads end (Linux does the same) */
        if (threads[i].proc == current && &threads[i] != cur && threads[i].state != TS_FREE && threads[i].state != TS_DEAD) {
            threads[i].state = TS_DEAD;
            threads[i].wait_addr = 0;
        }
    current->threads = 1;
    for (i = 0; path[i] && i < 127; i++) current->path[i] = path[i];
    current->path[i] = 0;
    for (i = 3; i < MAX_FILES; i++)                         /* O_CLOEXEC files close */
        if (current->files[i].used && (current->files[i].flags & LX_O_CLOEXEC)) file_close(&current->files[i]);
    signal_exec_reset(current);                             /* handlers are gone; "ignore" stays */
    cur->fs_base = 0;
    wrmsr(MSR_FS_BASE, 0);
    cur->gs_base = 0;
    wrmsr(MSR_KERNEL_GS_BASE, 0);                           /* (the program's GS, swapped in at the way out) */
    cur->alt_sp = cur->alt_size = 0;
    cur->clear_tid = 0;
    __asm__ volatile("fxrstor %0" ::"m"(fpu_template));
    memset(f, 0, __builtin_offsetof(Frame, vector));       /* all general registers 0 */
    f->rip = entry;
    f->rsp = sp;
    f->rflags = 0x202;
    f->cs = 0x23;
    f->ss = 0x1B;
    klog("Program %s now runs %s", current->name, path);
    return 0;
}
