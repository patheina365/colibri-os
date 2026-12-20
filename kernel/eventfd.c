/* Colibri OS -- eventfd: a counter one can wait on, as a file (Linux eventfd2).

   Many Linux programs wake their own threads or event loops with it (GLib and
   so every GTK program, Firefox, Chromium, systemd's libraries ...):
     write(8 bytes)  adds a number to the counter
     read(8 bytes)   gives the counter and sets it to 0 (with EFD_SEMAPHORE: gives 1, takes 1 away)
     poll / epoll    readable while the counter is not 0
   A read at 0 waits (or -EAGAIN with EFD_NONBLOCK), like a write that would overflow.
   It is a device without a name (chardev.c), so dup, fork, poll and epoll know it already. */

#define EFD_SEMAPHORE 1
#define EFD_MAX 0xFFFFFFFFFFFFFFFEull                /* the largest counter */

typedef struct { u64 count; int semaphore; } EventFd;

static CharDev eventfd_dev;

static i64 efd_read(CharDev *d, void *ctx, u8 *buf, u64 n) {
    EventFd *e = (EventFd *)ctx;
    u64 now, give;
    if (n < 8) return -C_EINVAL;
    do {
        now = __atomic_load_n(&e->count, __ATOMIC_ACQUIRE);
        if (!now) return chardev_later(d, ctx);       /* nothing yet: wait (or -EAGAIN) */
        give = e->semaphore ? 1 : now;
    } while (!__atomic_compare_exchange_n(&e->count, &now, now - give, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    memcpy(buf, &give, 8);
    return 8;
}

static i64 efd_write(CharDev *d, void *ctx, const u8 *buf, u64 n) {
    EventFd *e = (EventFd *)ctx;
    u64 add, now;
    if (n < 8) return -C_EINVAL;
    memcpy(&add, buf, 8);
    if (add == ~0ull) return -C_EINVAL;
    do {
        now = __atomic_load_n(&e->count, __ATOMIC_ACQUIRE);
        if (add > EFD_MAX - now) return chardev_later(d, ctx);   /* would overflow: wait until someone reads */
    } while (!__atomic_compare_exchange_n(&e->count, &now, now + add, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    return 8;
}

static int efd_poll(CharDev *d, void *ctx) {
    u64 now = __atomic_load_n(&((EventFd *)ctx)->count, __ATOMIC_ACQUIRE);
    return (now ? 1 : 0) | (now < EFD_MAX ? 4 : 0);
}

static void efd_close(CharDev *d, void *ctx) { kfree(ctx); }

static CharDev eventfd_dev = {.name = "eventfd", .read = efd_read, .write = efd_write, .poll = efd_poll, .close = efd_close};

/* eventfd2(initval, flags): flags EFD_SEMAPHORE, EFD_NONBLOCK (= O_NONBLOCK), EFD_CLOEXEC (= O_CLOEXEC) */
static i64 eventfd_new(u64 initval, u64 flags) {
    EventFd *e;
    int fd = fd_free();
    if (flags & ~(u64)(EFD_SEMAPHORE | O_NONBLOCK_ | LX_O_CLOEXEC)) return -C_EINVAL;
    if (fd == MAX_FILES) return -C_EMFILE;
    if (!(e = (EventFd *)kmalloc(sizeof(EventFd)))) return -C_ENOMEM;
    e->count = (u32)initval;
    e->semaphore = (flags & EFD_SEMAPHORE) != 0;
    memset(&current->files[fd], 0, sizeof(OpenFile));
    current->files[fd].chr = chardev_open_nameless(&eventfd_dev, e);
    if (!current->files[fd].chr) { kfree(e); return -C_ENFILE; }
    current->files[fd].used = 1;
    current->files[fd].flags = C_O_RDWR | (int)(flags & (O_NONBLOCK_ | LX_O_CLOEXEC));
    return fd;
}
