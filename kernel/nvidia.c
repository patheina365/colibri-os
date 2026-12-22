/* Graphics cards: list them, and the Nvidia driver module.

   "gpu" in the terminal lists the graphics cards on the PCI bus and, for
   Nvidia cards, reads the card's two ID registers (only reading).

   "sudo gpu nvidia" loads drivers/nvidia (Nvidia's open driver core + our
   translation layer, see drivers/nvidia/bridge.h) from the stick and lets
   Nvidia's core recognise the card. The module is an ELF file built like a
   Linux program: it is copied into memory, its addresses are corrected
   ("relocations"), and it runs on a stack of its own (Nvidia's core needs
   more than a thread's 32 KB).

   The driver has a worker of its own (a kernel thread on the last core): it
   works with interrupts on and without the kernel lock, so mouse, windows and
   programs go on beside it. What it needs from Colibri (the bridge below)
   takes the lock for that moment only. The kernel loop watches over it
   (gpu_service): when it says nothing for too long, its report gets the place
   where it stands, and after a minute it is stopped. */
#include "kernel.h"
#include "../drivers/nvidia/bridge.h"

/* --- Graphics cards on the PCI bus ----------------------------------------- */
#define MAX_GPUS 4
static NvPciGpu gpus[MAX_GPUS];
static int gpu_n;

static const char *vendor_name(u32 v) { return *hw_vendor(v) ? hw_vendor(v) : "unknown"; }   /* (hardware.c) */

/* Memory windows (BARs). With size = 1 also their sizes: that needs the
   usual trick of writing all ones and reading back, with the card's memory
   switched off for a moment (interrupts are off, nobody draws then). */
static void gpu_bars(NvPciGpu *g, int size) {
    u32 cmd = pci_read(g->bus, g->dev, g->fn, PCI_COMMAND);
    int i;
    if (size) pci_write(g->bus, g->dev, g->fn, PCI_COMMAND, cmd & ~(PCI_CMD_MEMORY | PCI_CMD_IO));
    for (i = 0; i < 6; i++) {
        int off = PCI_BAR0 + 4 * i;
        u32 lo = pci_read(g->bus, g->dev, g->fn, off), hi = 0, slo, shi = 0;
        int is64 = (lo & 7) == 4;
        g->bar[i] = 0;
        g->bar_size[i] = 0;
        if (lo & 1) continue;                               /* I/O ports: not needed */
        if (is64 && i < 5) hi = pci_read(g->bus, g->dev, g->fn, off + 4);
        g->bar[i] = ((u64)hi << 32) | (lo & ~0xFu);
        if (size) {
            pci_write(g->bus, g->dev, g->fn, off, 0xFFFFFFFFu);
            slo = pci_read(g->bus, g->dev, g->fn, off) & ~0xFu;
            pci_write(g->bus, g->dev, g->fn, off, lo);
            if (is64 && i < 5) {
                pci_write(g->bus, g->dev, g->fn, off + 4, 0xFFFFFFFFu);
                shi = pci_read(g->bus, g->dev, g->fn, off + 4);
                pci_write(g->bus, g->dev, g->fn, off + 4, hi);
            } else shi = 0xFFFFFFFFu;
            g->bar_size[i] = ~(((u64)shi << 32) | slo) + 1;
        }
        if (is64) i++;                                      /* the upper half takes the next slot */
    }
    if (size) pci_write(g->bus, g->dev, g->fn, PCI_COMMAND, cmd);
}

static int gpu_add(int bus, int dev, int fn, u32 id, void *arg) {
    NvPciGpu *g;
    (void)arg;
    if (pci_read(bus, dev, fn, PCI_CLASS) >> 24 != 0x03) return 0;   /* not a display controller */
    if (gpu_n >= MAX_GPUS) return 1;
    g = &gpus[gpu_n++];
    memset(g, 0, sizeof(*g));
    g->bus = bus; g->dev = dev; g->fn = fn;
    g->vendor = id & 0xFFFF;
    g->device = id >> 16;
    g->subsystem = pci_read(bus, dev, fn, PCI_SUBSYSTEM);
    g->irq = pci_read(bus, dev, fn, PCI_INTERRUPT_LINE) & 0xFF;
    gpu_bars(g, 0);
    return 0;
}
static void gpus_find(void) {
    gpu_n = 0;
    pci_scan(gpu_add, 0);
}

