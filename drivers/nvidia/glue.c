/* Colibri translation layer for Nvidia's open driver core.

   Nvidia's core (nv-kernel.o, 14 MB, built from extern.nosync/
   open-gpu-kernel-modules) never talks to an operating system directly: it
   calls ~400 functions named os_* / nv_* ("give me memory", "read the PCI
   config", "wait 10 microseconds"). On Linux, Nvidia's kernel-open/ folder
   answers them. Here this file does, with what Colibri offers through the
   bridge (bridge.h). Every function the core wants and this file does not
   have gets a placeholder (stubs.c, made by make_stubs.py at build time):
   it says once in the log that it was asked for, and answers "not supported".
   That way the log tells exactly which "shelf" is still missing.

   Colibri runs us in one worker thread, beside everything else. There is never
   a second thread in here, so locks only have to exist, not to wait. */

#define NV_DEFINE_REGISTRY_KEY_TABLE        /* nv-reg.h: define the NVreg_* values and nv_parms[] here */
#define NV_FIRMWARE_FOR_NAME(name) name     /* nv-firmware.h: the file name alone (Colibri: /drivers/nvidia/firmware/) */
#include <nv.h>
#include <nv-priv.h>
#include <os-interface.h>
#include <osapi.h>
#include <nv-reg.h>
#include <nvUnixVersion.h>
#include <nv-gpu-info.h>
#include <stdarg.h>
#include "bridge.h"

static const NvColibri *C;

