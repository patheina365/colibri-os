/* Colibri OS -- using all of the processor's cores (SMP).

   At power-on only one core runs (the "boot core"); the firmware leaves the
   others asleep. This file:
     1. reads the list of cores from the ACPI table "APIC" (MADT)
     2. copies a small start program below 1 MB (a sleeping core wakes up in
        16-bit mode, like a PC from 1981, and can only start there)
     3. wakes each core with the INIT / STARTUP signals of the APIC; the start
        program switches it to 64-bit mode and jumps into the kernel
     4. gives every core its own segments, emergency stack and timer.

   How the cores share the work is decided in process.c (the scheduler) and by
   the core manager further down. */
#include "kernel.h"

static u32 smp_ids[MAX_CPUS];          /* APIC id of every core found (0 = boot core) */
static int smp_found = 1;
int smp_online = 1;                    /* cores running (boot core included) */
Cpu cpus[MAX_CPUS];

/* --- The big kernel lock ------------------------------------------------------
   Programs run on all cores at the same time. Inside the kernel, only one core
   works at a time: whoever enters (an interrupt, a system call, cli) takes the
   lock, whoever leaves gives it back. Simple, and every part of the kernel
   that was written for one core stays correct. While a core waits for the lock
   it still answers "forget old page tables" -- otherwise two cores could wait
   for each other forever. 
   (A fair "ticket" lock was tried in 0.9.1.1-0.9.2.0: whoever comes takes a number. With it the screen's
   core held the lock for 250 ms at a time and keys and clicks got lost -- back to this one until it is
   understood why.) */
volatile int smp_lock_on;              /* 1 once the other cores run */
static volatile int bkl;
static volatile u64 bkl_taken_ms;          /* when the holder took it (time_ms) */
static volatile int smp_frozen;        /* the crash screen: everyone else stands still */
static volatile int standstill_cpu = -1; /* the emergency console owns the PC: its core (smp_standstill_begin) */
static int bkl_fake[MAX_CPUS];         /* that core "has" the kernel lock while a frozen core holds it */

void smp_cpu_setup(Cpu *c) {
    c->self = c;
    wrmsr(MSR_GS_BASE, (u64)c);        /* this core's Cpu */
    wrmsr(MSR_KERNEL_GS_BASE, 0);      /* (the program's GS, swapped in by swapgs) */
}

static void smp_poll(Cpu *c) {
    if (c->flush) {
        u64 r;
        __asm__ volatile("mov %%cr3, %0; mov %0, %%cr3" : "=r"(r) :: "memory");
        c->flush = 0;
    }
    while (smp_frozen) __asm__ volatile("pause");
}

/* Measuring (smp_lock_stats): the longest time one core held the lock, where it
   took it, and the longest time a core waited for it. A driver that waits for
   its hardware while holding the lock shows up here: everyone else waits too. */
static u64 bkl_since[MAX_CPUS], bkl_held_max, bkl_wait_max;
static void *bkl_from[MAX_CPUS], *bkl_held_where;
int bkl_call[MAX_CPUS];                                  /* the system call each core is in + 1 (process.c), 0 = none */
static int bkl_held_call = -1;
static char bkl_held_prog[32];

__attribute__((noinline)) void bkl_take(void) {
    Cpu *c = this_cpu();
    u64 t0, t1;
    if (c->holds) return;
    if (standstill_cpu == (int)c->id && __atomic_load_n(&bkl, __ATOMIC_RELAXED)) {   /* the others stand still: */
        c->holds = 1;                                   /* the one who holds it will not use it meanwhile */
        bkl_fake[c->id] = 1;
        return;
    }
    t0 = rdtsc();
    {
        u64 spins = 0;
        while (__atomic_exchange_n(&bkl, 1, __ATOMIC_ACQUIRE))
            while (__atomic_load_n(&bkl, __ATOMIC_RELAXED)) {
                smp_poll(c);
                __asm__ volatile("pause");
                if (!(++spins & 0xFFFFF) && bkl_hang_check()) return;   /* (the crash screen took over on this core) */
            }
    }
    bkl_taken_ms = time_ms();
    c->holds = 1;
    t1 = rdtsc();
    bkl_since[c->id] = t1;
    bkl_from[c->id] = __builtin_return_address(0);
    if (t1 - t0 > bkl_wait_max) bkl_wait_max = t1 - t0;     /* (we hold the lock: plain writes are fine) */
}

