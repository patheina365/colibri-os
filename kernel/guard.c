/* Colibri OS -- crash protection ("guard").

   - The crash report: what happened, where (function names come from
     /system/kernel.sym, written by tools/pe_link.py), registers, the chain
     of calls, the last 40 log lines, programs, memory and devices. Shown in
     the emergency console ("report"), saved as /system/crashes/crash-...txt
     on the stick (Enter on the crash screen), and a copy is kept in the
     graphics card's memory beyond the visible screen (the "vault") -- if
     the next start finds one there that was never saved, it saves it.
   - Hardware errors: the processor's machine-check banks (MCA). When a part
     breaks, the processor raises exception 18; Colibri says in plain words
     which part (memory, cache, bus, ...) and the crash screen shows the dead
     bird in changing colours. Errors the processor corrected by itself are
     found by looking every 10 seconds (a warning, no crash).
   - The watchdog: if the kernel loop has not run for 30 seconds while the
     clock still ticks, Colibri froze -- say so instead of standing still.
   - If the graphics card disappears, Colibri goes on blind: log, report on
     the stick, three beeps.
   - Self-tests for the emergency console: memory, processor, graphics memory.
   - The fault simulator: sudo crash kernel|hang|mce|ram|gpu|corrected|nmi.

   Included at the end of all.c, so it may use the other parts' own helpers. */
#include "kernel.h"

static void bad_page_add(u64 addr, const char *why, int remember);

/* --- Reading processor registers (MSRs) without crashing -------------------------
   A register the processor does not have raises a protection fault; the fault
   handler sees msr_probe, skips the instruction and we get "no". */
static volatile int msr_probe, msr_failed;

int guard_msr_fault(Frame *f) {
    const u8 *ip = (const u8 *)f->rip;
    if (!msr_probe || f->vector != 13 || (f->cs & 3)) return 0;
    if (ip[0] != 0x0F || (ip[1] != 0x32 && ip[1] != 0x30)) return 0;   /* rdmsr / wrmsr */
    f->rip += 2;
    if (ip[1] == 0x32) f->rax = f->rdx = 0;
    msr_failed = 1;
    return 1;
}

static int msr_get(u32 nr, u64 *v) {
    u32 lo, hi;
    msr_failed = 0;
    msr_probe = 1;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(nr) : "memory");
    msr_probe = 0;
    *v = ((u64)hi << 32) | lo;
    return !msr_failed;
}

static int msr_set(u32 nr, u64 v) {
    msr_failed = 0;
    msr_probe = 1;
    __asm__ volatile("wrmsr" ::"c"(nr), "a"((u32)v), "d"((u32)(v >> 32)) : "memory");
    msr_probe = 0;
    return !msr_failed;
}

static int cpu_vendor;                  /* 1 Intel, 2 AMD */
static int cpu_family, cpu_model;

static void cpu_ident(void) {
    u32 a, b, c, d;
    cpuid(0, &a, &b, &c, &d);
    cpu_vendor = b == 0x756e6547 ? 1 : b == 0x68747541 ? 2 : 0;
    cpuid(1, &a, &b, &c, &d);
    cpu_family = (a >> 8) & 15;
    cpu_model = (a >> 4) & 15;
    if (cpu_family == 15) cpu_family += (a >> 20) & 0xFF;
    if (cpu_family >= 6) cpu_model |= ((a >> 16) & 15) << 4;
}

/* --- Machine checks (hardware errors the processor reports) ------------------------ */
#define MC_VAL   (1ull << 63)
#define MC_OVER  (1ull << 62)
#define MC_UC    (1ull << 61)
#define MC_EN    (1ull << 60)
#define MC_MISCV (1ull << 59)
#define MC_ADDRV (1ull << 58)
#define MC_PCC   (1ull << 57)

typedef struct { int bank; u64 status, addr, misc, ipid; } McaRecord;
static int mca_on, mca_banks, mca_smca;
static int hw_crash;                    /* this crash is a broken part: coloured bird */
static char hw_head[96];               /* "Hardware error: working memory (RAM)" */
static char hw_text[320];              /* the whole story in plain words */
static char boot_left[240];            /* a hardware error still stored from before this start */
static u64 corrected_count;

/* the fault simulator */
static McaRecord sim_rec;
static int sim_mce, sim_corrected, sim_hang, sim_gpu, sim_nmi;
static char sim_label[96];             /* "TEST (sudo crash mce) -- ..." */

/* Which part broke, in plain words; *memory = 1 for the working memory (RAM) */
static const char *mca_part(const McaRecord *r, int *memory, const char **short_name) {
    u32 code = r->status & 0xFFFF;
    *memory = 0;
    *short_name = "processor";
    if (r->ipid) {                                          /* AMD Zen: each bank says which unit it is */
        u32 hwid = (r->ipid >> 32) & 0xFFF, type = (r->ipid >> 48) & 0xFFFF;
        switch (hwid) {
        case 0xB0:
            *short_name = "processor core";
            switch (type) {
            case 0: return "processor core (load/store unit, level-1 data cache)";
            case 1: return "processor core (instruction fetch, level-1 instruction cache)";
            case 2: *short_name = "processor cache"; return "processor level-2 cache";
            case 3: return "processor core (instruction decoder)";
            case 5: return "processor core (execution unit)";
            case 6: return "processor core (floating-point unit)";
            }
            return "processor core";
        case 0x07: *short_name = "processor cache"; return "processor level-3 cache";
        case 0x96: *memory = 1; *short_name = "memory (RAM)"; return "working memory (RAM), found by the memory controller";
        case 0x2E: *short_name = "processor fabric"; return "processor data fabric (connects cores, memory and devices)";
        case 0x46: *short_name = "PCIe slot"; return "PCIe connection (graphics card or NVMe slot)";
        case 0x18: return "processor input/output hub";
        case 0x01: return "processor power manager (SMU)";
        case 0xFF: return "processor security unit (PSP)";
        }
    }
    if ((code & 0xEF80) == 0x0080) { *memory = 1; *short_name = "memory (RAM)"; return "working memory (RAM) or its controller"; }
    if ((code & 0xE800) == 0x0800) { *short_name = "bus"; return "bus between the processor, memory and devices"; }
    if ((code & 0xEF00) == 0x0100) {
        static const char *level[] = {"processor cache (level 0)", "processor level-1 cache", "processor level-2 cache", "processor cache"};
        *short_name = "processor cache";
        return level[code & 3];
    }
    if ((code & 0xEFF0) == 0x0010) { *short_name = "processor cache"; return "processor address cache (TLB)"; }
    if ((code & 0xEFFC) == 0x000C) { *short_name = "processor cache"; return "processor cache"; }
    if (code == 0x0400) return "processor (a core hung: its internal timer ran out)";
    if (code == 0x0005) return "processor (internal parity error)";
    if (code == 0x0003) { *short_name = "mainboard"; return "mainboard (an outside error signal)"; }
    if (code == 0x0002) return "processor (its microcode memory)";
    return "processor (it gave no details)";
}

