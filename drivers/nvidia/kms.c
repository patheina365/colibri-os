/* Stage 3: Nvidia's display part ("NVKMS", nvidia-modeset, MIT licence) on Colibri.

   NVKMS is the part of Nvidia's driver that drives the screens: which monitors
   are connected, what they can show (EDID, modes), and later the picture itself.
   On Linux it is a module of its own (nvidia-modeset.ko); its few wishes to the
   system are the nvkms_* functions below (Linux: kernel-open/nvidia-modeset/
   nvidia-modeset-linux.c). Here they are answered with what glue.c already has.

   NVKMS talks to Nvidia's core (the RM) only through nvkms_call_rm, and to its
   users through the "KAPI" function table -- the same table Linux's nvidia-drm uses.

   One thread: Linux runs NVKMS's timers and event work in a kernel thread that
   takes nvkms_lock first, so they never run in the middle of a call into NVKMS.
   Here they wait in a list and run only between calls (kms_pump). */
#include "nvidia-modeset-os-interface.h"
#include "nvkms.h"
#include "nvkms-kapi.h"
#include "nv_stdarg.h"
#include "nvVer.h"                       /* NV_VERSION_STRING */

/* What glue.c offers (same module) */
void *colibri_alloc(NvU64 size);             /* zeroed */
void colibri_free(void *p);
int colibri_vfmt(char *out, int max, const char *f, va_list va);
void colibri_say(const char *line);
NvU64 colibri_now_ns(void);
void colibri_wait_us(NvU64 us);              /* busy wait; the card's interrupts are still served */
void colibri_map_write_combining(NvU64 addr, NvU64 size);   /* (physical = virtual) for the picture: fast writes */
void colibri_between(void);                  /* between two calls: the core's own queued work and timers */
int colibri_gpu(nv_gpu_info_t *info);        /* the card stage 1 found: 1 = there is one */
int colibri_gpu_open(void);                  /* stage 2 (if it has not run yet): 1 = the card runs */
void rm_kernel_rmapi_op(void *sp, void *ops); /* Nvidia's core: one RM call for NVKMS */

/* Built with -mfunction-return=thunk-extern (like Linux): every "ret" goes through here */
__asm__(".text\n.globl __x86_return_thunk\n.hidden __x86_return_thunk\n__x86_return_thunk:\n ret\n int3\n");

static void kms_say(const char *f, ...) {
    char line[256];
    va_list va;
    va_start(va, f);
    colibri_vfmt(line, sizeof line, f, va);
    va_end(va);
    colibri_say(line);
}

/* --- Settings (Linux: module parameters; these are Linux's defaults) ------------ */
NvBool nvkms_test_fail_alloc_core_channel(enum NvKmsFailAllocCoreChannelMethod m) { (void)m; return NV_FALSE; }
enum NvKmsFrlRateForce nvkms_force_frl_rate(void) { return NVKMS_FRL_RATE_FORCE_NONE; }
NvBool nvkms_conceal_vrr_caps(void) { return NV_FALSE; }
NvBool nvkms_enhanced_pcon_support(void) { return NV_FALSE; }
NvBool nvkms_output_rounding_fix(void) { return NV_TRUE; }
NvBool nvkms_disable_hdmi_frl(void) { return NV_FALSE; }
NvBool nvkms_disable_vrr_memclk_switch(void) { return NV_FALSE; }
NvBool nvkms_hdmi_deepcolor(void) { return NV_TRUE; }
NvU32 nvkms_max_output_color_bpc(void) { return 10; }
NvBool nvkms_opportunistic_display_sync(void) { return NV_TRUE; }
enum NvKmsDebugForceColorSpace nvkms_debug_force_color_space(void) { return NVKMS_DEBUG_FORCE_COLOR_SPACE_NONE; }
NvBool nvkms_enable_overlay_layers(void) { return NV_TRUE; }
NvBool nvkms_opportunistic_flip_sync(void) { return NV_TRUE; }
NvBool nvkms_debug_logging(void) { return NV_FALSE; }
NvBool nvkms_allow_write_combining(void) { return NV_TRUE; }
NvBool nvkms_kernel_supports_syncpts(void) { return NV_FALSE; }     /* (Tegra only) */
NvBool nvkms_syncpt_op(enum NvKmsSyncPtOp op, NvKmsSyncPtOpParams *p) { (void)op; (void)p; return NV_FALSE; }
void nvkms_extcon_report_hdmi(NvBool state) { (void)state; }
void nvkms_extcon_report_hdmi_audio(NvBool state) { (void)state; }
struct nvkms_backlight_device *nvkms_register_backlight(NvU32 gpu_id, NvU32 display_id, void *drv_priv,
                                                        NvU32 current_brightness) {
    (void)gpu_id; (void)display_id; (void)drv_priv; (void)current_brightness;
    return 0;                                /* (laptop screens: later) */
}
void nvkms_unregister_backlight(struct nvkms_backlight_device *bd) { (void)bd; }
NvBool nvkms_fd_is_nvidia_chardev(int fd) { (void)fd; return NV_FALSE; }   /* no /dev/nvidia* files */
void *nvkms_get_per_open_data(int fd) { (void)fd; return 0; }

