/* Colibri OS -- NVMe SSDs (the M.2 kind). Reads everywhere; writes only where
   disk.c allows it (Colibri's own part). Never a format or delete command.
   One admin queue and one I/O queue, no interrupts (it waits for each answer),
   at most 32 KB per command through its own buffer. NVMe spec 1.4, chapter 7.6. */

#define NVME_MAX     4
#define NVME_QSIZE   64            /* entries per queue (each queue fits in one page) */
#define NVME_BUF     32768         /* bytes per read command */
#define NVME_WAIT_MS 5000          /* longest wait for one answer */

typedef struct {
    u64 regs;
    u32 stride;                    /* bytes between doorbells */
    u32 qsize;
    u8 *asq, *acq, *iosq, *iocq;   /* the queues, one page each */
    u64 *prps;                     /* list of pages for reads over 8 KB */
    u8 *buf;
    u16 asq_tail, acq_head, iosq_tail, iocq_head, cid;
    u8 aphase, iophase, dead;
    u32 nsid, block, max_bytes;
    u64 blocks;
    char model[41], serial[21], firmware[9];
} NvmeCtl;
static NvmeCtl nvmes[NVME_MAX];
static int nvme_count;

static u32 nvme_r32(NvmeCtl *c, u32 off) { return *(volatile u32 *)(c->regs + off); }
static void nvme_w32(NvmeCtl *c, u32 off, u32 v) { *(volatile u32 *)(c->regs + off) = v; }
static u64 nvme_r64(NvmeCtl *c, u32 off) { return nvme_r32(c, off) | (u64)nvme_r32(c, off + 4) << 32; }
static void nvme_w64(NvmeCtl *c, u32 off, u64 v) { nvme_w32(c, off, (u32)v); nvme_w32(c, off + 4, (u32)(v >> 32)); }

/* One command at a time. A worker (the stick saving, when Colibri lives on this SSD)
   waits for the SSD without the kernel lock; see DevLock in smp.c */
static DevLock nvme_lock;

/* wait until (CSTS & mask) == want; 0 = ok */
static int nvme_wait_ready(NvmeCtl *c, u32 want, u32 ms) {
    u64 until = time_ms() + ms;
    for (;;) {
        u32 s = nvme_r32(c, 0x1C);
        if (s == 0xFFFFFFFF) return -1;                    /* the SSD does not answer at all */
        if ((s & 1) == want) return 0;
        if (s & 2) return -2;                              /* controller fatal status */
        if (time_ms() > until) return -3;
        delay_ms(1);
    }
}

/* Send one command (16 dwords) and wait for its answer.
   0 = ok, > 0 = the SSD's error code, -1 = no answer in time */
static int nvme_cmd(NvmeCtl *c, int io, u32 *cmd, u32 *result) {
    u8 *sq = io ? c->iosq : c->asq, *cq = io ? c->iocq : c->acq;
    u16 *tail = io ? &c->iosq_tail : &c->asq_tail, *head = io ? &c->iocq_head : &c->acq_head;
    u8 *phase = io ? &c->iophase : &c->aphase;
    u16 cid = ++c->cid;
    if (c->dead) return -1;
    cmd[0] = (cmd[0] & 0xFFFF) | (u32)cid << 16;
    memcpy(sq + *tail * 64, cmd, 64);
    *tail = (u16)((*tail + 1) % c->qsize);
    __asm__ volatile("mfence" ::: "memory");
    nvme_w32(c, 0x1000 + (2 * io) * c->stride, *tail);    /* ring: new command */
    u64 until = time_ms() + NVME_WAIT_MS;
    for (;;) {
        volatile u32 *e = (volatile u32 *)(cq + *head * 16);
        u32 dw3 = e[3];
        if (((dw3 >> 16) & 1) == *phase) {
            u32 dw0 = e[0];
            *head = (u16)((*head + 1) % c->qsize);
            if (!*head) *phase ^= 1;
            nvme_w32(c, 0x1000 + (2 * io + 1) * c->stride, *head);   /* ring: answer taken */
            if ((dw3 & 0xFFFF) != cid) continue;          /* an old answer: keep waiting for ours */
            if (result) *result = dw0;
            return (int)((dw3 >> 17) & 0x7FF);             /* status code + type, 0 = ok */
        }
        if (time_ms() > until) {
            c->dead = 1;
            klog("NVMe: %s does not answer -- switched off until the next start", c->model);
            return -1;
        }
        __asm__ volatile("pause");
    }
}