static void mca_describe(const McaRecord *r, char *out, int max) {
    int mem, n;
    const char *s, *part = mca_part(r, &mem, &s);
    const char *how = !(r->status & MC_UC) ? "corrected by the processor"
                    : (r->status & MC_PCC) ? "not correctable, the processor's state is damaged" : "not correctable";
    n = format(out, max, "%s -- %s", part, how);
    if ((r->status & MC_ADDRV) && n < max) n += format(out + n, max - n, ", address %lx", r->addr);
    if (n < max) format(out + n, max - n, " (bank %d, status %lx)", r->bank, r->status);
}

static int mca_read(int bank, McaRecord *r) {
    r->bank = bank;
    r->addr = r->misc = r->ipid = 0;
    if (!msr_get(0x401 + 4 * bank, &r->status) || !(r->status & MC_VAL)) return 0;
    if (r->status & MC_ADDRV) msr_get(0x402 + 4 * bank, &r->addr);
    if (r->status & MC_MISCV) msr_get(0x403 + 4 * bank, &r->misc);
    if (mca_smca) msr_get(0xC0002005 + 0x10 * bank, &r->ipid);
    return 1;
}

/* Right after the interrupt table: switch machine checks on */
void guard_init(void) {
    u32 a, b, c, d;
    u64 cap, cr4;
    cpu_ident();
    cpuid(1, &a, &b, &c, &d);
    if (!(d & (1 << 7))) { klog("Hardware errors: this processor has no machine checks"); return; }
    if ((d & (1 << 14)) && msr_get(0x179, &cap)) {          /* MCA: banks of error registers */
        mca_banks = cap & 0xFF;
        if (mca_banks > 32) mca_banks = 32;
        if (cap & (1 << 8)) msr_set(0x17B, ~0ull);          /* MCG_CTL: report everything */
        cpuid(0x80000000, &a, &b, &c, &d);
        if (cpu_vendor == 2 && a >= 0x80000007) { cpuid(0x80000007, &a, &b, &c, &d); mca_smca = (b >> 3) & 1; }
        for (int i = 0; i < mca_banks; i++) {
            McaRecord r;
            if (mca_read(i, &r)) {                          /* still there from before the restart */
                mca_describe(&r, boot_left, sizeof(boot_left));
                klog("Hardware error stored from before this start: %s", boot_left);
            }
            if (!(cpu_vendor == 1 && cpu_family == 6 && cpu_model < 0x1A && i == 0))   /* old Intel: leave bank 0 */
                msr_set(0x400 + 4 * i, ~0ull);
            msr_set(0x401 + 4 * i, 0);
        }
        mca_on = mca_banks > 0;
    }
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    __asm__ volatile("mov %0, %%cr4" ::"r"(cr4 | (1 << 6)));   /* CR4.MCE */
    klog("Hardware errors: machine checks on, %d banks%s", mca_banks, mca_smca ? " (AMD, with unit names)" : "");
}

/* Exception 18 (machine check) or 2 (NMI): find out what broke. The crash
   screen follows (panic.c), with the coloured bird. */
void guard_hw_fault(Frame *f) {
    McaRecord best, r;
    int found = 0, mem = 0, sim = sim_mce || sim_nmi;
    const char *s = "", *part = 0;
    char d[260];
    hw_crash = 1;
    if (sim_mce) { best = sim_rec; found = 1; }
    else if (mca_on && f->vector == 18)
        for (int i = 0; i < mca_banks; i++)
            if (mca_read(i, &r)) {
                if (!found || ((r.status & MC_UC) && !(best.status & MC_UC)) || ((r.status & MC_PCC) && !(best.status & MC_PCC))) best = r;
                found++;
            }
    if (mca_on && !sim) msr_set(0x17A, 0);                 /* MCG_STATUS: "machine check in progress" off */
    sim_mce = sim_nmi = 0;
    if (found) {
        part = mca_part(&best, &mem, &s);
        mca_describe(&best, d, sizeof(d));
        format(hw_head, sizeof(hw_head), "Hardware error: %s", s);
        format(hw_text, sizeof(hw_text), "%s%s", sim ? sim_label : "", d);
        if (mem && (best.status & MC_ADDRV) && !best.ipid)  /* a real address (AMD's memory controller gives its own kind) */
            bad_page_add(best.addr, "machine check", !sim);
    } else if (f->vector == 2) {
        u8 p = inb(0x61);
        format(hw_head, sizeof(hw_head), "Hardware emergency signal (NMI)");
        format(hw_text, sizeof(hw_text), "%s%s", sim ? sim_label : "",
               (p & 0x80) ? "memory parity error: the mainboard reported a damaged bit in the working memory (RAM)"
               : (p & 0x40) ? "I/O channel check: a card in the PC (graphics, network, ...) reported an error"
               : "the mainboard sent an emergency signal (NMI) without saying why");
    } else {
        format(hw_head, sizeof(hw_head), "Hardware error in the processor (machine check)");
        format(hw_text, sizeof(hw_text), "the processor reported a hardware error but kept no details");
    }
    (void)part;
    klog("HARDWARE ERROR: %s", hw_text);
}

const char *guard_hw_reason(void) { return hw_crash ? hw_head : 0; }
const char *guard_hw_text(void) { return hw_crash ? hw_text : 0; }

/* Every 10 s: errors the processor fixed by itself (no exception) */
static void mca_poll(void) {
    static u64 last_toast;
    McaRecord r;
    for (int i = -1; i < mca_banks; i++) {
        int mem;
        const char *s;
        char d[260], t[200];
        if (i < 0) {                                        /* the simulated one first */
            if (!sim_corrected) continue;
            sim_corrected = 0;
            r = sim_rec;
        } else if (!mca_on || !mca_read(i, &r)) continue;
        else msr_set(0x401 + 4 * i, 0);                     /* seen: clear it */
        corrected_count++;
        mca_part(&r, &mem, &s);
        mca_describe(&r, d, sizeof(d));
        klog("Hardware warning%s: %s%s", (r.status & MC_UC) ? "" : " (corrected)", i < 0 ? sim_label : "", d);
        if (!last_toast || time_ms() - last_toast > 60000) {
            last_toast = time_ms();
            format(t, sizeof(t), tr((r.status & MC_UC) ? "%sHardware warning: the processor found an error in the %s. If this comes often, that part may be failing."
                                                       : "%sHardware warning: the processor fixed an error in the %s. If this comes often, that part may be failing."),
                   i < 0 ? "TEST: " : "", tr(s));
            toast(t);
        }
    }
}

/* --- Bad memory pages: found by the RAM test or the processor, never used again ----- */
#define MAX_BAD 64
#define BAD_FILE "/system/badpages.txt"
static u64 bad_page[MAX_BAD];
static int bad_n, bad_unsaved, bad_in_use;