/* --- Memory, text, time ------------------------------------------------------------ */
void *nvkms_alloc(size_t size, NvBool zero) { (void)zero; return colibri_alloc(size); }
void nvkms_free(void *p, size_t size) { (void)size; colibri_free(p); }
void *nvkms_memset(void *p, NvU8 c, size_t n) { NvU8 *d = p; while (n--) *d++ = c; return p; }
void *nvkms_memcpy(void *d, const void *s, size_t n) { return nvkms_memmove(d, s, n); }
void *nvkms_memmove(void *d, const void *s, size_t n) {
    NvU8 *a = d; const NvU8 *b = s;
    if (a < b) while (n--) *a++ = *b++;
    else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
int nvkms_memcmp(const void *x, const void *y, size_t n) {
    const NvU8 *a = x, *b = y;
    for (; n; n--, a++, b++) if (*a != *b) return *a < *b ? -1 : 1;
    return 0;
}
size_t nvkms_strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
int nvkms_strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}
/* Kernel callers only (KAPI): "user" addresses are ordinary ones */
int nvkms_copyin(void *k, NvU64 u, size_t n) { nvkms_memcpy(k, (const void *)(NvUPtr)u, n); return 0; }
int nvkms_copyout(NvU64 u, const void *k, size_t n) { nvkms_memcpy((void *)(NvUPtr)u, k, n); return 0; }
int nvkms_vsnprintf(char *s, size_t size, const char *f, va_list ap) { return colibri_vfmt(s, (int)size, f, ap); }
int nvkms_snprintf(char *s, size_t size, const char *f, ...) {
    va_list va; int n;
    va_start(va, f); n = colibri_vfmt(s, (int)size, f, va); va_end(va);
    return n;
}
void nvkms_log(const int level, const char *gpu, const char *msg) {
    static const char *const kind[] = { "", "warning: ", "error: " };
    kms_say("NVKMS: %s%s%s%s", level >= 0 && level <= 2 ? kind[level] : "", gpu ? gpu : "", gpu ? " " : "", msg);
}
void nvkms_dump_stack(void) {}
NvU64 nvkms_get_usec(void) { return colibri_now_ns() / 1000; }
void nvkms_usleep(NvU64 usec) { colibri_wait_us(usec); }
void nvkms_yield(void) { colibri_wait_us(0); }

/* --- Locks: one thread, so a semaphore only counts ------------------------------ */
struct nvkms_sema_t { int count; };
nvkms_sema_handle_t *nvkms_sema_alloc(void) {
    nvkms_sema_handle_t *s = colibri_alloc(sizeof *s);
    if (s) s->count = 1;
    return s;
}
void nvkms_sema_free(nvkms_sema_handle_t *s) { colibri_free(s); }
void nvkms_sema_down(nvkms_sema_handle_t *s) {
    if (s->count <= 0) kms_say("NVKMS: a lock was taken twice (one thread only) -- going on");
    s->count--;
}
void nvkms_sema_up(nvkms_sema_handle_t *s) { s->count++; }
void nvkms_lock_pm_from_kapi(void) {}
void nvkms_unlock_pm_from_kapi(void) {}

