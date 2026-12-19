/* Colibri OS -- SATA disks: hard disks (HDD) and SATA SSDs, through the
   AHCI controller on the mainboard. Reads everywhere; writes only where
   disk.c allows it (Colibri's own part).
   One command at a time, no interrupts (it waits for each answer). AHCI 1.3.1. */

#define AHCI_MAX_DISKS 8
#define AHCI_BUF       32768
#define AHCI_WAIT_MS   10000       /* a hard disk may still be spinning up */

typedef struct {
    u64 port;                      /* this port's registers */
    u8 *list, *table, *buf;        /* command list + received FIS (one page), command table, buffer */
    u32 block;
    u64 blocks;
    int rpm, dead;                 /* rpm 1 = SSD */
    char model[41], serial[21], firmware[9];
} AhciDisk;
static AhciDisk ahci_disks[AHCI_MAX_DISKS];
static int ahci_count;

static u32 ahci_r(u64 base, u32 off) { return *(volatile u32 *)(base + off); }
static void ahci_w(u64 base, u32 off, u32 v) { *(volatile u32 *)(base + off) = v; }

/* One command at a time. A worker (the stick saving, when Colibri lives on this disk)
   waits for the disk without the kernel lock; see DevLock in smp.c */
static DevLock ahci_lock;

static int ahci_wait(u64 base, u32 off, u32 mask, u32 want, u32 ms) {
    u64 until = time_ms() + ms;
    while ((ahci_r(base, off) & mask) != want) {
        if (time_ms() > until) return -1;
        delay_ms(1);
    }
    return 0;
}

/* one ATA command with our buffer (write = the buffer goes to the disk); 0 = ok */
static int ahci_cmd(AhciDisk *d, u8 command, u64 lba, u32 count, u32 bytes, int write) {
    u64 p = d->port;
    if (d->dead) return -1;
    if (ahci_wait(p, 0x20, 0x88, 0, AHCI_WAIT_MS)) { d->dead = 1; klog("SATA: %s stays busy -- switched off", d->model); return -1; }
    memset(d->list, 0, 32);
    *(u32 *)d->list = 5 | (write ? 1 << 6 : 0) | (bytes ? 1 << 16 : 0);   /* 5-dword command, buffer pieces, direction */
    *(u64 *)(d->list + 8) = (u64)d->table;
    memset(d->table, 0, 0x90);
    u8 *f = d->table;
    f[0] = 0x27; f[1] = 0x80; f[2] = command;              /* host -> disk, it is a command */
    f[4] = (u8)lba; f[5] = (u8)(lba >> 8); f[6] = (u8)(lba >> 16);
    f[7] = 0x40;                                           /* block numbers, not cylinders */
    f[8] = (u8)(lba >> 24); f[9] = (u8)(lba >> 32); f[10] = (u8)(lba >> 40);
    f[12] = (u8)count; f[13] = (u8)(count >> 8);
    *(u64 *)(d->table + 0x80) = (u64)d->buf;
    *(u32 *)(d->table + 0x8C) = bytes ? bytes - 1 : 0;
    ahci_w(p, 0x10, 0xFFFFFFFF);                           /* clear old events */
    __asm__ volatile("mfence" ::: "memory");
    ahci_w(p, 0x38, 1);                                    /* go */
    u64 until = time_ms() + AHCI_WAIT_MS;
    while (ahci_r(p, 0x38) & 1) {
        if (ahci_r(p, 0x10) & (1u << 30)) break;           /* the disk reported an error */
        if (time_ms() > until) { d->dead = 1; klog("SATA: %s does not answer -- switched off", d->model); return -1; }
        __asm__ volatile("pause");
    }
    if ((ahci_r(p, 0x10) & (1u << 30)) || (ahci_r(p, 0x20) & 1)) {
        klog("SATA: %s: command %02x failed (status %02x, error %02x)", d->model, command, ahci_r(p, 0x20) & 0xFF, (ahci_r(p, 0x20) >> 8) & 0xFF);
        return -1;
    }
    return 0;
}

static int ahci_read(int unit, u64 lba, u32 count, void *out) {
    AhciDisk *d = &ahci_disks[unit];
    u8 *o = out;
    int r = 0;
    u32 per = AHCI_BUF / d->block;
    if (!devlock_take(&ahci_lock)) return -1;
    while (count) {
        u32 n = count < per ? count : per;
        if (ahci_cmd(d, 0x25, lba, n, n * d->block, 0)) { r = -1; break; }   /* READ DMA EXT */
        memcpy(o, d->buf, n * d->block);
        o += n * d->block; lba += n; count -= n;
    }
    devlock_give(&ahci_lock);
    return r;
}

/* Writing. drive_write (disk.c) lets this be called only for Colibri's own part. */
static int ahci_write(int unit, u64 lba, u32 count, const void *in) {
    AhciDisk *d = &ahci_disks[unit];
    const u8 *p = in;
    int r = 0;
    u32 per = AHCI_BUF / d->block;
    if (!devlock_take(&ahci_lock)) return -1;
    while (count) {
        u32 n = count < per ? count : per;
        memcpy(d->buf, p, n * d->block);
        if (ahci_cmd(d, 0x35, lba, n, n * d->block, 1)) { r = -1; break; }   /* WRITE DMA EXT */
        p += n * d->block; lba += n; count -= n;
    }
    devlock_give(&ahci_lock);
    return r;
}

static int ahci_flush(int unit) {
    int r;
    if (!devlock_take(&ahci_lock)) return -1;
    r = ahci_cmd(&ahci_disks[unit], 0xEA, 0, 0, 0, 0);                       /* FLUSH CACHE EXT */
    devlock_give(&ahci_lock);
    return r;
}

