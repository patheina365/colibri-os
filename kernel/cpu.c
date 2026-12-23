/* Colibri OS -- setting up the processor.
   - GDT: the segments (kernel and, later, programs)
   - TSS: where the processor finds a clean stack in an emergency
   - IDT: where the processor jumps on faults and interrupts
   - PIC and PIT: the classic interrupt controller and the timer */
#include "kernel.h"

/* --- GDT and TSS ------------------------------------------------------- */
typedef struct __attribute__((packed)) {
    u32 reserved0;
    u64 rsp[3];
    u64 reserved1;
    u64 ist[7];
    u64 reserved2;
    u16 reserved3, iomap;
} Tss;

static u64 gdt[7] __attribute__((aligned(16)));
static Tss tss __attribute__((aligned(16)));
static u8 double_fault_stack[16 * 1024] __attribute__((aligned(16)));   /* for double faults */

struct __attribute__((packed)) DescPtr { u16 limit; u64 base; };

void gdt_load(struct DescPtr *p);
__asm__(
    ".globl gdt_load\n"
    "gdt_load:\n"
    "    lgdt (%rcx)\n"
    "    mov $0x10, %ax\n"
    "    mov %ax, %ds\n"
    "    mov %ax, %es\n"
    "    mov %ax, %ss\n"
    "    xor %eax, %eax\n"
    "    mov %ax, %fs\n"
    "    mov %ax, %gs\n"
    "    pop %rax\n"                    /* return address ... */
    "    pushq $0x08\n"                 /* ... with the new code segment */
    "    push %rax\n"
    "    mov $0x28, %ax\n"
    "    ltr %ax\n"
    "    lretq\n");

static void gdt_init(void) {
    struct DescPtr p;
    u64 t = (u64)&tss;
    gdt[0] = 0;
    gdt[1] = 0x00AF9A000000FFFFull;     /* 0x08 kernel code, 64 bit */
    gdt[2] = 0x00CF92000000FFFFull;     /* 0x10 kernel data */
    gdt[3] = 0x00CFF2000000FFFFull;     /* 0x18 program data (ring 3) */
    gdt[4] = 0x00AFFA000000FFFFull;     /* 0x20 program code (ring 3) */
    gdt[5] = (sizeof(Tss) - 1) | ((t & 0xFFFFFF) << 16) | (0x89ull << 40) | (((t >> 24) & 0xFF) << 56);
    gdt[6] = t >> 32;                   /* 0x28 TSS (two entries long) */
    memset(&tss, 0, sizeof(tss));
    tss.ist[0] = (u64)double_fault_stack + sizeof(double_fault_stack);
    tss.iomap = sizeof(Tss);
    p.limit = sizeof(gdt) - 1;
    p.base = (u64)gdt;
    gdt_load(&p);
}

/* --- IDT and the 256 entry stubs --------------------------------------- */
/* Each stub is 16 bytes long: it pushes the error code (a 0 if the
   processor does not supply one) and the interrupt number onto the stack,
   then continues to the common part. That saves all registers and calls
   isr_dispatch() in C. */
__asm__(
    ".text\n"
    ".p2align 4\n"
    ".globl isr_stubs\n"
    "isr_stubs:\n"
    ".set n, 0\n"
    ".rept 256\n"
    "  .p2align 4\n"
    "  .set has_error, (n == 8) + (n == 10) + (n == 11) + (n == 12) + (n == 13) + (n == 14) + (n == 17) + (n == 21) + (n == 29) + (n == 30)\n"
    "  .if has_error == 0\n"
    "    pushq $0\n"
    "  .endif\n"
    "  pushq $n\n"
    "  jmp isr_common\n"
    "  .set n, n + 1\n"
    ".endr\n"
    "isr_common:\n"
    "    testb $3, 24(%rsp)\n"         /* from a program? then GS: the kernel's per-core data */
    "    jz 1f\n"
    "    swapgs\n"
    "1:  push %rax\n push %rbx\n push %rcx\n push %rdx\n push %rsi\n push %rdi\n push %rbp\n"
    "    push %r8\n push %r9\n push %r10\n push %r11\n push %r12\n push %r13\n push %r14\n push %r15\n"
    "    cld\n"
    "    mov %rsp, %rcx\n"
    "    sub $32, %rsp\n"
    "    call isr_dispatch\n"
    "    mov %rax, %rsp\n"             /* a different frame = a different program */
    "    mov %rsp, %rcx\n"
    "    sub $32, %rsp\n"
    "    call cpu_leave\n"             /* several cores: give back the kernel lock */
    "    add $32, %rsp\n"
    "    pop %r15\n pop %r14\n pop %r13\n pop %r12\n pop %r11\n pop %r10\n pop %r9\n pop %r8\n"
    "    pop %rbp\n pop %rdi\n pop %rsi\n pop %rdx\n pop %rcx\n pop %rbx\n pop %rax\n"
    "    add $16, %rsp\n"
    "    testb $3, 8(%rsp)\n"          /* back into a program: its GS again */
    "    jz 2f\n"
    "    swapgs\n"
    "2:  iretq\n");