/* Which card shows the picture right now? The one whose memory window
   contains the firmware's framebuffer. */
static int gpu_shows_screen(const NvPciGpu *g) {
    int i;
    for (i = 0; i < 6; i++)
        if (g->bar[i] && boot_info.fb_addr >= g->bar[i] && boot_info.fb_addr < g->bar[i] + (g->bar_size[i] ? g->bar_size[i] : 0x10000000ull))
            return 1;
    return 0;
}

static int gpus_list(char *out, int max) {
    int i, n = 0, b;
    gpus_find();
    if (!gpu_n) return text_add(out, max, 0, "No graphics card found on the PCI bus.\n");
    for (i = 0; i < gpu_n; i++) {
        NvPciGpu *g = &gpus[i];
        n = text_add(out, max, n, "%02x:%02x.%x  %s graphics, ID %04x:%04x%s\n", g->bus, g->dev, g->fn,
                     vendor_name(g->vendor), g->vendor, g->device, gpu_shows_screen(g) ? "  (shows the picture)" : "");
        for (b = 0; b < 6; b++)
            if (g->bar[b]) n = text_add(out, max, n, "    memory window %d at %lx\n", b, g->bar[b]);
        if (g->vendor == PCI_VENDOR_NVIDIA && g->bar[0]) {
            volatile u32 *r = (volatile u32 *)g->bar[0];
            u32 boot42;
            map_range(g->bar[0], 0x200000, 2);              /* device registers: never cached */
            boot42 = r[0xA00 / 4];
            n = text_add(out, max, n, "    Nvidia chip: architecture %x, implementation %x (boot0 %08x, boot42 %08x)\n",
                         (boot42 >> 24) & 0x3F, (boot42 >> 20) & 0xF, r[0], boot42);
        }
    }
    return n;
}

/* --- The driver's report ------------------------------------------------------
   Every line the driver says goes into the system log and into this text: the
   terminal shows it while it grows, and gpu_service keeps it on the stick. */
static char nv_text[16384];
static volatile int nv_len;                 /* only grows until the next job */
static volatile int nv_state;               /* C_GPU_IDLE, _WORKING, _OFF */

static void nv_line(const char *line) {
    u64 f = irq_save();
    klog("%s", line);
    nv_len = text_add(nv_text, sizeof(nv_text), nv_len, "%s\n", line);
    irq_restore(f);
}
static void nv_say(const char *f, ...) {
    char line[256];
    va_list va;
    va_start(va, f);
    vformat(line, sizeof(line), f, va);
    va_end(va);
    nv_line(line);
}

/* --- What Colibri offers the module (bridge.h) ------------------------------
   The worker calls these with interrupts on and without the kernel lock: each
   takes the lock (irq_save) for as long as it needs the kernel. */
static SYSV void nvc_log(const char *line) { nv_line(line); module_alive(); }
static SYSV void nvc_delay_us(nvb_u64 us) {
    u64 end = module_time_ns() + us * 1000;
    if (us >= 20000) worker_sleep(us / 1000 - 10);          /* long: leave the core to others (its timer ticks every 10 ms) */
    while (module_time_ns() < end) __asm__ volatile("pause");
}
static SYSV nvb_u64 nvc_ram_bytes(void) { return memory_total(); }
/* Memory the card reads past the cache: the module owns these 2 MB blocks completely.
   Write the cached contents out first, then change the mode -- on every core. */
static SYSV void nvc_map_ram(nvb_u64 phys, nvb_u64 size, nvb_u32 mode) {
    u64 f;
    if ((phys | size) & 0x1FFFFF) { klog("Nvidia: map_ram %llx+%llx is not whole 2 MB blocks", phys, size); return; }
    for (u64 a = phys; a < phys + size; a += 64) __asm__ volatile("clflush (%0)" :: "r"(a) : "memory");
    __asm__ volatile("mfence" ::: "memory");
    f = irq_save();
    map_range(phys, size, (int)mode);
    smp_tlb_flush(0, 0, 0);
    irq_restore(f);
}