int bkl_busy(void) { return __atomic_load_n(&bkl, __ATOMIC_RELAXED) != 0; }   /* someone holds it now */

/* Does the lock's holder hang? Asked by every core's clock before it takes the lock, and while a core waits for it:
   held for 30 s while nothing said "still alive" (guard.c decides). 1 = the crash screen took over on this core and
   went on again (repaired): the lock counts as ours. */
int bkl_hang_check(void) {
    Cpu *c = this_cpu();
    int holder = -1;
    if (!bkl_busy() || c->holds || time_ms() - bkl_taken_ms < 30000) return 0;
    for (int i = 0; i < smp_online; i++) if (i != (int)c->id && cpus[i].holds) holder = i;
    return guard_lock_hangs(bkl_taken_ms, holder);
}

void bkl_drop(void) {
    Cpu *c = this_cpu();
    u64 held;
    if (!c->holds) return;
    if (bkl_fake[c->id]) { bkl_fake[c->id] = 0; c->holds = 0; return; }   /* (not ours: it stays with its holder) */
    held = rdtsc() - bkl_since[c->id];
    if (held > bkl_held_max) {                                /* (which call, which program: guard.c's report) */
        bkl_held_max = held; bkl_held_where = bkl_from[c->id]; bkl_held_call = bkl_call[c->id] - 1;
        process_name_now(bkl_held_prog, sizeof(bkl_held_prog));
    }
    bkl_call[c->id] = 0;
    c->holds = 0;
    __atomic_store_n(&bkl, 0, __ATOMIC_RELEASE);
}

/* (with the lock) the numbers since the last call, in microseconds; then from 0 again */
void smp_lock_call(int *call, char *prog, int max) { *call = bkl_held_call; format(prog, max, "%s", bkl_held_prog); bkl_held_call = -1; bkl_held_prog[0] = 0; }
void smp_lock_stats(u64 *held_us, u64 *wait_us, void **where) {
    u64 per_us = tsc_per_ms / 1000 ? tsc_per_ms / 1000 : 1;
    *held_us = bkl_held_max / per_us;
    *wait_us = bkl_wait_max / per_us;
    *where = bkl_held_where;
    bkl_held_max = bkl_wait_max = 0;
    bkl_held_where = 0;
}

/* Leaving an interrupt or a system call: back into kernel work that had
   interrupts off keeps the lock (it was in the middle of something), anything
   else (a program, the idle loop, kernel work with interrupts on) gives it back. */
void cpu_leave(Frame *f) {
    if (!smp_lock_on) return;
    if ((f->cs & 3) == 0 && !(f->rflags & 0x200)) return;
    bkl_drop();
}

/* --- Device locks: a slow driver without the big lock ---------------------------
   A driver that waits for its hardware (a stick, an SSD) takes the lock of its
   device instead of keeping the kernel lock all along: the screen and the other
   cores go on meanwhile. Whoever holds a device lock may still take the kernel
   lock for short moments (irq_save) -- so whoever waits for a device lock while
   holding the kernel lock must give the kernel lock away as long as it waits,
   or the two would wait for each other forever.

   What that means for a caller that holds the kernel lock (a system call, the
   kernel loop) and reaches devlock_take -- directly or deep down, e.g. reading
   the stick:
     - While it waits, other cores run kernel code: files may be deleted or
       renamed, processes may end, lists may change. After the wait, a pointer
       looked up before (a Node *, a Process *) may point to freed memory.
       Look it up again (by its path, its pid) before using it.
     - Caller that cannot do that (it is in the middle of walking the file tree):
       kernel_lock_keep(1) ... kernel_lock_keep(0) around it. Then devlock_take
       never gives the lock away; if the device is busy, it fails at once (0),
       and the read or write reports an error instead of waiting.
       fat_read_file_now (files.c's node_ready in a system call) and the
       installer's copy do that. It does not fail in practice: a device lock is
       only held without the kernel lock by whoever holds the stick's lock
       (fat.c's fat_lock: the saving worker), and those callers took that first.
     - A worker (interrupts on) never holds the kernel lock, so it never gives
       it away; it must take it (irq_save) for every look at shared things. */
