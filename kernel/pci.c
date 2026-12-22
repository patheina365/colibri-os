/* Colibri OS -- the PCI bus: reading and writing the devices' settings
   (configuration space), finding devices, and letting a device ring the
   processor by itself (MSI). */
#include "kernel.h"

u32 pci_read(int bus, int dev, int fn, int off) {
    outl(0xCF8, 0x80000000u | (bus << 16) | (dev << 11) | (fn << 8) | (off & 0xFC));
    return inl(0xCFC);
}
void pci_write(int bus, int dev, int fn, int off, u32 v) {
    outl(0xCF8, 0x80000000u | (bus << 16) | (dev << 11) | (fn << 8) | (off & 0xFC));
    outl(0xCFC, v);
}

/* Every device on every bus: visit(bus, dev, fn, id, arg) for each; a visit that
   returns non-zero ends the walk. id = vendor | device << 16. */
void pci_scan(PciVisit visit, void *arg) {
    for (int bus = 0; bus < 256; bus++)
        for (int dev = 0; dev < 32; dev++)
            for (int fn = 0; fn < 8; fn++) {
                u32 id = pci_read(bus, dev, fn, PCI_ID);
                if ((id & 0xFFFF) == 0xFFFF || !id) { if (fn == 0) break; continue; }
                if (visit(bus, dev, fn, id, arg)) return;
                if (fn == 0 && !(pci_read(bus, dev, fn, PCI_HEADER_TYPE) & PCI_MULTI_FUNCTION)) break;
            }
}

/* Where a capability lives in a device's settings (0 = it has none) */
/* A memory BAR's address (64-bit BARs take two slots); 0 = an I/O port BAR */
u64 pci_bar(int bus, int dev, int fn, int idx) {
    u32 lo = pci_read(bus, dev, fn, PCI_BAR0 + idx * 4);
    u64 a;
    if (lo & 1) return 0;
    a = lo & ~0xFull;
    if ((lo & 6) == 4) a |= (u64)pci_read(bus, dev, fn, PCI_BAR0 + 4 + idx * 4) << 32;
    return a;
}

int pci_find_cap(int bus, int dev, int fn, int cap) {
    int at, n = 0;
    if (!(pci_read(bus, dev, fn, PCI_COMMAND) & PCI_STATUS_CAPS)) return 0;
    at = pci_read(bus, dev, fn, PCI_CAP_LIST) & 0xFC;
    while (at && n++ < 48) {
        u32 v = pci_read(bus, dev, fn, at);
        if ((v & 0xFF) == (u32)cap) return at;
        at = (v >> 8) & 0xFC;
    }
    return 0;
}

/* Memory and "may read main memory" (bus master) for a device and every bridge on
   the way to it: a bridge only passes a device's reads on when it may itself.
   Returns the device's command word from before. */
typedef struct { int bus; } DmaPath;
static int allow_bridge(int b, int d, int f, u32 id, void *arg) {
    DmaPath *p = arg;
    u32 buses, cmd;
    (void)id;
    if (((pci_read(b, d, f, PCI_HEADER_TYPE) >> 16) & 0x7F) != PCI_HEADER_BRIDGE) return 0;
    buses = pci_read(b, d, f, PCI_BRIDGE_BUSES);          /* primary, secondary, subordinate */
    if (p->bus < (int)((buses >> 8) & 0xFF) || p->bus > (int)((buses >> 16) & 0xFF)) return 0;
    cmd = pci_read(b, d, f, PCI_COMMAND) & 0xFFFF;
    if ((cmd & PCI_CMD_DMA) != PCI_CMD_DMA) {
        pci_write(b, d, f, PCI_COMMAND, cmd | PCI_CMD_DMA);
        klog("PCI: bridge %02x:%02x.%x may now pass reads on", b, d, f);
    }
    return 0;
}
u32 pci_allow_dma(int bus, int dev, int fn) {
    u32 before = pci_read(bus, dev, fn, PCI_COMMAND) & 0xFFFF;
    DmaPath p = {bus};
    if ((before & PCI_CMD_DMA) != PCI_CMD_DMA) pci_write(bus, dev, fn, PCI_COMMAND, before | PCI_CMD_DMA);
    if (bus) pci_scan(allow_bridge, &p);
    return before;
}