static void nvme_text(char *out, const u8 *in, int len) {   /* space-padded text -> trimmed */
    memcpy(out, in, len);
    out[len] = 0;
    while (len > 0 && (out[len - 1] == ' ' || !out[len - 1])) out[--len] = 0;
}

static void nvme_buf_cmd(u32 *cmd, NvmeCtl *c, u32 bytes) {     /* point a command at our buffer */
    u64 b = (u64)c->buf;
    u32 pages = (bytes + 4095) / 4096;
    cmd[6] = (u32)b; cmd[7] = (u32)(b >> 32);
    if (pages == 2) { cmd[8] = (u32)(b + 4096); cmd[9] = (u32)((b + 4096) >> 32); }
    else if (pages > 2) {
        for (u32 i = 1; i < pages; i++) c->prps[i - 1] = b + i * 4096;
        cmd[8] = (u32)(u64)c->prps; cmd[9] = (u32)((u64)c->prps >> 32);
    }
}

static int nvme_read(int unit, u64 lba, u32 count, void *out) {
    NvmeCtl *c = &nvmes[unit];
    u8 *p = out;
    int r = 0;
    u32 per = c->max_bytes / c->block;
    if (!devlock_take(&nvme_lock)) return -1;
    while (count) {
        u32 n = count < per ? count : per, cmd[16] = {0};
        cmd[0] = 0x02;                                     /* Read -- the only I/O command used */
        cmd[1] = c->nsid;
        nvme_buf_cmd(cmd, c, n * c->block);
        cmd[10] = (u32)lba; cmd[11] = (u32)(lba >> 32);
        cmd[12] = n - 1;
        int s = nvme_cmd(c, 1, cmd, 0);
        if (s) { klog("NVMe: reading block %lu failed (%d)", lba, s); r = -1; break; }
        memcpy(p, c->buf, n * c->block);
        p += n * c->block; lba += n; count -= n;
    }
    devlock_give(&nvme_lock);
    return r;
}

/* Writing. drive_write (disk.c) lets this be called only for Colibri's own part. */
static int nvme_write(int unit, u64 lba, u32 count, const void *in) {
    NvmeCtl *c = &nvmes[unit];
    const u8 *p = in;
    int r = 0;
    u32 per = c->max_bytes / c->block;
    if (!devlock_take(&nvme_lock)) return -1;
    while (count) {
        u32 n = count < per ? count : per, cmd[16] = {0};
        memcpy(c->buf, p, n * c->block);
        cmd[0] = 0x01;                                     /* Write */
        cmd[1] = c->nsid;
        nvme_buf_cmd(cmd, c, n * c->block);
        cmd[10] = (u32)lba; cmd[11] = (u32)(lba >> 32);
        cmd[12] = n - 1;
        int s = nvme_cmd(c, 1, cmd, 0);
        if (s) { klog("NVMe: writing block %lu failed (%d)", lba, s); r = -1; break; }
        p += n * c->block; lba += n; count -= n;
    }
    devlock_give(&nvme_lock);
    return r;
}

static int nvme_flush(int unit) {                          /* the SSD's cache onto its cells */
    NvmeCtl *c = &nvmes[unit];
    u32 cmd[16] = {0};
    if (!devlock_take(&nvme_lock)) return -1;
    cmd[0] = 0x00;
    cmd[1] = c->nsid;
    int s = nvme_cmd(c, 1, cmd, 0);
    devlock_give(&nvme_lock);
    return s ? -1 : 0;
}