static int bkl_keep;                                 /* (with the kernel lock) > 0: devlock_take keeps it */
void kernel_lock_keep(int on) {
    if (!irq_enabled()) bkl_keep += on ? 1 : -1;     /* (a worker holds no kernel lock: nothing to keep) */
}
int irq_enabled(void) {
    u64 f;
    __asm__ volatile("pushfq; pop %0" : "=r"(f));
    return (f & 0x200) != 0;                         /* interrupts on = this core does not hold the kernel lock */
}
int devlock_try(DevLock *l) {
    if (standstill_cpu >= 0 && standstill_cpu == (int)this_cpu()->id) return 1;   /* the console owns every device */
    return !__atomic_exchange_n(&l->held, 1, __ATOMIC_ACQUIRE);
}
void devlock_give(DevLock *l) { __atomic_store_n(&l->held, 0, __ATOMIC_RELEASE); }
int devlock_take(DevLock *l) {
    u64 until = time_ms() + 30000;
    while (!devlock_try(l)) {
        if (panic_active || time_ms() > until) return 0;     /* crash screen: the holder stands still for good */
        if (irq_enabled()) worker_sleep(2);                  /* a worker: sleep a moment */
        else if (bkl_keep) {                                  /* the caller may not lose it (see above): fail instead */
            klog("Device lock: busy, and the caller must keep the kernel lock -- not waiting");
            return 0;
        } else { sti(); __asm__ volatile("hlt"); cli(); }     /* holding the kernel lock: give it away meanwhile (like sleep_ms) */
    }
    return 1;
}

/* --- 1. Which cores are there? ---------------------------------------------- */

static void smp_find_cores(void) {
    const u8 *madt = acpi_find("APIC"), *e, *end;
    u32 me = lapic_id();
    smp_ids[0] = me;
    cpus[0].apic = me;
    if (!madt) { klog("Cores: no APIC table -- only the boot core"); return; }
    end = madt + *(const u32 *)(madt + 4);
    for (e = madt + 44; e + 2 <= end && e[1] >= 2; e += e[1]) {
        u32 id, flags;
        if (e[0] == 0 && e[1] >= 8) { id = e[3]; flags = *(const u32 *)(e + 4); }          /* local APIC */
        else if (e[0] == 9 && e[1] >= 16) { id = *(const u32 *)(e + 4); flags = *(const u32 *)(e + 8); }   /* x2APIC */
        else continue;
        if (!(flags & 1) || id == me) continue;          /* switched off in the firmware, or ourselves */
        if (id > 0xFF && !lapic_x2) continue;            /* only reachable in x2APIC mode */
        if (smp_found >= MAX_CPUS) break;
        {   int dup = 0;
            for (int i = 0; i < smp_found; i++) if (smp_ids[i] == id) dup = 1;
            if (!dup) smp_ids[smp_found++] = id;
        }
    }
}

/* --- 2. The start program (copied below 1 MB) ----------------------------------
   Real mode -> 32-bit protected mode -> 64-bit long mode, with a tiny page
   table of its own that only maps the first 2 MB; then the kernel's real
   page tables, a stack, and the jump to smp_ap_entry. Everything inside
   refers to itself relative to where it was copied: no fixed addresses. */
#define T_OFF(sym) ((u64)(sym) - (u64)smp_tramp)
extern char smp_tramp[], smp_tramp_end[], smp_t32[], smp_t64[], smp_t_gdt[], smp_t_gdtr[],
            smp_t_far32[], smp_t_far64[], smp_t_pml4[], smp_t_efer[], smp_t_cr3[], smp_t_stack[], smp_t_entry[];