/* --- MSI: the device rings the processor ------------------------------------ */
/* The device writes a small number (the vector) to the processor's interrupt
   address. One vector per device, all on the core that switched it on. */
static struct { volatile u32 rang, seen; } msi[MSI_VECTORS];

/* Switch MSI on for a device: the vector, 0 = the device cannot (then ask it: polling) */
int msi_enable(int bus, int dev, int fn) {
    static int used;
    int cap = pci_find_cap(bus, dev, fn, PCI_CAP_MSI), vector;
    u32 ctrl;
    if (!cap || used >= MSI_VECTORS || !lapic_on()) return 0;
    vector = MSI_FIRST_VECTOR + used++;
    ctrl = pci_read(bus, dev, fn, cap) >> 16;
    pci_write(bus, dev, fn, cap + 4, MSI_ADDRESS | (lapic_id() << 12));
    if (ctrl & MSI_64BIT) {
        pci_write(bus, dev, fn, cap + 8, 0);
        pci_write(bus, dev, fn, cap + 12, (u32)vector);
    } else pci_write(bus, dev, fn, cap + 8, (u32)vector);
    ctrl = (ctrl & ~MSI_MULTIPLE) | MSI_ENABLE;            /* one message, on */
    pci_write(bus, dev, fn, cap, (pci_read(bus, dev, fn, cap) & 0xFFFF) | (ctrl << 16));
    pci_write(bus, dev, fn, PCI_COMMAND, (pci_read(bus, dev, fn, PCI_COMMAND) & 0xFFFF) | PCI_CMD_NO_INTX);
    klog("PCI: %02x:%02x.%x rings by itself (MSI, vector %d)", bus, dev, fn, vector);
    return vector;
}

/* The interrupt itself (cpu.c) */
/* who is woken when a device rings (a driver's worker that handles it); in the interrupt, so only a waiting one */
static struct Thread *msi_waker[MSI_VECTORS];
void msi_wakes(int vector, struct Thread *t) {
    int slot = vector - MSI_FIRST_VECTOR;
    if (slot >= 0 && slot < MSI_VECTORS) msi_waker[slot] = t;
}
void msi_rang(int vector) {
    struct Thread *t = msi_waker[vector - MSI_FIRST_VECTOR];
    msi[vector - MSI_FIRST_VECTOR].rang++;
    if (t) worker_wake_waiting(t);
}

/* Did the device ring since the last question? Also while interrupts are off:
   then the ring waits in the processor (its request register). */
int msi_check(int vector) {
    int slot = vector - MSI_FIRST_VECTOR, yes;
    if (slot < 0 || slot >= MSI_VECTORS) return 0;
    yes = msi[slot].rang != msi[slot].seen || lapic_irr(vector);
    msi[slot].seen = msi[slot].rang;
    return yes;
}

/* Test with QEMU's teaching device "edu" (1234:11e8, only in the test machine):
   it rings when asked to. Proves that MSI arrives, without any real hardware. */
void msi_selftest(void) {
    const HwPci *p = 0;
    int vector;
    u64 bar;
    volatile u32 *edu;
    for (int i = 0; i < hardware_pci_count() && !p; i++)          /* the device manager's list (hardware.c) */
        if (hardware_pci(i)->vendor == 0x1234 && hardware_pci(i)->device == 0x11E8) p = hardware_pci(i);
    if (!p) return;
    pci_allow_dma(p->bus, p->dev, p->fn);
    vector = msi_enable(p->bus, p->dev, p->fn);
    if (!vector) { klog("PCI: MSI test -- the test device cannot ring"); return; }
    bar = pci_read(p->bus, p->dev, p->fn, PCI_BAR0) & ~0xFull;
    map_range(bar, 0x1000, 2);
    edu = (volatile u32 *)bar;
    edu[0x60 / 4] = 1;                                     /* "ring now" */
    int ok = 0;
    for (int i = 0; i < 1000 && !ok; i++) { ok = msi_check(vector); if (!ok) delay_ms(1); }
    klog("PCI: MSI test -- %s", ok ? "the test device rang" : "no ring arrived");
    edu[0x64 / 4] = 1;                                     /* "heard it" */
}