extern char isr_stubs[];
static u64 idt[512] __attribute__((aligned(16)));
static IrqHandler irq_table[16];

static void idt_set_entry(int nr, u64 target, int ist, int ring) {
    idt[nr * 2] = (target & 0xFFFF) | (0x08ull << 16) | ((u64)ist << 32) |
                  ((u64)(0x8E | (ring << 5)) << 40) | (((target >> 16) & 0xFFFF) << 48);
    idt[nr * 2 + 1] = target >> 32;
}

void interrupts_init(void) {
    struct DescPtr p;
    int i;
    for (i = 0; i < 256; i++) idt_set_entry(i, (u64)isr_stubs + i * 16, i == 8 ? 1 : 0, 0);
    p.limit = sizeof(idt) - 1;
    p.base = (u64)idt;
    __asm__ volatile("lidt %0" ::"m"(p));

    /* PIC: move the 16 legacy hardware interrupts to 32..47 */
    outb(0x20, 0x11); io_wait(); outb(0xA0, 0x11); io_wait();
    outb(0x21, 32);   io_wait(); outb(0xA1, 40);   io_wait();
    outb(0x21, 4);    io_wait(); outb(0xA1, 2);    io_wait();
    outb(0x21, 1);    io_wait(); outb(0xA1, 1);    io_wait();
    outb(0x21, 0xFB); outb(0xA1, 0xFF);             /* mask everything except the cascade (2) */
}

void irq_set(int irq, IrqHandler h) { irq_table[irq] = h; }

void irq_unmask(int irq) {
    if (irq < 8) outb(0x21, inb(0x21) & ~(1 << irq));
    else outb(0xA1, inb(0xA1) & ~(1 << (irq - 8)));
}

void tss_set_rsp0(u64 rsp) { tss.rsp[0] = rsp; }
u64 *tss_rsp0_ptr(void) { return &tss.rsp[0]; }
void smp_ipi_fast(int vector);

static int scheduler_on;
void scheduler_start(void) { scheduler_on = 1; }

#define LAPIC_VECTOR 48
static void timer_tick(void);
static void lapic_eoi(void);

Frame *isr_dispatch(Frame *f) {
    if (f->vector == SMP_IPI_FLUSH || f->vector == SMP_IPI_STOP) {     /* another core asks: answer without the lock */
        smp_ipi_fast((int)f->vector);
        lapic_eoi();
        return f;
    }
    if (smp_lock_on && f->vector == LAPIC_VECTOR && bkl_hang_check()) { lapic_eoi(); return f; }   /* (a hang: smp.c, guard.c) */
    if (smp_lock_on) {
        /* The other cores' clock (and "wake up"): when a program runs here and another core holds the kernel lock,
           the program simply goes on -- waiting for the lock would stop it until the holder lets go, and the holder
           may be waiting for exactly this program (the screen's core for the glass helper: gfx.c). It takes its
           turn at the next tick instead. (cpu_leave gives back only a lock this core holds.) */
        if (this_cpu()->id && (f->cs & 3) && (f->vector == LAPIC_VECTOR || f->vector == SMP_IPI_WAKE) && bkl_busy()) {
            lapic_eoi();
            return f;
        }
        bkl_take();
        if (f->vector == SMP_IPI_WAKE) { lapic_eoi(); return schedule(f); }
        if (this_cpu()->id) {                   /* the other cores: only take turns, the boot core keeps the clock and devices */
            if (f->vector == LAPIC_VECTOR) { lapic_eoi(); return schedule(f); }
            if (f->vector == 0xFF) return f;
        }
    }
    if (f->vector < 32) {
        if (f->vector == 13 && guard_msr_fault(f)) return f;     /* a processor register that is not there */
        if (f->vector == 18 || f->vector == 2) {               /* hardware error: always the crash screen */
            guard_hw_fault(f);
            if (panic_frame(f)) return schedule(f);
            return f;
        }
        module_catch(f);                        /* a driver module crashed: only that driver stops */
        if (scheduler_on) {
            int r = user_fault(f);
            if (r == 2) return f;               /* repaired: on where it was */
            if (r) return schedule(f);
        }
        if (panic_frame(f)) return schedule(f);        /* repaired in the emergency console */
    } else if (f->vector == 0x80) {
        return schedule(f);                     /* voluntary yield */
    } else if (f->vector == LAPIC_VECTOR) {     /* the processor's own timer */
        timer_tick();
        lapic_eoi();
        if (guard_tick(f)) return schedule(f);  /* the watchdog: has the kernel loop frozen? */
        if (scheduler_on) {
            if (usb_poll()) kernel_wake();
            if (ticks % 10 == 0 || schedule_needed()) return schedule(f);
        }
    } else if (f->vector == 0xFF) {
        return f;                                /* spurious: nothing to acknowledge */
    } else if (f->vector >= MSI_FIRST_VECTOR && f->vector < MSI_FIRST_VECTOR + MSI_VECTORS) {   /* a device rang (pci.c) */
        msi_rang((int)f->vector);
        lapic_eoi();
        if (scheduler_on) kernel_wake();
    } else if (f->vector < 48) {
        int irq = f->vector - 32;
        /* "Spurious" interrupt 7 or 15: no acknowledge */
        if (irq == 7 || irq == 15) {
            outb(irq == 7 ? 0x20 : 0xA0, 0x0B);
            if (!(inb(irq == 7 ? 0x20 : 0xA0) & 0x80)) {
                if (irq == 15) outb(0x20, 0x20);
                return f;
            }
        }
        if (irq_table[irq]) irq_table[irq]();
        if (irq >= 8) outb(0xA0, 0x20);
        outb(0x20, 0x20);
        if (irq == 0 && guard_tick(f)) return schedule(f);
        if (scheduler_on) {
            if (irq == 1 || irq == 12) kernel_wake();   /* input: the kernel should hand it out right away */
            if (irq == 0 && usb_poll()) kernel_wake();  /* USB keyboard, mouse, plugged in */
            if ((irq == 0 && ticks % 10 == 0) || schedule_needed()) return schedule(f);
        }
    }
    return f;
}

