/* Colibri OS -- programs talk to the Nvidia card: /dev/nvidiactl and /dev/nvidia0.

   Nvidia's Vulkan and OpenGL for Linux (libGLX_nvidia, libnvidia-glcore) open these files and send
   ioctls, map memory with mmap and wait with poll -- the same on Colibri as on Linux. The driver module
   answers (drivers/nvidia/glue.c: file_open, file_ioctl ...); here they are handed over:

     ioctl   the program's arguments are copied in, the request waits for the driver's worker (one at a
             time: Nvidia's core is not built for two), the answer is copied back. Meanwhile the program
             waits (chardev_later) and the worker wakes it when it is done. Pointers inside the arguments
             (Nvidia's core follows them with os_memcpy_from_user) are read through the program's own
             page tables (program_copy).
     mmap    the page the driver names (system memory or the card's), with its memory type
     poll    an event waits
     close   later, on the worker

   The devices appear when the driver has started the card (sudo gpu nvidia start). */

#define NVF_CLOSES 64
#define NV_ESC_XFER (200 + 11)                  /* NV_ESC_IOCTL_XFER_CMD: big arguments behind a pointer */
#define NV_IOCTL_MAX 16384                      /* NV_ABSOLUTE_MAX_IOCTL_SIZE */

typedef struct { void *file; int minor, dead; } NvOpen;   /* dead: closed while its request runs (the worker frees it) */

static struct {
    volatile int state;                         /* 0 free, 1 for the worker, 2 done */
    NvOpen *owner;
    Thread *thread;
    Process *proc;
    u32 cmd, size;
    u64 user;                                   /* where the arguments are in the program */
    u8 *buf;
    int ret;
} nvf_req;
static void *nvf_closes[NVF_CLOSES];
static volatile int nvf_close_n;
static int nvf_ready;

static int copy_from_user(u64 *pml4, u64 src, u8 *dst, u64 n);
static int nvf_is_ours(CharDev *d);

/* --- for the module (on the worker, during a request) ------------------------------------------- */
static SYSV nvb_u32 nvc_program_copy(void *kernel, nvb_u64 program, nvb_u64 n, nvb_u32 to_program) {
    Process *p = nvf_req.proc;
    u64 f;
    int ok;
    if (!p || !n) return n ? 1 : 0;
    f = irq_save();                             /* (the program's other threads may change its memory meanwhile) */
    ok = to_program ? vm_poke(p->vm, program, kernel, n) : copy_from_user(p->pml4, program, kernel, n);
    irq_restore(f);
    return ok ? 0 : 1;
}

static SYSV void *nvc_program_file(nvb_u32 fd) {
    Process *p = nvf_req.proc;
    NvOpen *o = 0;
    u64 f = irq_save();
    if (p && fd < MAX_FILES && p->files[fd].used && p->files[fd].chr && nvf_is_ours(p->files[fd].chr->dev))
        o = p->files[fd].chr->ctx;
    irq_restore(f);
    if (!o) return 0;
    if (!o->file) o->file = nv_mod->file_open((nvb_u32)o->minor);   /* (an fd opened only to be mapped) */
    return o->file;
}

/* --- the worker's part ----------------------------------------------------------------------------- */
static int nvf_pending(void) { return nvf_req.state == 1 || nvf_close_n > 0; }
static int nvf_open_n;                                  /* the card's files open now */
static int nvf_serving(void) { return nvf_open_n > 0 && nv_mod && nv_mod->service && nv_state != C_GPU_OFF; }

static void nv_call_file_ioctl(void) { nv_ret = nv_mod->file_ioctl(((NvOpen *)nvf_req.owner)->file, nvf_req.cmd, nvf_req.buf, nvf_req.size); }
static void *nvf_closing;
static void nv_call_file_close(void) { nv_mod->file_close(nvf_closing); nv_ret = 0; }

static void nvf_work(void) {
    while (nvf_close_n > 0) {
        u64 f = irq_save();
        nvf_closing = nvf_close_n > 0 ? nvf_closes[--nvf_close_n] : 0;
        irq_restore(f);
        if (nvf_closing && nv_mod) nv_call(nv_call_file_close);
    }
    if (nvf_req.state == 1) {
        u64 f = irq_save();
        NvOpen *o = nvf_req.owner;                      /* (taken with the lock: a close sees the request running) */
        irq_restore(f);
        if (!o->file) o->file = nv_mod->file_open((nvb_u32)o->minor);
        nvf_req.ret = !o->file ? -C_ENODEV : nv_call(nv_call_file_ioctl);
        f = irq_save();
        nvf_req.state = 2;
        if (o->dead) {                                  /* its program closed the file meanwhile (it died): the file
                                                           goes now, after the driver is done with it */
            if (o->file && nvf_close_n < NVF_CLOSES) nvf_closes[nvf_close_n++] = o->file;
            nvf_req.owner = 0;
            kfree(o);
            nvf_open_n--;
        } else if (nvf_req.thread && nvf_req.thread->state == TS_WAITING) { nvf_req.thread->wake = 0; nvf_req.thread->state = TS_READY; }
        irq_restore(f);
    }
}

/* --- the devices (system calls, with the kernel lock) -------------------------------------------- */
static int nvf_open(CharDev *d, int flags, void **ctx) {
    NvOpen *o;
    (void)flags;
    if (!nv_mod || nv_state == C_GPU_OFF) return -C_ENODEV;
    if (!(o = kmalloc(sizeof(NvOpen)))) return -C_ENOMEM;
    o->file = 0;
    o->dead = 0;
    nvf_open_n++;
    o->minor = (int)d->minor;
    *ctx = o;
    return 0;
}