static int bad_reserve(u64 addr) {                          /* 1 = taken out of use now */
    u64 p = addr / PAGE_SIZE;
    if (p < 256 || p >= bitmap_pages || page_is_used(p)) return 0;
    page_mark_used(p);
    free_pages--;
    return 1;
}

static void bad_page_add(u64 addr, const char *why, int remember) {
    addr &= ~(PAGE_SIZE - 1);
    for (int i = 0; i < bad_n; i++) if (bad_page[i] == addr) return;
    if (bad_n >= MAX_BAD) return;
    bad_page[bad_n++] = addr;
    if (!bad_reserve(addr)) bad_in_use++;
    if (remember) bad_unsaved = 1;
    klog("Memory: page %lx is bad (%s) -- never used again%s", addr, why, remember ? "" : " (test: only until the restart)");
}

static void bad_pages_save(void) {
    static char t[MAX_BAD * 20 + 120];
    int n = format(t, sizeof(t), "# Bad memory pages (found by the RAM test or the processor). Colibri never uses them.\n");
    for (int i = 0; i < bad_n; i++) n += format(t + n, sizeof(t) - n, "%lx\n", bad_page[i]);
    if (!node_put(BAD_FILE, t, (u64)n)) bad_unsaved = 0;
}

/* --- Function names for addresses (/system/kernel.sym) -------------------------------- */
static const char *sym_text;
static u64 sym_size, sym_base, text_lo, text_hi;

static u64 hex_at(const char *p, const char *end, const char **next) {
    u64 v = 0;
    while (p < end && *p == ' ') p++;
    for (; p < end; p++) {
        int c = *p;
        if (c >= '0' && c <= '9') v = v * 16 + (u64)(c - '0');
        else if (c >= 'a' && c <= 'f') v = v * 16 + (u64)(c - 'a' + 10);
        else break;
    }
    if (next) *next = p;
    return v;
}

/* the place of a function in the file (rva), or ~0 */
static u64 sym_find(const char *name) {
    u64 n = strlen(name);
    for (const char *p = sym_text, *end = sym_text + sym_size; p < end;) {
        const char *e = p, *nm;
        u64 rva;
        while (e < end && *e != '\n') e++;
        rva = hex_at(p, e, &nm);
        if (nm < e && *nm == ' ' && (u64)(e - nm - 1) == n && !memcmp(nm + 1, name, n)) return rva;
        p = e + 1;
    }
    return ~0ull;
}

static void sym_load(void) {
    Node *n = node_find("/system/kernel.sym");
    u64 rva_main, rva_here, tstart, tsize;
    const char *p;
    if (!n || n->is_dir || n->size < 40) { klog("Crash reports: no /system/kernel.sym -- addresses without names"); return; }
    sym_text = (const char *)n->data;
    sym_size = n->size;
    rva_main = sym_find("kernel_main");
    rva_here = sym_find("guard_heartbeat");
    sym_base = (u64)kernel_main - rva_main;
    if (rva_main == ~0ull || rva_here == ~0ull || sym_base + rva_here != (u64)guard_heartbeat) {
        klog("Crash reports: /system/kernel.sym belongs to another build -- not used");
        sym_text = 0;
        return;
    }
    p = strstr(sym_text, "text ");                        /* "# colibri kernel symbols, text 1000 5a000" */
    if (!p || p > sym_text + 80) { sym_text = 0; return; }
    tstart = hex_at(p + 5, sym_text + 80, &p);
    tsize = hex_at(p, sym_text + 80, 0);
    text_lo = sym_base + tstart;
    text_hi = text_lo + tsize;
    klog("Crash reports: function names ready (%lu KB)", sym_size >> 10);
}

/* "fat_flush+0x45"; 0 = not a kernel address we know */
static int sym_name(u64 addr, char *out, int max) {
    const char *best = 0, *best_end = 0;
    u64 best_rva = 0, off;
    if (!sym_text || addr < text_lo || addr >= text_hi) return 0;
    off = addr - sym_base;
    for (const char *p = sym_text, *end = sym_text + sym_size; p < end;) {
        const char *e = p, *nm;
        u64 rva;
        while (e < end && *e != '\n') e++;
        if (*p != '#') {
            rva = hex_at(p, e, &nm);
            if (rva > off) break;                           /* sorted: the one before is it */
            best = nm + 1; best_end = e; best_rva = rva;
        }
        p = e + 1;
    }
    if (!best) return 0;
    {
        int k = (int)(best_end - best);
        if (k > max - 24) k = max - 24;
        memcpy(out, best, k);
        format(out + k, max - k, "+0x%lx", off - best_rva);
    }
    return 1;
}

/* Where an address lies, in words: kernel function, driver module, ... */
static void where_text(u64 addr, char *out, int max) {
    char n[100];
    for (int m = 0; m < module_count; m++)
        if (addr >= modules[m].base && addr - modules[m].base < modules[m].size) {
            module_where(addr, n, sizeof(n));
            format(out, max, "driver module %s", n);
            return;
        }
    if (sym_name(addr, n, sizeof(n))) format(out, max, "kernel: %s", n);
    else if (sym_text) format(out, max, "%p (not kernel code)", addr);
    else format(out, max, "kernel at %p", addr);
}

/* For the crash screen: one short line "In: kernel: fat_flush+0x45" */
void guard_where(u64 addr, char *out, int max) { where_text(addr, out, max); }

/* The chain of calls: with frame pointers every function's frame starts
   with the caller's frame and the return address. */
static int trace(u64 rbp, u64 *out, int max) {
    u64 top = (u64)bitmap_pages * PAGE_SIZE;
    int n = 0;
    if (top < 0x100000000ull) top = 0x100000000ull;
    while (n < max && rbp > 0x1000 && !(rbp & 7) && rbp + 16 <= top) {
        u64 next = ((u64 *)rbp)[0], ret = ((u64 *)rbp)[1];
        if (ret < 0x1000) break;
        out[n++] = ret;
        if (next <= rbp || next - rbp > 0x100000) break;
        rbp = next;
    }
    return n;
}

/* --- The crash report ---------------------------------------------------------------- */
static char rep[32768];
static int rep_n, rep_saved;
static char rep_name[64];
static void *rep_jmp[5];
static volatile int rep_building, rep_saving;
static void vault_store(void);
static void vault_mark_saved(void);

static void rp(const char *f, ...) {
    va_list va;
    if (rep_n >= (int)sizeof(rep) - 1) return;
    va_start(va, f);
    rep_n += vformat(rep + rep_n, (int)sizeof(rep) - rep_n, f, va);
    va_end(va);
    if (rep_n > (int)sizeof(rep) - 1) rep_n = (int)sizeof(rep) - 1;
}

/* A second fault while writing the report or saving it (panic.c calls this) */
void guard_nested_fault(void) {
    if (rep_saving) reboot();                              /* saving broke: just restart */
    if (rep_building) {
        rep_building = 0;
        panic_active = 1;
        __builtin_longjmp(rep_jmp, 1);
    }
}

