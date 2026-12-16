/* Driver modules (drivers/nvidia, drivers/wifi): code built like a Linux
   program (ELF, position independent) that is loaded from the stick, its
   addresses corrected ("relocations"), and called on a stack of its own
   with interrupts off -- one thing at a time. Shared by nvidia.c and wifi.c. */
#include "kernel.h"

typedef struct { u8 ident[16]; u16 type, machine; u32 version; u64 entry, phoff, shoff; u32 flags;
                 u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx; } Elf64Ehdr;
typedef struct { u32 type, flags; u64 offset, vaddr, paddr, filesz, memsz, align; } Elf64Phdr;
typedef struct { i64 tag; u64 val; } Elf64Dyn;
typedef struct { u64 offset, info; i64 addend; } Elf64Rela;
typedef struct { u32 name, type; u64 flags, addr, offset, size; u32 link, info; u64 addralign, entsize; } Elf64Shdr;
typedef struct { u32 name; u8 info, other; u16 shndx; u64 value, size; } Elf64Sym;

/* Loaded modules, so a crash inside one can be named (function + offset) */
typedef struct { u64 base, size; const u8 *file; u64 file_size; const char *who; } LoadedModule;
static LoadedModule modules[4];
static int module_count;

/* Name of the function at a code address inside a module ("ieee80211_begin_scan+0x142") */
static void module_where(u64 addr, char *out, int max) {
    for (int m = 0; m < module_count; m++) {
        LoadedModule *lm = &modules[m];
        const Elf64Ehdr *h = (const Elf64Ehdr *)lm->file;
        u64 off = addr - lm->base, best = 0;
        const char *name = 0;
        if (addr < lm->base || off >= lm->size) continue;
        if (h->shoff && h->shoff + (u64)h->shnum * sizeof(Elf64Shdr) <= lm->file_size) {
            const Elf64Shdr *sh = (const Elf64Shdr *)(lm->file + h->shoff);
            for (int i = 0; i < h->shnum; i++) {
                const Elf64Sym *sym;
                const char *str;
                u64 n;
                if (sh[i].type != 2 || sh[i].link >= h->shnum) continue;      /* SHT_SYMTAB */
                if (sh[i].offset + sh[i].size > lm->file_size) continue;
                sym = (const Elf64Sym *)(lm->file + sh[i].offset);
                str = (const char *)(lm->file + sh[sh[i].link].offset);
                n = sh[i].size / sizeof(Elf64Sym);
                for (u64 k = 0; k < n; k++)
                    if ((sym[k].info & 15) == 2 && sym[k].value <= off && off < sym[k].value + sym[k].size) {
                        name = str + sym[k].name; best = sym[k].value;
                    }
            }
        }
        if (name) format(out, max, "%s %s+0x%lx", lm->who, name, off - best);
        else format(out, max, "%s +0x%lx", lm->who, off);
        return;
    }
    format(out, max, "the kernel at %p", addr);
}

/* Load path; *entry = the module's start function. 0 = fine, else why not. */
static const char *module_load(const char *path, const char *who, void **entry) {
    Node *f = node_find(path);
    Elf64Ehdr *h;
    Elf64Phdr *ph;
    u64 span = 0, base, i, rela = 0, rela_size = 0;
    if (!f || f->is_dir || f->size < sizeof(Elf64Ehdr)) return "the driver file is not on the stick";
    h = (Elf64Ehdr *)f->data;
    if (memcmp(h->ident, "\x7f" "ELF", 4) || h->ident[4] != 2 || h->machine != 62 || h->type != 3)
        return "the driver file is not a 64-bit x86 module";
    ph = (Elf64Phdr *)(f->data + h->phoff);
    for (i = 0; i < h->phnum; i++)
        if (ph[i].type == 1 && ph[i].vaddr + ph[i].memsz > span) span = ph[i].vaddr + ph[i].memsz;
    base = pages_alloc((span + PAGE_SIZE - 1) / PAGE_SIZE);
    if (!base) return "not enough memory for the driver";
    memset((void *)base, 0, (span + PAGE_SIZE - 1) / PAGE_SIZE * PAGE_SIZE);
    for (i = 0; i < h->phnum; i++) {
        if (ph[i].type == 1) memcpy((void *)(base + ph[i].vaddr), f->data + ph[i].offset, ph[i].filesz);
        if (ph[i].type == 2) {                              /* dynamic section: where the corrections are */
            Elf64Dyn *d = (Elf64Dyn *)(f->data + ph[i].offset);
            for (; d->tag; d++) {
                if (d->tag == 7) rela = d->val;             /* DT_RELA */
                if (d->tag == 8) rela_size = d->val;        /* DT_RELASZ */
            }
        }
    }
    for (i = 0; i < rela_size / sizeof(Elf64Rela); i++) {
        Elf64Rela *r = (Elf64Rela *)(base + rela) + i;
        if ((u32)r->info != 8) { klog("%s: unknown correction type %u", who, (u32)r->info); return "the driver needs a correction Colibri does not know"; }
        *(u64 *)(base + r->offset) = base + (u64)r->addend;   /* R_X86_64_RELATIVE */
    }
    klog("%s: driver module loaded at %lx (%lu KB, %lu corrections)", who, base, span >> 10, rela_size / sizeof(Elf64Rela));
    if (module_count < 4) modules[module_count++] = (LoadedModule){base, span, f->data, f->size, who};
    *entry = (void *)(base + h->entry);
    return 0;
}