__asm__(
    ".text\n"
    ".p2align 12\n"
    ".globl smp_tramp\n"
    "smp_tramp:\n"
    ".code16\n"
    "    cli\n"
    "    cld\n"
    "    mov %cs, %ax\n"
    "    mov %ax, %ds\n"
    "    xor %ebx, %ebx\n"
    "    mov %cs, %bx\n"
    "    shl $4, %ebx\n"                                    /* ebx = where we were copied to */
    "    lgdtl (smp_t_gdtr - smp_tramp)\n"
    "    mov %cr0, %eax\n"
    "    or $1, %eax\n"
    "    mov %eax, %cr0\n"                                  /* protected mode */
    "    ljmpl *(smp_t_far32 - smp_tramp)\n"
    ".code32\n"
    ".globl smp_t32\n"
    "smp_t32:\n"
    "    mov $0x10, %ax\n"
    "    mov %ax, %ds\n"
    "    mov %ax, %es\n"
    "    mov %ax, %ss\n"
    "    mov $0x20, %eax\n"
    "    mov %eax, %cr4\n"                                  /* PAE */
    "    mov (smp_t_pml4 - smp_tramp)(%ebx), %eax\n"
    "    mov %eax, %cr3\n"                                  /* the tiny page table */
    "    mov $0xC0000080, %ecx\n"
    "    mov (smp_t_efer - smp_tramp)(%ebx), %eax\n"
    "    mov (smp_t_efer - smp_tramp + 4)(%ebx), %edx\n"
    "    wrmsr\n"                                           /* long mode (+ NX, syscall) like the boot core */
    "    mov %cr0, %eax\n"
    "    or $0x80000001, %eax\n"
    "    mov %eax, %cr0\n"                                  /* paging on */
    "    ljmp *(smp_t_far64 - smp_tramp)(%ebx)\n"
    ".code64\n"
    ".globl smp_t64\n"
    "smp_t64:\n"
    "    mov %ebx, %ebx\n"                                 /* (upper half of rbx is undefined after the switch) */
    "    mov (smp_t_cr3 - smp_tramp)(%rbx), %rax\n"
    "    mov %rax, %cr3\n"                                  /* the kernel's page tables */
    "    mov (smp_t_stack - smp_tramp)(%rbx), %rsp\n"
    "    mov (smp_t_entry - smp_tramp)(%rbx), %rax\n"
    "    jmp *%rax\n"
    ".p2align 3\n"
    ".globl smp_t_gdt\n"
    "smp_t_gdt:\n"
    "    .quad 0\n"
    "    .quad 0x00CF9A000000FFFF\n"                        /* 0x08: 32-bit code */
    "    .quad 0x00CF92000000FFFF\n"                        /* 0x10: data */
    "    .quad 0x00AF9A000000FFFF\n"                        /* 0x18: 64-bit code */
    ".globl smp_t_gdtr\n"
    "smp_t_gdtr:  .word 31\n .long 0\n"                     /* base: filled in */
    ".p2align 2\n"
    ".globl smp_t_far32\n"
    "smp_t_far32: .long 0\n .word 0x08\n"                   /* offset: filled in */
    ".p2align 2\n"
    ".globl smp_t_far64\n"
    "smp_t_far64: .long 0\n .word 0x18\n"
    ".p2align 3\n"
    ".globl smp_t_pml4\n"
    "smp_t_pml4:  .quad 0\n"
    ".globl smp_t_efer\n"
    "smp_t_efer:  .quad 0\n"
    ".globl smp_t_cr3\n"
    "smp_t_cr3:   .quad 0\n"
    ".globl smp_t_stack\n"
    "smp_t_stack: .quad 0\n"
    ".globl smp_t_entry\n"
    "smp_t_entry: .quad 0\n"
    ".globl smp_tramp_end\n"
    "smp_tramp_end:\n"
    ".text\n");

/* Where below 1 MB: 4 free pages (start program + its 3 page tables). The
   memory manager never hands out anything below 1 MB (memory.c). */
static u64 smp_low_pages(void) {
    u64 i, n = boot_info.mmap_size / boot_info.desc_size;
    if (boot_info.low_pages) return boot_info.low_pages;           /* kept by the start program before anything else */
    for (i = 0; i < n; i++) {
        EFI_MEMORY_DESCRIPTOR *e = (EFI_MEMORY_DESCRIPTOR *)(boot_info.mmap + i * boot_info.desc_size);
        u64 s = e->PhysicalStart, end = s + e->NumberOfPages * PAGE_SIZE;
        if (e->Type != EfiConventionalMemory && e->Type != EfiBootServicesCode && e->Type != EfiBootServicesData) continue;
        if (s < 0x8000) s = 0x8000;                       /* leave the very bottom alone */
        s = (s + PAGE_SIZE - 1) & ~(u64)(PAGE_SIZE - 1);
        if (end > 0x9F000) end = 0x9F000;
        if (s + 4 * PAGE_SIZE <= end) return s;
    }
    return 0;
}

/* --- 3. Messages between running cores ----------------------------------------- */
static void smp_send(int cpu, int vector) { apic_send_ipi(cpus[cpu].apic, ICR_FIXED | (u32)vector); }