/* --- Shared pointers that may die before the timer that holds them --------------- */
struct nvkms_ref_ptr { NvU32 refs; void *ptr; };
struct nvkms_ref_ptr *nvkms_alloc_ref_ptr(void *ptr) {
    struct nvkms_ref_ptr *r = colibri_alloc(sizeof *r);
    if (r) { r->refs = 1; r->ptr = ptr; }
    return r;
}
static void ref_put(struct nvkms_ref_ptr *r) { if (--r->refs == 0) colibri_free(r); }
void nvkms_free_ref_ptr(struct nvkms_ref_ptr *r) { if (r) { r->ptr = 0; ref_put(r); } }
void nvkms_inc_ref(struct nvkms_ref_ptr *r) { r->refs++; }
void *nvkms_dec_ref(struct nvkms_ref_ptr *r) { void *p = r->ptr; ref_put(r); return p; }

/* --- Timers and event work: a list, run between calls ------------------------------ */
struct nvkms_timer_t {
    struct nvkms_timer_t *next;
    nvkms_timer_proc_t *proc;
    void *data;
    NvU32 data32;
    NvU64 due_ns;
    NvBool ref, cancel, complete;
};
static struct nvkms_timer_t *timers;

static struct nvkms_timer_t *timer_add(nvkms_timer_proc_t *proc, void *data, NvU32 data32, NvU64 usec, NvBool ref) {
    struct nvkms_timer_t *t = colibri_alloc(sizeof *t);
    if (!t) return 0;
    t->proc = proc; t->data = data; t->data32 = data32; t->ref = ref;
    t->due_ns = colibri_now_ns() + usec * 1000;
    t->next = timers;
    timers = t;
    return t;
}
nvkms_timer_handle_t *nvkms_alloc_timer(nvkms_timer_proc_t *proc, void *data, NvU32 data32, NvU64 usec) {
    return timer_add(proc, data, data32, usec, NV_FALSE);
}
NvBool nvkms_alloc_timer_with_ref_ptr(nvkms_timer_proc_t *proc, struct nvkms_ref_ptr *r, NvU32 data32, NvU64 usec) {
    nvkms_inc_ref(r);
    if (timer_add(proc, r, data32, usec, NV_TRUE)) return NV_TRUE;
    ref_put(r);
    return NV_FALSE;
}
static int timer_listed(struct nvkms_timer_t *t) {
    struct nvkms_timer_t *x;
    for (x = timers; x; x = x->next) if (x == t) return 1;
    return 0;
}
void nvkms_free_timer(nvkms_timer_handle_t *t) {
    if (!t) return;
    if (timer_listed(t)) t->cancel = NV_TRUE;   /* freed when its turn comes */
    else colibri_free(t);                       /* it already ran */
}

/* Run every timer that is due (once each; new ones wait for the next round) */
static int timers_due(void) {
    struct nvkms_timer_t **p = &timers, *t, *ready = 0;
    NvU64 now = colibri_now_ns();
    int n = 0;
    while ((t = *p) != 0) {
        if (t->cancel || t->due_ns <= now) { *p = t->next; t->next = ready; ready = t; }
        else p = &t->next;
    }
    while ((t = ready) != 0) {
        void *data = t->data;
        ready = t->next;
        if (t->ref) {
            data = nvkms_dec_ref(t->data);
            if (!data) t->cancel = NV_TRUE;
        }
        if (!t->cancel) { t->proc(data, t->data32); t->complete = NV_TRUE; n++; }
        if (t->ref || t->cancel) colibri_free(t);   /* the rest: nvkms_free_timer frees them */
    }
    return n;
}

/* The KAPI's event queue: Linux hands "events waiting" to a kernel thread */
struct nvkms_per_open {
    void *data;                              /* NVKMS's own per-open state */
    struct NvKmsKapiDevice *device;
    NvBool events;
};
#define OPENS 8
static struct nvkms_per_open *opens[OPENS];

void nvkms_event_queue_changed(nvkms_per_open_handle_t *o, NvBool available) {
    if (o) o->events = available;
}

/* Between calls: run due timers and hand waiting events to the KAPI, until all is quiet */
static void kms_pump(void) {
    int round, i, busy;
    for (round = 0; round < 64; round++) {
        colibri_between();
        busy = timers_due();
        for (i = 0; i < OPENS; i++)
            if (opens[i] && opens[i]->events && opens[i]->device) {
                opens[i]->events = NV_FALSE;
                nvKmsKapiHandleEventQueueChange(opens[i]->device);
                busy = 1;
            }
        if (!busy) return;
    }
}