/* Safety net: a crash inside a driver module (or in what it calls) does not stop
   Colibri. The processor's fault comes back here; the caller gets -1 and
   module_fault says what happened, e.g. "page fault in WiFi ieee80211_begin_scan+0x142". */
static void *module_jmp[5];
static volatile int module_guarded;
static char module_fault[160];

void module_catch(Frame *f) {
    static const char *names[] = {"division by zero", "debug", "NMI", "breakpoint", "overflow", "bounds",
                                  "unknown instruction", "no FPU", "double fault", "", "bad TSS",
                                  "missing segment", "stack fault", "protection fault", "page fault"};
    char where[100];
    u64 cr2 = 0;
    if (!module_guarded || (f->cs & 3) || f->vector == 2) return;
    module_guarded = 0;
    __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
    module_where(f->rip, where, sizeof(where));
    format(module_fault, sizeof(module_fault), "%s in %s%s", f->vector < 15 ? names[f->vector] : "processor fault",
           where, f->vector == 14 ? "" : "");
    if (f->vector == 14) {
        int n = (int)strlen(module_fault);
        format(module_fault + n, sizeof(module_fault) - n, " (address %lx)", cr2);
    }
    klog("Driver crash caught: %s", module_fault);
    __builtin_longjmp(module_jmp, 1);
}

/* Run fn() on the given stack (fn is plain kernel C; only the stack changes).
   0 = fine, -1 = it crashed (caught, see module_fault). */
static __attribute__((noinline)) int module_run(void (*fn)(void), u8 *stack, u64 pages) {
    u64 top = ((u64)stack + pages * PAGE_SIZE - 64) & ~15ull;
    if (__builtin_setjmp(module_jmp)) return -1;
    module_guarded = 1;
    __asm__ volatile(
        "mov %%rsp, %%rbx\n\t"
        "mov %0, %%rsp\n\t"
        "sub $32, %%rsp\n\t"                                /* shadow space (Microsoft convention) */
        "call *%1\n\t"
        "mov %%rbx, %%rsp"
        :: "r"(top), "r"(fn) : "rbx", "rax", "rcx", "rdx", "r8", "r9", "r10", "r11", "memory", "cc");
    module_guarded = 0;
    return 0;
}

/* --- Things both bridges offer their module ---------------------------------- */
static int module_is_ram(u64 a, u64 size) {
    u64 i, n = boot_info.mmap_size / boot_info.desc_size;
    for (i = 0; i < n; i++) {
        EFI_MEMORY_DESCRIPTOR *e = (EFI_MEMORY_DESCRIPTOR *)(boot_info.mmap + i * boot_info.desc_size);
        u64 s = e->PhysicalStart, end = s + e->NumberOfPages * PAGE_SIZE;
        if (e->Type == EfiMemoryMappedIO || e->Type == EfiMemoryMappedIOPortSpace || e->Type == EfiReservedMemoryType) continue;
        if (a < end && a + size > s) return 1;
    }
    return 0;
}
/* mode 0 = normal memory, else device registers (never cached) */
static void module_map(u64 phys, u64 size, int mode) {
    if (mode && module_is_ram(phys, size)) return;      /* RAM stays as it is (cached) */
    if (!mode && phys + size <= 0x100000000ull) return; /* already there */
    map_range(phys, size, mode);
}
static u64 module_time_ns(void) {
    if (tsc_per_ms) {
        u64 d = rdtsc() - tsc_start;
        return d / tsc_per_ms * 1000000ull + (d % tsc_per_ms) * 1000000ull / tsc_per_ms;
    }
    return time_ms() * 1000000ull;
}
static const void *module_file(const char *path, u64 *size) {
    Node *n = node_find(path);
    if (!n || n->is_dir) return 0;
    if (size) *size = n->size;
    return n->data;
}