/* --- Timer (PIT) ------------------------------------------------------- */
volatile u64 ticks;
static int tick_ms = 1;

/* The clock: counting timer interrupts alone loses time whenever the kernel
   works with interrupts off for long (e.g. drawing a big Retina screen) --
   then animations crawl. So the processor's own counter (TSC), which always
   runs, gives the time; the interrupt only brings "ticks" up to date. */
static u64 tsc_start, tsc_per_ms;

static inline u64 rdtsc(void) {
    u32 lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}

/* Random numbers for everything in the kernel (password salts, program stacks,
   Wi-Fi keys, the GPU): the processor's own generator (RDRAND) when it has
   one, always mixed with the time counter */
static u64 rnd_state = 0x9E3779B97F4A7C15ull;
static int rnd_hw = -1;                         /* -1 = not asked yet */
u64 random_u64(void) {
    u64 x = 0;
    int ok = 0;
    if (rnd_hw < 0) { u32 a, b, c, d; cpuid(1, &a, &b, &c, &d); rnd_hw = (c >> 30) & 1; }
    if (rnd_hw)
        for (int k = 0; k < 10 && !ok; k++) __asm__ volatile("rdrand %0; setc %b1" : "=r"(x), "=q"(ok) :: "cc");
    rnd_state ^= x ^ rdtsc() ^ ticks;
    rnd_state ^= rnd_state << 13; rnd_state ^= rnd_state >> 7; rnd_state ^= rnd_state << 17;   /* xorshift */
    return ok ? x ^ (rnd_state >> 1) : rnd_state * 0x2545F4914F6CDD1Dull;
}
void random_bytes(void *out, u64 n) {
    u8 *b = out;
    while (n) {
        u64 v = random_u64();
        for (int i = 0; i < 8 && n; i++, n--) *b++ = (u8)(v >> (8 * i));
    }
}

/* Measure the TSC against 50 ms of PIT channel 2 (works without interrupts) */
static void tsc_calibrate(void) {
    u32 count = 1193182 / 20;
    u64 a, b;
    u8 t = inb(0x61);
    int guard = 0;
    outb(0x61, (t & ~2) | 1);               /* gate on, speaker off */
    outb(0x43, 0xB0);                       /* channel 2, mode 0 */
    outb(0x42, count & 0xFF);
    outb(0x42, count >> 8);
    t = inb(0x61);
    outb(0x61, t & ~1);                     /* restart the count */
    outb(0x61, t | 1);
    a = rdtsc();
    while (!(inb(0x61) & 0x20) && ++guard < 50000000) {}
    b = rdtsc();
    if (guard >= 50000000 || b <= a) return;   /* no usable PIT: keep counting interrupts */
    tsc_per_ms = (b - a) / 50;
    tsc_start = rdtsc();
}