/* --- NVKMS's clients: the KAPI (Linux: also programs through /dev/nvidia-modeset) --- */
struct nvkms_per_open *nvkms_open_from_kapi(struct NvKmsKapiDevice *device) {
    struct nvkms_per_open *o = colibri_alloc(sizeof *o);
    int i;
    if (!o) return 0;
    o->device = device;
    o->data = nvKmsOpen(1, NVKMS_CLIENT_KERNEL_SPACE, o);
    if (!o->data) { colibri_free(o); return 0; }
    for (i = 0; i < OPENS; i++) if (!opens[i]) { opens[i] = o; return o; }
    kms_say("NVKMS: more than %d clients", OPENS);
    nvKmsClose(o->data);
    colibri_free(o);
    return 0;
}
void nvkms_close_from_kapi(struct nvkms_per_open *o) {
    int i;
    if (!o) return;
    for (i = 0; i < OPENS; i++) if (opens[i] == o) opens[i] = 0;
    nvKmsClose(o->data);
    colibri_free(o);
}
NvBool nvkms_ioctl_from_kapi(struct nvkms_per_open *o, NvU32 cmd, void *params, const size_t size) {
    return o && o->data && nvKmsIoctl(o->data, cmd, (NvU64)(NvUPtr)params, size);
}
NvBool nvkms_ioctl_from_kapi_try_pmlock(struct nvkms_per_open *o, NvU32 cmd, void *params, const size_t size) {
    return nvkms_ioctl_from_kapi(o, cmd, params, size);
}

/* --- Nvidia's core ------------------------------------------------------------------- */
void nvkms_call_rm(void *ops) { rm_kernel_rmapi_op(0, ops); }
NvU32 nvkms_enumerate_gpus(nv_gpu_info_t *info) { return colibri_gpu(info) ? 1 : 0; }
NvBool nvkms_open_gpu(NvU32 gpu_id, NvBool reset_aware) {
    nv_gpu_info_t g;
    (void)reset_aware;
    return colibri_gpu(&g) && g.gpu_id == gpu_id && colibri_gpu_open() ? NV_TRUE : NV_FALSE;
}
void nvkms_close_gpu(NvU32 gpu_id, NvBool reset_aware) { (void)gpu_id; (void)reset_aware; }

/* --- Stage 3a: which screens hang on the card, and what they can show (only reads) --- */
static struct NvKmsKapiFunctionsTable kapi = { .versionString = NV_VERSION_STRING };
static struct NvKmsKapiDevice *device;
static int loaded;

static int kms_start(void) {
    nv_gpu_info_t g;
    struct NvKmsKapiAllocateDeviceParams p;
    if (device) return 1;
    if (!loaded) {
        if (!nvKmsModuleLoad()) { kms_say("NVKMS did not start (nvKmsModuleLoad) -- see the lines above"); return 0; }
        if (!nvKmsKapiGetFunctionsTableInternal(&kapi)) {
            kms_say("NVKMS: wrong version (%s)", kapi.versionString);
            return 0;
        }
        loaded = 1;
        kms_pump();
        kms_say("NVKMS started (Nvidia's display part, %s).", NV_VERSION_STRING);
    }
    if (!colibri_gpu(&g)) { kms_say("(No Nvidia card: only NVKMS was started, as a test.)"); return 0; }
    if (!colibri_gpu_open()) { kms_say("Stage 2 did not get the card running -- stop."); return 0; }
    nvkms_memset(&p, 0, sizeof p);
    p.gpuId = g.gpu_id;
    device = kapi.allocateDevice(&p);
    kms_pump();
    if (!device) { kms_say("NVKMS could not open the card's display engine -- see the lines above"); return 0; }
    return 1;
}

