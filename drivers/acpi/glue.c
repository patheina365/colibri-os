/* ACPI module -- what uACPI expects from a kernel, on top of the bridge.

   Everything here runs in ONE worker thread. That makes it simple: locks only
   count, "jobs for later" go into a list that work() empties, and the chip's
   interrupt (SCI) is not used at all -- work() asks the registers instead. A
   faulty laptop firmware can therefore never flood Colibri with interrupts. */
#include "module.h"
#include <uacpi/context.h>
#include <uacpi/internal/stdlib.h>

const AcColibri *C;

void *memset(void *d, int c, uacpi_size n) {
    void *p = d;
    __asm__ volatile("rep stosb" : "+D"(p), "+c"(n) : "a"(c) : "memory");
    return d;
}
void *memcpy(void *d, const void *s, uacpi_size n) {
    void *p = d;
    __asm__ volatile("rep movsb" : "+D"(p), "+S"(s), "+c"(n) :: "memory");
    return d;
}
void *memmove(void *d, const void *s, uacpi_size n) {
    if ((char *)d <= (const char *)s || (char *)d >= (const char *)s + n) return memcpy(d, s, n);
    for (char *a = (char *)d + n, *end = d; a > end; ) { a--; *a = ((const char *)s)[a - end]; }
    return d;
}
int memcmp(const void *a, const void *b, uacpi_size n) {
    const unsigned char *x = a, *y = b;
    for (; n; n--, x++, y++) if (*x != *y) return *x - *y;
    return 0;
}

#define HEAP_PAGES_ALLOC(n) C->pages_alloc(n)
#define HEAP_PAGES_FREE(a, n) C->pages_free((acb_u64)(a), n)
#define HEAP_BAD(p) say("ACPI: freeing memory that was never given out (%p)", p)
#include "../heap.h"

void *uacpi_kernel_alloc(uacpi_size size) { return mem_get(size); }
void uacpi_kernel_free(void *p) { mem_put(p); }

/* --- The log ----------------------------------------------------------------- */
void say(const char *fmt, ...) {
    char line[200];
    va_list va;
    va_start(va, fmt);
    uacpi_vsnprintf(line, sizeof(line), fmt, va);
    va_end(va);
    C->log(line);
}
void uacpi_kernel_log(uacpi_log_level level, const uacpi_char *text) {
    static int lines;                           /* a broken firmware must not fill the log */
    char line[160];
    int n = 0;
    (void)level;
    if (lines >= 150) return;
    if (++lines == 150) { C->log("ACPI: (more messages are left out)"); return; }
    while (text[n] && text[n] != '\n' && n < (int)sizeof(line) - 1) { line[n] = text[n]; n++; }
    line[n] = 0;
    say("ACPI: %s", line);
}

/* --- Memory, ports, PCI --------------------------------------------------------- */
uacpi_status uacpi_kernel_get_rsdp(uacpi_phys_addr *out) {
    *out = C->rsdp;
    return C->rsdp ? UACPI_STATUS_OK : UACPI_STATUS_NOT_FOUND;
}
void *uacpi_kernel_map(uacpi_phys_addr a, uacpi_size len) { C->map(a, len, 0); return (void *)a; }
void uacpi_kernel_unmap(void *a, uacpi_size len) { (void)a; (void)len; }

uacpi_status uacpi_kernel_io_map(uacpi_io_addr base, uacpi_size len, uacpi_handle *h) {
    if (base + len > 0x10000) return UACPI_STATUS_INVALID_ARGUMENT;
    *h = (uacpi_handle)(base | 0x10000);        /* (never 0) */
    return UACPI_STATUS_OK;
}
void uacpi_kernel_io_unmap(uacpi_handle h) { (void)h; }
#define PORT(h, off) (uacpi_u16)((uacpi_u64)(h) + (off))
uacpi_status uacpi_kernel_io_read8(uacpi_handle h, uacpi_size off, uacpi_u8 *v) { *v = in8(PORT(h, off)); return UACPI_STATUS_OK; }
uacpi_status uacpi_kernel_io_read16(uacpi_handle h, uacpi_size off, uacpi_u16 *v) { __asm__ volatile("inw %1, %0" : "=a"(*v) : "Nd"(PORT(h, off))); return UACPI_STATUS_OK; }
uacpi_status uacpi_kernel_io_read32(uacpi_handle h, uacpi_size off, uacpi_u32 *v) { __asm__ volatile("inl %1, %0" : "=a"(*v) : "Nd"(PORT(h, off))); return UACPI_STATUS_OK; }
uacpi_status uacpi_kernel_io_write8(uacpi_handle h, uacpi_size off, uacpi_u8 v) { out8(PORT(h, off), v); return UACPI_STATUS_OK; }
uacpi_status uacpi_kernel_io_write16(uacpi_handle h, uacpi_size off, uacpi_u16 v) { __asm__ volatile("outw %0, %1" :: "a"(v), "Nd"(PORT(h, off))); return UACPI_STATUS_OK; }
uacpi_status uacpi_kernel_io_write32(uacpi_handle h, uacpi_size off, uacpi_u32 v) { __asm__ volatile("outl %0, %1" :: "a"(v), "Nd"(PORT(h, off))); return UACPI_STATUS_OK; }