/* Called with the big lock held: after changing page tables, every core that
   uses them right now forgets its old copies (TLB) before we go on.
   pml4 = 0: the kernel's own part, which every core uses. */
void smp_tlb_flush(u64 *pml4, u64 addr, u64 len) {
    Cpu *me = this_cpu();
    int i, waiting = 0;
    if (len && len <= 64 * PAGE_SIZE) {
        for (u64 a = addr & ~(u64)(PAGE_SIZE - 1); a < addr + len; a += PAGE_SIZE) __asm__ volatile("invlpg (%0)" ::"r"(a) : "memory");
    } else {
        u64 r;
        __asm__ volatile("mov %%cr3, %0; mov %0, %%cr3" : "=r"(r) :: "memory");
    }
    if (!smp_lock_on) return;
    for (i = 0; i < smp_online; i++) {
        if (&cpus[i] == me || (pml4 && cpus[i].cr3 != (u64)pml4)) continue;
        cpus[i].flush = 1;
        smp_send(i, SMP_IPI_FLUSH);
        waiting = 1;
    }
    if (!waiting) return;
    for (i = 0; i < smp_online; i++) {
        u64 t = time_ms() + 100;
        while (cpus[i].flush && time_ms() < t) __asm__ volatile("pause");
        if (cpus[i].flush) klog("Cores: core %d did not answer (page tables)", i);
    }
}

void smp_stop_others(void) {
    Cpu *me;
    if (!smp_lock_on || smp_frozen) return;
    me = this_cpu();
    smp_frozen = 1;
    for (int i = 0; i < smp_online; i++) if (&cpus[i] != me) smp_send(i, SMP_IPI_STOP);
}

void smp_resume_others(void) { smp_frozen = 0; }

/* --- The emergency console owns the PC ------------------------------------------
   Like the crash screen, the console needs nothing that someone else may hold: the other cores stand still
   while it is open, and on its core the kernel lock and every device lock count as its own. Before that it
   waits (at most 3 s) until no stick or USB work is under way, so nothing is frozen halfway through a write;
   a holder that never finishes (a hung driver) is passed by -- the console is for exactly that.
   (With interrupts off; the caller may hold the kernel lock: it is given away while waiting.) */
void smp_standstill_begin(int (*busy)(void)) {
    u64 until = time_ms() + 3000;
    while (busy && busy() && time_ms() < until) { sti(); __asm__ volatile("hlt"); cli(); }
    if (smp_lock_on) smp_stop_others();
    standstill_cpu = (int)this_cpu()->id;
}
/* The hang watchdog (guard.c) on this core: the others stand still, the kernel lock counts as this core's */
void smp_take_over(void) {
    Cpu *c = this_cpu();
    standstill_cpu = (int)c->id;
    c->holds = 1;
    bkl_fake[c->id] = 1;
    smp_stop_others();
}

void smp_standstill_end(void) {
    Cpu *c = this_cpu();
    standstill_cpu = -1;
    if (bkl_fake[c->id]) { bkl_fake[c->id] = 0; c->holds = 0; }
    if (smp_lock_on) smp_resume_others();
    bkl_take();                                         /* (the caller held it: it has it again, for real) */
}

void smp_wake(int cpu) {
    if (smp_lock_on && cpu > 0 && cpu < smp_online && &cpus[cpu] != this_cpu()) smp_send(cpu, SMP_IPI_WAKE);
}

/* The two quick messages are answered without the big lock (the sender holds it) */
void smp_ipi_fast(int vector) {
    Cpu *c = this_cpu();
    if (vector == SMP_IPI_FLUSH) smp_poll(c);
    else while (smp_frozen) __asm__ volatile("pause");
}

/* --- 4. A woken core sets itself up ---------------------------------------- */
typedef struct __attribute__((packed)) { u32 r0; u64 rsp[3]; u64 r1; u64 ist[7]; u64 r2; u16 r3, iomap; } SmpTss;
static u64 smp_gdt[MAX_CPUS][7] __attribute__((aligned(16)));
static SmpTss smp_tss[MAX_CPUS] __attribute__((aligned(16)));
static u64 smp_cr0, smp_cr4, smp_pat;
static volatile int smp_booting;          /* which core is starting right now */
static volatile int smp_go;               /* the others may start taking work */
static volatile int smp_alive[MAX_CPUS];
static u64 smp_df_stack[MAX_CPUS];        /* emergency stack (double fault) of each core */