/* --- Memory functions the compiler may use by itself --------------------- */
void *memcpy(void *d, const void *s, unsigned long n) {
    unsigned char *a = d; const unsigned char *b = s;
    while (n--) *a++ = *b++;
    return d;
}
void *memmove(void *d, const void *s, unsigned long n) {
    unsigned char *a = d; const unsigned char *b = s;
    if (a < b) while (n--) *a++ = *b++;
    else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
void *memset(void *d, int c, unsigned long n) {
    unsigned char *a = d;
    while (n--) *a++ = (unsigned char)c;
    return d;
}
int memcmp(const void *x, const void *y, unsigned long n) {
    const unsigned char *a = x, *b = y;
    for (; n; n--, a++, b++) if (*a != *b) return *a - *b;
    return 0;
}

/* --- Text: a small printf ----------------------------------------------- */
static int put(char *o, int max, int n, char c) { if (n < max - 1) o[n] = c; return n + 1; }

static int vfmt(char *o, int max, const char *f, va_list va) {
    int n = 0;
    for (; *f; f++) {
        int left = 0, zero = 0, plus = 0, space = 0, alt = 0, width = 0, prec = -1, lng = 0, i, len, neg = 0;
        char buf[72], *s, conv;
        unsigned long long v = 0;
        if (*f != '%') { n = put(o, max, n, *f); continue; }
        for (f++;; f++) {
            if (*f == '-') left = 1; else if (*f == '0') zero = 1; else if (*f == '+') plus = 1;
            else if (*f == ' ') space = 1; else if (*f == '#') alt = 1; else break;
        }
        if (*f == '*') { width = va_arg(va, int); if (width < 0) { left = 1; width = -width; } f++; }
        else while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0';
        if (*f == '.') {
            f++; prec = 0;
            if (*f == '*') { prec = va_arg(va, int); f++; }
            else while (*f >= '0' && *f <= '9') prec = prec * 10 + *f++ - '0';
        }
        while (*f == 'l' || *f == 'h' || *f == 'z' || *f == 'j' || *f == 't' || *f == 'L' || *f == 'q') {
            if (*f == 'l' || *f == 'z' || *f == 'j' || *f == 't' || *f == 'q' || *f == 'L') lng++;
            f++;
        }
        conv = *f;
        if (!conv) break;
        s = buf; len = 0;
        switch (conv) {
        case 'd': case 'i': {
            long long x = lng ? va_arg(va, long long) : va_arg(va, int);
            if (x < 0) { neg = 1; v = (unsigned long long)-x; } else v = (unsigned long long)x;
            goto number10;
        }
        case 'u': v = lng ? va_arg(va, unsigned long long) : va_arg(va, unsigned int);
        number10:
            do { buf[len++] = (char)('0' + v % 10); v /= 10; } while (v);
            break;
        case 'x': case 'X': case 'p': case 'o': {
            const char *dig = conv == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            unsigned base = conv == 'o' ? 8 : 16;
            if (conv == 'p') { v = (unsigned long long)va_arg(va, void *); alt = 1; }
            else v = lng ? va_arg(va, unsigned long long) : va_arg(va, unsigned int);
            do { buf[len++] = dig[v % base]; v /= base; } while (v);
            if (alt && base == 16) { buf[len++] = conv == 'X' ? 'X' : 'x'; buf[len++] = '0'; }
            break;
        }
        case 'c': buf[len++] = (char)va_arg(va, int); break;
        case 's':
            s = va_arg(va, char *);
            if (!s) s = "(null)";
            for (len = 0; s[len] && (prec < 0 || len < prec); len++) ;
            if (!left) for (i = len; i < width; i++) n = put(o, max, n, ' ');
            for (i = 0; i < len; i++) n = put(o, max, n, s[i]);
            if (left) for (i = len; i < width; i++) n = put(o, max, n, ' ');
            continue;
        case '%': n = put(o, max, n, '%'); continue;
        default: n = put(o, max, n, '%'); n = put(o, max, n, conv); continue;
        }
        if (conv != 'c') {
            /* digits are in buf backwards */
            int digits = len, pad;
            char sign = neg ? '-' : plus ? '+' : space ? ' ' : 0;
            if (prec > digits) digits = prec;
            pad = width - digits - (sign ? 1 : 0);
            if (!left && !zero) for (i = 0; i < pad; i++) n = put(o, max, n, ' ');
            if (sign) n = put(o, max, n, sign);
            if (!left && zero) for (i = 0; i < pad; i++) n = put(o, max, n, '0');
            for (i = len; i < digits; i++) n = put(o, max, n, '0');
            for (i = len - 1; i >= 0; i--) n = put(o, max, n, buf[i]);
            if (left) for (i = 0; i < pad; i++) n = put(o, max, n, ' ');
        } else {
            for (i = 1; i < width && !left; i++) n = put(o, max, n, ' ');
            n = put(o, max, n, buf[0]);
            for (i = 1; i < width && left; i++) n = put(o, max, n, ' ');
        }
    }
    if (max > 0) o[n < max ? n : max - 1] = 0;
    return n;
}

/* Everything Nvidia prints is collected line by line into the system log */
static char line_buf[256];
static int line_n;
static void print_text(const char *s) {
    for (; *s; s++) {
        if (*s == '\n' || line_n >= (int)sizeof(line_buf) - 1) {
            line_buf[line_n] = 0;
            if (line_n) C->log(line_buf);
            line_n = 0;
            if (*s == '\n') continue;
        }
        line_buf[line_n++] = *s;
    }
}
static void say(const char *f, ...) {
    char b[256];
    va_list va;
    va_start(va, f); vfmt(b, sizeof(b), f, va); va_end(va);
    print_text(b);
    print_text("\n");
}

/* placeholders (stubs.c) report here, once each */
void colibri_nv_wants(const char *name, int *told) {
    if (*told) return;
    *told = 1;
    say("NV wants %s -- not built yet", name);
}

static NvU32 print_level = NV_DBG_WARNINGS;     /* only warnings and errors */

int nv_printf(NvU32 level, const char *f, ...) {
    char b[512];
    va_list va;
    if (level < print_level) return 0;
    va_start(va, f); vfmt(b, sizeof(b), f, va); va_end(va);
    print_text(b);
    return 0;
}
void out_string(const char *s) { print_text(s); }
NvS32 os_snprintf(char *b, NvU32 size, const char *f, ...) {
    va_list va; int n;
    va_start(va, f); n = vfmt(b, (int)size, f, va); va_end(va);
    return n;
}
NvS32 os_vsnprintf(char *b, NvU32 size, const char *f, va_list va) { return vfmt(b, (int)size, f, va); }
NV_STATUS nv_log_error(nv_state_t *nv, NvU32 num, const char *f, va_list va) {
    char b[512];
    (void)nv; (void)num;
    vfmt(b, sizeof(b), f, va);
    print_text(b);
    return NV_OK;
}
void os_dbg_init(void) {}
void os_dbg_set_level(NvU32 level) { (void)level; }
void os_dbg_breakpoint(void) { say("NV: the core asked for a debugger breakpoint"); }
void os_dump_stack(void) {}
void os_bug_check(NvU32 code, const char *text) { say("NV: bug check %u: %s", code, text ? text : ""); }
void os_add_record_for_crashLog(void *p, NvU32 size) { (void)p; (void)size; }
void os_delete_record_for_crashLog(void *p) { (void)p; }

/* --- Memory (the small heap all driver modules share) -------------------------- */
#define HEAP_PAGES_ALLOC(n) C->pages_alloc(n)
#define HEAP_PAGES_FREE(a, n) C->pages_free((NvU64)(a), n)
#define HEAP_BAD(p) say("NV: freeing memory that was never given out (%p)", p)
#include "../heap.h"

NV_STATUS os_alloc_mem(void **addr, NvU64 size) {
    *addr = mem_get(size);
    return *addr ? NV_OK : NV_ERR_NO_MEMORY;
}
void os_free_mem(void *p) { mem_put(p); }
void *os_mem_copy(void *d, const void *s, NvU32 n) { return memmove(d, s, n); }
void *os_mem_set(void *d, NvU8 c, NvU32 n) { return memset(d, c, n); }
NvS32 os_mem_cmp(const NvU8 *a, const NvU8 *b, NvU32 n) { return memcmp(a, b, n); }

NvU64 os_page_size = 4096, os_page_mask = ~0xFFFull, os_max_page_size = 4096;
NvU8 os_page_shift = 12;
NvBool os_cc_enabled, os_cc_sev_snp_enabled, os_cc_sme_enabled, os_cc_snp_vtom_enabled, os_cc_tdx_enabled;
NvBool os_dma_buf_enabled, os_imex_channel_is_supported, os_tdisp_enabled;
nv_cap_t *nvidia_caps_root;

/* "Capabilities": on Linux small files that grant rights (/dev/nvidia-caps).
   Colibri has no such files -- the entries only have to exist. */
nv_cap_t *os_nv_cap_create_dir_entry(nv_cap_t *parent, const char *name, int mode) { (void)parent; (void)name; (void)mode; return mem_get(64); }
nv_cap_t *os_nv_cap_create_file_entry(nv_cap_t *parent, const char *name, int mode) { (void)parent; (void)name; (void)mode; return mem_get(64); }
void os_nv_cap_destroy_entry(nv_cap_t *c) { mem_put(c); }
int os_nv_cap_validate_and_dup_fd(const nv_cap_t *c, int fd) { (void)c; (void)fd; return -1; }
void os_nv_cap_close_fd(int fd) { (void)fd; }

/* --- Text helpers ------------------------------------------------------------ */
char *os_string_copy(char *d, const char *s) { char *r = d; while ((*d++ = *s++) != 0) continue; return r; }
NvU32 os_string_length(const char *s) { NvU32 n = 0; while (s[n]) n++; return n; }
NvS32 os_string_compare(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}
NvU32 os_strtoul(const char *s, char **end, NvU32 base) {
    NvU32 v = 0;
    while (*s == ' ') s++;
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { s += 2; base = 16; }
    if (base == 0) base = s[0] == '0' ? 8 : 10;
    for (;; s++) {
        int d = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'a' && *s <= 'z' ? *s - 'a' + 10 :
                *s >= 'A' && *s <= 'Z' ? *s - 'A' + 10 : 99;
        if (d >= (int)base) break;
        v = v * base + (NvU32)d;
    }
    if (end) *end = (char *)s;
    return v;
}

/* --- Locks: one thread only -> nobody ever waits ---------------------------
   (Nvidia's own GPU lock keeps its owner itself and loops on its semaphore while another holds it. The only
   other "thread" here is the card's interrupt: it may keep the GPU lock for its second part, the bottom
   half. That part runs at once (irq_poll), and a wait on a semaphore runs one still open, so the loop
   always ends.) */
static void irq_bottom_half(void);
NV_STATUS os_alloc_spinlock(void **l) { *l = mem_get(8); return *l ? NV_OK : NV_ERR_NO_MEMORY; }
void os_free_spinlock(void *l) { mem_put(l); }
NvU64 os_acquire_spinlock(void *l) { (void)l; return 0; }
void os_release_spinlock(void *l, NvU64 flags) { (void)l; (void)flags; }
NV_STATUS os_alloc_mutex(void **l) { *l = mem_get(8); return *l ? NV_OK : NV_ERR_NO_MEMORY; }
void os_free_mutex(void *l) { mem_put(l); }
NV_STATUS os_acquire_mutex(void *l) { (void)l; return NV_OK; }
NV_STATUS os_cond_acquire_mutex(void *l) { (void)l; return NV_OK; }
void os_release_mutex(void *l) { (void)l; }
void *os_alloc_semaphore(NvU32 initial) { (void)initial; return mem_get(8); }
void os_free_semaphore(void *l) { mem_put(l); }
NV_STATUS os_acquire_semaphore(void *l) { (void)l; irq_bottom_half(); return NV_OK; }
NV_STATUS os_cond_acquire_semaphore(void *l) { (void)l; return NV_OK; }
NV_STATUS os_release_semaphore(void *l) { (void)l; return NV_OK; }
void *os_alloc_rwlock(void) { return mem_get(8); }
void os_free_rwlock(void *l) { mem_put(l); }
NV_STATUS os_acquire_rwlock_read(void *l) { (void)l; return NV_OK; }
NV_STATUS os_acquire_rwlock_write(void *l) { (void)l; return NV_OK; }
NV_STATUS os_cond_acquire_rwlock_read(void *l) { (void)l; return NV_OK; }
NV_STATUS os_cond_acquire_rwlock_write(void *l) { (void)l; return NV_OK; }
void os_release_rwlock_read(void *l) { (void)l; }
void os_release_rwlock_write(void *l) { (void)l; }
NvBool os_semaphore_may_sleep(void) { return NV_TRUE; }
/* The card's interrupts. Two ways, Colibri picks by itself:
   - MSI: the card rings the processor. Colibri only counts the rings; whenever the
     core waits (os_delay) we look whether it rang and only then call the core's handler.
   - Asking (polling): call the handler at every wait. For cards without MSI, and
     as the backup: once a millisecond we ask anyway; if that finds work the ring
     never announced (3 times), MSI does not arrive on this PC and we switch to
     asking for good.
   Inside the handler the core sees "interrupt context" and another thread, so its
   locks behave as on Linux: finding the GPU lock busy, it leaves the work for later.
   When the handler asks for its second part (the bottom half), it has taken the GPU lock and keeps it
   until that part is done: so it runs right away. (It ran only after the core's step before, and a step
   that waited -- NVKMS reading the screens -- then wanted the GPU lock itself and waited for ever:
   a real RTX 5060, 18.12.) The lock was free when the handler took it, so nobody else holds it now. */
#define IRQ_BACKUP_NS 1000000ull            /* MSI: ask anyway once per millisecond */
#define IRQ_MISSES 3                        /* backup found work the ring did not announce */
static nv_state_t *irq_nv;                  /* the card, from stage 2 on */
static NvU32 irq_vector;                    /* MSI vector, 0 = asking */
static int in_isr, bh_pending, irq_heard, irq_missed;
static NvU64 irq_backup_at;
NvBool os_is_isr(void) { return in_isr ? NV_TRUE : NV_FALSE; }
static void irq_poll(void) {
    NvU32 bottom = 0;
    int rang = 0, handled;
    if (!irq_nv || in_isr) return;
    if (irq_vector) {
        rang = C->msi_check(irq_vector) != 0;
        if (!rang) {
            NvU64 now = C->time_ns();
            if (now < irq_backup_at) return;
            irq_backup_at = now + IRQ_BACKUP_NS;
        }
    }
    in_isr = 1;
    handled = rm_isr(NULL, irq_nv, &bottom);
    in_isr = 0;
    if (handled && bottom) { bh_pending = 1; irq_bottom_half(); }
    if (!irq_vector || !handled) return;
    if (rang && !irq_heard) { irq_heard = 1; say("Interrupts: the card rings (MSI) -- in use"); }
    if (!rang && ++irq_missed >= IRQ_MISSES && !irq_heard) {
        irq_vector = 0;
        say("Interrupts: the card's ring does not arrive -- asking it instead (polling)");
    }
}
/* At the start: MSI when the card can, else asking */
static void irq_start(nv_state_t *nv, const NvPciGpu *g) {
    irq_vector = C->msi_on(g->bus, g->dev, g->fn);
    if (irq_vector) nv->flags |= NV_FLAG_USES_MSI;
    say(irq_vector ? "Interrupts: MSI on (vector %u), asking as a backup" : "Interrupts: the card cannot ring -- asking it (polling)", irq_vector);
    irq_heard = irq_missed = 0;
    irq_nv = nv;
}
/* The rest of an interrupt's work (it gives the GPU lock back) */
static void irq_bottom_half(void) {
    if (!irq_nv || !bh_pending) return;
    bh_pending = 0;
    rm_isr_bh(NULL, irq_nv);
}

/* --- Time -------------------------------------------------------------------- */
NvU64 os_get_monotonic_time_ns(void) { return C->time_ns(); }
NvU64 os_get_monotonic_time_ns_hr(void) { return C->time_ns(); }
NvU64 os_get_monotonic_tick_resolution_ns(void) { return 1; }
NV_STATUS os_get_system_time(NvU32 *sec, NvU32 *usec) {      /* the date, as Linux gives it */
    NvU64 t = C->wall_ns();
    *sec = (NvU32)(t / 1000000000ull);
    *usec = (NvU32)(t / 1000 % 1000000);
    return NV_OK;
}
static void timers_run(void);
NV_STATUS os_delay(NvU32 ms) { C->delay_us((NvU64)ms * 1000); irq_poll(); timers_run(); return NV_OK; }
NV_STATUS os_delay_us(NvU32 us) { C->delay_us(us); irq_poll(); return NV_OK; }
NV_STATUS os_schedule(void) { irq_poll(); return NV_OK; }      /* "let others work": here that is the card's interrupt */
NvU64 os_get_cpu_frequency(void) { return 0; }

/* --- Who is asking ----------------------------------------------------------- */
NvU32 os_get_current_process(void) { return 1; }
NvU32 os_get_current_process_flags(void) { return 0; }
void os_get_current_process_name(char *b, NvU32 n) { if (n) os_snprintf(b, n, "colibri"); }
NV_STATUS os_get_current_thread(NvU64 *t) { *t = in_isr ? 2 : 1; return NV_OK; }   /* 2: the interrupt */
NV_STATUS os_get_euid(NvU32 *id) { *id = 0; return NV_OK; }
NvBool os_is_administrator(void) { return NV_TRUE; }
NvBool os_check_access(RsAccessRight r) { (void)r; return NV_TRUE; }
NvU32 os_get_cpu_number(void) { return 0; }
NvU32 os_get_cpu_count(void) { return 1; }
NvBool os_is_init_ns(void) { return NV_TRUE; }
void *os_get_pid_info(void) { return 0; }
void os_put_pid_info(void *p) { (void)p; }
NV_STATUS os_find_ns_pid(void *p, NvU32 *pid) { (void)p; *pid = 1; return NV_OK; }
NvU64 os_get_max_user_va(void) { return 0x00007FFFFFFFFFFFull; }

/* --- What kind of system this is ---------------------------------------------- */
NV_STATUS os_get_version_info(os_version_info *v) {
    memset(v, 0, sizeof(*v));
    v->os_major_version = 0;
    v->os_minor_version = 1;
    return NV_OK;
}
NvBool os_is_efi_enabled(void) { return NV_TRUE; }
NV_STATUS os_get_is_openrm(NvBool *open) { *open = NV_TRUE; return NV_OK; }
NvBool os_is_grid_supported(void) { return NV_FALSE; }
NvBool os_is_vgx_hyper(void) { return NV_FALSE; }
NvBool os_is_nvswitch_present(void) { return NV_FALSE; }
NvBool os_pci_remove_supported(void) { return NV_FALSE; }
NvBool os_supports_kernel_suspend_notifiers(void) { return NV_FALSE; }
NvBool nv_is_chassis_notebook(void) { return NV_FALSE; }
NvBool nv_acpi_is_battery_present(void) { return NV_FALSE; }          /* (a laptop would say yes) */
NV_STATUS nv_acpi_get_powersource(NvU32 *ac) { *ac = 1; return NV_OK; }   /* on mains power */
NvBool nv_platform_supports_s0ix(void) { return NV_FALSE; }
NvBool nv_s2idle_pm_configured(void) { return NV_FALSE; }
NvU64 os_get_reclaimable_memory_usage(void) { return 0; }

/* The NVreg_* settings (nv-reg.h) go into the core's registry at the start,
   like Linux does it */
NV_STATUS os_registry_init(void) {
    nv_parm_t *e;
    for (e = nv_parms; e->name; e++) rm_write_registry_dword(NULL, NULL, e->name, *e->data);
    return NV_OK;
}

/* --- Port I/O and caches ----------------------------------------------------- */
NvU8 os_io_read_byte(NvU32 p) { NvU8 v; __asm__ volatile("inb %w1, %0" : "=a"(v) : "Nd"((NvU16)p)); return v; }
NvU16 os_io_read_word(NvU32 p) { NvU16 v; __asm__ volatile("inw %w1, %0" : "=a"(v) : "Nd"((NvU16)p)); return v; }
NvU32 os_io_read_dword(NvU32 p) { NvU32 v; __asm__ volatile("inl %w1, %0" : "=a"(v) : "Nd"((NvU16)p)); return v; }
void os_io_write_byte(NvU32 p, NvU8 v) { __asm__ volatile("outb %0, %w1" :: "a"(v), "Nd"((NvU16)p)); }
void os_io_write_word(NvU32 p, NvU16 v) { __asm__ volatile("outw %0, %w1" :: "a"(v), "Nd"((NvU16)p)); }
void os_io_write_dword(NvU32 p, NvU32 v) { __asm__ volatile("outl %0, %w1" :: "a"(v), "Nd"((NvU16)p)); }
NV_STATUS os_flush_cpu_cache_all(void) { __asm__ volatile("wbinvd" ::: "memory"); return NV_OK; }
void os_flush_cpu_write_combine_buffer(void) { __asm__ volatile("sfence" ::: "memory"); }

/* --- PCI ------------------------------------------------------------------------ */
typedef struct { NvU32 bus, dev, fn; } PciHandle;

void *os_pci_init_handle(NvU32 domain, NvU8 bus, NvU8 slot, NvU8 fn, NvU16 *vendor, NvU16 *device) {
    PciHandle *h;
    NvU32 id;
    if (domain) return 0;
    id = C->pci_read(bus, slot, fn, 0);
    if ((id & 0xFFFF) == 0xFFFF) return 0;
    if (vendor) *vendor = (NvU16)id;
    if (device) *device = (NvU16)(id >> 16);
    h = mem_get(sizeof(*h));
    if (!h) return 0;
    h->bus = bus; h->dev = slot; h->fn = fn;
    return h;
}
static NV_STATUS pci_get(void *handle, NvU32 off, NvU32 *v) {
    PciHandle *h = handle;
    if (!h || off >= 256) { *v = 0xFFFFFFFFu; return NV_ERR_NOT_SUPPORTED; }   /* (extended space: not yet) */
    *v = C->pci_read(h->bus, h->dev, h->fn, off & ~3u) >> ((off & 3) * 8);
    return NV_OK;
}
NV_STATUS os_pci_read_byte(void *h, NvU32 off, NvU8 *r) { NvU32 v; NV_STATUS s = pci_get(h, off, &v); *r = (NvU8)v; return s; }
NV_STATUS os_pci_read_word(void *h, NvU32 off, NvU16 *r) { NvU32 v; NV_STATUS s = pci_get(h, off, &v); *r = (NvU16)v; return s; }
NV_STATUS os_pci_read_dword(void *h, NvU32 off, NvU32 *r) { return pci_get(h, off, r); }
static NV_STATUS pci_put(void *handle, NvU32 off, NvU32 v, int bytes) {
    PciHandle *h = handle;
    NvU32 old, shift = (off & 3) * 8, mask = bytes == 4 ? 0xFFFFFFFFu : ((1u << (bytes * 8)) - 1) << shift;
    if (!h || off >= 256) return NV_ERR_NOT_SUPPORTED;
    old = C->pci_read(h->bus, h->dev, h->fn, off & ~3u);
    say("NV: writes PCI config %02x:%02x.%x +%03x = %x (%d bytes)", h->bus, h->dev, h->fn, off, v, bytes);
    C->pci_write(h->bus, h->dev, h->fn, off & ~3u, (old & ~mask) | ((v << shift) & mask));
    return NV_OK;
}
NV_STATUS os_pci_write_byte(void *h, NvU32 off, NvU8 v) { return pci_put(h, off, v, 1); }
NV_STATUS os_pci_write_word(void *h, NvU32 off, NvU16 v) { return pci_put(h, off, v, 2); }
NV_STATUS os_pci_write_dword(void *h, NvU32 off, NvU32 v) { return pci_put(h, off, v, 4); }
void os_pci_remove(void *h) { (void)h; }

/* --- Mapping device memory: Colibri uses physical = virtual addresses ---------- */
void *os_map_kernel_space(NvU64 start, NvU64 size, NvU32 mode) {
    C->map(start, size, mode == NV_MEMORY_WRITECOMBINED ? 1 : mode == NV_MEMORY_CACHED ? 0 : 2);
    return (void *)start;
}
void os_unmap_kernel_space(void *addr, NvU64 size) { (void)addr; (void)size; }

/* --- Work for later ("work items"): Linux runs them on a helper thread.
   Here they wait in a list and run when the core asks to flush the queue,
   or at the end of each step. -------------------------------------------- */
#define WORK_MAX 64
static void *work[WORK_MAX];
static int work_n, work_running;

NV_STATUS os_queue_work_item(struct os_work_queue *q, void *data) {
    (void)q;
    if (work_n >= WORK_MAX) return NV_ERR_INSUFFICIENT_RESOURCES;
    work[work_n++] = data;
    return NV_OK;
}
static void work_run_all(void) {
    if (work_running) return;
    work_running = 1;
    while (work_n) {
        void *d = work[0];
        int i;
        for (i = 1; i < work_n; i++) work[i - 1] = work[i];
        work_n--;
        rm_execute_work_item(NULL, d);
    }
    work_running = 0;
}
NV_STATUS os_flush_work_queue(struct os_work_queue *q, NvBool is_unload) { (void)q; (void)is_unload; work_run_all(); return NV_OK; }
NvBool os_is_queue_flush_ongoing(struct os_work_queue *q) { (void)q; return work_running ? NV_TRUE : NV_FALSE; }

/* --- The card ------------------------------------------------------------------- */
struct nv_dma_device {                       /* the core only passes it around */
    struct { NvU64 start, limit; } addressable_range;
};

typedef struct {
    nv_state_t nv;                           /* first: what the core works with */
    struct nv_dma_device dma;
    PciHandle pci;
    NvPciGpu gpu;
} ColNv;

static ColNv *card;                          /* stage 1: one card */
static nv_state_t *ctl;                      /* the "control device" the core asks for */

nv_state_t *nv_get_ctl_state(void) {
    if (!ctl && (ctl = mem_get(sizeof(nv_state_t))))
        ctl->flags |= NV_FLAG_INITIALIZED | NV_FLAG_CONTROL;   /* (as nvidia_ctl_open: the core lets only it make clients) */
    return ctl;
}
nv_state_t *nv_get_adapter_state(NvU32 domain, NvU8 bus, NvU8 slot) {
    if (card && !domain && card->gpu.bus == bus && card->gpu.dev == slot) return &card->nv;
    return 0;
}
NvBool nv_is_gpu_accessible(nv_state_t *nv) { (void)nv; return NV_TRUE; }
NvBool nv_requires_dma_remap(nv_state_t *nv) { (void)nv; return NV_FALSE; }
void nv_set_dma_address_size(nv_state_t *nv, NvU32 bits) { (void)nv; say("NV: card can reach %u bits of memory", bits); }
NvBool nv_dynamic_power_available(nv_state_t *nv) { (void)nv; return NV_FALSE; }

/* The picture Colibri shows right now (the firmware's screen): the core
   must leave it alone */
void nv_get_screen_info(nv_state_t *nv, NvU64 *addr, NvU32 *w, NvU32 *h, NvU32 *depth, NvU32 *pitch, NvU64 *size) {
    ColNv *c = (ColNv *)nv;
    *addr = c->gpu.fb_phys;
    *w = c->gpu.fb_w;
    *h = c->gpu.fb_h;
    *depth = 32;
    *pitch = c->gpu.fb_pitch;
    *size = c->gpu.fb_size;
}

/* --- Stage 2: what starting the card's control processor (GSP) needs ------------ */

/* Nvidia's firmware files: boot.c read the ones for this PC's card from the stick */
const void *nv_get_firmware(nv_state_t *nv, nv_firmware_type_t type, nv_firmware_chip_family_t family,
                            const void **buf, NvU32 *size) {
    const char *name = nv_firmware_for_chip_family(type, family);
    char path[96];
    const void *data;
    nvb_u64 n = 0;
    (void)nv;
    if (!name || !name[0]) return 0;
    os_snprintf(path, sizeof(path), "/drivers/nvidia/firmware/%s.bin", name);
    data = C->file(path, &n);
    if (!data) { say("NV: firmware %s is not on the stick", path); return 0; }
    say("NV: firmware %s.bin (%llu KB)", name, n >> 10);
    *buf = data;
    *size = (NvU32)n;
    return data;                                 /* the handle: nothing to give back later */
}
void nv_put_firmware(const void *handle) { (void)handle; }

/* Memory for the card. Colibri's addresses are physical = virtual, so the card and the
   driver use the same numbers. Each allocation is one contiguous block, aligned to the
   page size asked for. Normal ("cached") memory comes straight from Colibri. Memory the
   card reads PAST the processor's cache (uncached / write-combining) must really be
   mapped that way: it comes from 2 MB blocks of its own (bridge: map_ram), shared out
   from the start of each block. */
typedef struct {
    NvU64 base, pages;                  /* what the driver sees */
    NvU64 raw, raw_pages;               /* what Colibri gave (0 = from a shared block) */
    NvU32 cache;
} ColAlloc;

#define BLOCK (2ull << 20)
typedef struct { NvU64 base, used, size; NvU32 mode; } Block;
static Block blocks[2];                 /* [0] uncached, [1] write-combining: the one being filled */

static NvU64 own_blocks(NvU64 bytes, NvU32 mode, NvU64 *raw, NvU64 *raw_pages) {
    NvU64 size = (bytes + BLOCK - 1) & ~(BLOCK - 1), pages = size / 4096 + BLOCK / 4096 - 1;
    NvU64 r = C->pages_alloc(pages), base;
    if (!r) return 0;
    base = (r + BLOCK - 1) & ~(BLOCK - 1);
    C->map_ram(base, size, mode);
    *raw = r;
    *raw_pages = pages;
    return base;
}

static NvU64 uncached_get(NvU64 bytes, NvU64 align, NvU32 mode, NvU64 *raw, NvU64 *raw_pages) {
    Block *b = &blocks[mode == 1];
    NvU64 at;
    *raw = 0; *raw_pages = 0;
    if (bytes > BLOCK / 2) return own_blocks(bytes, mode, raw, raw_pages);    /* big: blocks of its own */
    at = (b->used + align - 1) & ~(align - 1);
    if (!b->base || at + bytes > b->size) {              /* a new shared block (the old one is kept) */
        NvU64 r, rp;
        b->base = own_blocks(BLOCK, mode, &r, &rp);
        if (!b->base) return 0;
        b->size = BLOCK; b->mode = mode; at = 0;
    }
    b->used = at + bytes;
    memset((void *)(b->base + at), 0, bytes);
    return b->base + at;
}

NV_STATUS nv_alloc_pages(nv_state_t *nv, NvU32 page_count, NvU64 page_size, NvBool contiguous, NvU32 cache_type,
                         NvBool zeroed, NvBool unencrypted, NvS32 node, NvU64 *pte_array, void **priv) {
    ColAlloc *a = mem_get(sizeof(ColAlloc));
    NvU64 align = page_size > 4096 ? page_size : 4096, i;
    (void)nv; (void)zeroed; (void)unencrypted; (void)node;
    if (!a || !page_count) return NV_ERR_NO_MEMORY;
    a->pages = page_count;
    a->cache = cache_type;
    if (cache_type == NV_MEMORY_CACHED) {
        a->raw_pages = page_count + align / 4096 - 1;
        a->raw = C->pages_alloc(a->raw_pages);                  /* zeroed by Colibri */
        a->base = a->raw ? (a->raw + align - 1) & ~(align - 1) : 0;
    } else
        a->base = uncached_get((NvU64)page_count * 4096, align, cache_type == NV_MEMORY_WRITECOMBINED ? 1 : 2,
                               &a->raw, &a->raw_pages);
    if (!a->base) { mem_put(a); say("NV: no memory for %u pages for the card", page_count); return NV_ERR_NO_MEMORY; }
    for (i = 0; i < (contiguous ? 1 : page_count); i++) pte_array[i] = a->base + i * 4096;
    *priv = a;
    return NV_OK;
}

NV_STATUS nv_free_pages(nv_state_t *nv, NvU32 page_count, NvBool contiguous, NvU32 cache_type, void *priv) {
    ColAlloc *a = priv;
    (void)nv; (void)page_count; (void)contiguous; (void)cache_type;
    if (!a) return NV_OK;
    if (a->raw) {
        if (a->cache != NV_MEMORY_CACHED) C->map_ram((a->raw + BLOCK - 1) & ~(BLOCK - 1), (a->pages * 4096 + BLOCK - 1) & ~(BLOCK - 1), 0);
        C->pages_free(a->raw, a->raw_pages);
    }                                    /* (a piece of a shared block stays: blocks are kept) */
    mem_put(a);
    return NV_OK;
}

void *nv_alloc_kernel_mapping(nv_state_t *nv, void *priv, NvU64 page, NvU32 offset, NvU64 size, void **mapping) {
    ColAlloc *a = priv;
    (void)nv; (void)size;
    *mapping = 0;
    return a ? (void *)(a->base + page * 4096 + offset) : 0;
}
void nv_free_kernel_mapping(nv_state_t *nv, void *priv, void *addr, void *mapping) { (void)nv; (void)priv; (void)addr; (void)mapping; }

NV_STATUS nv_get_num_phys_pages(void *priv, NvU32 *n) {
    if (!priv || !n) return NV_ERR_INVALID_ARGUMENT;
    *n = (NvU32)((ColAlloc *)priv)->pages;
    return NV_OK;
}
NV_STATUS nv_get_phys_pages(void *priv, void *pages, NvU32 *n) {       /* no "struct page" here: the addresses */
    ColAlloc *a = priv;
    NvU32 i, count;
    if (!a || !pages || !n) return NV_ERR_INVALID_ARGUMENT;
    count = *n < a->pages ? *n : (NvU32)a->pages;
    for (i = 0; i < count; i++) ((NvU64 *)pages)[i] = a->base + (NvU64)i * 4096;
    *n = count;
    return NV_OK;
}

/* No IOMMU in between: the card uses the same addresses as the processor */
NV_STATUS nv_dma_map_alloc(nv_dma_device_t *d, NvU64 n, NvU64 *va, NvBool contig, NvBool ro, void **priv) {
    (void)d; (void)n; (void)va; (void)contig; (void)ro; (void)priv;
    return NV_OK;
}
NV_STATUS nv_dma_unmap_alloc(nv_dma_device_t *d, NvU64 n, NvU64 *va, void **priv) { (void)d; (void)n; (void)va; (void)priv; return NV_OK; }
NV_STATUS nv_dma_map_mmio(nv_dma_device_t *d, NvU64 n, NvU64 *va) { (void)n; *va += d ? d->addressable_range.start : 0; return NV_OK; }
void nv_dma_unmap_mmio(nv_dma_device_t *d, NvU64 n, NvU64 va) { (void)d; (void)n; (void)va; }
void nv_dma_cache_invalidate(nv_dma_device_t *d, void *priv) { (void)d; (void)priv; }
void nv_flush_coherent_cpu_cache_range(nv_state_t *nv, NvU64 start, NvU64 end) {
    (void)nv;
    for (start &= ~63ull; start < end; start += 64) __asm__ volatile("clflush (%0)" :: "r"(start) : "memory");
    __asm__ volatile("mfence" ::: "memory");
}

/* Random numbers: the kernel's (random_u64) */
NV_STATUS os_get_random_bytes(NvU8 *out, NvU16 n) {
    while (n) {
        NvU64 v = C->random();
        for (int i = 0; i < 8 && n; i++, n--) *out++ = (NvU8)(v >> (8 * i));
    }
    return NV_OK;
}

/* Timers the core sets ("call me back in N nanoseconds"). Linux runs them from a timer
   interrupt; here they run whenever the core waits (os_delay) or a step ends. */
struct nv_nano_timer { nv_state_t *nv; void *event; NvU64 due; int armed; };
#define TIMERS 32
static struct nv_nano_timer *timers[TIMERS];
static int timers_running;

static void timers_run(void) {
    int i;
    if (timers_running) return;
    timers_running = 1;
    for (i = 0; i < TIMERS; i++) {
        struct nv_nano_timer *t = timers[i];
        if (t && t->armed && C->time_ns() >= t->due) {
            t->armed = 0;
            rm_run_nano_timer_callback(NULL, t->nv, t->event);
        }
    }
    timers_running = 0;
}
void nv_create_nano_timer(nv_state_t *nv, void *event, nv_nano_timer_t **out) {
    struct nv_nano_timer *t = mem_get(sizeof(*t));
    int i;
    *out = 0;
    if (!t) return;
    t->nv = nv; t->event = event;
    for (i = 0; i < TIMERS; i++) if (!timers[i]) { timers[i] = t; *out = (nv_nano_timer_t *)t; return; }
    say("NV: more than %d timers", TIMERS);
    mem_put(t);
}
void nv_start_nano_timer(nv_state_t *nv, nv_nano_timer_t *t, NvU64 ns) {
    (void)nv;
    if (!t) return;
    ((struct nv_nano_timer *)t)->due = C->time_ns() + ns;
    ((struct nv_nano_timer *)t)->armed = 1;
}
void nv_cancel_nano_timer(nv_state_t *nv, nv_nano_timer_t *t) { (void)nv; if (t) ((struct nv_nano_timer *)t)->armed = 0; }
void nv_destroy_nano_timer(nv_state_t *nv, nv_nano_timer_t *t) {
    int i;
    (void)nv;
    for (i = 0; i < TIMERS; i++) if (timers[i] == (struct nv_nano_timer *)t) timers[i] = 0;
    mem_put(t);
}
NvS32 nv_start_rc_timer(nv_state_t *nv) { (void)nv; return 0; }      /* the 1-second health check: later */
NvS32 nv_stop_rc_timer(nv_state_t *nv) { (void)nv; return 0; }

/* Waiting for "something happened": one thread only, so waiting means letting the
   timers and queued work run until someone says "wake up" (at most 5 seconds). */
struct os_wait_queue { int woken; };
NV_STATUS os_alloc_wait_queue(os_wait_queue **q) { *q = mem_get(sizeof(struct os_wait_queue)); return *q ? NV_OK : NV_ERR_NO_MEMORY; }
void os_free_wait_queue(os_wait_queue *q) { mem_put(q); }
void os_wake_up(os_wait_queue *q) { if (q) q->woken = 1; }
void os_wait_interruptible(os_wait_queue *q) {
    NvU64 end = C->time_ns() + 5000000000ull;
    while (q && !q->woken && C->time_ns() < end) { timers_run(); work_run_all(); C->delay_us(50); }
    if (q && !q->woken) say("NV: waited 5 s for an event that never came");
    if (q) q->woken = 0;
}

/* Power and ACPI: a desktop on mains power, nothing to switch */
NV_STATUS nv_indicate_idle(nv_state_t *nv) { (void)nv; return NV_OK; }
NV_STATUS nv_indicate_not_idle(nv_state_t *nv) { (void)nv; return NV_OK; }
void nv_idle_holdoff(nv_state_t *nv) { (void)nv; }
void nv_acpi_methods_init(NvU32 *present) { if (present) *present = 0; }
void nv_acpi_methods_uninit(void) {}

/* --- Stage 1 ------------------------------------------------------------------ */
static int rm_started;

/* The card's own ID registers (BAR0 + 0 and + 0xA00): readable without
   switching anything on */
static void read_ids(const NvPciGpu *g, NvU32 *boot0, NvU32 *boot42) {
    volatile NvU32 *r = (volatile NvU32 *)g->bar[0];
    C->map(g->bar[0], 0x200000, 2);
    *boot0 = r[0];
    *boot42 = r[0xA00 / 4];
}

static int SYSV probe(const NvPciGpu *g) {
    NvU32 boot0, boot42, i, j;
    NV_STATUS st;
    nv_state_t *nv;

    say("Nvidia driver core %s (open, MIT) -- stage 1: recognise the card", NV_VERSION_STRING);
    if (!g) {                                   /* no Nvidia card (test machine): only start the core */
        if (!rm_started) {
            say("Starting Nvidia's core ...");
            if (!rm_init_rm(NULL)) { say("rm_init_rm failed -- see the lines above"); return -1; }
            rm_started = 1;
            if (!rm_init_event_locks(NULL, nv_get_ctl_state())) say("(the control device's event lock failed)");   /* (as Linux: the control device has one too -- freeing a client takes it) */
            work_run_all();
            say("Core started.");
        }
        return 0;
    }
    say("Card %02x:%02x.%x  %04x:%04x  registers at %llx (%llu MB)", g->bus, g->dev, g->fn,
        g->vendor, g->device, g->bar[0], g->bar_size[0] >> 20);
    if (!g->bar[0] || g->bar_size[0] < 0x1000000) { say("The card shows no register window -- stop."); return -1; }

    read_ids(g, &boot0, &boot42);
    say("ID registers: boot0 %08x, boot42 %08x (architecture %x, chip %x)", boot0, boot42,
        (boot42 >> 24) & 0x3F, (boot42 >> 20) & 0xF);
    if (boot0 == 0xFFFFFFFFu) { say("The card does not answer -- stop."); return -1; }

    if (!rm_started) {
        say("Starting Nvidia's core ...");
        if (!rm_init_rm(NULL)) { say("rm_init_rm failed -- see the lines above"); return -1; }
        rm_started = 1;
        if (!rm_init_event_locks(NULL, nv_get_ctl_state())) say("(the control device's event lock failed)");   /* (as Linux: the control device has one too -- freeing a client takes it) */
        work_run_all();
        say("Core started.");
    }

    if (!card) {
        card = mem_get(sizeof(ColNv));
        if (!card) { say("No memory -- stop."); return -1; }
        card->gpu = *g;
        nv = &card->nv;
        card->dma.addressable_range.limit = ~0ull;
        os_mem_copy(nv->cached_gpu_info.vbios_version, "??.??.??.??.??", 15);
        nv->bars[NV_GPU_BAR_INDEX_REGS].offset = 0x10;
        nv->bars[NV_GPU_BAR_INDEX_REGS].cpu_address = g->bar[0];
        nv->bars[NV_GPU_BAR_INDEX_REGS].size = g->bar_size[0];
        nv->regs = &nv->bars[NV_GPU_BAR_INDEX_REGS];
        nv->pci_info.vendor_id = (NvU16)g->vendor;
        nv->pci_info.device_id = (NvU16)g->device;
        nv->subsystem_vendor = (NvU16)g->subsystem;
        nv->subsystem_id = (NvU16)(g->subsystem >> 16);
        nv->os_state = card;
        nv->dma_dev = &card->dma;
        nv->pci_info.domain = 0;
        nv->pci_info.bus = (NvU8)g->bus;
        nv->pci_info.slot = (NvU8)g->dev;
        nv->pci_info.function = (NvU8)g->fn;
        card->pci.bus = g->bus; card->pci.dev = g->dev; card->pci.fn = g->fn;
        nv->handle = &card->pci;
        if (!rm_init_event_locks(NULL, nv)) say("(event locks failed)");

        st = rm_is_supported_device(NULL, nv);
        work_run_all();
        if (st != NV_OK) { say("Nvidia's core says: not a supported card (status %x)", st); card = 0; return -1; }
        say("Nvidia's core knows this card.");

        if (!rm_init_private_state(NULL, nv)) { say("rm_init_private_state failed -- see the lines above"); return -1; }
        work_run_all();

        /* the other memory windows (BAR1 = the card's memory, BAR3 ...) */
        for (i = 1, j = 1; i < 6 && j < NV_GPU_NUM_BARS; i++)
            if (g->bar[i]) {
                nv->bars[j].offset = 0x10 + 4 * i;
                nv->bars[j].cpu_address = g->bar[i];
                nv->bars[j].size = g->bar_size[i];
                j++;
            }
        nv->fb = &nv->bars[NV_GPU_BAR_INDEX_FB];
        nv->interrupt_line = g->irq;
    }
    say("Stage 1 done: Nvidia's core has set itself up for this card.");
    return 0;
}

/* Stage 2: what Linux does when a program first opens the card (nv_start_device):
   ask for the firmware, then rm_init_adapter, which loads the firmware into the card's
   own control processor (GSP) and waits until it reports in. Works the same for every
   Turing or newer card: the core picks the firmware by the chip it finds. */
static int started;
static int SYSV start(void) {
    nv_state_t *nv;
    if (!card) { say("Stage 1 first (the card has not been recognised)."); return -1; }
    nv = &card->nv;
    if (started) { say("The card's control processor is already running."); return 0; }
    say("Stage 2: start the card's control processor (GSP) ...");
    rm_set_rm_firmware_requested(NULL, nv);
    if (!nv->request_firmware) say("(the core does not want firmware for this card)");
    if (rm_ref_dynamic_power(NULL, nv, NV_DYNAMIC_PM_COARSE) != NV_OK) say("(power reference refused -- going on)");
    work_run_all();
    irq_start(nv, &card->gpu);              /* the core tests the card's interrupt during the start */
    if (!rm_init_adapter(NULL, nv)) {
        irq_nv = 0;
        work_run_all();
        timers_run();
        say("rm_init_adapter failed -- see the lines above");
        return -1;
    }
    work_run_all();
    timers_run();
    irq_bottom_half();
    nv->flags |= NV_FLAG_INITIALIZED;
    started = 1;
    say("Stage 2 done: the card's control processor runs Nvidia's firmware.");
    return 0;
}

/* --- For the display part (kms.c, same module) ------------------------------------ */
void *colibri_alloc(NvU64 size) { return mem_get(size); }
void colibri_free(void *p) { mem_put(p); }
int colibri_vfmt(char *o, int max, const char *f, va_list va) { return vfmt(o, max, f, va); }
void colibri_say(const char *line) { say("%s", line); }
/* card memory the processor only writes, in long rows (the picture): write-combining, like the firmware's screen.
   Uncached, every 4 bytes would be a trip of its own over PCIe */
void colibri_map_write_combining(NvU64 addr, NvU64 size) { C->map(addr & ~0xFFFull, (size + (addr & 0xFFF) + 0xFFF) & ~0xFFFull, 1); }
NvU64 colibri_now_ns(void) { return C->time_ns(); }
void colibri_wait_us(NvU64 us) { if (us) C->delay_us(us); irq_poll(); }
void colibri_between(void) {                 /* nobody is in the core right now: do what waited */
    work_run_all();
    timers_run();
    irq_bottom_half();
}
int colibri_gpu(nv_gpu_info_t *info) {
    if (!card) return 0;
    os_mem_set(info, 0, sizeof(*info));
    info->gpu_id = card->nv.gpu_id;
    info->pci_info.bus = card->nv.pci_info.bus;
    info->pci_info.slot = card->nv.pci_info.slot;
    info->pci_info.function = card->nv.pci_info.function;
    return 1;
}
int colibri_gpu_open(void) { return started; }
int colibri_kms_displays(void);

static int SYSV screens(void) {
    int r;
    r = colibri_kms_displays();
    colibri_between();
    return r;
}

/* The core says so while it sets up the card's memory window: the picture lies in it */
void os_disable_console_access(void) { C->close_screen(1); }
void os_enable_console_access(void) { C->close_screen(0); }

/* Tests of Colibri's watchdog and safety net ("sudo gpu nvidia hangtest / crashtest") */
static __attribute__((noinline)) void test_wait_for_nothing(void) {
    static volatile int never;
    while (!never) C->delay_us(100);
}
static int SYSV test(NvU32 what) {
    say(what ? "Test: crashing inside the driver on purpose ..." : "Test: hanging inside the driver on purpose, with the screen closed ...");
    if (what) *(volatile NvU32 *)0x14 = 1;
    C->close_screen(1);
    test_wait_for_nothing();
    return 0;
}

int colibri_kms_show(NvU32 want_w, NvU32 want_h, NvU64 *addr, NvU32 *pitch, NvU32 *hz100);
static int SYSV show(nvb_u32 want_w, nvb_u32 want_h, nvb_u64 *addr, nvb_u32 *pitch, nvb_u32 *hz100) {
    NvU64 a = 0;
    NvU32 p = 0, hz = 0;
    int r = colibri_kms_show(want_w, want_h, &a, &p, &hz);
    colibri_between();
    *addr = a; *pitch = p; *hz100 = hz;
    return r;
}

int colibri_kms_hide(void);
static int SYSV hide(void) {
    int r = colibri_kms_hide();
    colibri_between();
    return r;
}

/* --- Programs: /dev/nvidiactl and /dev/nvidia0 ----------------------------------------------------
   Nvidia's Vulkan and OpenGL (libGLX_nvidia, libnvidia-glcore) talk to the card the Linux way: they open
   these files, send ioctls (almost all go to Nvidia's core: rm_ioctl, escape.c), map memory with mmap and
   wait for events with poll. This is the part of Nvidia's Linux layer (kernel-open/nvidia/nv.c, nv-mmap.c)
   that a file needs; Colibri's kernel (nvidia.c) hands the requests over, one at a time, on the worker. */
#include <nv-ioctl.h>
#include <nv-ioctl-numbers.h>
#include <nv-ioctl-numa.h>

typedef struct ColEvent { nv_event_t event; struct ColEvent *next; } ColEvent;
typedef struct {
    nv_file_private_t nvfp;             /* first: the core only knows this part */
    nv_state_t *nv;                     /* the card, or the control device */
    nv_alloc_mapping_list_node_t *mappings;   /* what an mmap of this file shows (set by RM_MAP_MEMORY) */
    ColEvent *ev_head, *ev_tail;
    volatile int dataless;              /* an event without data waits */
} ColFile;
#define COLFILE(p) ((ColFile *)(p))

static void *SYSV file_open(nvb_u32 minor) {
    ColFile *f;
    if (minor != 255 && (minor != 0 || !irq_nv)) return 0;   /* the control device, or the card once it runs */
    if (!(f = mem_get(sizeof(ColFile)))) return 0;
    f->nv = minor == 255 ? nv_get_ctl_state() : irq_nv;
    return f;
}

static void SYSV file_close(void *p) {
    ColFile *f = p;
    if (!f) return;
    rm_cleanup_file_private(NULL, f->nv, &f->nvfp);
    colibri_between();
    while (f->ev_head) { ColEvent *e = f->ev_head; f->ev_head = e->next; mem_put(e); }
    while (f->mappings) {
        nv_alloc_mapping_list_node_t *n = f->mappings;
        f->mappings = n->pNext;
        if (n->context.memArea.pRanges) os_free_mem(n->context.memArea.pRanges);
        os_free_mem(n);
    }
    mem_put(f);
}

static int SYSV file_ioctl(void *p, nvb_u32 cmd, void *arg, nvb_u32 size) {
    ColFile *f = p;
    int r = 0;
    switch (cmd) {
    case NV_ESC_WAIT_OPEN_COMPLETE:
        if (size < sizeof(nv_ioctl_wait_open_complete_t)) return -22;
        ((nv_ioctl_wait_open_complete_t *)arg)->rc = 0;
        ((nv_ioctl_wait_open_complete_t *)arg)->adapterStatus = NV_OK;
        return 0;
    case NV_ESC_CARD_INFO: {                            /* the cards there are: ours */
        nv_ioctl_card_info_t *ci = arg;
        if (size < sizeof(*ci)) return -22;
        memset(arg, 0, size);
        if (!irq_nv) return 0;
        ci->valid = NV_TRUE;
        ci->pci_info = irq_nv->pci_info;
        ci->gpu_id = irq_nv->gpu_id;
        ci->interrupt_line = irq_nv->interrupt_line;
        if (irq_nv->regs) { ci->reg_address = irq_nv->regs->cpu_address; ci->reg_size = irq_nv->regs->size; }
        if (irq_nv->fb) { ci->fb_address = irq_nv->fb->cpu_address; ci->fb_size = irq_nv->fb->size; }
        ci->minor_number = 0;
        return 0;
    }
    case NV_ESC_ATTACH_GPUS_TO_FD:                      /* (one card, always there) */
    case NV_ESC_SYS_PARAMS:
        return 0;
    case NV_ESC_CHECK_VERSION_STR:
        r = rm_perform_version_check(NULL, arg, size) == NV_OK ? 0 : -22;
        break;
    case NV_ESC_NUMA_INFO: {
        nv_ioctl_numa_info_t *api = arg;
        if (size < sizeof(*api) || f->nv == nv_get_ctl_state()) return -22;
        if (rm_get_gpu_numa_info(NULL, f->nv, api) != NV_OK) { r = -16; break; }
        api->status = NV_IOCTL_NUMA_STATUS_DISABLED;
        api->use_auto_online = NV_FALSE;
        api->memblock_size = 0;
        break;
    }
    default:
        r = rm_ioctl(NULL, f->nv, &f->nvfp, cmd, arg, size) == NV_OK ? 0 : -22;
    }
    colibri_between();
    return r;
}

/* mmap: the control device shows system memory the core allocated, a card file its memory (BAR) */
static int SYSV file_page(void *p, nvb_u64 off, nvb_u64 *phys, nvb_u32 *cache) {
    ColFile *f = p;
    nv_alloc_mapping_context_t *c;
    if (!f || !f->mappings || !f->mappings->context.valid) return -6;
    c = &f->mappings->context;
    *cache = c->caching == NV_MEMORY_CACHED ? 0 : c->caching == NV_MEMORY_WRITECOMBINED ? 1 : 2;
    if (f->nv == nv_get_ctl_state()) {
        ColAlloc *a = c->alloc;
        if (!a || c->page_index + (off >> 12) >= a->pages) return -6;
        *phys = a->base + (c->page_index << 12) + off;
        *cache = a->cache == NV_MEMORY_CACHED ? 0 : a->cache == NV_MEMORY_WRITECOMBINED ? 1 : 2;
        return 0;
    }
    for (NvU64 i = 0, at = 0; i < c->memArea.numRanges; i++) {
        NvU64 size = c->memArea.pRanges[i].size;
        if (off < at + size) { *phys = c->memArea.pRanges[i].start + (off - at); return 0; }
        at += size;
    }
    return -6;
}

static nvb_u32 SYSV file_poll(void *p) {
    ColFile *f = p;
    if (f && f->dataless) { f->dataless = 0; return 1; }      /* (like nvidia_poll: a dataless one is seen once) */
    return f && f->ev_head ? 1 : 0;
}

/* /proc/driver/nvidia/... */
static nvb_u32 SYSV proc_text(const char *name, char *out, nvb_u32 max) {
    if (name[0] == 'v')                               /* "version" */
        return (nvb_u32)os_snprintf(out, max, "NVRM version: NVIDIA UNIX Open Kernel Module for x86_64  %s  Release Build  (colibri)\n"
                                              "GCC version:  (Colibri OS)\n", NV_VERSION_STRING);
    if (name[0] == 'n')                               /* "numa" */
        return (nvb_u32)os_snprintf(out, max, "disabled\n");
    if (name[0] == 'i' && irq_nv)                     /* "information" */
        return (nvb_u32)os_snprintf(out, max, "Model: \t\t NVIDIA GPU\nIRQ:   \t\t %u\nBus Location: \t %04x:%02x:%02x.%x\n"
                                              "Device Minor: \t 0\nBus Type: \t PCIe\n", irq_nv->interrupt_line,
                                    irq_nv->pci_info.domain, irq_nv->pci_info.bus, irq_nv->pci_info.slot, irq_nv->pci_info.function);
    if (name[0] == 'p')                               /* "params" */
        return (nvb_u32)os_snprintf(out, max, "ResmanDebugLevel: 4294967295\nModifyDeviceFiles: 0\nDeviceFileUID: 0\n"
                                              "DeviceFileGID: 0\nDeviceFileMode: 438\nEnableGpuFirmware: 18\n");
    return 0;
}

/* --- what the core asks the Linux layer about files (nv.c, nv-mmap.c, nv-usermap.c) --- */
nv_file_private_t *NV_API_CALL nv_get_file_private(NvS32 fd, void **os_private) {
    ColFile *f = C->program_file((nvb_u32)fd);
    *os_private = f;
    return f ? &f->nvfp : NULL;
}
void NV_API_CALL nv_put_file_private(void *os_private) { (void)os_private; }
nv_state_t *NV_API_CALL nv_get_state_ptr_from_nvfp(nv_file_private_t *nvfp) { return nvfp ? COLFILE(nvfp)->nv : NULL; }   /* (the card, or the control device: REGISTER_FD and others check which) */
nv_alloc_mapping_list_node_t **NV_API_CALL nv_acquire_file_va(nv_file_private_t *nvfp, NvBool write) {
    (void)write;
    return &COLFILE(nvfp)->mappings;                     /* (one request at a time: no lock needed) */
}
void NV_API_CALL nv_release_file_va(nv_file_private_t *nvfp, NvBool write) { (void)nvfp; (void)write; }
void NV_API_CALL nv_acquire_mmap_lock(nv_state_t *nv) { (void)nv; }
void NV_API_CALL nv_release_mmap_lock(nv_state_t *nv) { (void)nv; }
NvBool NV_API_CALL nv_get_all_mappings_revoked_locked(nv_state_t *nv) { (void)nv; return NV_FALSE; }
void NV_API_CALL nv_set_safe_to_mmap_locked(nv_state_t *nv, NvBool safe) { (void)nv; (void)safe; }
NV_STATUS NV_API_CALL nv_revoke_gpu_mappings(nv_state_t *nv) { (void)nv; return NV_OK; }
NvU32 NV_API_CALL nv_get_dev_minor(nv_state_t *nv) { return nv == nv_get_ctl_state() ? 255 : 0; }
NV_STATUS NV_API_CALL nv_alloc_user_mapping(nv_state_t *nv, void *priv, NvU64 page_index, NvU32 page_offset,
                                            NvU64 size, NvU32 protect, NvU64 *user_address, void **ppriv) {
    ColAlloc *a = priv;
    (void)nv; (void)size; (void)protect; (void)ppriv;
    *user_address = a->base + (page_index << 12) + page_offset;   /* (physical = virtual, contiguous) */
    return NV_OK;
}
void NV_API_CALL nv_free_user_mapping(nv_state_t *nv, void *priv, NvU64 address, void *ppriv) { (void)nv; (void)priv; (void)address; (void)ppriv; }
NV_STATUS NV_API_CALL os_memcpy_from_user(void *to, const void *from, NvU32 n) {
    return C->program_copy(to, (nvb_u64)(NvUPtr)from, n, 0) == 0 ? NV_OK : NV_ERR_INVALID_POINTER;
}
NV_STATUS NV_API_CALL os_memcpy_to_user(void *to, const void *from, NvU32 n) {
    return C->program_copy((void *)from, (nvb_u64)(NvUPtr)to, n, 1) == 0 ? NV_OK : NV_ERR_INVALID_POINTER;
}

void NV_API_CALL nv_post_event(nv_event_t *event, NvHandle handle, NvU32 index, NvU32 info32, NvU16 info16, NvBool data_valid) {
    ColFile *f = COLFILE(event->nvfp);
    if (data_valid) {
        ColEvent *e = mem_get(sizeof(ColEvent));
        if (!e) return;
        e->event = *event;
        e->event.hObject = handle;
        e->event.index = index;
        e->event.info32 = info32;
        e->event.info16 = info16;
        if (f->ev_tail) f->ev_tail->next = e;
        else f->ev_head = e;
        f->ev_tail = e;
    } else f->dataless = 1;
}
int NV_API_CALL nv_get_event(nv_file_private_t *nvfp, nv_event_t *event, NvU32 *pending) {
    ColFile *f = COLFILE(nvfp);
    ColEvent *e = f->ev_head;
    if (!e) return NV_ERR_GENERIC;
    *event = e->event;
    f->ev_head = e->next;
    if (f->ev_tail == e) f->ev_tail = NULL;
    *pending = f->ev_head != NULL;
    mem_put(e);
    return NV_OK;
}

/* The card's interrupts and the core's timers while programs use the card (see bridge.h) */
static void SYSV service(void) {
    irq_poll();
    irq_bottom_half();
    timers_run();
    colibri_between();
}

static const NvModule module = { NVMOD_VERSION, probe, start, screens, test, show, hide,
                                  file_open, file_close, file_ioctl, file_page, file_poll, proc_text, service };

const NvModule *SYSV nvmod_entry(const NvColibri *colibri) {
    C = colibri;
    if (C->version != NVMOD_VERSION) return 0;
    if (!nvidia_caps_root) nvidia_caps_root = mem_get(64);
    return &module;
}

/* --- NVLink helpers (the core has the NVLink library built in) ----------------- */
void *nvlink_malloc(NvLength n) { return mem_get(n); }
void nvlink_free(void *p) { mem_put(p); }
void *nvlink_memset(void *d, int c, NvLength n) { return memset(d, c, n); }
void *nvlink_memcpy(void *d, const void *s, NvLength n) { return memcpy(d, s, n); }
char *nvlink_strcpy(char *d, const char *s) { return os_string_copy(d, s); }
NvLength nvlink_strlen(const char *s) { return os_string_length(s); }
int nvlink_strcmp(const char *a, const char *b) { return os_string_compare(a, b); }
void *nvlink_allocLock(void) { return mem_get(8); }
void nvlink_acquireLock(void *l) { (void)l; }
void nvlink_releaseLock(void *l) { (void)l; }
void nvlink_freeLock(void *l) { mem_put(l); }
void nvlink_assert(int x) { if (!x) say("NV: nvlink assertion failed"); }
void nvlink_sleep(unsigned int ms) { C->delay_us((NvU64)ms * 1000); }
int nvlink_is_admin(void) { return 1; }
NvU64 nvlink_get_platform_time(void) { return C->time_ns(); }