/* serial, firmware and the SSD's own health page (SMART, log page 2: only reads) */
static int nvme_info(int unit, char *out, int max) {
    NvmeCtl *c = &nvmes[unit];
    int n = text_add(out, max, 0, "  Serial %s, firmware %s\n", c->serial, c->firmware);
    u32 cmd[16] = {0};
    u8 h[512];                                             /* (a copy: the buffer is free again for others) */
    if (!devlock_take(&nvme_lock)) return n;
    cmd[0] = 0x02;                                         /* Get Log Page */
    cmd[1] = 0xFFFFFFFF;
    nvme_buf_cmd(cmd, c, 512);
    cmd[10] = 0x02 | (512 / 4 - 1) << 16;
    int s = nvme_cmd(c, 0, cmd, 0);
    if (!s) memcpy(h, c->buf, 512);
    devlock_give(&nvme_lock);
    if (s) return text_add(out, max, n, "  Health: the SSD did not give it (%d)\n", s);
    int temp = (int)(h[1] | h[2] << 8) - 273;
    u64 hours = *(u64 *)(h + 128), written = *(u64 *)(h + 48), cycles = *(u64 *)(h + 112), errors = *(u64 *)(h + 160);
    n = text_add(out, max, n, "  Health: %s, %d C, %u%% worn, %u%% spare left\n",
                 h[0] ? "WARNING" : "good", temp, h[5], h[3]);
    n = text_add(out, max, n, "  Used for %lu hours, switched on %lu times, %lu GB written, %lu media errors\n",
                 hours, cycles, written * 512000 / 1000000000, errors);
    if (h[0]) n = text_add(out, max, n, "  The SSD warns (%x): %s%s%s%s\n", h[0], h[0] & 1 ? "almost no spare left. " : "",
                           h[0] & 2 ? "too hot. " : "", h[0] & 4 ? "less reliable. " : "", h[0] & 8 ? "read-only now. " : "");
    return n;
}