static const char *hw_kind_name(int k) {
    static const char *kinds[] = {"", "graphics", "network", "wifi", "usb", "input", "disk", "sound", "bluetooth", "camera", "other", "system"};
    return k > 0 && k < 12 ? kinds[k] : "?";
}

void guard_report_make(const char *reason, Frame *f, int culprit, const char *culprit_name) {
    static CProcess list[32];
    static CHwDevice dev[48];
    static char logbuf[9000];
    static int cut;
    Time t;
    u64 cr0, cr2, cr3, cr4, up = time_ms() / 1000;
    char w[140];
    rep_n = 0;
    rep_saved = 0;
    cut = 0;
    clock_read(&t);
    format(rep_name, sizeof(rep_name), "crash-%04d-%02d-%02d-%02d%02d%02d.txt", t.year, t.month, t.day, t.hour, t.minute, t.second);
    rp("Colibri OS crash report\n=======================\n\n");
    rp("What happened:  %s\n", reason);
    if (hw_crash) rp("Broken part:    %s\n", hw_text);
    if (f && (f->cs & 3)) rp("Where:          inside a program's own code at %p\n", f->rip);
    else if (f) { where_text(f->rip, w, sizeof(w)); rp("Where:          %s\n", w); }
    if (culprit) rp("Working for:    the program \"%s\" (number %d) -- ending it may repair this\n", culprit_name, culprit);
    else if (!hw_crash) rp("Working for:    nobody -- the kernel itself broke\n");
    if (culprit && process_user(culprit) >= 0) rp("Started by:     %s (user)\n", users_name(process_user(culprit)));
    if (users_count()) rp("Signed in:      %s\n", users_name(users_current()));
    rp("When:           %04d-%02d-%02d %02d:%02d:%02d, %lu:%02lu:%02lu after the start\n", t.year, t.month, t.day,
       t.hour, t.minute, t.second, up / 3600, up / 60 % 60, up % 60);
    rp("Version:        Colibri OS %s\n", VERSION);
    rp("Processor:      %s\n", cpu_name);
    rp("Memory:         %lu MB free of %lu MB", memory_free() >> 20, memory_total() >> 20);
    if (bad_n) rp(", %d bad pages left out", bad_n);
    rp("\n");
    if (corrected_count) rp("Hardware:       the processor corrected %lu errors since the start\n", corrected_count);
    if (boot_left[0]) rp("Before start:   %s\n", boot_left);

    if (__builtin_setjmp(rep_jmp)) { cut = 1; rp("\n(The report stops here: a second fault happened while writing it.)\n"); goto done; }
    rep_building = 1;

    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    rp("\nRegisters\n");
    if (f) {
        rp("  RIP %p  RSP %p  RBP %p  FLAGS %lx\n", f->rip, f->rsp, f->rbp, f->rflags);
        rp("  RAX %p  RBX %p  RCX %p  RDX %p\n", f->rax, f->rbx, f->rcx, f->rdx);
        rp("  RSI %p  RDI %p  R8  %p  R9  %p\n", f->rsi, f->rdi, f->r8, f->r9);
        rp("  R10 %p  R11 %p  R12 %p  R13 %p\n", f->r10, f->r11, f->r12, f->r13);
        rp("  R14 %p  R15 %p  CS %lx  SS %lx\n", f->r14, f->r15, f->cs, f->ss);
        rp("  vector %lu  error code %lx\n", f->vector, f->error);
    }
    rp("  CR0 %lx  CR2 %p  CR3 %p  CR4 %lx\n", cr0, cr2, cr3, cr4);
    if (f && f->vector == 14) rp("  (CR2 is the address that was not there: %s, %s)\n", (f->error & 2) ? "write" : "read",
                                 (f->error & 16) ? "execute" : (f->error & 1) ? "forbidden" : "not present");

    {
        u64 calls[20], rbp = f && !(f->cs & 3) ? f->rbp : (u64)__builtin_frame_address(0);
        int n = trace(rbp, calls, 20);
        rp("\nChain of calls (newest first)\n");
        if (f && !(f->cs & 3)) { where_text(f->rip, w, sizeof(w)); rp("  #0  %p  %s\n", f->rip, w); }
        for (int i = 0; i < n; i++) {
            where_text(calls[i] - 1, w, sizeof(w));        /* -1: inside the call, not after it */
            rp("  #%-2d %p  %s\n", i + 1, calls[i], w);
        }
        if (!n && !(f && !(f->cs & 3))) rp("  (none found)\n");
    }

    {
        int n = process_list(list, 32);
        rp("\nPrograms (%d)\n", n);
        for (int i = 0; i < n; i++)
            rp("  %-4d %-8s %5lu KB  %s\n", list[i].pid, list[i].state == 2 ? "waiting" : "running", list[i].memory >> 10, list[i].name);
    }

    {
        int n = hardware_list(dev, 48);
        rp("\nDevices\n");
        for (int i = 0; i < n; i++)
            if (dev[i].kind != C_HW_SYSTEM)
                rp("  %-9s %-12s %-40s %s\n", hw_kind_name(dev[i].kind), dev[i].where, dev[i].name, dev[i].driver);
    }

    {
        int len = klog_read(logbuf, sizeof(logbuf)), lines = 0, i;
        for (i = len - 1; i > 0; i--)
            if (logbuf[i - 1] == '\n' && ++lines == 40) break;
        rp("\nThe last log lines\n%s\n", logbuf + i);
    }

done:
    rep_building = 0;
    if (!cut) vault_store();
}

const char *guard_report(int *len) { if (len) *len = rep_n; return rep_n ? rep : 0; }

/* Save the report on the stick (Enter on the crash screen). 0 = saved */
int guard_report_save(void) {
    char path[96];
    int r = -1;
    if (!rep_n || !fat_on) return -1;
    if (rep_saved) return 0;
    rep_saving = 1;
    format(path, sizeof(path), "/system/crashes/%s", rep_name);
    if (!node_put(path, rep, (u64)rep_n)) {
        if (bad_unsaved) bad_pages_save();
        r = fat_flush() == 0 ? 0 : -1;
    }
    rep_saving = 0;
    if (!r) {
        rep_saved = 1;
        vault_mark_saved();
        klog("Crash report saved: %s", path);
    }
    return r;
}

const char *guard_report_name(void) { return rep_name; }

/* --- The graphics card: its memory beyond the screen, and is it still there? --------- */
#define VAULT_BYTES (64 * 1024)
typedef struct { char magic[8]; u32 len, sum, saved, pad; char name[48]; } VaultHead;
static NvPciGpu sgpu;                   /* the card that shows the picture */
static int sgpu_ok, gpu_gone;
static u64 vram_free_start, vram_free_end;   /* graphics memory beyond the visible screen */
static volatile u8 *vault;

static u32 sum32(const u8 *p, u32 n) {
    u32 s = 0x2EC4B6u;
    for (u32 i = 0; i < n; i++) s = ((s << 5) | (s >> 27)) ^ p[i];
    return s;
}