typedef struct { uacpi_pci_address a; } PciDev;
uacpi_status uacpi_kernel_pci_device_open(uacpi_pci_address a, uacpi_handle *h) {
    PciDev *d;
    if (a.segment) return UACPI_STATUS_NOT_FOUND;
    if (!(d = mem_get(sizeof(*d)))) return UACPI_STATUS_OUT_OF_MEMORY;
    d->a = a;
    *h = d;
    return UACPI_STATUS_OK;
}
void uacpi_kernel_pci_device_close(uacpi_handle h) { mem_put(h); }
static uacpi_u32 pci_get(uacpi_handle h, uacpi_size off) {
    PciDev *d = h;
    return off < 256 ? C->pci_read(d->a.bus, d->a.device, d->a.function, (acb_u32)off & ~3u) : 0xFFFFFFFFu;
}
static uacpi_status pci_put(uacpi_handle h, uacpi_size off, uacpi_u32 v, uacpi_u32 mask) {
    PciDev *d = h;
    int shift = (int)(off & 3) * 8;
    if (off >= 256) return UACPI_STATUS_INVALID_ARGUMENT;
    if (mask != 0xFFFFFFFFu) v = (pci_get(h, off) & ~(mask << shift)) | (v & mask) << shift;
    C->pci_write(d->a.bus, d->a.device, d->a.function, (acb_u32)off & ~3u, v);
    return UACPI_STATUS_OK;
}
uacpi_status uacpi_kernel_pci_read8(uacpi_handle h, uacpi_size off, uacpi_u8 *v) { *v = (uacpi_u8)(pci_get(h, off) >> (off & 3) * 8); return UACPI_STATUS_OK; }
uacpi_status uacpi_kernel_pci_read16(uacpi_handle h, uacpi_size off, uacpi_u16 *v) { *v = (uacpi_u16)(pci_get(h, off) >> (off & 2) * 8); return UACPI_STATUS_OK; }
uacpi_status uacpi_kernel_pci_read32(uacpi_handle h, uacpi_size off, uacpi_u32 *v) { *v = pci_get(h, off); return UACPI_STATUS_OK; }
uacpi_status uacpi_kernel_pci_write8(uacpi_handle h, uacpi_size off, uacpi_u8 v) { return pci_put(h, off, v, 0xFF); }
uacpi_status uacpi_kernel_pci_write16(uacpi_handle h, uacpi_size off, uacpi_u16 v) { return pci_put(h, off & ~1ull, v, 0xFFFF); }
uacpi_status uacpi_kernel_pci_write32(uacpi_handle h, uacpi_size off, uacpi_u32 v) { return pci_put(h, off, v, 0xFFFFFFFFu); }

/* --- Time ------------------------------------------------------------------------ */
uacpi_u64 uacpi_kernel_get_nanoseconds_since_boot(void) { return C->time_ns(); }
uacpi_u64 now_ms(void) { return C->time_ns() / 1000000; }
void uacpi_kernel_stall(uacpi_u8 us) {
    uacpi_u64 end = C->time_ns() + us * 1000ull;
    while (C->time_ns() < end) __asm__ volatile("pause");
}
void uacpi_kernel_sleep(uacpi_u64 ms) { C->sleep_ms(ms ? ms : 1); }

/* --- Jobs for later ---------------------------------------------------------------- */
typedef struct Job { struct Job *next; uacpi_work_handler fn; uacpi_handle ctx; } Job;
static Job *jobs, **jobs_end = &jobs;
static int jobs_open;
uacpi_handle uacpi_kernel_create_work_item(void) { return mem_get(sizeof(Job)); }
void uacpi_kernel_free_work_item(uacpi_handle h) { mem_put(h); }
void uacpi_kernel_schedule_work(uacpi_work_type type, uacpi_handle item, uacpi_work_handler fn, uacpi_handle ctx) {
    Job *j = item;
    (void)type;
    j->next = 0; j->fn = fn; j->ctx = ctx;
    *jobs_end = j;
    jobs_end = &j->next;
    jobs_open++;
}
int run_waiting(void) {
    int n = 0;
    while (jobs && n < 200) {                   /* (a job may add new ones, or use its item again) */
        Job *j = jobs;
        jobs = j->next;
        if (!jobs) jobs_end = &jobs;
        j->fn(j->ctx);
        jobs_open--;
        n++;
    }
    return n;
}

/* --- The chip's interrupt: asked, not used ------------------------------------------- */
static uacpi_interrupt_handler sci;
static uacpi_handle sci_ctx;
static int in_sci;
uacpi_status uacpi_kernel_install_interrupt_handler(uacpi_u32 irq, uacpi_interrupt_handler h, uacpi_handle ctx, uacpi_handle *out) {
    (void)irq;
    if (sci) return UACPI_STATUS_ALREADY_EXISTS;
    sci = h; sci_ctx = ctx;
    *out = &sci;
    return UACPI_STATUS_OK;
}
uacpi_status uacpi_kernel_uninstall_interrupt_handler(uacpi_interrupt_handler h, uacpi_handle irq) {
    (void)h; (void)irq;
    sci = 0;
    return UACPI_STATUS_OK;
}
static void ask_sci(void) {
    if (!sci || in_sci) return;
    in_sci = 1;
    sci(sci_ctx);
    in_sci = 0;
}

