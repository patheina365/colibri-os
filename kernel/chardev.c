/* Colibri OS -- devices programs talk to (the core, see docs/SYSTEM-LAYER.md).

   A driver puts a device under /dev with chardev_register: a name and the
   functions it answers. A program then uses it like a file:

     open("/dev/<name>")   -> the driver's open (it may keep its own data per open)
     read / write          -> read / write
     ioctl(fd, cmd, arg)   -> ioctl: commands with a pointer into the program
     mmap(fd, offset)      -> mmap_page: which physical page lies at this offset
                              (graphics memory, a shared buffer ...), page by page
     poll                  -> poll: is there something to read?
     close (the last copy) -> close

   Every kind of program goes through here: Linux programs (open/ioctl/mmap),
   Windows programs later (CreateFile/DeviceIoControl/MapViewOfFile). The
   graphics card driver (Nvidia: /dev/nvidiactl, /dev/nvidia0) plugs in here.

   An open device is a CharOpen: dup and starting programs copy the file,
   so it counts its copies and the driver hears "close" only once.
   /dev/example is a small device that shows (and tests) every part. */

#define C_ENODEV 19
#define C_ENFILE 23

typedef struct CharOpen { CharDev *dev; void *ctx; int refs; } CharOpen;

#define MAX_CHARDEVS 32
#define MAX_CHAROPENS 2048              /* (eventfd, memfd, /dev/shm, /proc files are opens too) */
static CharDev *chardevs[MAX_CHARDEVS];
static int chardev_n;
static CharOpen charopens[MAX_CHAROPENS];
static void chardev_builtin(void);

int chardev_register(CharDev *d) {
    chardev_builtin();
    if (!d || !d->name || !d->name[0]) return -C_EINVAL;
    for (int i = 0; i < chardev_n; i++) if (!strcmp(chardevs[i]->name, d->name)) return -C_EEXIST;
    if (chardev_n >= MAX_CHARDEVS) return -C_ENOMEM;
    chardevs[chardev_n++] = d;
    klog("Device /dev/%s ready", d->name);
    return 0;
}

/* The device behind a whole path ("/dev/name"), or 0 */
static CharDev *chardev_find(const char *path) {
    chardev_builtin();
    if (memcmp(path, "/dev/", 5)) return 0;
    for (int i = 0; i < chardev_n; i++) if (!strcmp(path + 5, chardevs[i]->name)) return chardevs[i];
    return 0;
}

/* Open: 0 and *out, or -error (-ENOENT: no such device) */
static i64 chardev_open(const char *path, int flags, CharOpen **out) {
    CharDev *d = chardev_find(path);
    CharOpen *c = 0;
    void *ctx = 0;
    if (!d) return -C_ENOENT;
    for (int i = 0; i < MAX_CHAROPENS && !c; i++) if (!charopens[i].refs) c = &charopens[i];
    if (!c) return -C_ENFILE;
    if (d->open) {
        int r = d->open(d, flags, &ctx);
        if (r < 0) return r;
    }
    c->dev = d;
    c->ctx = ctx;
    c->refs = 1;
    *out = c;
    return 0;
}

/* Something opened without a name under /dev (shared.c): 0 = too many open */
static CharOpen *chardev_open_nameless(CharDev *d, void *ctx) {
    for (int i = 0; i < MAX_CHAROPENS; i++)
        if (!charopens[i].refs) {
            charopens[i].dev = d;
            charopens[i].ctx = ctx;
            charopens[i].refs = 1;
            return &charopens[i];
        }
    return 0;
}

static i64 chardev_resize(CharOpen *c, u64 size) { return c->dev->resize ? c->dev->resize(c->dev, c->ctx, size) : -C_EINVAL; }

static void chardev_ref(CharOpen *c) { if (c) c->refs++; }
static CharDev *chardev_of(CharOpen *c) { return c->dev; }

static void chardev_unref(CharOpen *c) {
    if (!c || --c->refs > 0) return;
    if (c->dev->close) c->dev->close(c->dev, c->ctx);
    memset(c, 0, sizeof(*c));
}

static i64 chardev_read(CharOpen *c, u64 buf, u64 n) {
    return c->dev->read ? c->dev->read(c->dev, c->ctx, (u8 *)buf, n) : -C_EINVAL;
}

static i64 chardev_write(CharOpen *c, u64 buf, u64 n) {
    return c->dev->write ? c->dev->write(c->dev, c->ctx, (const u8 *)buf, n) : -C_EINVAL;
}

/* read or write at *pos (and move it): a device that is a file in memory; the others as they read and write */
static i64 chardev_rw_at(CharOpen *c, u64 buf, u64 n, u64 *pos, int write) {
    i64 r;
    if (!c->dev->rw_at) return write ? chardev_write(c, buf, n) : chardev_read(c, buf, n);
    r = c->dev->rw_at(c->dev, c->ctx, (u8 *)buf, n, *pos, write);
    if (r > 0) *pos += (u64)r;
    return r;
}
static int chardev_seekable(CharOpen *c) { return c->dev->rw_at != 0; }
static u64 chardev_size(CharOpen *c) { return c->dev->size ? c->dev->size(c->dev, c->ctx) : 0; }

/* (a driver's ioctl that cannot go on yet, e.g. a full buffer) a program that waits (no O_NONBLOCK)
   gets the same call again a moment later (syscall_again); for the others it is -EAGAIN.
   Returns what the driver answers now. */