static void screen_gpu_find(void) {
    u64 fl = irq_save(), bar_end = 0;
    gpus_find();
    for (int i = 0; i < gpu_n; i++) {
        gpu_bars(&gpus[i], 1);                              /* sizes too (memory windows off for a moment) */
        if (!sgpu_ok && gpu_shows_screen(&gpus[i])) { sgpu = gpus[i]; sgpu_ok = 1; }
    }
    irq_restore(fl);
    if (!sgpu_ok) { klog("Guard: no PCI graphics card shows the picture (no vault, no graphics test)"); return; }
    for (int b = 0; b < 6; b++)
        if (sgpu.bar[b] && sgpu.bar_size[b] && boot_info.fb_addr >= sgpu.bar[b] && boot_info.fb_addr < sgpu.bar[b] + sgpu.bar_size[b])
            bar_end = sgpu.bar[b] + sgpu.bar_size[b];
    vram_free_start = (boot_info.fb_addr + boot_info.fb_size + 0x1FFFFF) & ~0x1FFFFFull;   /* the next 2 MB step */
    vram_free_end = bar_end;
    if (vram_free_end > vram_free_start + 64 * 0x100000ull) vram_free_end = vram_free_start + 64 * 0x100000ull;
    if (!bar_end || vram_free_end < vram_free_start + 0x200000) {
        klog("Guard: graphics card %04x:%04x shows no memory beyond the screen", sgpu.vendor, sgpu.device);
        vram_free_start = vram_free_end = 0;
        return;
    }
    map_range(vram_free_start, vram_free_end - vram_free_start, 1);
    klog("Guard: graphics card %04x:%04x, %lu MB of its memory beyond the screen are reachable",
         sgpu.vendor, sgpu.device, (vram_free_end - vram_free_start) >> 20);
}

static void vram_copy_out(u8 *dst, u64 src, u32 n) {
    for (u32 i = 0; i < n; i += 4) { u32 v = *(volatile u32 *)(src + i); memcpy(dst + i, &v, n - i < 4 ? n - i : 4); }
}

static void vram_copy_in(u64 dst, const u8 *src, u32 n) {
    for (u32 i = 0; i < n; i += 4) { u32 v = 0; memcpy(&v, src + i, n - i < 4 ? n - i : 4); *(volatile u32 *)(dst + i) = v; }
    __asm__ volatile("sfence" ::: "memory");
}

/* At the start: is there a report from the last crash that never reached the stick? */
static void vault_setup(void) {
    VaultHead h;
    volatile u32 *s;
    int ok = 1;
    if (!vram_free_start) return;
    s = (volatile u32 *)(vram_free_start + VAULT_BYTES);    /* a test page right after the vault */
    for (u32 i = 0; i < 1024; i++) s[i] = 0xC0110000u ^ (i * 2654435761u);
    __asm__ volatile("sfence" ::: "memory");
    for (u32 i = 0; i < 1024; i++) if (s[i] != (0xC0110000u ^ (i * 2654435761u))) ok = 0;
    if (!ok) { klog("Vault: the graphics memory beyond the screen does not keep what is written -- no vault"); return; }
    vault = (volatile u8 *)vram_free_start;
    vram_copy_out((u8 *)&h, (u64)vault, sizeof(h));
    if (!memcmp(h.magic, "CLBVAULT", 8) && h.len && h.len <= VAULT_BYTES - sizeof(h)) {
        u8 *buf = (u8 *)pages_alloc(VAULT_BYTES / PAGE_SIZE);
        if (!buf) return;
        vram_copy_out(buf, (u64)vault + sizeof(h), h.len);
        h.name[47] = 0;
        if (sum32(buf, h.len) != h.sum) klog("Vault: holds something broken -- ignored");
        else if (h.saved) klog("Vault: holds the report of an earlier crash (%s, already on the stick)", h.name);
        else {
            char path[96], t[160];
            format(path, sizeof(path), "/system/crashes/%s", h.name[0] ? h.name : "crash-from-vault.txt");
            if (!node_put(path, buf, h.len)) {
                h.saved = 1;
                vram_copy_in((u64)vault, (const u8 *)&h, sizeof(h));
                klog("Vault: found the report of the last crash in the graphics memory -- saved as %s", path);
                format(t, sizeof(t), tr("A report about the last crash was found and saved (%s)."), path);
                toast(t);
            }
        }
        pages_free((u64)buf, VAULT_BYTES / PAGE_SIZE);
    } else klog("Vault: ready in the graphics memory beyond the screen (empty)");
}

/* The graphics card's own driver runs (Nvidia, stage 2): its memory is the driver's now, the vault
   would write into what it keeps there. Crash reports go only to the stick from then on. */
void vault_release(void) {
    if (vault) klog("Vault: the graphics card's driver owns its memory now -- no vault");
    vault = 0;
}

static void vault_store(void) {
    VaultHead h;
    u32 len = (u32)rep_n;
    if (!vault || gpu_gone) return;
    if (len > VAULT_BYTES - sizeof(h)) len = VAULT_BYTES - sizeof(h);
    memset(&h, 0, sizeof(h));
    memcpy(h.magic, "CLBVAULT", 8);
    h.len = len;
    h.sum = sum32((const u8 *)rep, len);
    format(h.name, sizeof(h.name), "%s", rep_name);
    vram_copy_in((u64)vault + sizeof(h), (const u8 *)rep, len);
    vram_copy_in((u64)vault, (const u8 *)&h, sizeof(h));
}

static void vault_mark_saved(void) {
    u32 one = 1;
    if (vault && !gpu_gone) vram_copy_in((u64)vault + __builtin_offsetof(VaultHead, saved), (const u8 *)&one, 4);
}

static void beep(int times) {
    u32 div = 1193182 / 880;
    for (int k = 0; k < times; k++) {
        outb(0x43, 0xB6);
        outb(0x42, div & 0xFF);
        outb(0x42, div >> 8);
        outb(0x61, inb(0x61) | 3);
        delay_ms(180);
        outb(0x61, inb(0x61) & ~3);
        delay_ms(120);
    }
}