static struct Thread *nv_worker;
static SYSV nvb_u32 nvc_msi_on(nvb_u32 bus, nvb_u32 dev, nvb_u32 fn) {      /* (rings on the worker's core) */
    u64 f = irq_save();
    nvb_u32 v = (nvb_u32)msi_enable((int)bus, (int)dev, (int)fn);
    if (v) msi_wakes((int)v, nv_worker);                    /* the card rang: the worker looks (service) */
    irq_restore(f);
    return v;
}
static SYSV nvb_u32 nvc_msi_check(nvb_u32 vector) { return (nvb_u32)msi_check((int)vector); }
/* The date in ns since 1970: the card's security timer is set from it, and
   Nvidia's core checks that it lies after the card's own count */
static SYSV nvb_u64 nvc_wall_ns(void) {
    static u64 base;                                /* the date at module_time_ns() == 0 */
    if (!base) {
        Time t;
        u64 f = irq_save();
        rtc_read(&t);
        base = (u64)time_seconds(&t) * 1000000000ull - module_time_ns();
        irq_restore(f);
    }
    return base + module_time_ns();
}
static SYSV void nvc_close_screen(nvb_u32 on) {
    u64 f = irq_save();
    gfx_close((int)on);
    irq_restore(f);
}
static SYSV nvb_u32 nvc_program_copy(void *kernel, nvb_u64 program, nvb_u64 n, nvb_u32 to_program);   /* (nvidia_files.c) */
static SYSV void *nvc_program_file(nvb_u32 fd);
static const NvColibri nv_colibri = {
    NVMOD_VERSION, nvc_log, bridge_pages_alloc, bridge_pages_free, bridge_pci_read, bridge_pci_write,
    bridge_map, bridge_time_ns, nvc_delay_us, bridge_file, nvc_ram_bytes, nvc_map_ram, bridge_random, nvc_wall_ns,
    nvc_msi_on, nvc_msi_check, nvc_close_screen, nvc_program_copy, nvc_program_file,
};

/* --- The worker --------------------------------------------------------------- */
static const NvModule *nv_mod;
static struct Thread *nv_worker;
static volatile int nv_job;                 /* C_GPU_NVIDIA ..: what to do, 0 = nothing */
static u8 *nv_stack;
#define NV_STACK_PAGES 64                   /* 256 KB */
static ModuleRun nv_run;
static NvPciGpu nv_gpu;                     /* the card the driver works with */
static int nv_has_gpu, nv_ret;

/* Into the module on its own stack; a crash there comes back here (module.c). 0 = it did its job */
static void nv_call_probe(void) { nv_ret = nv_mod->probe(nv_has_gpu ? &nv_gpu : 0); }
static void nv_call_start(void) { nv_ret = nv_mod->start(); }
static void nv_call_screens(void) { nv_ret = nv_mod->screens(); }
static u64 nv_show_addr;
static u32 nv_show_pitch, nv_show_hz;
static void nv_call_show(void) { nv_ret = nv_mod->show((u32)gfx_phys_w(), (u32)gfx_phys_h(), &nv_show_addr, &nv_show_pitch, &nv_show_hz); }
static void nv_call_hide(void) { nv_ret = nv_mod->hide(); }
static volatile int nv_give_back;           /* the emergency console wants the firmware's picture back */
static void nv_screen_give_back(void) { nv_give_back = 1; if (nv_worker) worker_wake(nv_worker); }
static void nv_call_hang(void) { nv_ret = nv_mod->test(0); }
static void nv_call_crash(void) { nv_ret = nv_mod->test(1); }
static int nv_call(void (*fn)(void)) {
    int r = module_run(&nv_run, fn, nv_stack, NV_STACK_PAGES);
    if (r == 0) return nv_ret;
    nvc_close_screen(0);
    nv_say("The driver crashed: %s. Colibri keeps running; restart the PC to try again.", nv_run.fault);
    nv_state = C_GPU_OFF;
    return -1;
}

static const char *nv_load(void) {
    void *entry;
    const char *err;
    nv_line("Reading the driver ...");
    err = module_load("/drivers/nvidia/nvidia.mod", "Nvidia", &entry);
    if (err) return err;
    if (!nv_stack) nv_stack = (u8 *)pages_alloc(NV_STACK_PAGES);
    if (!nv_stack) return "not enough memory for the driver's stack";
    nv_mod = ((NvModEntry)entry)(&nv_colibri);
    return nv_mod ? 0 : "the driver module does not fit this Colibri (version)";
}