static u64 tick_irqs;
static void timer_tick(void) {
    static int told;
    tick_irqs++;
    if (!told && time_ms() > 10000) {             /* does the timer really tick 1000 times a second? */
        told = 1;
        klog("Timer: %lu interrupts in %lu ms", tick_irqs, time_ms());
    }
    if (tsc_per_ms) {
        u64 now = (rdtsc() - tsc_start) / tsc_per_ms;
        if (now > ticks) ticks = now;
    } else ticks += tick_ms;
}

/* --- Local APIC timer -------------------------------------------------
   The old PIT timer reaches the processor through the old interrupt chip
   (8259 PIC). On many new PCs that path is simply not connected any more --
   one test PC got 1 timer interrupt in 26 seconds, so keys waited for ages.
   Every x86-64 processor has its own timer inside (the local APIC): use
   that, the PIT only when there is no APIC. */
static volatile u32 *lapic;
static int lapic_x2;                              /* x2APIC mode: registers are MSRs */
static void lapic_w(u32 reg, u32 v) {
    if (lapic_x2) wrmsr(MSR_X2APIC + (reg >> 4), v);
    else lapic[reg / 4] = v;
}
static u32 lapic_r(u32 reg) { return lapic_x2 ? (u32)rdmsr(MSR_X2APIC + (reg >> 4)) : lapic[reg / 4]; }

/* A message to another core (dest = its APIC id; ignored with ICR_ALL_BUT_ME) */
static void apic_send_ipi(u32 dest, u32 low) {
    if (lapic_x2) { wrmsr(MSR_X2APIC + (LAPIC_ICR_LOW >> 4), ((u64)dest << 32) | low); return; }
    lapic_w(LAPIC_ICR_HIGH, dest << 24);
    lapic_w(LAPIC_ICR_LOW, low);
    for (int i = 0; i < 100000 && (lapic_r(LAPIC_ICR_LOW) & ICR_PENDING); i++) __asm__ volatile("pause");
}
static void lapic_eoi(void) { if (lapic || lapic_x2) lapic_w(0xB0, 0); }
int lapic_on(void) { return lapic || lapic_x2; }
u32 lapic_id(void) {
    if (lapic_x2) return (u32)rdmsr(MSR_X2APIC + (LAPIC_ID >> 4));
    return lapic ? lapic_r(LAPIC_ID) >> 24 : 0;
}
int lapic_irr(int vector) {
    if (!lapic_on()) return 0;
    return (lapic_r(LAPIC_IRR + (u32)(vector / 32) * 0x10) >> (vector % 32)) & 1;
}

/* At the very start: the other cores into "wait for start" (INIT), before the
   firmware's memory is given free. The firmware leaves them in a loop of its own,
   and Colibri soon reuses that memory: a core still running there would run
   whatever lands in it. Asleep, they wait for smp_start. */
void cpu_park_other_cores(void) {
    u32 a, b, c, d;
    u64 base;
    cpuid(1, &a, &b, &c, &d);
    if (!(d & (1 << 9))) return;                      /* no APIC: no other cores either */
    base = rdmsr(MSR_APIC_BASE);
    if (!(base & APIC_BASE_ON)) return;
    lapic_x2 = (base & APIC_BASE_X2) != 0;
    if (!lapic_x2) {
        map_range(base & 0xFFFFFF000ull, 0x1000, 2);
        lapic = (volatile u32 *)(base & 0xFFFFFF000ull);
    }
    apic_send_ipi(0, ICR_ALL_BUT_ME | ICR_INIT);
    lapic = 0;                                        /* set up for real by the timer (lapic_timer_start) */
    lapic_x2 = 0;
}