/* The monitor's name from its EDID (descriptor 0xFC), or "" */
static void edid_name(const NvU8 *e, NvU32 len, char *out, int max) {
    int d, i, n = 0;
    out[0] = 0;
    if (len < 128) return;
    for (d = 54; d <= 108; d += 18)
        if (!e[d] && !e[d + 1] && e[d + 3] == 0xFC) {
            for (i = 5; i < 18 && e[d + i] != '\n' && n < max - 1; i++) out[n++] = (char)e[d + i];
            while (n && out[n - 1] == ' ') n--;
            out[n] = 0;
            return;
        }
}

#define SHOW_MODES 12
static void show_modes(NvKmsKapiDisplay disp) {
    struct NvKmsKapiDisplayMode m;
    NvBool valid, preferred;
    int i, more, shown = 0, count = 0;
    for (i = 0; i < 512; i++) {
        more = kapi.getDisplayMode(device, disp, (NvU32)i, &m, &valid, &preferred);
        if (more < 0) { kms_say("    (mode %d: error)", i); break; }
        if (!more) break;
        if (!valid) continue;
        count++;
        if (shown < SHOW_MODES || preferred) {
            NvU64 hz100 = m.timings.hTotal && m.timings.vTotal
                ? (NvU64)m.timings.pixelClockHz * 100 / ((NvU64)m.timings.hTotal * m.timings.vTotal) : 0;
            kms_say("    %ux%u  %llu.%02llu Hz%s", m.timings.hVisible, m.timings.vVisible,
                    hz100 / 100, hz100 % 100, preferred ? "  (the monitor's own, best)" : "");
            shown++;
        }
    }
    kms_say("    %d modes in all%s", count, count > shown ? " (not all shown)" : "");
}

int colibri_kms_displays(void) {
    struct NvKmsKapiDeviceResourcesInfo *res;
    struct NvKmsKapiDynamicDisplayParams *dyn;
    NvKmsKapiDisplay disps[16];
    NvU32 i, n = 16, connected = 0;
    char name[16];
    int ok = 0;

    kms_say("Stage 3a: the screens on the card (only reading) ...");
    if (!kms_start()) return -1;
    res = colibri_alloc(sizeof *res);
    dyn = colibri_alloc(sizeof *dyn);
    if (!res || !dyn) { kms_say("No memory -- stop."); goto out; }

    if (!kapi.getDeviceResourcesInfo(device, res)) { kms_say("NVKMS gives no device information -- stop."); goto out; }
    kms_say("The card has %u heads (one picture each), %u sockets; widest picture %u x %u",
            res->numHeads, res->numConnectors, res->caps.maxWidthInPixels, res->caps.maxHeightInPixels);
    for (i = 0; i < res->numConnectors && i < NVKMS_KAPI_MAX_CONNECTORS; i++) {
        struct NvKmsKapiConnectorInfo ci;
        if (kapi.getConnectorInfo(device, res->connectorHandles[i], &ci))
            kms_say("  socket %u: %s", ci.physicalIndex, NvKmsConnectorTypeString(ci.type));
    }

    if (!kapi.getDisplays(device, &n, disps)) { kms_say("NVKMS lists no displays -- stop."); goto out; }
    for (i = 0; i < n; i++) {
        struct NvKmsKapiStaticDisplayInfo si;
        struct NvKmsKapiConnectorInfo ci;
        const char *socket = "?";
        nvkms_memset(&si, 0, sizeof si);
        if (kapi.getStaticDisplayInfo(device, disps[i], &si) &&
            kapi.getConnectorInfo(device, si.connectorHandle, &ci))
            socket = NvKmsConnectorTypeString(ci.type);
        nvkms_memset(dyn, 0, sizeof *dyn);
        dyn->handle = disps[i];
        if (!kapi.getDynamicDisplayInfo(device, dyn)) { kms_say("  display %u (%s): no answer", i, socket); continue; }
        kms_pump();
        if (!dyn->connected) { kms_say("  display %u (%s): nothing plugged in", i, socket); continue; }
        connected++;
        edid_name(dyn->edid.buffer, dyn->edid.bufferSize, name, sizeof name);
        kms_say("  display %u (%s%s): \"%s\"%s%s", i, socket, si.isDpMST ? ", MST" : "",
                name[0] ? name : "no name", dyn->vrrSupported ? ", G-Sync/FreeSync capable" : "",
                dyn->edid.bufferSize ? "" : ", no EDID");
        show_modes(disps[i]);
    }
    kms_say("Stage 3a done: %u screen%s connected.", connected, connected == 1 ? "" : "s");
    ok = 1;
out:
    colibri_free(res);
    colibri_free(dyn);
    kms_pump();
    return ok ? 0 : -1;
}