/* The first Nvidia card, with everything the driver wants to know about it */
static void nv_find_card(void) {
    u64 f = irq_save();
    gpus_find();
    nv_has_gpu = 0;
    for (int i = 0; i < gpu_n && !nv_has_gpu; i++) {
        if (gpus[i].vendor != PCI_VENDOR_NVIDIA) continue;
        gpu_bars(&gpus[i], 1);                              /* now with sizes */
        nv_gpu = gpus[i];
        nv_gpu.fb_phys = boot_info.fb_addr;
        nv_gpu.fb_size = boot_info.fb_size;
        nv_gpu.fb_w = boot_info.width;
        nv_gpu.fb_h = boot_info.height;
        nv_gpu.fb_pitch = boot_info.pitch * 4;
        nv_has_gpu = 1;
    }
    irq_restore(f);
}

/* The stages build on each other: 1 recognise the card, 2 start its control
   processor, 3a list the screens on it (only reads), 3b show the picture through it */
static void nvf_devices(void);
static int nvf_pending(void);
static void nvf_work(void);
static int nvf_serving(void);
static void nv_call_service(void) { nv_mod->service(); nv_ret = 0; }

static void nv_do(int job) {
    const char *err;
    if (!nv_mod && (err = nv_load()) != 0) { nv_say("Nvidia driver: %s.", err); return; }
    if (job == C_GPU_NVIDIA_HANG || job == C_GPU_NVIDIA_CRASH) { nv_call(job == C_GPU_NVIDIA_HANG ? nv_call_hang : nv_call_crash); return; }
    if (!nv_has_gpu) nv_find_card();
    if (nv_call(nv_call_probe) != 0) return;
    if (!nv_has_gpu) nv_line("(No Nvidia card in this PC: only Nvidia's core was started, as a test.)");
    if (job == C_GPU_NVIDIA) return;
    if (nv_has_gpu) {
        /* The card reads its start code from main memory itself (DMA), and the
           firmware may have switched that off when it handed over the PC.
           Linux switches it on here too (pci_set_master). */
        u64 f = irq_save();
        u32 before = pci_allow_dma(nv_gpu.bus, nv_gpu.dev, nv_gpu.fn);
        u32 after = pci_read(nv_gpu.bus, nv_gpu.dev, nv_gpu.fn, PCI_COMMAND) & 0xFFFF;
        irq_restore(f);
        nv_say("PCI command %04x -> %04x (memory + may read main memory)", before, after);
        if (nv_call(nv_call_start) != 0) return;
        vault_release();                                    /* the card's memory is the driver's now */
        nvf_devices();                                      /* programs may talk to it now (nvidia_files.c) */
    }
    if (job == C_GPU_NVIDIA_SCREENS) nv_call(nv_call_screens);      /* (without a card: only starts NVKMS, as a test) */
    if (job == C_GPU_NVIDIA_SHOW && nv_has_gpu) {
        u64 f;
        nvc_close_screen(1);                                /* nobody writes the old picture while the engine changes over */
        if (nv_call(nv_call_show) == 0 && nv_show_addr) {
            f = irq_save();
            gfx_screen_lend(nv_show_addr, (int)(nv_show_pitch / 4), 1, nv_screen_give_back);   /* 1: X8R8G8B8 is our own order (0 swapped red and blue) */
            irq_restore(f);
            toast(tr("The picture now comes from the graphics card's own driver."));
        }
        nvc_close_screen(0);
    }
}

/* While programs have the card's files open, the worker looks at the card when it rings and at least this often
   (a program waiting for the card to say "done" sleeps in poll: nothing else would ask the card) */
#define NV_SERVE_MS 2

static void nv_work(void) {
    for (;;) {
        u64 f = irq_save();
        while (!nv_job && !nv_give_back && !nvf_pending()) {
            if (nvf_serving()) { worker_sleep(NV_SERVE_MS); break; }   /* programs use the card: its interrupts too */
            worker_sleep(0);
        }
        irq_restore(f);
        if (nvf_serving()) nv_call(nv_call_service);
        if (nvf_pending()) { nvf_work(); if (!nv_job && !nv_give_back) continue; }   /* a program's request first */
        if (!nv_job && !nv_give_back) continue;             /* (only woken to look at the card) */
        if (nv_give_back) {                                 /* the screen back to the firmware's picture */
            nv_give_back = 0;
            if (nv_mod && nv_state != C_GPU_OFF) nv_call(nv_call_hide);
            gfx_screen_returned();
            continue;
        }
        nv_do(nv_job);
        nv_job = 0;
        if (nv_state == C_GPU_WORKING) nv_state = C_GPU_IDLE;
    }
}