/* Every 2 s: does the graphics card still answer? If not: go on blind. */
static void gpu_check(void) {
    u32 id;
    if (!sgpu_ok || gpu_gone || gpu_driver_works()) return;     /* (a card that is being started may be silent) */
    id = pci_read(sgpu.bus, sgpu.dev, sgpu.fn, 0);
    if ((id & 0xFFFF) != 0xFFFF && !sim_gpu) return;
    gpu_gone = 1;
    klog("GRAPHICS CARD GONE: %02x:%02x.%x (%04x:%04x) answers no more%s -- Colibri goes on without a picture",
         sgpu.bus, sgpu.dev, sgpu.fn, sgpu.vendor, sgpu.device, sim_gpu ? " (TEST: sudo crash gpu)" : "");
    if (!sim_gpu) {                                         /* draw into memory from now on, not into a card that is gone */
        u64 bytes = (u64)gfx_fb_pitch * phys_h * 4;
        u64 a = pages_alloc((bytes + PAGE_SIZE - 1) / PAGE_SIZE);
        if (a) gfx_fb = (volatile u32 *)a;
    }
    format(hw_text, sizeof(hw_text), "%sthe graphics card %02x:%02x.%x (ID %04x:%04x) stopped answering -- it is gone, switched off or broken",
           sim_gpu ? sim_label : "", sgpu.bus, sgpu.dev, sgpu.fn, sgpu.vendor, sgpu.device);
    hw_crash = 1;
    guard_report_make("The graphics card stopped answering (Colibri goes on without a picture)", 0, 0, "");
    hw_crash = 0;
    klog(guard_report_save() == 0 ? "Graphics card gone: report saved on the stick" : "Graphics card gone: could not save the report");
    beep(3);
    if (sim_gpu) {
        sim_gpu = 0;
        toast("TEST: the graphics card is 'gone'. Colibri kept running, saved a report in /system/crashes and beeped 3 times. "
              "(On a real loss the screen stays dark.)");
        gpu_gone = 0;                                       /* the test is over: watch it again */
    }
}

/* --- The watchdog ----------------------------------------------------------------------
   The kernel loop calls guard_heartbeat() at least 4 times a second. The timer
   interrupt adds up the time in which it came steadily; if that reaches 30 s
   without a heartbeat, Colibri froze. (The Nvidia driver has a watchdog of its
   own, nvidia.c: it runs beside the kernel loop.) */
static volatile u64 wd_alive, wd_last;
static volatile int wd_armed, wd_pid = -1;      /* wd_pid: the process that runs the kernel loop */

static volatile u64 wd_pet_at;                  /* when long legit work last said "still alive" (time_ms) */
void guard_pet(void) { wd_alive = 0; wd_pet_at = time_ms(); }

/* A core has waited 30 s for the kernel lock and nothing said "still alive" meanwhile: whoever holds it hangs (a
   loop in a system call, say). The timer's watchdog cannot notice that (it needs the lock itself), nor can F8
   (the keyboard is read with the lock). So the waiting core takes over: the others stand still, the lock counts
   as its own (smp.c), and the crash screen comes -- with F8 for the emergency console, Enter for the report.
   (smp.c's bkl_take asks, while it waits.) 1 = it was repaired from the console, go on. */
int guard_lock_hangs(u64 waiting_since_ms, int holder_core) {
    static volatile int once;
    static char why[160];
    u64 now = time_ms();
    if (!wd_armed || panic_active || now - waiting_since_ms < 30000 || now - wd_pet_at < 30000) return 0;
    if (__atomic_exchange_n(&once, 1, __ATOMIC_ACQ_REL)) return 0;
    {
        Process *p = holder_core >= 0 ? cpus[holder_core].proc : 0;
        int call = holder_core >= 0 ? bkl_call[holder_core] - 1 : -1;
        if (p && call >= 0) format(why, sizeof(why), "Colibri froze -- %s's system call %d held the kernel for 30 seconds", p->name, call);
        else format(why, sizeof(why), "Colibri froze -- one part held the kernel for 30 seconds");
    }
    smp_take_over();                                    /* first: klog and the crash screen need the lock, which now counts as ours */
    klog("Watchdog: %s (core %d)", why, holder_core);
    return panic_froze(why);
}

int guard_tick(Frame *f) {
    u64 now = time_ms(), d = now - wd_last, limit;
    wd_last = now;
    if (!wd_armed || panic_active) return 0;
    if (d < 200) wd_alive += d;                             /* long gaps = interrupts were off: not counted */
    limit = 30000;
    if (wd_alive < limit) return 0;
    /* best: catch the kernel loop itself (then "where" shows where it hangs); if it
       never runs any more (waits forever), any kernel code after 40 s, anything after 50 s */
    if (current_pid != wd_pid && (wd_alive < limit + 10000 || (f->cs & 3)) && wd_alive < limit + 20000) return 0;
    wd_armed = 0;
    klog("Watchdog: the kernel loop has not run for %lu s", wd_alive / 1000);
    return panic_report("Colibri froze -- the system stopped answering for 30 seconds", f);
}

void guard_boot(void) {
    Node *n = node_find(BAD_FILE);
    sym_load();
    if (n && !n->is_dir) {
        const char *p = (const char *)n->data, *end = p + n->size;
        while (p < end) {
            const char *e = p;
            while (e < end && *e != '\n') e++;
            if (*p != '#' && e > p) {
                u64 a = hex_at(p, e, 0);
                if (a && bad_n < MAX_BAD) { bad_page[bad_n++] = a & ~(PAGE_SIZE - 1); if (!bad_reserve(a)) bad_in_use++; }
            }
            p = e + 1;
        }
        if (bad_n) klog("Memory: %d bad pages from %s left out%s", bad_n, BAD_FILE, bad_in_use ? " (some were already in use)" : "");
    }
}

/* Every 10 s: did one core hold the kernel lock for long? While it does, every
   other core stops as soon as it needs the kernel, and the screen waits too.
   (Only with several cores: with one, the lock is not used.) */
static void lock_report(void) {
    static u64 next = 10000;
    u64 held, waited;
    void *where;
    char w[100];
    if (!smp_lock_on || time_ms() < next) return;
    next = time_ms() + 10000;
    int call;
    char prog[32];
    smp_lock_stats(&held, &waited, &where);
    smp_lock_call(&call, prog, sizeof(prog));
    if (held < 20000 && waited < 20000) return;
    where_text((u64)where, w, sizeof(w));
    if (call >= 0) klog("Lock: held up to %lu ms (system call %d of %s), a core waited up to %lu ms", held / 1000, call, prog, waited / 1000);
    else klog("Lock: held up to %lu ms (taken in %s), a core waited up to %lu ms", held / 1000, w, waited / 1000);
}

void guard_heartbeat(void) {
    static u64 next_poll = 5000, next_gpu;
    static int first = 1;
    lock_report();
    wd_alive = 0;
    wd_pet_at = time_ms();
    wd_armed = 1;
    wd_pid = current_pid;
    if (sim_hang) {                                         /* the simulated freeze: the kernel loop stops here */
        sim_hang = 0;
        klog("TEST: the kernel loop hangs now (sudo crash hang) -- the watchdog should notice in 30 s");
        sti();                                              /* (also gives back the kernel lock) */
        for (;;) __asm__ volatile("pause");
    }
    if (first) {
        first = 0;
        screen_gpu_find();
        vault_setup();
        if (boot_left[0]) {
            char t[300];
            format(t, sizeof(t), tr("Hardware warning: the processor still remembers an error from before this start -- %s"), boot_left);
            toast(t);
        }
    }
    if (time_ms() >= next_poll) { next_poll = time_ms() + 10000; mca_poll(); }
    if (time_ms() >= next_gpu) { next_gpu = time_ms() + 2000; gpu_check(); }
}