/* --- Stage 3b: the picture through the card -------------------------------------------
   What Linux's nvidia-drm does for a desktop, in one go: a picture in the card's memory (pitch
   linear, 32 bits a pixel), a surface on it, the display engine taken over from the firmware, and
   one head that shows the surface on the first connected screen -- in the fastest mode of the size
   Colibri draws now (2560 x 1440: 144 Hz instead of the firmware's 60). Any card, any monitor.
   If any step fails, everything made so far goes again and the firmware's picture stays. */
static struct NvKmsKapiMemory *show_mem;
static struct NvKmsKapiSurface *show_surf;
static void *show_cpu;                      /* the picture, mapped for the processor, while it is shown */

static NvU32 mode_hz100(const struct NvKmsKapiDisplayMode *m) {
    return m->timings.hTotal && m->timings.vTotal
        ? (NvU32)((NvU64)m->timings.pixelClockHz * 100 / ((NvU64)m->timings.hTotal * m->timings.vTotal)) : 0;
}

/* The first connected screen: its handle, the head that can drive it, its fastest mode of w x h */
static int show_pick(NvU32 w, NvU32 h, NvKmsKapiDisplay *disp, NvU32 *head, struct NvKmsKapiDisplayMode *mode) {
    struct NvKmsKapiDynamicDisplayParams *dyn = colibri_alloc(sizeof *dyn);
    NvKmsKapiDisplay disps[16];
    NvU32 i, n = 16;
    int found = 0;
    if (!dyn || !kapi.getDisplays(device, &n, disps)) { colibri_free(dyn); return 0; }
    for (i = 0; i < n && !found; i++) {
        struct NvKmsKapiStaticDisplayInfo si;
        struct NvKmsKapiDisplayMode m;
        NvBool valid, preferred;
        NvU32 best = 0, k;
        int more, j, took_preferred = 0;
        nvkms_memset(dyn, 0, sizeof *dyn);
        dyn->handle = disps[i];
        if (!kapi.getDynamicDisplayInfo(device, dyn) || !dyn->connected) continue;
        nvkms_memset(&si, 0, sizeof si);
        if (!kapi.getStaticDisplayInfo(device, disps[i], &si) || !si.headMask) continue;
        for (j = 0; j < 512; j++) {
            more = kapi.getDisplayMode(device, disps[i], (NvU32)j, &m, &valid, &preferred);
            if (more <= 0) break;
            if (!valid || m.timings.hVisible != w || m.timings.vVisible != h) continue;
            if (preferred) { best = mode_hz100(&m); *mode = m; took_preferred = 1; continue; }   /* the monitor's own: first choice */
            if (took_preferred || mode_hz100(&m) <= best) continue;                                /* else the fastest of that size */
            best = mode_hz100(&m);
            *mode = m;
        }
        if (!best) { kms_say("  display %u: no mode of %u x %u", i, w, h); continue; }
        for (k = 0; k < 32 && !(si.headMask & (1u << k)); k++) {}
        *disp = disps[i];
        *head = k;
        found = 1;
    }
    colibri_free(dyn);
    kms_pump();
    return found;
}

static void show_undo(int owned) {
    if (show_surf) kapi.destroySurface(device, show_surf);
    if (show_mem) kapi.freeMemory(device, show_mem);
    show_surf = 0;
    show_mem = 0;
    if (owned) kapi.releaseOwnership(device);
    kms_pump();
}