static void smp_gdt_load(int i) {
    struct __attribute__((packed)) { u16 limit; u64 base; } p;
    u64 t = (u64)&smp_tss[i];
    u64 *g = smp_gdt[i];
    g[0] = 0;
    g[1] = 0x00AF9A000000FFFFull;     /* same layout as the boot core (cpu.c) */
    g[2] = 0x00CF92000000FFFFull;
    g[3] = 0x00CFF2000000FFFFull;
    g[4] = 0x00AFFA000000FFFFull;
    g[5] = (sizeof(SmpTss) - 1) | ((t & 0xFFFFFF) << 16) | (0x89ull << 40) | (((t >> 24) & 0xFF) << 56);
    g[6] = t >> 32;
    memset(&smp_tss[i], 0, sizeof(SmpTss));
    smp_tss[i].ist[0] = smp_df_stack[i];
    smp_tss[i].iomap = sizeof(SmpTss);
    p.limit = sizeof(smp_gdt[i]) - 1;
    p.base = (u64)g;
    gdt_load((struct DescPtr *)&p);
}

void smp_ap_main(void);
__asm__(
    ".globl smp_ap_entry\n"
    "smp_ap_entry:\n"
    "    and $-16, %rsp\n"
    "    sub $32, %rsp\n"
    "    call smp_ap_main\n"
    "1:  cli\n"
    "    hlt\n"
    "    jmp 1b\n");
extern char smp_ap_entry[];

void smp_ap_main(void) {
    int i = smp_booting;
    struct __attribute__((packed)) { u16 limit; u64 base; } ip = { sizeof(idt) - 1, (u64)idt };
    __asm__ volatile("mov %0, %%cr0" ::"r"(smp_cr0));
    __asm__ volatile("mov %0, %%cr4" ::"r"(smp_cr4));
    smp_gdt_load(i);
    __asm__ volatile("lidt %0" ::"m"(ip));
    wrmsr(0x277, smp_pat);                                   /* same memory types as the boot core */
    if (lapic_x2) wrmsr(MSR_APIC_BASE, rdmsr(MSR_APIC_BASE) | APIC_BASE_X2 | APIC_BASE_ON);
    lapic_w(0xF0, 0x100 | 0xFF);                             /* own APIC on */
    lapic_w(0x80, 0);
    __asm__ volatile("fninit");
    {
        Cpu *c = &cpus[i];
        u64 r;
        smp_cpu_setup(c);
        syscall_msrs_init();                                 /* programs on this core may call the kernel */
        c->rsp0 = &smp_tss[i].rsp[0];
        __asm__ volatile("mov %%cr3, %0" : "=r"(r));
        c->cr3 = r;
        c->last_switch = ticks;
    }
    smp_alive[i] = 1;                                        /* the boot core is waiting for this */
    while (!smp_go) __asm__ volatile("pause");               /* until the lock is on */
    /* Own timer: every 10 ms this core looks for (other) work */
    lapic_w(0x3E0, 0x3);
    lapic_w(0x320, LAPIC_VECTOR | (1u << 17));
    lapic_w(0x380, lapic_per_ms * 10);
    for (;;) __asm__ volatile("sti; hlt");                   /* this is the core's idle thread */
}