/* --- The fault simulator (sudo crash ...) -------------------------------------------- */
int guard_simulate(int kind, const char *who) {
    static const char *names[] = {"kernel", "hang", "mce", "ram", "gpu", "corrected", "nmi", "lock"};
    u64 page;
    if (kind < 0 || kind > 7) return -C_EINVAL;
    klog("%s: sudo crash %s (fault simulator)", who, names[kind]);
    format(sim_label, sizeof(sim_label), "TEST (sudo crash %s), nothing is really broken: ", names[kind]);
    memset(&sim_rec, 0, sizeof(sim_rec));
    switch (kind) {
    case 0:                                                 /* a real mistake inside the kernel */
        *(volatile u64 *)8 = 0xC011B21ull;                  /* address 0: the classic "null pointer" */
        break;
    case 1: sim_hang = 1; break;
    case 7:                                                 /* a system call that never ends, holding the kernel lock:
                                                               only guard_lock_hangs can notice (the timer and F8 wait) */
        for (;;) __asm__ volatile("pause");
    case 2:                                                 /* the level-2 cache breaks while reading data */
        sim_rec.bank = 2;
        sim_rec.status = MC_VAL | MC_UC | MC_EN | MC_PCC | 0x0116;
        sim_mce = 1;
        __asm__ volatile("int $18");
        break;
    case 3:                                                 /* a bit in the working memory breaks */
        page = page_alloc();
        sim_rec.bank = 7;
        sim_rec.status = MC_VAL | MC_UC | MC_EN | MC_ADDRV | 0x009F;
        sim_rec.addr = page + 0x5A8;
        sim_mce = 1;
        __asm__ volatile("int $18");
        break;
    case 4: sim_gpu = 1; break;
    case 5:                                                 /* the processor fixed a memory error by itself */
        sim_rec.bank = 7;
        sim_rec.status = MC_VAL | MC_EN | MC_ADDRV | 0x009F;
        sim_rec.addr = 0x7E3A1000;
        sim_corrected = 1;
        break;
    case 6:
        sim_nmi = 1;
        __asm__ volatile("int $2");
        break;
    }
    return 0;
}

/* --- Self-tests (emergency console) --------------------------------------------------- */
static GuardSay g_say;
static void say(const char *f, ...) {
    char b[220];
    va_list va;
    va_start(va, f);
    vformat(b, sizeof(b), f, va);
    va_end(va);
    g_say(b);
}

static int ram_page_ok(u64 a) {
    volatile u64 *q = (volatile u64 *)a;
    int ok = 1;
    for (int pass = 0; pass < 2; pass++) {
        u64 x = pass ? 0xAAAAAAAAAAAAAAAAull : 0x5555555555555555ull;
        for (int i = 0; i < 512; i++) q[i] = (a + (u64)i * 8) ^ x;
        for (int i = 0; i < 512; i += 8) __asm__ volatile("clflush (%0)" ::"r"(q + i) : "memory");   /* out of the cache: into the chips */
        __asm__ volatile("mfence" ::: "memory");
        for (int i = 0; i < 512; i++) if (q[i] != ((a + (u64)i * 8) ^ x)) ok = 0;
    }
    return ok;
}

static void test_ram(GuardBusy busy) {
    u64 p, tested = 0, todo = free_pages, t0 = time_ms(), used = memory_total() - memory_free();
    int found = 0, stop = 0;
    say("  Testing the free working memory: %lu MB, two patterns each (Esc stops) ...", todo >> 8);
    for (p = 256; p < bitmap_pages && !stop; p++) {
        if (page_is_used(p)) { if (page_bitmap[p >> 6] == ~0ull) p |= 63; continue; }
        if (!ram_page_ok(p * PAGE_SIZE)) {
            if (found < 20) say("  BAD: memory page at %lx gives back wrong values", p * PAGE_SIZE);
            bad_page_add(p * PAGE_SIZE, "RAM test", 1);
            found++;
        }
        if (++tested % 8192 == 0 && busy) stop = busy((int)(tested * 100 / (todo ? todo : 1)));
    }
    say("  %s %lu MB in %lu s. (The %lu MB Colibri and the programs use right now cannot be tested while they run.)",
        stop ? "Stopped after" : "Tested", tested >> 8, (time_ms() - t0) / 1000, used >> 20);
    if (!found) say("  Result: no errors found.");
    else {
        say("  Result: %d BAD PAGES. Colibri will never use them again (remembered in %s).", found, BAD_FILE);
        say("  Many bad pages mean a memory stick is failing: test the sticks one at a time.");
        if (bad_unsaved && fat_on) { bad_pages_save(); fat_flush(); }
    }
}

static int fpu_ok(void) {
    static u8 area[512] __attribute__((aligned(16)));
    u64 two = 0x4000000000000000ull, three = 0x4008000000000000ull, one = 0x3FF0000000000000ull, r1, r2;
    __asm__ volatile("fxsave %0" : "=m"(area));             /* a program's own values stay untouched */
    __asm__ volatile(
        "movq %2, %%xmm0\n\t"
        "sqrtsd %%xmm0, %%xmm1\n\t"                         /* sqrt(2) * sqrt(2) = 2.0000000000000004 */
        "mulsd %%xmm1, %%xmm1\n\t"
        "movq %%xmm1, %0\n\t"
        "movq %4, %%xmm2\n\t"
        "movq %3, %%xmm3\n\t"
        "divsd %%xmm3, %%xmm2\n\t"                          /* 1 / 3 * 3 = 1 */
        "mulsd %%xmm3, %%xmm2\n\t"
        "movq %%xmm2, %1"
        : "=r"(r1), "=r"(r2) : "r"(two), "r"(three), "r"(one) : "memory");
    __asm__ volatile("fxrstor %0" ::"m"(area));
    return r1 == 0x4000000000000001ull && r2 == 0x3FF0000000000000ull;
}

/* The processor's temperature in degrees (-1000 = cannot be read) */
static int cpu_temp(const char **how) {
    u32 a, b, c, d;
    u64 v, t;
    if (cpu_vendor == 2 && cpu_family >= 0x17 && (pci_read(0, 0, 0, 0) & 0xFFFF) == 0x1022) {
        u64 fl = irq_save();                                /* AMD Zen: SMN register 0x59800, like Linux k10temp */
        pci_write(0, 0, 0, 0x60, 0x59800);
        a = pci_read(0, 0, 0, 0x64);
        irq_restore(fl);
        {
            int mc = (int)((a >> 21) * 125);
            if ((a & (1 << 19)) || ((a >> 16) & 3) == 3) mc -= 49000;
            *how = "AMD sensor Tctl";
            return mc / 1000;
        }
    }
    cpuid(0, &a, &b, &c, &d);
    if (cpu_vendor == 1 && a >= 6) {
        cpuid(6, &a, &b, &c, &d);
        if ((a & 1) && msr_get(0x19C, &v) && (v & (1u << 31))) {   /* IA32_THERM_STATUS: degrees below the limit */
            int tj = 100;
            if (msr_get(0x1A2, &t) && ((t >> 16) & 0xFF)) tj = (t >> 16) & 0xFF;
            *how = "Intel sensor";
            return tj - (int)((v >> 16) & 0x7F);
        }
    }
    *how = 0;
    return -1000;
}