int colibri_kms_show(NvU32 w, NvU32 h, NvU64 *addr, NvU32 *pitch_out, NvU32 *hz100) {
    struct NvKmsKapiAllocateMemoryParams mp;
    struct NvKmsKapiCreateSurfaceParams sp;
    struct NvKmsKapiRequestedModeSetConfig *cfg;
    struct NvKmsKapiModeSetReplyConfig *reply;
    struct NvKmsKapiHeadRequestedConfig *hc;
    struct NvKmsKapiLayerRequestedConfig *lc;
    struct NvKmsKapiDisplayMode mode;
    NvKmsKapiDisplay disp = 0;
    NvU32 head = 0, pitch = (w * 4 + 255) & ~255u;
    NvU8 compress = 0;
    void *cpu = 0;
    int owned = 0, ok = 0;

    kms_say("Stage 3b: the picture through the card ...");
    if (!kms_start()) return -1;
    if (show_surf) { kms_say("The picture already goes through the card."); return -1; }
    if (!show_pick(w, h, &disp, &head, &mode)) { kms_say("No connected screen can show %u x %u -- the picture stays as it is.", w, h); return -1; }
    kms_say("  screen found: head %u, %u x %u at %u.%02u Hz", head, w, h, mode_hz100(&mode) / 100, mode_hz100(&mode) % 100);

    nvkms_memset(&mp, 0, sizeof mp);
    mp.layout = NvKmsSurfaceMemoryLayoutPitch;
    mp.type = NVKMS_KAPI_ALLOCATION_TYPE_SCANOUT;
    mp.size = ((NvU64)pitch * h + 0x1FFFFF) & ~0x1FFFFFull;  /* whole 2 MB blocks: the processor maps it in those (write-combining) */
    mp.useVideoMemory = NV_TRUE;
    mp.noDisplayCaching = NV_TRUE;                          /* the processor writes into it while it is shown (like
                                                               nvidia-drm's dumb buffers): without, the display engine
                                                               keeps its first picture -- black -- and never looks again */
    mp.compressible = &compress;
    if (!(show_mem = kapi.allocateMemory(device, &mp))) { kms_say("  no room for the picture in the card's memory"); goto out; }
    if (!kapi.mapMemory(device, show_mem, NVKMS_KAPI_MAPPING_TYPE_KERNEL, &cpu) || !cpu) {
        kms_say("  the picture's memory cannot be reached from the processor"); goto out;
    }
    if (!((NvU64)(NvUPtr)cpu & 0x1FFFFF))                       /* the processor writes the whole picture each time: fast; */
        colibri_map_write_combining((NvU64)(NvUPtr)cpu, mp.size);   /* (only whole blocks of its own, nothing else in them) */
    else kms_say("  (the picture does not start on a 2 MB block: it stays uncached, slower)");
    {                                                         /* does what the processor writes arrive? (one look, logged) */
        volatile NvU32 *px = (volatile NvU32 *)cpu;
        NvU32 back;
        px[0] = 0x12345678u;
        back = px[0];
        kms_say("  picture memory at %llx, pitch %u: %s", (NvU64)(NvUPtr)cpu, pitch,
                back == 0x12345678u ? "the processor reaches it" : "what is written does NOT come back");
    }
    {                                                         /* four bars until Colibri draws: is our picture what the screen shows? */
        static const NvU32 bar[4] = {0xFF0000u, 0x00FF00u, 0x0000FFu, 0xFFFFFFu};
        NvU32 x, y;
        for (y = 0; y < h; y++) {
            volatile NvU32 *row = (volatile NvU32 *)((NvU8 *)cpu + (NvU64)y * pitch);
            for (x = 0; x < w; x++) row[x] = bar[x * 4 / w];
        }
    }

    nvkms_memset(&sp, 0, sizeof sp);
    sp.planes[0].memory = show_mem;
    sp.planes[0].offset = 0;
    sp.planes[0].pitch = pitch;
    sp.width = w;
    sp.height = h;
    sp.format = NvKmsSurfaceMemoryFormatX8R8G8B8;
    if (!(show_surf = kapi.createSurface(device, &sp))) { kms_say("  NVKMS did not take the picture as a surface"); goto out; }

    if (!kapi.grabOwnership(device)) { kms_say("  the display engine could not be taken over from the firmware"); goto out; }
    owned = 1;
    kms_pump();

    cfg = colibri_alloc(sizeof *cfg);
    reply = colibri_alloc(sizeof *reply);
    if (!cfg || !reply) { colibri_free(cfg); colibri_free(reply); kms_say("  no memory"); goto out; }
    cfg->headsMask = 1u << head;
    hc = &cfg->headRequestedConfig[head];
    hc->modeSetConfig.bActive = NV_TRUE;
    hc->modeSetConfig.numDisplays = 1;
    hc->modeSetConfig.displays[0] = disp;
    hc->modeSetConfig.mode = mode;
    hc->modeSetConfig.olutFpNormScale = NVKMS_OLUT_FP_NORM_SCALE_DEFAULT;   /* the output at full strength: 0 (the
                                                           zero of a fresh config) scaled every pixel to black. A full mode
                                                           set always sends it on cards with an output LUT (RTX 20 on),
                                                           as nvidia-drm's fresh state has it */
    hc->flags.activeChanged = NV_TRUE;
    hc->flags.displaysChanged = NV_TRUE;
    hc->flags.modeChanged = NV_TRUE;
    lc = &hc->layerRequestedConfig[NVKMS_KAPI_LAYER_PRIMARY_IDX];
    lc->config.csc = NVKMS_IDENTITY_CSC_MATRIX;             /* colours as they are: all zeros made every colour black */
    lc->config.surface = show_surf;
    lc->config.compParams.compMode = NVKMS_COMPOSITION_BLENDING_MODE_OPAQUE;
    lc->config.compParams.surfaceAlpha = 0xFF;
    lc->config.minPresentInterval = 1;
    lc->config.srcWidth = (NvU16)w;
    lc->config.srcHeight = (NvU16)h;
    lc->config.dstWidth = (NvU16)w;
    lc->config.dstHeight = (NvU16)h;
    lc->flags.surfaceChanged = NV_TRUE;
    lc->flags.srcXYChanged = NV_TRUE;
    lc->flags.srcWHChanged = NV_TRUE;
    lc->flags.dstXYChanged = NV_TRUE;
    lc->flags.dstWHChanged = NV_TRUE;
    lc->flags.cscChanged = NV_TRUE;                         /* (like nvidia-drm: every part of the layer is new) */
    lc->flags.inputTfChanged = NV_TRUE;
    lc->flags.outputTfChanged = NV_TRUE;
    lc->flags.inputColorSpaceChanged = NV_TRUE;
    lc->flags.inputColorRangeChanged = NV_TRUE;
    lc->flags.hdrMetadataChanged = NV_TRUE;
    lc->flags.matrixOverridesChanged = NV_TRUE;
    lc->flags.ilutChanged = NV_TRUE;
    lc->flags.tmoChanged = NV_TRUE;
    lc->flags.precompColorPassthroughChanged = NV_TRUE;
    ok = kapi.applyModeSetConfig(device, cfg, reply, NV_TRUE) ? 1 : 0;
    kms_say("  mode set: %s, flip result %d (0 = fine)", ok ? "yes" : "no", (int)reply->flipResult);
    colibri_free(cfg);
    colibri_free(reply);
    kms_pump();
    if (!ok) { kms_say("  the screen did not take the new mode"); goto out; }
    kms_say("  four coloured bars on the screen now (red, green, blue, white) for 5 seconds ...");
    {
        NvU64 until = colibri_now_ns() + 5000000000ull;
        while (colibri_now_ns() < until) { colibri_wait_us(20000); kms_pump(); }
    }

    show_cpu = cpu;
    *addr = (NvU64)(NvUPtr)cpu;
    *pitch_out = pitch;
    *hz100 = mode_hz100(&mode);
    kms_say("Stage 3b done: the picture goes through the card, %u x %u at %u.%02u Hz.", w, h, *hz100 / 100, *hz100 % 100);
    return 0;
out:
    if (cpu) kapi.unmapMemory(device, show_mem, NVKMS_KAPI_MAPPING_TYPE_KERNEL, cpu);
    show_undo(owned);
    kms_say("Stage 3b stopped -- the firmware's picture stays.");
    return -1;
}

/* The screen back to the firmware's picture (the emergency console wants a picture that needs no driver):
   giving up the display engine makes NVKMS show the firmware's picture again (its console restore). */
int colibri_kms_hide(void) {
    if (!show_surf) return 0;                           /* (nothing shown) */
    if (show_cpu) kapi.unmapMemory(device, show_mem, NVKMS_KAPI_MAPPING_TYPE_KERNEL, show_cpu);
    show_cpu = 0;
    show_undo(1);
    kms_say("Stage 3b undone: the firmware's picture is back.");
    return 0;
}