/* --- Starting the other cores ---------------------------------------------- */
void smp_start(void) {
    u64 low, *pml4, *pdpt, *pd;
    int i;
    if (!lapic && !lapic_x2) { klog("Cores: no APIC -- only the boot core"); return; }
    smp_find_cores();
    klog("Cores: %d found", smp_found);
    if (smp_found < 2) return;
    low = smp_low_pages();
    if (!low) { klog("Cores: no free memory below 1 MB for the start program -- only the boot core"); return; }

    memcpy((void *)low, smp_tramp, smp_tramp_end - smp_tramp);
    pml4 = (u64 *)(low + PAGE_SIZE);
    pdpt = (u64 *)(low + 2 * PAGE_SIZE);
    pd = (u64 *)(low + 3 * PAGE_SIZE);
    memset(pml4, 0, 3 * PAGE_SIZE);
    pml4[0] = (u64)pdpt | 3;
    pdpt[0] = (u64)pd | 3;
    pd[0] = 0x83;                                            /* 0..2 MB, as it is */
    *(u32 *)(low + T_OFF(smp_t_gdtr) + 2) = (u32)(low + T_OFF(smp_t_gdt));
    *(u32 *)(low + T_OFF(smp_t_far32)) = (u32)(low + T_OFF(smp_t32));
    *(u32 *)(low + T_OFF(smp_t_far64)) = (u32)(low + T_OFF(smp_t64));
    *(u64 *)(low + T_OFF(smp_t_pml4)) = (u64)pml4;
    /* the boot core's EFER without LMA ("long mode is on"): that bit only reads back,
       and real AMD processors refuse a write with it set while paging is still off
       (the core then restarts the whole PC); QEMU does not mind */
    *(u64 *)(low + T_OFF(smp_t_efer)) = rdmsr(MSR_EFER) & ~EFER_LMA;
    *(u64 *)(low + T_OFF(smp_t_cr3)) = (u64)kernel_pml4();
    *(u64 *)(low + T_OFF(smp_t_entry)) = (u64)smp_ap_entry;
    __asm__ volatile("mov %%cr0, %0" : "=r"(smp_cr0));
    __asm__ volatile("mov %%cr4, %0" : "=r"(smp_cr4));
    smp_pat = rdmsr(0x277);

    if (!prefs_get_int("system.multicore", 1)) { klog("Cores: switched off (sudo cores on) -- only the boot core"); return; }
    if (node_find(ONE_CORE_FILE)) { klog("Cores: " ONE_CORE_FILE " on the stick -- only the boot core"); return; }
    fat_save_log();                                          /* if waking them goes wrong, the log is on the stick */
    if (!lapic_per_ms) { klog("Cores: no processor timer -- only the boot core"); return; }
    for (i = 1; i < smp_found && smp_online < MAX_CPUS; i++) {
        u64 stack = pages_alloc(KSTACK_SIZE / PAGE_SIZE), df = pages_alloc(4), t;
        int k = smp_online;                                  /* its number: 1, 2, 3 ... without gaps */
        u64 fl;
        if (!stack || !df) break;
        smp_df_stack[k] = df + 4 * PAGE_SIZE;
        *(u64 *)(low + T_OFF(smp_t_stack)) = stack + KSTACK_SIZE;
        cpus[k].id = k;
        cpus[k].apic = smp_ids[i];
        fl = irq_save();
        cpus[k].idle = cpus[k].thread = smp_idle_thread(k, stack);
        irq_restore(fl);
        if (!cpus[k].idle) { pages_free(stack, KSTACK_SIZE / PAGE_SIZE); pages_free(df, 4); break; }
        cpus[k].pid = 0;
        smp_booting = k;
        __asm__ volatile("mfence" ::: "memory");
        apic_send_ipi(smp_ids[i], ICR_INIT);                     /* INIT */
        delay_ms(10);
        apic_send_ipi(smp_ids[i], ICR_STARTUP | (u32)(low >> 12));  /* STARTUP at "low" */
        t = time_ms() + 2;
        while (!smp_alive[k] && time_ms() < t) __asm__ volatile("pause");
        if (!smp_alive[k]) apic_send_ipi(smp_ids[i], ICR_STARTUP | (u32)(low >> 12));   /* the rule says: twice */
        t = time_ms() + 200;
        while (!smp_alive[k] && time_ms() < t) __asm__ volatile("pause");
        klog("Cores: core %d (APIC %u) %s", k, smp_ids[i], smp_alive[k] ? "awake" : "not awake yet");
        if (!smp_alive[k]) {
            klog("Cores: core with APIC %u did not wake up", smp_ids[i]);
            /* its stacks stay reserved: a core that wakes up late must not stand on freed memory */
            cpus[k].idle->state = TS_DEAD;                   /* never chosen */
            continue;
        }
        smp_online++;
    }
    klog("Cores: %d of %d awake", smp_online, smp_found);
    if (smp_online < 2) return;
    /* From now on the kernel is shared: switch on the lock, then let them work */
    {
        u64 fl = irq_save();
        smp_lock_on = 1;
        bkl_take();
        smp_go = 1;
        irq_restore(fl);
    }
    klog("Cores: all %d cores take work", smp_online);
}