static void test_cpu(void) {
    static const u8 abc[32] = {0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
                               0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad};
    u8 h[32], h2[32];
    u64 x = 0x123456789ull, s = 0, t0, ms;
    int errors = 0, temp;
    const char *how;
    volatile u64 steps = 1000000;
    say("  Processor: %s, %d %s in use (tested: the core this console runs on)", cpu_name, smp_online, smp_online == 1 ? "core" : "cores");
    for (u64 i = 0; i < steps; i++) {                       /* multiply, divide, remainder */
        x = x * 6364136223846793005ull + 1442695040888963407ull;
        s += (x >> 33) / 7 + x % 1000003;
    }
    if (x != 0xb14ddd5fd479bbc9ull || s != 0x8c081144e511ull) { errors++; say("  Whole numbers:   WRONG RESULT"); }
    else say("  Whole numbers:   ok (a million multiplications and divisions)");
    sha256((const u8 *)"abc", 3, h);
    if (memcmp(h, abc, 32)) { errors++; say("  SHA-256:         WRONG RESULT"); }
    else say("  SHA-256:         ok");
    {
        u64 pages = 256, buf = pages_alloc(pages);
        if (buf) {
            for (u64 i = 0; i < pages * PAGE_SIZE / 8; i++) ((u64 *)buf)[i] = i * 0x9E3779B97F4A7C15ull;
            t0 = time_ms();
            sha256((const u8 *)buf, pages * PAGE_SIZE, h);
            sha256((const u8 *)buf, pages * PAGE_SIZE, h2);
            ms = time_ms() - t0;
            pages_free(buf, pages);
            if (memcmp(h, h2, 32)) { errors++; say("  Same work twice: DIFFERENT RESULTS -- the processor is not stable"); }
            else say("  Same work twice: ok, same result (%lu MB per second)", ms ? 2000 / ms : 2000);
        }
    }
    if (!fpu_ok()) { errors++; say("  Decimal numbers: WRONG RESULT"); }
    else say("  Decimal numbers: ok");
    temp = cpu_temp(&how);
    if (temp > -100 && temp < 150)
        say("  Temperature:     %d degrees C (%s)%s", temp, how, temp >= 95 ? "  -- VERY HOT: check the cooler" : temp >= 85 ? "  -- hot" : "");
    else say("  Temperature:     this processor does not tell (or Colibri cannot read it here)");
    if (corrected_count) say("  Hardware errors the processor corrected since the start: %lu", corrected_count);
    say(errors ? "  Result: %d PROBLEMS -- the processor gives wrong results (too hot? overclocked? broken?)" : "  Result: all fine.", errors);
}

static void test_gpu(GuardBusy busy) {
    u32 id;
    u64 start, end, words = 0, bad = 0;
    if (!sgpu_ok) { say("  No graphics card found that shows the picture -- nothing to test."); return; }
    id = pci_read(sgpu.bus, sgpu.dev, sgpu.fn, 0);
    say("  Graphics card %02x:%02x.%x, ID %04x:%04x: %s", sgpu.bus, sgpu.dev, sgpu.fn, sgpu.vendor, sgpu.device,
        (id & 0xFFFF) == 0xFFFF ? "DOES NOT ANSWER" : "answers");
    if ((id & 0xFFFF) == 0xFFFF) return;
    if (!vram_free_start) { say("  The card shows the processor no memory beyond the screen -- nothing to test."); return; }
    start = vram_free_start + VAULT_BYTES + PAGE_SIZE;     /* not the vault */
    end = vram_free_end;
    if (end > start + 16 * 0x100000ull) end = start + 16 * 0x100000ull;
    say("  Writing and reading back %lu MB of graphics memory beyond the screen ...", (end - start) >> 20);
    for (u64 a = start; a < end; a += 0x100000) {
        volatile u64 *q = (volatile u64 *)a;
        u64 n = (end - a < 0x100000 ? end - a : 0x100000) / 8;     /* never past the end of the card's memory */
        for (int pass = 0; pass < 2; pass++) {
            u64 x = pass ? 0xAAAAAAAAAAAAAAAAull : 0x5555555555555555ull;
            for (u64 i = 0; i < n; i++) q[i] = (a + i * 8) ^ x;
            __asm__ volatile("sfence" ::: "memory");
            for (u64 i = 0; i < n; i++, words++) if (q[i] != ((a + i * 8) ^ x)) bad++;
        }
        if (busy && busy((int)((a - start) * 100 / (end - start)))) { say("  Stopped."); break; }
    }
    if (!words) return;
    if (bad == words) say("  Result: this memory does not keep anything -- the card does not show it to the processor (normal for some cards).");
    else if (bad) say("  Result: %lu OF %lu VALUES WRONG -- the graphics memory may be failing.", bad, words);
    else say("  Result: no errors. (The memory that shows the picture is not tested.)");
    if (vault) say("  Crash vault: in use (a copy of a crash report survives here%s).", " if the card keeps its memory over a restart -- unknown, just tried");
}

void guard_test(const char *what, GuardSay out, GuardBusy busy) {
    g_say = out;
    if (!strcmp(what, "ram")) test_ram(busy);
    else if (!strcmp(what, "cpu")) test_cpu();
    else if (!strcmp(what, "gpu")) test_gpu(busy);
    else say("  test ram | test cpu | test gpu");
}

/* --- Small reports for the emergency console and the terminal ------------------------- */
int guard_disk_info(CDiskInfo *o) {
    memset(o, 0, sizeof(*o));
    o->found = vol.disk >= 0 || fat_on;
    o->saving = fat_on;
    o->unsaved = fat_on && changes;
    if (fat_on) {
        o->cluster = vol.cluster_bytes;
        o->total = (u64)vol.clusters * vol.cluster_bytes;
        o->free = vol.free_count == 0xFFFFFFFF ? ~0ull : (u64)vol.free_count * vol.cluster_bytes;
    }
    if (drive_get(vol.disk)) o->block = drive_get(vol.disk)->block;
    return 0;
}

void guard_status(GuardSay out) {
    g_say = out;
    say("  Machine checks:  %s", mca_on ? "on" : "not available on this processor");
    if (mca_on) say("                   %d banks, %lu errors corrected since the start", mca_banks, corrected_count);
    if (boot_left[0]) say("  From before the start: %s", boot_left);
    say("  Bad memory pages: %d%s", bad_n, bad_n ? " (never used)" : "");
    say("  Watchdog:        %s", wd_armed ? "watching (30 s)" : "not started yet");
    say("  Function names:  %s", sym_text ? "ready" : "missing (/system/kernel.sym)");
    say("  Crash vault:     %s", vault ? "ready in the graphics memory" : "not available");
}