int nvme_start(int bus, int dev, int fn) {
    NvmeCtl *c;
    u64 bar, cap, mem;
    u32 cmd[16];
    int s;
    if (nvme_count >= NVME_MAX) return 0;
    c = &nvmes[nvme_count];
    memset(c, 0, sizeof(*c));
    bar = pci_bar(bus, dev, fn, 0);
    if (!bar) { klog("NVMe %02x:%02x.%d: no register window", bus, dev, fn); return -1; }
    pci_allow_dma(bus, dev, fn);
    map_range(bar, 0x4000, 2);
    c->regs = bar;
    cap = nvme_r64(c, 0x00);
    if (cap == ~0ull) { klog("NVMe %02x:%02x.%d: does not answer", bus, dev, fn); return -1; }
    if ((cap >> 48) & 0xF) { klog("NVMe: needs pages over 4 KB -- not supported"); return -1; }
    if (!((cap >> 37) & 1)) { klog("NVMe: no normal command set -- not supported"); return -1; }
    c->stride = 4u << ((cap >> 32) & 0xF);
    c->qsize = (u32)(cap & 0xFFFF) + 1 < NVME_QSIZE ? (u32)(cap & 0xFFFF) + 1 : NVME_QSIZE;
    u32 to = (u32)((cap >> 24) & 0xFF) * 500;
    if (to < 1000) to = 1000;
    if (to > 30000) to = 30000;

    mem = pages_alloc(5 + NVME_BUF / 4096);               /* 4 queues + PRP list + buffer */
    if (!mem) { klog("NVMe: no memory"); return -1; }
    memset((void *)mem, 0, (5 + NVME_BUF / 4096) * 4096);
    c->asq = (u8 *)mem; c->acq = (u8 *)mem + 4096; c->iosq = (u8 *)mem + 8192; c->iocq = (u8 *)mem + 12288;
    c->prps = (u64 *)(mem + 16384); c->buf = (u8 *)mem + 20480;

    /* The PC's firmware used the SSD to start: stop it and set it up our way */
    if (nvme_r32(c, 0x14) & 1) nvme_w32(c, 0x14, nvme_r32(c, 0x14) & ~1u);
    if ((s = nvme_wait_ready(c, 0, to))) { klog("NVMe: did not stop (%d)", s); return -1; }
    nvme_w32(c, 0x24, (c->qsize - 1) | (c->qsize - 1) << 16);
    nvme_w64(c, 0x28, (u64)c->asq);
    nvme_w64(c, 0x30, (u64)c->acq);
    nvme_w32(c, 0x14, 1 | 6 << 16 | 4 << 20);            /* on, 64-byte commands, 16-byte answers, 4 KB pages */
    if ((s = nvme_wait_ready(c, 1, to))) { klog("NVMe: did not start (%d)", s); return -1; }
    c->aphase = c->iophase = 1;

    memset(cmd, 0, sizeof(cmd));                           /* Identify: the controller */
    cmd[0] = 0x06; cmd[10] = 1;
    nvme_buf_cmd(cmd, c, 4096);
    if ((s = nvme_cmd(c, 0, cmd, 0))) { klog("NVMe: Identify failed (%d)", s); return -1; }
    nvme_text(c->serial, c->buf + 4, 20);
    nvme_text(c->model, c->buf + 24, 40);
    nvme_text(c->firmware, c->buf + 64, 8);
    u8 mdts = c->buf[77];
    u32 nn = *(u32 *)(c->buf + 516);
    c->max_bytes = NVME_BUF;
    if (mdts && mdts < 4 && (4096u << mdts) < c->max_bytes) c->max_bytes = 4096u << mdts;

    for (u32 ns = 1; ns <= nn && ns <= 16 && !c->blocks; ns++) {   /* the first namespace with room */
        memset(cmd, 0, sizeof(cmd));
        cmd[0] = 0x06; cmd[1] = ns; cmd[10] = 0;
        nvme_buf_cmd(cmd, c, 4096);
        if (nvme_cmd(c, 0, cmd, 0)) continue;
        u64 size = *(u64 *)c->buf;
        u32 lbaf = *(u32 *)(c->buf + 128 + 4 * (c->buf[26] & 0xF));
        u32 shift = (lbaf >> 16) & 0xFF;
        if (!size || shift < 9 || shift > 12) continue;
        c->nsid = ns; c->blocks = size; c->block = 1u << shift;
    }
    if (!c->blocks) { klog("NVMe: %s has no usable space", c->model); return -1; }

    memset(cmd, 0, sizeof(cmd));                           /* I/O answer queue 1, no interrupts */
    cmd[0] = 0x05; cmd[6] = (u32)(u64)c->iocq; cmd[7] = (u32)((u64)c->iocq >> 32);
    cmd[10] = 1 | (c->qsize - 1) << 16; cmd[11] = 1;
    if ((s = nvme_cmd(c, 0, cmd, 0))) { klog("NVMe: answer queue refused (%d)", s); return -1; }
    memset(cmd, 0, sizeof(cmd));                           /* I/O command queue 1 -> answers to 1 */
    cmd[0] = 0x01; cmd[6] = (u32)(u64)c->iosq; cmd[7] = (u32)((u64)c->iosq >> 32);
    cmd[10] = 1 | (c->qsize - 1) << 16; cmd[11] = 1 | 1 << 16;
    if ((s = nvme_cmd(c, 0, cmd, 0))) { klog("NVMe: command queue refused (%d)", s); return -1; }

    Drive d;
    memset(&d, 0, sizeof(d));
    format(d.name, sizeof(d.name), "%s", c->model);
    d.kind = "NVMe SSD";
    d.block = c->block; d.blocks = c->blocks; d.unit = nvme_count;
    d.read = nvme_read; d.write = nvme_write; d.info = nvme_info; d.flush = nvme_flush;
    if (drive_add(&d) < 0) return -1;
    nvme_count++;
    return 1;
}
