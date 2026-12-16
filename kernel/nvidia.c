/* Graphics cards: list them, and the Nvidia driver module (stage 1).

   "gpu" in the terminal lists the graphics cards on the PCI bus and, for
   Nvidia cards, reads the card's two ID registers (only reading).

   "sudo gpu nvidia" loads drivers/nvidia (Nvidia's open driver core + our
   translation layer, see drivers/nvidia/bridge.h) from the stick and lets
   Nvidia's core recognise the card. The module is an ELF file built like a
   Linux program: it is copied into memory, its addresses are corrected
   ("relocations"), and it runs on a stack of its own (Nvidia's core needs
   more than a process's 32 KB) with interrupts off -- one thing at a time. */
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

/* --- What Colibri offers the module (bridge.h) ------------------------------ */
static SYSV void nvc_log(const char *line) { klog("%s", line); }
/* Zeroed, as the bridge promises: Nvidia's display part (NVKMS) builds its device
   records in such memory and takes every field it has not set yet for 0 */
static SYSV nvb_u64 nvc_pages_alloc(nvb_u64 count) {
    u64 a = pages_alloc(count);
    if (a) memset((void *)a, 0, count * PAGE_SIZE);
    return a;
}
static SYSV void nvc_pages_free(nvb_u64 a, nvb_u64 count) { pages_free(a, count); }
static SYSV nvb_u32 nvc_pci_read(nvb_u32 bus, nvb_u32 dev, nvb_u32 fn, nvb_u32 off) { return pci_read(bus, dev, fn, off); }
static SYSV void nvc_pci_write(nvb_u32 bus, nvb_u32 dev, nvb_u32 fn, nvb_u32 off, nvb_u32 v) { pci_write(bus, dev, fn, off, v); }
static SYSV void nvc_map(nvb_u64 phys, nvb_u64 size, nvb_u32 mode) { module_map(phys, size, (int)mode); }
static SYSV nvb_u64 nvc_time_ns(void) { return module_time_ns(); }
static SYSV void nvc_delay_us(nvb_u64 us) {
    u64 end = module_time_ns() + us * 1000;
    while (module_time_ns() < end) __asm__ volatile("pause");
}
static SYSV const void *nvc_file(const char *path, nvb_u64 *size) { return module_file(path, (u64 *)size); }
static SYSV nvb_u64 nvc_ram_bytes(void) { return memory_total(); }
/* Memory the card reads past the cache: the module owns these 2 MB blocks completely.
   Write the cached contents out first, then change the mode. */
static SYSV void nvc_map_ram(nvb_u64 phys, nvb_u64 size, nvb_u32 mode) {
    if ((phys | size) & 0x1FFFFF) { klog("Nvidia: map_ram %llx+%llx is not whole 2 MB blocks", phys, size); return; }
    for (u64 a = phys; a < phys + size; a += 64) __asm__ volatile("clflush (%0)" :: "r"(a) : "memory");
    __asm__ volatile("mfence" ::: "memory");
    map_range(phys, size, (int)mode);
}

static SYSV nvb_u64 nvc_random(void) { return random_u64(); }
static SYSV nvb_u32 nvc_msi_on(nvb_u32 bus, nvb_u32 dev, nvb_u32 fn) { return (nvb_u32)msi_enable((int)bus, (int)dev, (int)fn); }
static SYSV nvb_u32 nvc_msi_check(nvb_u32 vector) { return (nvb_u32)msi_check((int)vector); }
/* The date in ns since 1970: the card's security timer is set from it, and
   Nvidia's core checks that it lies after the card's own count */
static SYSV nvb_u64 nvc_wall_ns(void) {
    static u64 base;                                /* the date at module_time_ns() == 0 */
    if (!base) {
        Time t;
        rtc_read(&t);
        base = (u64)time_seconds(&t) * 1000000000ull - module_time_ns();
    }
    return base + module_time_ns();
}
static const NvColibri nv_colibri = {
    NVMOD_VERSION, nvc_log, nvc_pages_alloc, nvc_pages_free, nvc_pci_read, nvc_pci_write,
    nvc_map, nvc_time_ns, nvc_delay_us, nvc_file, nvc_ram_bytes, nvc_map_ram, nvc_random, nvc_wall_ns,
    nvc_msi_on, nvc_msi_check,
};

/* --- Loading the module ------------------------------------------------------- */
static const NvModule *nv_mod;
static u8 *nv_stack;
#define NV_STACK_PAGES 64                   /* 256 KB */

static const char *nv_load(void) {
    void *entry;
    const char *err = module_load("/drivers/nvidia/nvidia.mod", "Nvidia", &entry);
    if (err) return err;
    nv_stack = (u8 *)pages_alloc(NV_STACK_PAGES);
    if (!nv_stack) return "not enough memory for the driver's stack";
    nv_mod = ((NvModEntry)entry)(&nv_colibri);
    if (!nv_mod) return "the driver module does not fit this Colibri (version)";
    return 0;
}