i64 chardev_later(CharDev *d, void *ctx) {
    for (int fd = 0; fd < MAX_FILES; fd++) {
        OpenFile *o = &current->files[fd];
        if (o->used && o->chr && o->chr->dev == d && o->chr->ctx == ctx && (o->flags & O_NONBLOCK_)) return -C_EAGAIN;
    }
    syscall_again();
    return -C_EAGAIN;
}

static i64 chardev_ioctl(CharOpen *c, u64 cmd, u64 arg) {
    return c->dev->ioctl ? c->dev->ioctl(c->dev, c->ctx, cmd, arg) : -C_ENOTTY;
}

static int chardev_poll(CharOpen *c, int want) {
    return (c->dev->poll ? c->dev->poll(c->dev, c->ctx) : 1 | 4) & want;
}

/* Linux st_rdev: the device's number (major, minor) */
static u64 chardev_rdev(CharDev *d) {
    return ((u64)(d->major & 0xFFF) << 8) | (d->minor & 0xFF) | ((u64)(d->minor & ~0xFFu) << 12) |
           ((u64)(d->major & ~0xFFFu) << 32);
}

static int chardev_lazy(CharOpen *c) { return c && c->dev->lazy; }

/* One page of a device into a program's memory. 0 = there */
static i64 chardev_map(Vm *v, CharOpen *c, u64 va, u64 off, u32 prot) {
    u64 phys = 0;
    int cache = CD_CACHE_WB;
    i64 r = c->dev->mmap_page(c->dev, c->ctx, off, &phys, &cache);
    if (r < 0) return r;
    if (phys & 0xFFF) return -C_EINVAL;
    return vm_map_phys(v, va, phys, prot & 7, cache) ? 0 : -C_ENOMEM;
}

/* mmap of a device: the pages the driver names, with its memory type.
   Nothing is copied and nothing is owned: munmap leaves the pages to the driver. */
static i64 chardev_mmap(CharOpen *c, u64 addr, u64 len, u32 prot, int fixed, u64 off) {
    Vm *v = current->vm;
    u64 a, i;
    if (!c->dev->mmap_page) return -C_ENODEV;
    len = (len + PAGE_SIZE - 1) & ~0xFFFull;
    a = vm_reserve(v, addr, len, prot & 7, fixed, VMK_DEVICE);
    if (!a) return -C_ENOMEM;
    vm_set_device(v, a, c, off);
    for (i = 0; i < len && !c->dev->lazy; i += PAGE_SIZE) {
        i64 r = chardev_map(v, c, a + i, off + i, prot);
        if (r < 0) { vm_release(v, a, len); return r; }
    }
    return a;
}

/* --- /dev/example: every part once ---------------------------------------------
   read      "Hello from /dev/example\n"
   write     counts the bytes
   ioctl     EX_DOUBLE (u64 *): doubles the number;  EX_WRITTEN: bytes written so far
   mmap      offset 0: a page of its own that starts with "Colibri example page"
   Each open has its own page and counter. */
#define EX_DOUBLE  0xC0DE0001ull
#define EX_WRITTEN 0xC0DE0002ull
typedef struct { u64 written; } ExampleOpen;

static int ex_open(CharDev *d, int flags, void **ctx) {
    u64 p = page_alloc();
    (void)d; (void)flags;
    if (!p) return -C_ENOMEM;
    memset((void *)p, 0, PAGE_SIZE);
    memcpy((void *)(p + 64), "Colibri example page", 21);
    *ctx = (void *)p;                                    /* the counter at the start, the text at 64 */
    return 0;
}
static void ex_close(CharDev *d, void *ctx) { (void)d; pages_free((u64)ctx, 1); }
static i64 ex_read(CharDev *d, void *ctx, u8 *buf, u64 n) {
    static const char hello[] = "Hello from /dev/example\n";
    (void)d; (void)ctx;
    if (n > sizeof(hello) - 1) n = sizeof(hello) - 1;
    memcpy(buf, hello, n);
    return n;
}
static i64 ex_write(CharDev *d, void *ctx, const u8 *buf, u64 n) {
    (void)d; (void)buf;
    ((ExampleOpen *)ctx)->written += n;
    return n;
}
static i64 ex_ioctl(CharDev *d, void *ctx, u64 cmd, u64 arg) {
    (void)d;
    if (cmd == EX_DOUBLE) {
        if (!user_ok(arg, 8)) return -C_EFAULT;
        *(u64 *)arg *= 2;
        return 0;
    }
    if (cmd == EX_WRITTEN) return (i64)((ExampleOpen *)ctx)->written;
    return -C_ENOTTY;
}
static i64 ex_mmap_page(CharDev *d, void *ctx, u64 off, u64 *phys, int *cache) {
    (void)d;
    if (off) return -C_EINVAL;
    *phys = (u64)ctx;                                    /* kernel memory is mapped 1:1: address = physical */
    *cache = CD_CACHE_WB;
    return 0;
}

static CharDev example_dev = {"example", 240, 0, 0, ex_open, ex_close, ex_read, ex_write, ex_ioctl, ex_mmap_page, 0, 0, 0};

static void chardev_builtin(void) {
    static int done;
    if (done) return;
    done = 1;
    chardev_register(&example_dev);
}