static void nvf_close(CharDev *d, void *ctx) {
    NvOpen *o = ctx;
    (void)d;
    if (nvf_req.state == 1 && nvf_req.owner == o) { o->dead = 1; return; }   /* the worker runs its request right now
                                                           (without the lock): it frees o when the driver is done */
    if (o->file && nvf_close_n < NVF_CLOSES) { nvf_closes[nvf_close_n++] = o->file; if (nv_worker) worker_wake(nv_worker); }
    if (nvf_req.owner == o) nvf_req.owner = 0;  /* (an answer nobody fetches: the slot frees below) */
    kfree(o);
    nvf_open_n--;
}

static i64 nvf_ioctl(CharDev *d, void *ctx, u64 cmd, u64 arg) {
    NvOpen *o = ctx;
    u32 nr = (u32)cmd & 0xFF, size = (u32)(cmd >> 16) & 0x3FFF;
    u64 user = arg;
    u8 *buf;
    if (((cmd >> 8) & 0xFF) != 'F') return -C_ENOTTY;
    if (nvf_req.state == 2 && !nvf_req.owner) {          /* an answer whose file was closed meanwhile */
        kfree(nvf_req.buf);
        nvf_req.buf = 0;
        nvf_req.state = 0;
    }
    if (nvf_req.state == 2 && nvf_req.owner == o && nvf_req.thread == cur) {   /* our answer: back to the program */
        int ret = nvf_req.ret;
        static int told;
        if (nvf_req.size && !vm_poke(current->vm, nvf_req.user, nvf_req.buf, nvf_req.size)) ret = -C_EFAULT;
        if (ret < 0 && told < 60) { told++; klog("Nvidia: %s's request %u (%u bytes) failed: %d", current->name, nvf_req.cmd, nvf_req.size, ret); }
        kfree(nvf_req.buf);
        nvf_req.buf = 0;
        nvf_req.state = 0;
        return ret;
    }
    if (nvf_req.state != 0) return chardev_later(d, ctx);
    if (nr == NV_ESC_XFER) {                    /* { u32 cmd, u32 size, u64 ptr } */
        u8 x[16];
        if (size < 16 || !copy_from_user(current->pml4, arg, x, 16)) return -C_EFAULT;
        nr = *(u32 *)x;
        size = *(u32 *)(x + 4);
        user = *(u64 *)(x + 8);
    }
    if (size > NV_IOCTL_MAX) return -C_EINVAL;
    if (!(buf = kmalloc(size ? size : 1))) return -C_ENOMEM;
    if (size && !copy_from_user(current->pml4, user, buf, size)) { kfree(buf); return -C_EFAULT; }
    nvf_req.owner = o;
    nvf_req.thread = cur;
    nvf_req.proc = current;
    nvf_req.cmd = nr;
    nvf_req.size = size;
    nvf_req.user = user;
    nvf_req.buf = buf;
    nvf_req.state = 1;
    if (nv_worker) worker_wake(nv_worker);
    return chardev_later(d, ctx);
}

static i64 nvf_mmap_page(CharDev *d, void *ctx, u64 off, u64 *phys, int *cache) {
    NvOpen *o = ctx;
    nvb_u64 p = 0;
    nvb_u32 c = 2;
    (void)d;
    if (!o->file || nv_mod->file_page(o->file, off, &p, &c) != 0) return -C_EINVAL;
    *phys = p;
    *cache = c == 0 ? CD_CACHE_WB : c == 1 ? CD_CACHE_WC : CD_CACHE_UC;
    return 0;
}

static int nvf_poll(CharDev *d, void *ctx) {
    NvOpen *o = ctx;
    (void)d;
    return 4 | (o->file && nv_mod->file_poll(o->file) ? 1 : 0);
}

static CharDev nvf_ctl = {.name = "nvidiactl", .major = 195, .minor = 255, .open = nvf_open, .close = nvf_close,
                          .ioctl = nvf_ioctl, .mmap_page = nvf_mmap_page, .poll = nvf_poll};
static CharDev nvf_card = {.name = "nvidia0", .major = 195, .minor = 0, .open = nvf_open, .close = nvf_close,
                           .ioctl = nvf_ioctl, .mmap_page = nvf_mmap_page, .poll = nvf_poll};
static int nvf_is_ours(CharDev *d) { return d == &nvf_ctl || d == &nvf_card; }

/* (the worker, once the card runs) */
static void nvf_devices(void) {
    u64 f;
    if (nvf_ready) return;
    f = irq_save();
    nvf_ready = 1;
    chardev_register(&nvf_ctl);
    chardev_register(&nvf_card);
    irq_restore(f);
}

/* /proc/driver/nvidia/version and params (procfs.c) */
static u64 nvf_proc(const char *name, char *out, u64 max) {
    if (!nv_mod || !nvf_ready) return 0;
    return nv_mod->proc_text(name, out, (nvb_u32)max);
}
static u64 proc_nvidia_version(char *out, u64 max) { return nvf_proc("version", out, max); }
static u64 proc_nvidia_params(char *out, u64 max) { return nvf_proc("params", out, max); }
static u64 proc_nvidia_numa(char *out, u64 max) { return nvf_proc("numa", out, max); }
static u64 proc_nvidia_info(char *out, u64 max) { return nvf_proc("information", out, max); }
/* /sys/module/nvidia/initstate: "live" once the card runs (Nvidia's libraries look here first) */
static u64 proc_nvidia_initstate(char *out, u64 max) { return nvf_ready && max > 5 ? (u64)format(out, (int)max, "live\n") : 0; }