/* Calling into the module on its own stack (module.c). */
static const NvPciGpu *nv_arg_gpu;
static char *nv_arg_out;
static int nv_arg_len, nv_ret;

static void nv_call(void) { nv_ret = nv_mod->probe(nv_arg_gpu, nv_arg_out, nv_arg_len); }
static void nv_call_start(void) { nv_ret = nv_mod->start(nv_arg_out, nv_arg_len); }
static void nv_call_screens(void) { nv_ret = nv_mod->screens(nv_arg_out, nv_arg_len); }

static int nv_stage1(char *out, int max) {
    const char *err;
    int i, n;
    NvPciGpu *g = 0;
    u64 flags;
    gpus_find();
    for (i = 0; i < gpu_n; i++) if (gpus[i].vendor == PCI_VENDOR_NVIDIA) { g = &gpus[i]; break; }
    if (!nv_mod && (err = nv_load()) != 0) return text_add(out, max, 0, "Nvidia driver: %s.\n", err);
    flags = irq_save();
    if (g) {
        gpu_bars(g, 1);                                     /* now with sizes */
        g->fb_phys = boot_info.fb_addr;
        g->fb_size = boot_info.fb_size;
        g->fb_w = boot_info.width;
        g->fb_h = boot_info.height;
        g->fb_pitch = boot_info.pitch * 4;
    }
    nv_arg_gpu = g;                                         /* no card: only start Nvidia's core (test) */
    nv_arg_out = out;
    nv_arg_len = max;
    module_run(nv_call, nv_stack, NV_STACK_PAGES);
    irq_restore(flags);
    n = (int)strlen(out);
    if (!g) n = text_add(out, max, n, "(No Nvidia card in this PC: only Nvidia's core was started, as a test.)\n");
    return n;
}

/* Stage 2: start the card's control processor (stage 1 runs first when needed) */
static int nv_stage2(char *out, int max) {
    int n = nv_stage1(out, max);
    u64 flags;
    if (!nv_mod || nv_ret != 0) return n;
    {   NvPciGpu *g = 0;
        u32 cmd;
        for (int i = 0; i < gpu_n; i++) if (gpus[i].vendor == PCI_VENDOR_NVIDIA) { g = &gpus[i]; break; }
        if (!g) return n;                                   /* no card: nothing to start */
        /* The card reads its start code from main memory itself (DMA), and the
           firmware may have switched that off when it handed over the PC.
           Linux switches it on here too (pci_set_master). */
        cmd = pci_allow_dma(g->bus, g->dev, g->fn);
        n = text_add(out, max, n, "PCI command %04x -> %04x (memory + may read main memory)\n",
                     cmd, pci_read(g->bus, g->dev, g->fn, PCI_COMMAND) & 0xFFFF);
    }
    nv_arg_out = out + n;
    nv_arg_len = max - n;
    flags = irq_save();
    module_run(nv_call_start, nv_stack, NV_STACK_PAGES);
    irq_restore(flags);
    return (int)strlen(out);
}

/* Stage 3a: which screens hang on the card and what they can show (stages 1 + 2 first; only reads) */
static int nv_stage3(char *out, int max) {
    int n = nv_stage2(out, max);
    u64 flags;
    if (!nv_mod || nv_ret != 0 || n >= max - 1) return n;
    nv_arg_out = out + n;
    nv_arg_len = max - n;
    flags = irq_save();
    module_run(nv_call_screens, nv_stack, NV_STACK_PAGES);
    irq_restore(flags);
    return (int)strlen(out);
}

/* SYS_GPU: 0 = list the graphics cards, 1..3 = Nvidia stage 1, 2, 3a (all sudo) */
int gpu_syscall(int what, char *user_out, int max, int sudo) {
    static char text[16384];
    int n;
    if (max <= 0) return -C_EINVAL;
    if (what == 0) n = gpus_list(text, sizeof(text));
    else if (what >= 1 && what <= 3) {
        if (!sudo) return -C_EPERM;
        text[0] = 0;
        n = what == 1 ? nv_stage1(text, sizeof(text)) : what == 2 ? nv_stage2(text, sizeof(text))
                                                       : nv_stage3(text, sizeof(text));
        if (n > 0 && !node_put(NV_REPORT_FILE, text, (u64)n))      /* too long for a photo */
            klog("Nvidia: the whole report is in " NV_REPORT_FILE " (%d bytes)", n);
    } else return -C_EINVAL;
    if (n >= max) n = max - 1;
    memcpy(user_out, text, n);
    user_out[n] = 0;
    return n;
}