static int ahci_info(int unit, char *out, int max) {
    AhciDisk *d = &ahci_disks[unit];
    int n = text_add(out, max, 0, "  Serial %s, firmware %s\n", d->serial, d->firmware);
    if (d->rpm > 1) n = text_add(out, max, n, "  Spins at %d turns a minute\n", d->rpm);
    return n;
}

static void ahci_text(char *out, const u16 *w, int words) {   /* ATA text: two letters per word, swapped */
    int n = 0;
    for (int i = 0; i < words; i++) { out[n++] = (char)(w[i] >> 8); out[n++] = (char)w[i]; }
    out[n] = 0;
    while (n > 0 && (out[n - 1] == ' ' || !out[n - 1])) out[--n] = 0;
    while (out[0] == ' ') memmove(out, out + 1, n--);
}

static void ahci_port(u64 abar, int i) {
    u64 p = abar + 0x100 + 0x80 * (u64)i;
    u32 ssts = ahci_r(p, 0x28), sig = ahci_r(p, 0x24);
    if ((ssts & 0xF) != 3) return;                         /* nothing plugged in */
    if (sig != 0x00000101) {
        klog("SATA port %d: %s", i, sig == 0xEB140101 ? "a CD/DVD drive -- not supported yet" : "an unknown device");
        return;
    }
    if (ahci_count >= AHCI_MAX_DISKS) return;
    AhciDisk *d = &ahci_disks[ahci_count];
    memset(d, 0, sizeof(*d));
    d->port = p;
    u64 mem = pages_alloc(2 + AHCI_BUF / 4096);
    if (!mem) return;
    memset((void *)mem, 0, (2 + AHCI_BUF / 4096) * 4096);
    d->list = (u8 *)mem; d->table = (u8 *)mem + 4096; d->buf = (u8 *)mem + 8192;

    /* stop the port (the PC's firmware may still use it), give it our memory, start it */
    ahci_w(p, 0x18, ahci_r(p, 0x18) & ~1u);
    if (ahci_wait(p, 0x18, 1u << 15, 0, 500)) { klog("SATA port %d: does not stop", i); return; }
    ahci_w(p, 0x18, ahci_r(p, 0x18) & ~(1u << 4));
    if (ahci_wait(p, 0x18, 1u << 14, 0, 500)) { klog("SATA port %d: does not stop receiving", i); return; }
    ahci_w(p, 0x00, (u32)mem); ahci_w(p, 0x04, (u32)(mem >> 32));               /* command list */
    ahci_w(p, 0x08, (u32)(mem + 0x400)); ahci_w(p, 0x0C, (u32)((mem + 0x400) >> 32));   /* received FIS */
    ahci_w(p, 0x14, 0);                                    /* no interrupts */
    ahci_w(p, 0x30, 0xFFFFFFFF);                           /* clear link errors */
    ahci_w(p, 0x10, 0xFFFFFFFF);
    ahci_w(p, 0x18, ahci_r(p, 0x18) | 1u << 4);
    ahci_w(p, 0x18, ahci_r(p, 0x18) | 1);

    if (ahci_cmd(d, 0xEC, 0, 0, 512, 0)) { klog("SATA port %d: IDENTIFY failed", i); return; }   /* IDENTIFY DEVICE */
    u16 *w = (u16 *)d->buf;
    ahci_text(d->serial, w + 10, 10);
    ahci_text(d->model, w + 27, 20);
    ahci_text(d->firmware, w + 23, 4);
    if (!(w[83] & (1 << 10))) { klog("SATA: %s is too old (no 48-bit blocks)", d->model); return; }
    d->blocks = *(u64 *)(w + 100);
    d->block = 512;
    if ((w[106] & 0xC000) == 0x4000 && (w[106] & (1 << 12))) d->block = (u32)(w[117] | (u32)w[118] << 16) * 2;
    if (d->block < 512 || d->block > 4096) { klog("SATA: %s has %u-byte blocks -- not supported", d->model, d->block); return; }
    d->rpm = w[217];

    Drive dr;
    memset(&dr, 0, sizeof(dr));
    format(dr.name, sizeof(dr.name), "%s", d->model);
    dr.kind = d->rpm == 1 ? "SATA SSD" : "Hard disk (SATA)";
    dr.block = d->block; dr.blocks = d->blocks; dr.unit = ahci_count;
    dr.read = ahci_read; dr.write = ahci_write; dr.info = ahci_info; dr.flush = ahci_flush;
    if (drive_add(&dr) < 0) return;
    ahci_count++;
}

int ahci_start(int bus, int dev, int fn) {
    u64 abar = pci_bar(bus, dev, fn, 5);
    if (!abar) { klog("SATA %02x:%02x.%d: no register window", bus, dev, fn); return -1; }
    pci_allow_dma(bus, dev, fn);
    map_range(abar, 0x2000, 2);
    if (ahci_r(abar, 0x24) & 1) {                          /* the firmware still owns it: ask for it */
        ahci_w(abar, 0x28, ahci_r(abar, 0x28) | 2);
        ahci_wait(abar, 0x28, 1, 0, 2000);
    }
    ahci_w(abar, 0x04, ahci_r(abar, 0x04) | 1u << 31);     /* AHCI mode on */
    ahci_w(abar, 0x04, ahci_r(abar, 0x04) & ~2u);          /* no interrupts */
    u32 ports = ahci_r(abar, 0x0C);
    int before = ahci_count;
    for (int i = 0; i < 32; i++)
        if (ports & (1u << i)) ahci_port(abar, i);
    klog("SATA: %d disk(s) on this controller", ahci_count - before);
    return 1;
}