/* --- Locks (one thread: they only count) ------------------------------------------------ */
typedef struct { int units; } Sem;
uacpi_handle uacpi_kernel_create_semaphore(uacpi_u32 units) {
    Sem *s = mem_get(sizeof(*s));
    if (s) s->units = (int)units;
    return s;
}
void uacpi_kernel_free_semaphore(uacpi_handle h) { mem_put(h); }
uacpi_status uacpi_kernel_wait_for_semaphore(uacpi_handle h, uacpi_u16 timeout) {
    Sem *s = h;
    uacpi_u64 end = now_ms() + (timeout == 0xFFFF ? 10000 : timeout);
    /* nobody else can signal it but the chip (the firmware gives back its lock) */
    while (s->units <= 0) {
        if (now_ms() >= end) return UACPI_STATUS_TIMEOUT;
        ask_sci();
        if (s->units <= 0) C->sleep_ms(1);
    }
    s->units--;
    return UACPI_STATUS_OK;
}
void uacpi_kernel_signal_semaphore(uacpi_handle h) { ((Sem *)h)->units++; }
uacpi_handle uacpi_kernel_create_spinlock(void) { return mem_get(8); }
void uacpi_kernel_free_spinlock(uacpi_handle h) { mem_put(h); }
uacpi_cpu_flags uacpi_kernel_lock_spinlock(uacpi_handle h) { (void)h; return 0; }
void uacpi_kernel_unlock_spinlock(uacpi_handle h, uacpi_cpu_flags f) { (void)h; (void)f; }
uacpi_interrupt_state uacpi_kernel_disable_interrupts(void) { return 0; }
void uacpi_kernel_restore_interrupts(uacpi_interrupt_state s) { (void)s; }
uacpi_thread_id uacpi_kernel_get_thread_id(void) { return (uacpi_thread_id)1; }
uacpi_status uacpi_kernel_wait_for_work_completion(void) { ask_sci(); run_waiting(); return UACPI_STATUS_OK; }

uacpi_status uacpi_kernel_handle_firmware_request(uacpi_firmware_request *r) {
    if (r->type == UACPI_FIRMWARE_REQUEST_TYPE_FATAL)
        say("ACPI: the firmware reports a fatal error (type %x, code %x)", r->fatal.type, r->fatal.code);
    return UACPI_STATUS_OK;
}

/* --- Start ---------------------------------------------------------------------------- */
int node_there(Node *n) {
    uacpi_u32 sta = 0;
    if (uacpi_eval_sta(n, &sta) != UACPI_STATUS_OK) return 0;      /* (no _STA: uACPI says "all there") */
    return (sta & ACPI_STA_RESULT_DEVICE_PRESENT) || (sta & ACPI_STA_RESULT_DEVICE_FUNCTIONING);
}

static uacpi_interrupt_ret power_button(uacpi_handle ctx) {
    (void)ctx;
    happened |= AC_POWER_BUTTON;
    return UACPI_INTERRUPT_HANDLED;
}

static int step(const char *what, uacpi_status s) {
    if (s == UACPI_STATUS_OK) return 1;
    say("ACPI: %s: %s", what, uacpi_status_to_string(s));
    return 0;
}

static SYSV int m_start(void) {
    uacpi_u64 t = now_ms();
    if (!step("cannot start", uacpi_initialize(0))) return -1;
    uacpi_context_set_loop_timeout(3);          /* a firmware program that never ends: give up after 3 s */
    if (!step("the PC's tables cannot be read", uacpi_namespace_load())) return -1;
    ec_start();                                 /* before the devices are started: their programs ask it */
    surface_start();
    if (!step("the devices did not start", uacpi_namespace_initialize())) return -1;
    step("events", uacpi_finalize_gpe_initialization());
    uacpi_install_fixed_event_handler(UACPI_FIXED_EVENT_POWER_BUTTON, power_button, 0);   /* (many tablets have none) */
    battery_find();
    run_waiting();
    say("ACPI: ready after %llu ms", (unsigned long long)(now_ms() - t));
    return 0;
}

static SYSV int m_work(void) {
    int h;
    ask_sci();
    ec_work();
    run_waiting();
    h = happened;
    happened = 0;
    return h;
}

static SYSV void m_battery(AcBattery *out) { battery_read(out); }
static SYSV int m_light(int percent) { return light_do(percent); }

static const AcModule mod = {ACPIMOD_VERSION, m_start, m_work, m_battery, m_light};

SYSV const AcModule *acpimod_entry(const AcColibri *colibri) {
    if (colibri->version != ACPIMOD_VERSION) return 0;
    C = colibri;
    return &mod;
}