/* --- The watchdog (from the kernel loop) --------------------------------------- */
#define NV_QUIET_LOOK 15000                 /* ms without a word: look where it stands, then every 10 s */
#define NV_QUIET_STOP 60000                 /* ... and stop it */
#define NV_JOB_MAX    300000                /* longest a job may take at all */
static u64 nv_started;
static int nv_saved;                        /* so much of the report is on the stick */

int gpu_driver_works(void) { return nv_state == C_GPU_WORKING; }

static void nv_look(Frame *f) {             /* in the worker's own timer tick (worker_look) */
    nv_say("The driver has been quiet for %lu s. It stands here:", module_quiet(&nv_run) / 1000);
    module_trace(f, nv_stack, NV_STACK_PAGES, nv_line);
}

void gpu_service(void) {
    static u64 next_look, next_save;
    u64 now = time_ms(), quiet = module_quiet(&nv_run);    /* (the shared watchdog, module.c) */
    if (nv_state == C_GPU_WORKING && quiet) {
        if (quiet < NV_QUIET_LOOK) next_look = 0;
        else if (now >= next_look) { next_look = now + 10000; worker_look(nv_worker, nv_look); }
        if (module_hangs(&nv_run, nv_worker, now - nv_started >= NV_JOB_MAX ? 0 : NV_QUIET_STOP)) {
            nv_state = C_GPU_OFF;
            gfx_close(0);
            nv_say("The driver hangs: stopped after %lu s. Colibri keeps running; restart the PC to try again.", (now - nv_started) / 1000);
            toast(tr("The graphics card's driver got stuck and was stopped. Everything else keeps running."));
        }
    }
    /* the report onto the stick while it grows: even if the whole PC stopped, the last lines are there */
    if (nv_len == nv_saved || (nv_state == C_GPU_WORKING && now < next_save)) return;
    if (!nv_len) return;                    /* nothing said yet: keep the old report */
    next_save = now + 2000;
    nv_saved = nv_len;
    node_put(NV_REPORT_FILE, nv_text, (u64)nv_saved);
}

/* SYS_GPU (what: C_GPU_... in sdk/abi.h) */
int gpu_syscall(int what, char *user_out, int max, int sudo) {
    static char list[2048];
    const char *text = list;
    int n;
    if (max <= 0) return -C_EINVAL;
    switch (what) {
    case C_GPU_LIST: n = gpus_list(list, sizeof(list)); break;
    case C_GPU_REPORT: text = nv_text; n = nv_len; break;
    case C_GPU_STATE: return nv_state;
    case C_GPU_GLASS:
        if (!sudo) return -C_EPERM;
        if (max < (int)sizeof(CGpuGlass)) return -C_EINVAL;
        return gfx_glass_attach((CGpuGlass *)user_out, current_pid);
    case C_GPU_NVIDIA: case C_GPU_NVIDIA_START: case C_GPU_NVIDIA_SCREENS: case C_GPU_NVIDIA_HANG: case C_GPU_NVIDIA_CRASH:
    case C_GPU_NVIDIA_SHOW:
        if (!sudo) return -C_EPERM;
        if (nv_state == C_GPU_WORKING) return -C_EBUSY;
        if (nv_state == C_GPU_OFF) return 0;                /* its report says why, and what to do */
        if (!nv_worker && !(nv_worker = worker_start("Nvidia driver", nv_work))) return -C_ENOMEM;
        nv_len = nv_saved = 0;
        nv_text[0] = 0;
        nv_started = time_ms();
        nv_state = C_GPU_WORKING;
        nv_job = what;
        worker_wake(nv_worker);
        return 0;
    default: return -C_EINVAL;
    }
    if (n >= max) n = max - 1;
    memcpy(user_out, text, (u64)n);
    user_out[n] = 0;
    return n;
}