u32 lapic_per_ms;                                 /* the other cores use the same clock */
static int lapic_timer_start(int hz) {
    u32 a, b, c, d, per_ms;
    u64 base;
    cpuid(1, &a, &b, &c, &d);
    if (!(d & (1 << 9)) || !tsc_per_ms) return 0;  /* no APIC, or nothing to measure it against */
    base = rdmsr(MSR_APIC_BASE);
    if (!(base & APIC_BASE_ON)) { base |= APIC_BASE_ON; wrmsr(MSR_APIC_BASE, base); }   /* switched off: on */
    lapic_x2 = (base & APIC_BASE_X2) != 0;
    if (!lapic_x2) {
        u64 addr = base & 0xFFFFFF000ull;
        map_range(addr, 0x1000, 2);
        lapic = (volatile u32 *)addr;
    }
    lapic_w(0xF0, 0x100 | 0xFF);                  /* on, spurious vector 255 */
    lapic_w(0x80, 0);                             /* take every interrupt */
    lapic_w(0x3E0, 0x3);                          /* count at clock / 16 */
    lapic_w(0x320, 1u << 16);                     /* masked while we measure */
    lapic_w(0x380, 0xFFFFFFFF);
    delay_ms(20);
    per_ms = (0xFFFFFFFF - lapic_r(0x390)) / 20;
    if (per_ms < 100) { lapic = 0; lapic_x2 = 0; return 0; }
    lapic_w(0x320, LAPIC_VECTOR | (1u << 17));    /* periodic */
    lapic_w(0x380, per_ms * 1000 / (u32)hz);
    lapic_per_ms = per_ms;
    klog("Clock: processor timer (%s), %u counts per ms", lapic_x2 ? "x2APIC" : "APIC", per_ms);
    return 1;
}

void timer_init(int hz) {
    u32 divisor = 1193182 / hz;
    tick_ms = 1000 / hz;
    tsc_calibrate();
    if (tsc_per_ms) klog("Clock: processor counter, %d MHz", (int)(tsc_per_ms / 1000));
    else klog("Clock: timer interrupts only");
    if (lapic_timer_start(hz)) return;            /* the old PIT stays quiet */
    outb(0x43, 0x36);
    outb(0x40, divisor & 0xFF);
    outb(0x40, divisor >> 8);
    irq_set(0, timer_tick);
    irq_unmask(0);
}

/* Bring "ticks" up to date from the processor counter (any time, any place) */
void ticks_update(void) {
    if (tsc_per_ms) {
        u64 now = (rdtsc() - tsc_start) / tsc_per_ms;
        if (now > ticks) ticks = now;
    }
}

/* Nanoseconds since start, from the processor counter: no lock, any core (the programs' clocks: process.c) */
u64 time_ns(void) {
    u64 d;
    if (!tsc_per_ms) return ticks * 1000000;
    d = rdtsc() - tsc_start;
    return d / tsc_per_ms * 1000000 + d % tsc_per_ms * 1000000 / tsc_per_ms;
}

/* Milliseconds since start -- also works with interrupts off */
u64 time_ms(void) {
    if (tsc_per_ms) return (rdtsc() - tsc_start) / tsc_per_ms;
    return ticks;
}

/* Wait without interrupts (drivers during setup) */
void delay_ms(u64 ms) {
    u64 end = time_ms() + ms;
    while (time_ms() < end) __asm__ volatile("pause");
}
void delay_us(u64 us) {                         /* busy wait (the processor's clock; before it is measured: ~1 us a step) */
    if (!tsc_per_ms) { for (u64 i = 0; i < us * 64; i++) __asm__ volatile("pause"); return; }
    u64 end = rdtsc() + us * tsc_per_ms / 1000;
    while (rdtsc() < end) __asm__ volatile("pause");
}

void sleep_ms(u64 ms) {
    u64 end = ticks + ms;
    while (ticks < end) { sti(); __asm__ volatile("hlt"); }   /* sti: also gives back the kernel lock */
}

/* --- Processor --------------------------------------------------------- */
char cpu_name[49];

static void cpu_read_name(void) {
    u32 a, b, c, d, i, *w = (u32 *)cpu_name;
    char *s = cpu_name, *q;
    cpuid(0x80000000, &a, &b, &c, &d);
    if (a < 0x80000004) {
        memcpy(cpu_name, "Unknown x86-64 processor", 25);
        return;
    }
    for (i = 0; i < 3; i++) {
        cpuid(0x80000002 + i, &a, &b, &c, &d);
        w[i * 4] = a; w[i * 4 + 1] = b; w[i * 4 + 2] = c; w[i * 4 + 3] = d;
    }
    cpu_name[48] = 0;
    /* Remove leading and double spaces */
    q = cpu_name;
    while (*q == ' ') q++;
    while (*q) {
        if (*q == ' ' && (q[1] == ' ' || q[1] == 0)) { q++; continue; }
        *s++ = *q++;
    }
    *s = 0;
}

void cpu_init(void) {
    u64 cr0;
    u32 a, b, c, d;
    gdt_init();
    cpu_read_name();
    /* Write protection applies to the kernel too */
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile("mov %0, %%cr0" ::"r"(cr0 | (1 << 16)));
    /* Turn on NX (no-execute for data) if the processor supports it */
    cpuid(0x80000001, &a, &b, &c, &d);
    if (d & (1 << 20)) wrmsr(MSR_EFER, rdmsr(MSR_EFER) | (1 << 11));
}
