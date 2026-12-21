/* Colibri WiFi module -- the translation layer.

   OpenBSD's iwx driver and net80211 call kernel functions (malloc, mbufs,
   timeouts, tasks, DMA, PCI, tsleep ...). They are all here, done with
   what Colibri offers through the bridge (bridge.h).

   How it runs: there is one thread. Colibri calls poll() often; poll()
   checks the card (the interrupt handler, called by hand), runs timeouts
   that are due and queued tasks. When the driver "sleeps" (tsleep_nsec) to
   wait for the card, the card is checked over and over until wakeup()
   or the time is up. */
#include "compat/bsd.h"
#include <sys/queue.h>
#include <sys/tree.h>
#include <net/if_media.h>
#include <netinet/if_ether.h>
#include <net80211/ieee80211_var.h>
#include <net80211/ieee80211_radiotap.h>
#include <net80211/ieee80211_priv.h>
#include <crypto/md5.h>
#include <crypto/sha1.h>
#include <crypto/sha2.h>
#include <crypto/hmac.h>
/* the driver's softc starts like this (if_iwxvar.h: struct iwx_softc) */
struct iwx_softc_start { struct device sc_dev; struct ieee80211com sc_ic; };
#include "bridge.h"
#include "signoff.h"

static const WfColibri *C;

/* --- Text ----------------------------------------------------------------------- */
void *memcpy(void *d, const void *s, size_t n) { char *a = d; const char *b = s; while (n--) *a++ = *b++; return d; }
void *memmove(void *d, const void *s, size_t n) {
    char *a = d; const char *b = s;
    if (a < b) while (n--) *a++ = *b++;
    else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
void *memset(void *d, int c, size_t n) { unsigned char *a = d; while (n--) *a++ = (unsigned char)c; return d; }
int memcmp(const void *x, const void *y, size_t n) {
    const unsigned char *a = x, *b = y;
    for (; n; n--, a++, b++) if (*a != *b) return *a - *b;
    return 0;
}
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
int strcmp(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return (unsigned char)*a - (unsigned char)*b; }
int strncmp(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) { if (*a != *b) return (unsigned char)*a - (unsigned char)*b; if (!*a) return 0; }
    return 0;
}
char *strchr(const char *s, int c) { for (; *s; s++) if (*s == (char)c) return (char *)s; return c ? 0 : (char *)s; }
size_t strlcpy(char *d, const char *s, size_t n) {
    size_t l = strlen(s);
    if (n) { size_t k = l < n - 1 ? l : n - 1; memcpy(d, s, k); d[k] = 0; }
    return l;
}
size_t strlcat(char *d, const char *s, size_t n) { size_t l = strlen(d); return l + strlcpy(d + l, s, n > l ? n - l : 0); }
void explicit_bzero(void *p, size_t n) { volatile unsigned char *a = p; while (n--) *a++ = 0; }
int timingsafe_bcmp(const void *x, const void *y, size_t n) {
    const unsigned char *a = x, *b = y; int r = 0;
    while (n--) r |= *a++ ^ *b++;
    return r != 0;
}

int vsnprintf(char *out, size_t max, const char *f, va_list ap) {
    size_t n = 0;
#define PUT(c) do { char put_ = (char)(c); if (n + 1 < max) out[n] = put_; n++; } while (0)   /* (c once, also when full: PUT(buf[--len]) must count down) */
    for (; *f; f++) {
        char buf[32], pad = ' ', *s;
        int width = 0, left = 0, lng = 0, len, i, prec = -1;
        unsigned long long v;
        int neg = 0, base = 10, upper = 0;
        if (*f != '%') { PUT(*f); continue; }
        f++;
        for (; *f == '-' || *f == '0' || *f == '+' || *f == ' ' || *f == '#'; f++) { if (*f == '-') left = 1; if (*f == '0') pad = '0'; }
        if (*f == '*') { width = va_arg(ap, int); f++; }
        while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0';
        if (*f == '.') { f++; prec = 0; if (*f == '*') { prec = va_arg(ap, int); f++; } while (*f >= '0' && *f <= '9') prec = prec * 10 + *f++ - '0'; }
        while (*f == 'l' || *f == 'z' || *f == 'h' || *f == 'j' || *f == 'q' || *f == 't') { if (*f == 'l' || *f == 'z' || *f == 'j' || *f == 'q' || *f == 't') lng++; f++; }
        switch (*f) {
        case 's':
            s = va_arg(ap, char *);
            if (!s) s = "(null)";
            len = (int)strlen(s);
            if (prec >= 0 && len > prec) len = prec;
            if (!left) for (i = len; i < width; i++) PUT(' ');
            for (i = 0; i < len; i++) PUT(s[i]);
            if (left) for (i = len; i < width; i++) PUT(' ');
            continue;
        case 'c': PUT((char)va_arg(ap, int)); continue;
        case '%': PUT('%'); continue;
        case 'p': v = (unsigned long long)va_arg(ap, void *); base = 16; PUT('0'); PUT('x'); break;
        case 'd': case 'i': {
            long long sv = lng ? va_arg(ap, long long) : va_arg(ap, int);
            if (sv < 0) { neg = 1; v = (unsigned long long)-sv; } else v = (unsigned long long)sv;
            break;
        }
        case 'b':                                   /* OpenBSD's %b: number, then bit names -- just the number */
            v = va_arg(ap, unsigned int); (void)va_arg(ap, char *); base = 16; break;
        case 'X': upper = 1; /* fall through */
        case 'x': base = 16; /* fall through */
        case 'u': case 'o':
            if (*f == 'o') base = 8;
            v = lng ? va_arg(ap, unsigned long long) : va_arg(ap, unsigned int);
            break;
        default: PUT('%'); PUT(*f); continue;
        }
        len = 0;
        do { int d = (int)(v % base); buf[len++] = (char)(d < 10 ? '0' + d : (upper ? 'A' : 'a') + d - 10); v /= base; } while (v);
        if (neg) { if (pad == '0') { PUT('-'); width--; } else buf[len++] = '-'; }
        if (!left) for (i = len; i < width; i++) PUT(pad);
        while (len) PUT(buf[--len]);
        if (left) for (i = len; i < width; i++) PUT(' ');
    }
    if (max) out[n < max ? n : max - 1] = 0;
#undef PUT
    return (int)n;
}
int snprintf(char *out, size_t max, const char *f, ...) {
    va_list ap; int n;
    va_start(ap, f); n = vsnprintf(out, max, f, ap); va_end(ap);
    return n;
}

/* printf: OpenBSD prints in pieces ("iwx0: " ... "\n"); whole lines go to the log */
static char line[256];
static int line_n;
static char *report;                                /* attach(): also into this text */
static int report_n, report_max;
static void out_text(const char *s, int n) {
    for (int i = 0; i < n; i++) {
        if (report && report_n < report_max - 1) report[report_n++] = s[i], report[report_n] = 0;
        if (s[i] == '\n' || line_n == (int)sizeof(line) - 1) {
            line[line_n] = 0;
            if (line_n) C->log(line);
            line_n = 0;
        } else line[line_n++] = s[i];
    }
}
int printf(const char *f, ...) {
    char buf[512]; va_list ap; int n;
    va_start(ap, f); n = vsnprintf(buf, sizeof(buf), f, ap); va_end(ap);
    out_text(buf, n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1);
    return n;
}
void log(int level, const char *f, ...) {
    char buf[512]; va_list ap; int n;
    (void)level;
    va_start(ap, f); n = vsnprintf(buf, sizeof(buf), f, ap); va_end(ap);
    out_text(buf, n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1);
}
static void say(const char *f, ...) {
    char buf[512]; va_list ap; int n;
    va_start(ap, f); n = vsnprintf(buf, sizeof(buf), f, ap); va_end(ap);
    out_text(buf, n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1);
}
/* a panic must not take Colibri down: note it, stop the WiFi and jump back
   out of the module to where Colibri called it (GUARD in every entry) */
static int broken;
static void *panic_jump[5];
static int guarded;
__dead void panic(const char *f, ...) {
    char buf[300]; va_list ap;
    va_start(ap, f); vsnprintf(buf, sizeof(buf), f, ap); va_end(ap);
    C->log("WiFi: driver stopped (panic):");
    C->log(buf);
    broken = 1;
    if (guarded) __builtin_longjmp(panic_jump, 1);
    for (;;) __asm__ volatile("pause");
}

/* --- Memory: everything in whole pages (phys = virt, so it is ready for DMA) ---- */
typedef struct { uint64_t pages; uint64_t pad; } Hdr;
void *malloc(size_t size, int type, int flags) {
    uint64_t pages = (size + sizeof(Hdr) + PAGE_SIZE - 1) / PAGE_SIZE, a;
    (void)type; (void)flags;
    a = C->pages_alloc(pages);
    if (!a) { printf("WiFi: out of memory (%lu bytes)\n", (unsigned long)size); return 0; }
    ((Hdr *)a)->pages = pages;
    return (void *)(a + sizeof(Hdr));               /* (pages come zeroed: M_ZERO is free) */
}
void *mallocarray(size_t n, size_t size, int type, int flags) { return malloc(n * size, type, flags); }
void free(void *p, int type, size_t size) {
    (void)type; (void)size;
    if (!p) return;
    Hdr *h = (Hdr *)((char *)p - sizeof(Hdr));
    C->pages_free((uint64_t)h, h->pages);
}

/* --- Time --------------------------------------------------------------------- */
int hz = 100;
int ticks;
int cold = 0;
volatile time_t time_uptime, time_second;
static void clock_update(void) {
    uint64_t ns = C->time_ns();
    ticks = (int)(ns / 10000000ULL);
    time_uptime = time_second = (time_t)(ns / 1000000000ULL) + 1;
}
uint64_t getnsecuptime(void) { return C->time_ns(); }
uint64_t nsecuptime(void) { return C->time_ns(); }
time_t getuptime(void) { clock_update(); return time_uptime; }
void getmicrouptime(struct timeval *tv) { uint64_t ns = C->time_ns(); tv->tv_sec = ns / 1000000000ULL; tv->tv_usec = (ns / 1000) % 1000000; }
void microuptime(struct timeval *tv) { getmicrouptime(tv); }
void getmicrotime(struct timeval *tv) { getmicrouptime(tv); }
void microtime(struct timeval *tv) { getmicrouptime(tv); }
void nanouptime(struct timespec *ts) { uint64_t ns = C->time_ns(); ts->tv_sec = ns / 1000000000ULL; ts->tv_nsec = ns % 1000000000ULL; }
void DELAY(unsigned int us) {
    uint64_t end = C->time_ns() + (uint64_t)us * 1000;
    while (C->time_ns() < end) __asm__ volatile("pause");
}
int ratecheck(struct timeval *last, const struct timeval *min) {
    struct timeval now, d;
    getmicrouptime(&now);
    timersub(&now, last, &d);
    if (timercmp(&d, min, >=) || (last->tv_sec == 0 && last->tv_usec == 0)) { *last = now; return 1; }
    return 0;
}

/* --- Timeouts and tasks ----------------------------------------------------------- */
static struct timeout *timeouts;
void timeout_set(struct timeout *t, void (*fn)(void *), void *arg) {
    t->to_func = fn; t->to_arg = arg; t->to_flags = TIMEOUT_INITIALIZED; t->to_next = 0;
}
int timeout_del(struct timeout *t) {
    struct timeout **pp;
    if (!(t->to_flags & TIMEOUT_ONQUEUE)) return 0;
    for (pp = &timeouts; *pp; pp = &(*pp)->to_next) if (*pp == t) { *pp = t->to_next; break; }
    t->to_flags &= ~TIMEOUT_ONQUEUE;
    return 1;
}
int timeout_add_nsec(struct timeout *t, uint64_t ns) {
    int was = timeout_del(t);
    t->to_time = C->time_ns() + ns;
    t->to_flags |= TIMEOUT_ONQUEUE | TIMEOUT_INITIALIZED;
    t->to_next = timeouts;
    timeouts = t;
    return !was;
}
int timeout_add(struct timeout *t, int tk) { return timeout_add_nsec(t, (uint64_t)(tk < 0 ? 0 : tk) * 10000000ULL); }
int timeout_add_sec(struct timeout *t, int s) { return timeout_add_nsec(t, SEC_TO_NSEC(s)); }
int timeout_add_msec(struct timeout *t, uint64_t ms) { return timeout_add_nsec(t, MSEC_TO_NSEC(ms)); }
int timeout_add_usec(struct timeout *t, uint64_t us) { return timeout_add_nsec(t, USEC_TO_NSEC(us)); }
static void run_timeouts(void) {
    uint64_t now = C->time_ns();
    for (int round = 0; round < 32; round++) {          /* one due timeout at a time: the list changes */
        struct timeout *t, *due = 0;
        for (t = timeouts; t; t = t->to_next) if (t->to_time <= now) { due = t; break; }
        if (!due) return;
        timeout_del(due);
        due->to_func(due->to_arg);
    }
}

struct taskq { int dummy; };
static struct taskq the_taskq;
struct taskq *const systq = &the_taskq, *const systqmp = &the_taskq, *const net_tq_ = &the_taskq;
static struct task *tasks_head, *tasks_tail;
void task_set(struct task *t, void (*fn)(void *), void *arg) { t->t_func = fn; t->t_arg = arg; t->t_flags = 0; t->t_next = 0; }
int task_add(struct taskq *q, struct task *t) {
    (void)q;
    if (t->t_flags & TASK_ONQUEUE) return 0;
    t->t_flags |= TASK_ONQUEUE;
    t->t_next = 0;
    if (tasks_tail) tasks_tail->t_next = t; else tasks_head = t;
    tasks_tail = t;
    return 1;
}
int task_del(struct taskq *q, struct task *t) {
    struct task **pp, *prev = 0;
    (void)q;
    if (!(t->t_flags & TASK_ONQUEUE)) return 0;
    for (pp = &tasks_head; *pp; prev = *pp, pp = &(*pp)->t_next)
        if (*pp == t) { *pp = t->t_next; if (tasks_tail == t) tasks_tail = prev; break; }
    t->t_flags &= ~TASK_ONQUEUE;
    return 1;
}
struct taskq *taskq_create(const char *name, unsigned int n, int ipl, unsigned int flags) { (void)name; (void)n; (void)ipl; (void)flags; return &the_taskq; }
static int running_task;
static void run_tasks(void) {
    if (running_task) return;                           /* a task that sleeps: no tasks inside it */
    running_task = 1;
    for (int round = 0; round < 16 && tasks_head; round++) {
        struct task *t = tasks_head;
        tasks_head = t->t_next;
        if (!tasks_head) tasks_tail = 0;
        t->t_flags &= ~TASK_ONQUEUE;
        t->t_func(t->t_arg);
    }
    running_task = 0;
}
void taskq_barrier(struct taskq *q) { (void)q; run_tasks(); }
void taskq_del_barrier(struct taskq *q, struct task *t) { task_del(q, t); }

/* --- Sleeping and waking ---------------------------------------------------------- */
static int (*intr_fn)(void *);
static void *intr_arg;
#define MAX_SLEEP 8
static const volatile void *sleeping[MAX_SLEEP];
static int woken[MAX_SLEEP], sleep_depth;
void wakeup(const volatile void *ident) {
    for (int i = 0; i < sleep_depth; i++) if (sleeping[i] == ident) woken[i] = 1;
}
int tsleep_nsec(const volatile void *ident, int prio, const char *wmesg, uint64_t nsecs) {
    uint64_t end = nsecs == INFSLP ? C->time_ns() + SEC_TO_NSEC(10) : C->time_ns() + nsecs;   /* never forever */
    int me, r = EWOULDBLOCK;
    (void)prio; (void)wmesg;
    if (sleep_depth >= MAX_SLEEP) { DELAY(1000); return EWOULDBLOCK; }
    me = sleep_depth++;
    sleeping[me] = ident;
    woken[me] = 0;
    while (!broken) {
        if (intr_fn) intr_fn(intr_arg);                 /* "interrupt": look at the card */
        clock_update();
        run_timeouts();
        run_tasks();            /* OpenBSD's task thread works while this one sleeps: e.g. the scan
                                   start waits here for the task that switches the state to SCAN */
        if (woken[me]) { r = 0; break; }
        if (C->time_ns() >= end) break;
        DELAY(20);
    }
    sleep_depth--;
    return r;
}
void refcnt_rele_wake(struct refcnt *r) { if (refcnt_rele(r)) wakeup(r); }
void refcnt_finalize(struct refcnt *r, const char *wmesg) {
    refcnt_rele(r);
    for (int i = 0; i < 100 && r->r_refs; i++) { run_tasks(); tsleep_nsec(r, 0, wmesg, MSEC_TO_NSEC(10)); }
}

/* --- Random --------------------------------------------------------------------- */
uint32_t arc4random(void) { return (uint32_t)C->random(); }
void arc4random_buf(void *p, size_t n) {
    unsigned char *b = p;
    while (n) { uint64_t v = C->random(); for (int i = 0; i < 8 && n; i++, n--) *b++ = (unsigned char)(v >> (i * 8)); }
}
uint32_t arc4random_uniform(uint32_t upper) { return upper ? (uint32_t)(C->random() % upper) : 0; }

/* --- Firmware from the stick: /drivers/wifi/<name> ---------------------------------- */
int loadfirmware(const char *name, u_char **buf, size_t *len) {
    char path[128];
    wfb_u64 size = 0;
    const void *data;
    snprintf(path, sizeof(path), "/drivers/wifi/%s", name);
    data = C->file(path, &size);
    if (!data) { printf("WiFi: firmware file %s is missing on the stick\n", path); return ENOENT; }
    *buf = malloc(size, M_DEVBUF, M_WAITOK);       /* the driver frees it */
    if (!*buf) return ENOMEM;
    memcpy(*buf, data, size);
    *len = size;
    return 0;
}

/* --- Packets (mbufs) --------------------------------------------------------------- */
static struct mbuf *mbuf_new(unsigned int size, int hdr) {
    struct mbuf *m = malloc(sizeof(struct mbuf) + size, M_DEVBUF, M_NOWAIT);
    if (!m) return 0;
    m->m_ext.ext_buf = (caddr_t)(m + 1);
    m->m_ext.ext_size = size;
    m->m_data = m->m_ext.ext_buf;
    m->m_type = MT_DATA;
    m->m_flags = hdr ? M_PKTHDR : 0;
    return m;
}
struct mbuf *m_get(int how, int type) { struct mbuf *m = mbuf_new(MLEN, 0); (void)how; if (m) m->m_type = (short)type; return m; }
struct mbuf *m_gethdr(int how, int type) { struct mbuf *m = mbuf_new(MHLEN, 1); (void)how; if (m) m->m_type = (short)type; return m; }
/* a bigger buffer for m: a new mbuf with the same header takes m's place */
struct mbuf *m_clget(struct mbuf *m, int how, unsigned int size) {
    struct mbuf *n;
    (void)how;
    if (!m) { n = mbuf_new(size, 1); if (n) n->m_flags |= M_EXT; return n; }
    /* the caller keeps using m: give m itself a big buffer (the old small one is lost inside m's block) */
    {
        caddr_t buf = malloc(size, M_DEVBUF, M_NOWAIT);
        if (!buf) return 0;
        m->m_ext.ext_buf = buf;
        m->m_ext.ext_size = size;
        m->m_data = buf;
        m->m_flags |= M_EXT | M_EXTWR;              /* M_EXTWR here: the buffer is a malloc of its own */
    }
    return m;
}
struct mbuf *m_free(struct mbuf *m) {
    struct mbuf *n;
    if (!m) return 0;
    n = m->m_next;
    if (m->m_flags & M_EXTWR) free(m->m_ext.ext_buf, M_DEVBUF, 0);
    free(m, M_DEVBUF, 0);
    return n;
}
void m_freem(struct mbuf *m) { while (m) m = m_free(m); }
unsigned int m_length(struct mbuf *m) { unsigned int n = 0; for (; m; m = m->m_next) n += m->m_len; return n; }
void m_adj(struct mbuf *mp, int req) {
    struct mbuf *m;
    int len = req;
    if (!mp) return;
    if (len >= 0) {
        for (m = mp; m && len > 0; m = m->m_next) {
            int k = len < (int)m->m_len ? len : (int)m->m_len;
            m->m_len -= k; m->m_data += k; len -= k;
        }
        if (mp->m_flags & M_PKTHDR) mp->m_pkthdr.len -= req - len;
    } else {
        int total = (int)m_length(mp), keep = total + len;
        if (keep < 0) keep = 0;
        for (m = mp; m; m = m->m_next) {
            if ((int)m->m_len >= keep) { m->m_len = keep; keep = 0; } else keep -= m->m_len;
        }
        if (mp->m_flags & M_PKTHDR) mp->m_pkthdr.len = total + len < 0 ? 0 : total + len;
    }
}
void m_copydata(struct mbuf *m, int off, int len, void *p) {
    char *cp = p;
    while (m && off >= (int)m->m_len) { off -= m->m_len; m = m->m_next; }
    while (m && len > 0) {
        int k = (int)m->m_len - off < len ? (int)m->m_len - off : len;
        memcpy(cp, mtod(m, char *) + off, k);
        cp += k; len -= k; off = 0; m = m->m_next;
    }
}
/* everything in one buffer (with some room in front, for headers) */
static struct mbuf *m_flatten(struct mbuf *m, int front) {
    unsigned int total = m_length(m);
    struct mbuf *n;
    if (!m->m_next && M_LEADINGSPACE(m) >= front) return m;
    n = mbuf_new(total + front + 64, 1);
    if (!n) { m_freem(m); return 0; }
    n->m_pkthdr = m->m_pkthdr;
    n->m_flags = (m->m_flags & ~(M_EXT | M_EXTWR)) | M_PKTHDR;
    n->m_type = m->m_type;
    n->m_nextpkt = m->m_nextpkt;
    n->m_data += front;
    m_copydata(m, 0, total, n->m_data);
    n->m_len = total;
    n->m_pkthdr.len = total;
    m_freem(m);
    return n;
}
struct mbuf *m_pullup(struct mbuf *m, int len) {
    if (m->m_len >= (unsigned int)len) return m;
    if ((int)m_length(m) < len) { m_freem(m); return 0; }
    return m_flatten(m, 0);
}
int m_defrag(struct mbuf *m, int how) {
    struct mbuf *n;
    (void)how;
    if (!m->m_next) return 0;
    n = m_flatten(m_copym(m, 0, M_COPYALL, M_NOWAIT), 0);
    if (!n) return ENOBUFS;
    /* m must stay the same pointer: move n's buffer into m */
    m_freem(m->m_next);
    m->m_next = 0;
    if (m->m_flags & M_EXTWR) free(m->m_ext.ext_buf, M_DEVBUF, 0);
    {
        caddr_t buf = malloc(n->m_len + 64, M_DEVBUF, M_NOWAIT);
        if (!buf) { m_freem(n); return ENOBUFS; }
        memcpy(buf, n->m_data, n->m_len);
        m->m_ext.ext_buf = buf; m->m_ext.ext_size = n->m_len + 64;
        m->m_data = buf; m->m_len = n->m_len; m->m_pkthdr.len = n->m_len;
        m->m_flags |= M_EXT | M_EXTWR;
    }
    m_freem(n);
    return 0;
}
struct mbuf *m_copym(struct mbuf *m, int off, int len, int how) {
    int total = (int)m_length(m);
    struct mbuf *n;
    (void)how;
    if (len == M_COPYALL || off + len > total) len = total - off;
    if (len < 0) return 0;
    n = mbuf_new(len + 64, 1);
    if (!n) return 0;
    if (m->m_flags & M_PKTHDR) n->m_pkthdr = m->m_pkthdr;
    n->m_type = m->m_type;
    n->m_flags |= m->m_flags & (M_BCAST | M_MCAST);
    n->m_data += 32;
    m_copydata(m, off, len, n->m_data);
    n->m_len = len;
    n->m_pkthdr.len = len;
    return n;
}
struct mbuf *m_dup_pkt(struct mbuf *m, unsigned int adj, int how) {
    struct mbuf *n = m_copym(m, 0, M_COPYALL, how);
    (void)adj;
    if (n) n->m_flags = (m->m_flags & ~(M_EXT | M_EXTWR)) | M_PKTHDR;
    return n;
}
int m_dup_pkthdr(struct mbuf *to, struct mbuf *from, int how) {
    (void)how;
    to->m_pkthdr = from->m_pkthdr;
    to->m_flags = (to->m_flags & (M_EXT | M_EXTWR)) | (from->m_flags & ~(M_EXT | M_EXTWR)) | M_PKTHDR;
    return 0;
}
int m_copyback(struct mbuf *m0, int off, int len, const void *cp, int how) {
    struct mbuf *m = m0;
    const char *p = cp;
    (void)how;
    while (m && off >= (int)m->m_len) { off -= m->m_len; if (!m->m_next) break; m = m->m_next; }
    while (len > 0 && m) {
        int room = (int)m->m_len - off, k;
        if (room <= 0) {                              /* past the end: grow the last mbuf */
            int space = M_TRAILINGSPACE(m);
            if (space <= 0) return ENOBUFS;
            k = len < space ? len : space;
            memcpy(mtod(m, char *) + m->m_len, p, k);
            m->m_len += k;
        } else {
            k = len < room ? len : room;
            memcpy(mtod(m, char *) + off, p, k);
        }
        p += k; len -= k; off = 0;
        if (len > 0 && m->m_next) m = m->m_next;
    }
    if (m0->m_flags & M_PKTHDR) m0->m_pkthdr.len = (int)m_length(m0);
    return len ? ENOBUFS : 0;
}
struct mbuf *m_prepend(struct mbuf *m, int len, int how) {
    (void)how;
    if (M_LEADINGSPACE(m) < len || m->m_next) {
        m = m_flatten(m, len + 32);
        if (!m) return 0;
    }
    m->m_data -= len;
    m->m_len += len;
    if (m->m_flags & M_PKTHDR) m->m_pkthdr.len += len;
    return m;
}
/* make hlen bytes of room at skip (for crypto headers); *off: where inside the returned mbuf */
struct mbuf *m_makespace(struct mbuf *m0, int skip, int hlen, int *off) {
    struct mbuf *m = m_flatten(m0, 0);
    int total;
    if (!m) return 0;
    total = (int)m->m_len;
    if (M_TRAILINGSPACE(m) < hlen) {
        caddr_t buf = malloc(total + hlen + 64, M_DEVBUF, M_NOWAIT);
        if (!buf) return 0;
        memcpy(buf, m->m_data, total);
        if (m->m_flags & M_EXTWR) free(m->m_ext.ext_buf, M_DEVBUF, 0);
        m->m_ext.ext_buf = buf; m->m_ext.ext_size = total + hlen + 64; m->m_data = buf;
        m->m_flags |= M_EXT | M_EXTWR;
    }
    memmove(m->m_data + skip + hlen, m->m_data + skip, total - skip);
    m->m_len += hlen;
    m->m_pkthdr.len = m->m_len;
    *off = skip;
    return m;
}
struct mbuf *m_getptr(struct mbuf *m, int loc, int *off) {
    while (m && loc >= (int)m->m_len) { loc -= m->m_len; m = m->m_next; }
    if (m) *off = loc;
    return m;
}
void m_cat(struct mbuf *m, struct mbuf *n) { while (m->m_next) m = m->m_next; m->m_next = n; }
struct mbuf *m_split(struct mbuf *m0, int len, int how) {
    struct mbuf *n;
    int total = (int)m_length(m0);
    if (len >= total) return 0;
    n = m_copym(m0, len, total - len, how);
    if (!n) return 0;
    m_adj(m0, len - total);
    return n;
}
void ml_enqueue(struct mbuf_list *l, struct mbuf *m) {
    m->m_nextpkt = 0;
    if (l->ml_tail) l->ml_tail->m_nextpkt = m; else l->ml_head = m;
    l->ml_tail = m;
    l->ml_len++;
}
struct mbuf *ml_dequeue(struct mbuf_list *l) {
    struct mbuf *m = l->ml_head;
    if (!m) return 0;
    l->ml_head = m->m_nextpkt;
    if (!l->ml_head) l->ml_tail = 0;
    l->ml_len--;
    m->m_nextpkt = 0;
    return m;
}
void ml_purge(struct mbuf_list *l) { struct mbuf *m; while ((m = ml_dequeue(l))) m_freem(m); }
int mq_enqueue(struct mbuf_queue *q, struct mbuf *m) {
    if (q->mq_list.ml_len >= q->mq_maxlen) { q->mq_drops++; m_freem(m); return ENOBUFS; }
    ml_enqueue(&q->mq_list, m);
    return 0;
}
struct mbuf *mq_dequeue(struct mbuf_queue *q) { return ml_dequeue(&q->mq_list); }
unsigned int mq_purge(struct mbuf_queue *q) { unsigned int n = q->mq_list.ml_len; ml_purge(&q->mq_list); return n; }

/* --- The network interface ------------------------------------------------------------- */
static struct ifnet *the_if;
struct mbuf *ifq_dequeue(struct ifqueue *q) { return ml_dequeue(&q->ifq_list); }
int ifq_enqueue(struct ifqueue *q, struct mbuf *m) {
    if (q->ifq_list.ml_len >= (q->ifq_maxlen ? q->ifq_maxlen : 256)) { m_freem(m); return ENOBUFS; }
    ml_enqueue(&q->ifq_list, m);
    return 0;
}
void ifq_purge(struct ifqueue *q) { ml_purge(&q->ifq_list); }
void if_attach(struct ifnet *ifp) { the_if = ifp; }
void if_detach(struct ifnet *ifp) { (void)ifp; the_if = 0; }
void if_deactivate(struct ifnet *ifp) { (void)ifp; }
void if_link_state_change(struct ifnet *ifp) { (void)ifp; }
int if_setlladdr(struct ifnet *ifp, const uint8_t *a) { memcpy(((struct arpcom *)ifp)->ac_enaddr, a, ETHER_ADDR_LEN); return 0; }
void if_start(struct ifnet *ifp) { if (ifp->if_start) ifp->if_start(ifp); }
int if_enqueue(struct ifnet *ifp, struct mbuf *m) {
    int e = ifq_enqueue(&ifp->if_snd, m);
    if (!e) if_start(ifp);
    return e;
}
/* frames from the WiFi to Colibri (already plain Ethernet frames) */
static unsigned long dbg_rx_uni, dbg_rx_multi, dbg_rx_arp, dbg_rx_ip, dbg_rx_eapol, dbg_tx, dbg_tx_drop;
void if_input(struct ifnet *ifp, struct mbuf_list *ml) {
    static unsigned char frame[2048];
    struct mbuf *m;
    while ((m = ml_dequeue(ml))) {
        unsigned int n = m_length(m);
        if (n <= sizeof(frame)) {
            m_copydata(m, 0, n, frame);
            if (frame[0] & 1) dbg_rx_multi++; else dbg_rx_uni++;
            if (n >= 14 && frame[12] == 0x08 && frame[13] == 0x06) dbg_rx_arp++;
            else if (n >= 14 && frame[12] == 0x08 && frame[13] == 0x00) dbg_rx_ip++;
            else if (n >= 14 && frame[12] == 0x88 && frame[13] == 0x8e) dbg_rx_eapol++;
            C->rx(frame, n);
        }
        ifp->if_ipackets++;
        m_freem(m);
    }
}
struct ifnet *if_get(unsigned int i) { (void)i; return the_if; }
void if_put(struct ifnet *ifp) { (void)ifp; }

uint8_t etherbroadcastaddr[ETHER_ADDR_LEN] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
uint8_t etheranyaddr[ETHER_ADDR_LEN];
char *ether_sprintf(u_char *a) {
    static char buf[18];
    snprintf(buf, sizeof(buf), "%02x:%02x:%02x:%02x:%02x:%02x", a[0], a[1], a[2], a[3], a[4], a[5]);
    return buf;
}
void ether_ifattach(struct ifnet *ifp) { ifp->if_hdrlen = 14; ifp->if_mtu = 1500; if_attach(ifp); }
void ether_ifdetach(struct ifnet *ifp) { (void)ifp; }
int ether_ioctl(struct ifnet *ifp, struct arpcom *ac, u_long cmd, caddr_t data) { (void)ifp; (void)ac; (void)cmd; (void)data; return ENOTTY; }
int ether_addmulti(struct ifreq *ifr, struct arpcom *ac) { (void)ifr; (void)ac; return 0; }
int ether_delmulti(struct ifreq *ifr, struct arpcom *ac) { (void)ifr; (void)ac; return 0; }
int ether_output(struct ifnet *ifp, struct mbuf *m, struct sockaddr *dst, struct rtentry *rt) { (void)ifp; (void)dst; (void)rt; m_freem(m); return EOPNOTSUPP; }
uint32_t ether_crc32_le_update(uint32_t crc, const uint8_t *buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (crc & 1 ? 0xedb88320U : 0);
    }
    return crc;
}
int copyin(const void *u, void *k, size_t n) { memcpy(k, u, n); return 0; }
int copyout(const void *k, void *u, size_t n) { memcpy(u, k, n); return 0; }
int copyinstr(const void *u, void *k, size_t n, size_t *done) { size_t l = strlcpy(k, u, n); if (done) *done = l + 1; return 0; }
struct proc *curproc;
int suser(struct proc *p) { (void)p; return 0; }

/* media lists (ifconfig "media"): not needed, only the current word is kept */
void ifmedia_init(struct ifmedia *ifm, uint64_t mask, ifm_change_cb_t change, ifm_stat_cb_t status) {
    memset(ifm, 0, sizeof(*ifm));
    ifm->ifm_mask = mask; ifm->ifm_change_cb = change; ifm->ifm_status_cb = status;
    TAILQ_INIT(&ifm->ifm_list);
}
/* A real list after all: the WiFi code reads ifm_cur->ifm_media when a scan starts
   (an empty ifm_cur crashed "wifi scan" on a real PC) */
void ifmedia_add(struct ifmedia *ifm, uint64_t word, int data, void *aux) {
    struct ifmedia_entry *e = malloc(sizeof(*e), M_DEVBUF, M_WAITOK | M_ZERO);
    if (!e) return;
    e->ifm_media = word; e->ifm_data = (u_int)data; e->ifm_aux = aux;
    TAILQ_INSERT_TAIL(&ifm->ifm_list, e, ifm_list);
    ifm->ifm_nwords++;
}
void ifmedia_set(struct ifmedia *ifm, uint64_t word) {
    struct ifmedia_entry *e;
    TAILQ_FOREACH(e, &ifm->ifm_list, ifm_list)
        if (e->ifm_media == word) break;
    if (!e) {                                   /* not in the list: add it, like newer OpenBSD does */
        ifmedia_add(ifm, word, 0, 0);
        e = TAILQ_LAST(&ifm->ifm_list, ifmedia_list);
    }
    ifm->ifm_media = word;
    if (e) ifm->ifm_cur = e;
}
void ifmedia_delete_instance(struct ifmedia *ifm, uint64_t inst) {
    struct ifmedia_entry *e, *next;
    for (e = TAILQ_FIRST(&ifm->ifm_list); e; e = next) {
        next = TAILQ_NEXT(e, ifm_list);
        if (inst == IFM_INST_ANY || inst == IFM_INST(e->ifm_media)) {
            TAILQ_REMOVE(&ifm->ifm_list, e, ifm_list);
            if (ifm->ifm_cur == e) ifm->ifm_cur = 0;
            free(e, M_DEVBUF, sizeof(*e));
            ifm->ifm_nwords--;
        }
    }
}
int ifmedia_ioctl(struct ifnet *ifp, struct ifreq *ifr, struct ifmedia *ifm, u_long cmd) { (void)ifp; (void)ifr; (void)ifm; (void)cmd; return ENOTTY; }

/* WPA3 (SAE) is not built in: only WPA2 passwords */
int ieee80211_sae_derive_password_elem(uint8_t *a, const uint8_t *b, const uint8_t *c, const uint8_t *d) { (void)a; (void)b; (void)c; (void)d; return -1; }
int ieee80211_sae_derive_commit_elem(uint8_t *a, uint8_t *b, uint8_t *c, uint8_t *d, const uint8_t *e) { (void)a; (void)b; (void)c; (void)d; (void)e; return -1; }
uint16_t ieee80211_sae_verify_commit_elem(const uint8_t **a, const uint8_t **b, const uint8_t **c, const uint8_t *d, size_t e,
    const unsigned char *f, const unsigned char *g, const unsigned char *h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return 1; }
uint16_t ieee80211_sae_derive_shared_secret(uint8_t *a, const uint8_t *b, const uint8_t *c, const uint8_t *d, const uint8_t *e, const uint8_t *f) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return 1; }
int ieee80211_sae_derive_secret_keys(uint8_t *a, uint8_t *b, const uint8_t *c, const uint8_t *d, const uint8_t *e) { (void)a; (void)b; (void)c; (void)d; (void)e; return -1; }
int ieee80211_sae_verify_confirm(const uint8_t *a, size_t b, const uint8_t *c, const uint8_t *d, const uint8_t *e,
    const uint8_t *f, const uint8_t *g, const uint8_t *h, const uint8_t *i) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; return -1; }

/* --- DMA: phys = virt everywhere in Colibri ------------------------------------------- */
int bus_dmamap_create(bus_dma_tag_t t, bus_size_t size, int nseg, bus_size_t maxseg, bus_size_t bound, int flags, bus_dmamap_t *out) {
    struct bus_dmamap *m = malloc(sizeof(*m), M_DEVBUF, M_NOWAIT);
    (void)t; (void)maxseg; (void)bound; (void)flags;
    if (!m) return ENOMEM;
    m->_dm_size = size;
    m->_dm_maxsegs = nseg > 16 ? 16 : nseg;
    *out = m;
    return 0;
}
void bus_dmamap_destroy(bus_dma_tag_t t, bus_dmamap_t m) { (void)t; free(m, M_DEVBUF, 0); }
int bus_dmamap_load(bus_dma_tag_t t, bus_dmamap_t m, void *buf, bus_size_t len, struct proc *p, int flags) {
    (void)t; (void)p; (void)flags;
    m->dm_segs[0].ds_addr = (bus_addr_t)buf;
    m->dm_segs[0].ds_len = len;
    m->dm_nsegs = 1;
    m->dm_mapsize = len;
    return 0;
}
int bus_dmamap_load_mbuf(bus_dma_tag_t t, bus_dmamap_t map, struct mbuf *m, int flags) {
    int n = 0;
    (void)t; (void)flags;
    map->dm_mapsize = 0;
    for (; m; m = m->m_next) {
        if (!m->m_len) continue;
        if (n >= map->_dm_maxsegs) return EFBIG;
        map->dm_segs[n].ds_addr = (bus_addr_t)m->m_data;
        map->dm_segs[n].ds_len = m->m_len;
        map->dm_mapsize += m->m_len;
        n++;
    }
    map->dm_nsegs = n;
    return 0;
}
int bus_dmamap_load_raw(bus_dma_tag_t t, bus_dmamap_t m, bus_dma_segment_t *segs, int nseg, bus_size_t size, int flags) {
    (void)t; (void)flags;
    m->dm_segs[0] = segs[0];
    m->dm_nsegs = nseg > 0 ? 1 : 0;
    m->dm_mapsize = size;
    return 0;
}
void bus_dmamap_unload(bus_dma_tag_t t, bus_dmamap_t m) { (void)t; m->dm_nsegs = 0; m->dm_mapsize = 0; }
int bus_dmamem_alloc(bus_dma_tag_t t, bus_size_t size, bus_size_t align, bus_size_t bound, bus_dma_segment_t *segs, int nsegs, int *rsegs, int flags) {
    uint64_t pages = (size + PAGE_SIZE - 1) / PAGE_SIZE, extra = align > PAGE_SIZE ? align / PAGE_SIZE : 0, a, aligned;
    (void)t; (void)bound; (void)nsegs; (void)flags;
    a = C->pages_alloc(pages + extra);
    if (!a) return ENOMEM;
    aligned = align > PAGE_SIZE ? (a + align - 1) & ~(uint64_t)(align - 1) : a;
    segs[0].ds_addr = aligned;
    segs[0].ds_len = size;
    *rsegs = 1;
    return 0;
}
void bus_dmamem_free(bus_dma_tag_t t, bus_dma_segment_t *segs, int n) { (void)t; (void)segs; (void)n; }   /* (rare: kept) */
int bus_dmamem_map(bus_dma_tag_t t, bus_dma_segment_t *segs, int n, size_t size, caddr_t *kva, int flags) {
    (void)t; (void)n; (void)size; (void)flags;
    *kva = (caddr_t)segs[0].ds_addr;
    return 0;
}
void bus_dmamem_unmap(bus_dma_tag_t t, caddr_t kva, size_t size) { (void)t; (void)kva; (void)size; }
void bus_space_unmap(bus_space_tag_t t, bus_space_handle_t h, bus_size_t s) { (void)t; (void)h; (void)s; }

/* --- PCI --------------------------------------------------------------------------- */
static WfCard card;
static pcitag_t_ the_tag;
pcireg_t pci_conf_read(pci_chipset_tag_t pc, pcitag_t tag, int reg) { (void)pc; return C->pci_read(tag->bus, tag->dev, tag->fn, (wfb_u32)reg); }
void pci_conf_write(pci_chipset_tag_t pc, pcitag_t tag, int reg, pcireg_t v) { (void)pc; C->pci_write(tag->bus, tag->dev, tag->fn, (wfb_u32)reg, v); }
int pci_get_capability(pci_chipset_tag_t pc, pcitag_t tag, int cap, int *off, pcireg_t *value) {
    int p;
    if (!(pci_conf_read(pc, tag, PCI_COMMAND_STATUS_REG) & (1 << 20))) return 0;     /* no capability list */
    for (p = pci_conf_read(pc, tag, 0x34) & 0xfc; p; p = (pci_conf_read(pc, tag, p) >> 8) & 0xfc) {
        pcireg_t r = pci_conf_read(pc, tag, p);
        if ((int)(r & 0xff) == cap) { if (off) *off = p; if (value) *value = r; return 1; }
    }
    return 0;
}
pcireg_t pci_mapreg_type(pci_chipset_tag_t pc, pcitag_t tag, int reg) { return pci_conf_read(pc, tag, reg) & 0x7; }
int pci_mapreg_map(struct pci_attach_args *pa, int reg, pcireg_t type, int flags, bus_space_tag_t *tp, bus_space_handle_t *hp, bus_addr_t *bp, bus_size_t *sp, bus_size_t max) {
    pcireg_t lo = pci_conf_read(pa->pa_pc, pa->pa_tag, reg), hi = 0, slo, shi = 0, cmd;
    uint64_t base, size;
    (void)flags; (void)max;
    if ((type & 6) == 4) hi = pci_conf_read(pa->pa_pc, pa->pa_tag, reg + 4);
    /* the size: write all ones, read back (memory decoding off meanwhile) */
    cmd = pci_conf_read(pa->pa_pc, pa->pa_tag, PCI_COMMAND_STATUS_REG);
    pci_conf_write(pa->pa_pc, pa->pa_tag, PCI_COMMAND_STATUS_REG, cmd & ~3u);
    pci_conf_write(pa->pa_pc, pa->pa_tag, reg, 0xffffffff);
    slo = pci_conf_read(pa->pa_pc, pa->pa_tag, reg);
    pci_conf_write(pa->pa_pc, pa->pa_tag, reg, lo);
    if ((type & 6) == 4) {
        pci_conf_write(pa->pa_pc, pa->pa_tag, reg + 4, 0xffffffff);
        shi = pci_conf_read(pa->pa_pc, pa->pa_tag, reg + 4);
        pci_conf_write(pa->pa_pc, pa->pa_tag, reg + 4, hi);
    } else shi = 0xffffffff;
    pci_conf_write(pa->pa_pc, pa->pa_tag, PCI_COMMAND_STATUS_REG, cmd | 2 | 4);   /* memory + bus master on */
    base = ((uint64_t)hi << 32) | (lo & ~0xfu);
    size = ~(((uint64_t)shi << 32) | (slo & ~0xfu)) + 1;
    if (!base || !size || size > (64ull << 20)) { printf("WiFi: card registers at %lx size %lx: cannot use them\n", (unsigned long)base, (unsigned long)size); return EINVAL; }
    C->map(base, size, 2);
    *tp = 0;
    *hp = base;
    if (bp) *bp = base;
    if (sp) *sp = size;
    return 0;
}
int pci_intr_map_msix(struct pci_attach_args *pa, int v, pci_intr_handle_t *ih) { (void)pa; (void)v; (void)ih; return 1; }   /* no MSI-X: polled */
int pci_intr_map_msi(struct pci_attach_args *pa, pci_intr_handle_t *ih) { (void)pa; (void)ih; return 1; }
int pci_intr_map(struct pci_attach_args *pa, pci_intr_handle_t *ih) { (void)pa; ih->line = 0; return 0; }
const char *pci_intr_string(pci_chipset_tag_t pc, pci_intr_handle_t ih) { (void)pc; (void)ih; return "polled by Colibri"; }
void *pci_intr_establish(pci_chipset_tag_t pc, pci_intr_handle_t ih, int level, int (*fn)(void *), void *arg, const char *name) {
    (void)pc; (void)ih; (void)level; (void)name;
    intr_fn = fn; intr_arg = arg;
    return (void *)1;
}
void pci_intr_disestablish(pci_chipset_tag_t pc, void *h) { (void)pc; (void)h; intr_fn = 0; }
int pci_matchbyid(struct pci_attach_args *pa, const struct pci_matchid *ids, int n) {
    for (int i = 0; i < n; i++) if (PCI_VENDOR(pa->pa_id) == ids[i].pm_vid && PCI_PRODUCT(pa->pa_id) == ids[i].pm_pid) return 1;
    return 0;
}
static void (*mountroot_fn)(struct device *);
static struct device *mountroot_dev;
void config_mountroot(struct device *d, void (*fn)(struct device *)) { mountroot_dev = d; mountroot_fn = fn; }

/* ===================================================================================
   The module: attach, poll, scan, connect
   =================================================================================== */
extern const struct cfattach iwx_ca;
/* Block Ack ("A-MPDU"): the router packs many packets into one burst for us.
   On one real PC (12.12.) packets meant only for Colibri got lost while packets for
   everyone arrived -- the bursts are the main suspect. So for now Colibri says
   "no bursts, please": a bit slower, but every packet comes on its own. */
static int allow_bursts = 1;     /* 12.12.: Google works with bursts on -- kept on, the counters stay */
static unsigned long dbg_addba, dbg_keys_pair, dbg_keys_group;
static int (*orig_ampdu_rx_start)(struct ieee80211com *, struct ieee80211_node *, uint8_t);
static int (*orig_set_key)(struct ieee80211com *, struct ieee80211_node *, struct ieee80211_key *);
static int glue_ampdu_rx_start(struct ieee80211com *c, struct ieee80211_node *ni, uint8_t tid) {
    dbg_addba++;
    if (!allow_bursts || !orig_ampdu_rx_start) return ENOTSUP;     /* net80211 then says no to the router */
    return orig_ampdu_rx_start(c, ni, tid);
}
static int glue_set_key(struct ieee80211com *c, struct ieee80211_node *ni, struct ieee80211_key *k) {
    if (k->k_flags & IEEE80211_KEY_GROUP) dbg_keys_group++; else dbg_keys_pair++;
    return orig_set_key(c, ni, k);
}

static void *sc;                                    /* the driver's softc (struct iwx_softc) */
static struct ieee80211com *ic;
static int up;

/* --- "You are signed off": true or not (signoff.h) --------------------------------------------- */
static Signoff signoff;
static int signoff_heard, signoff_reason;
static unsigned long dbg_signoffs, dbg_fakes, dbg_rejoins;
static int set_flags_up(void);

/* Every frame from the card comes through here on its way to net80211 (build.py: if_iwx.c is
   compiled with ieee80211_inputm = glue_inputm). */
void glue_inputm(struct ifnet *ifp, struct mbuf *m, struct ieee80211_node *ni, struct ieee80211_rxinfo *rxi, struct mbuf_list *ml) {
    struct ieee80211_frame *wh = mtod(m, struct ieee80211_frame *);
    if (ic && m->m_len >= (int)sizeof(*wh) + 2 && ic->ic_state == IEEE80211_S_RUN && ic->ic_bss &&
        (wh->i_fc[0] & IEEE80211_FC0_TYPE_MASK) == IEEE80211_FC0_TYPE_MGT) {
        int kind = wh->i_fc[0] & IEEE80211_FC0_SUBTYPE_MASK, plain = !(wh->i_fc[1] & IEEE80211_FC1_PROTECTED);
        if ((kind == IEEE80211_FC0_SUBTYPE_DEAUTH || kind == IEEE80211_FC0_SUBTYPE_DISASSOC) &&
            !memcmp(wh->i_addr2, ic->ic_bss->ni_macaddr, 6)) {
            const uint8_t *body = (const uint8_t *)&wh[1] + (plain ? 0 : IEEE80211_CCMP_HDRLEN);
            int reason = body + 2 <= (const uint8_t *)wh + m->m_len ? body[0] | body[1] << 8 : 0;
            dbg_signoffs++;
            if (reason != signoff_reason || !plain) printf("WiFi: the router signs this PC off (reason %d%s)\n", reason, plain ? ", not encrypted" : "");
            signoff_reason = reason;
            if (plain && (ic->ic_bss->ni_flags & IEEE80211_NODE_RXMGMTPROT) && !IEEE80211_IS_MULTICAST(wh->i_addr1)) signoff_heard = 1;
        }
    }
    ieee80211_inputm(ifp, m, ni, rxi, ml);
}

static void signoff_check(void) {
    struct ieee80211_node *ni = ic ? ic->ic_bss : 0;
    int query, heard = signoff_heard;
    signoff_heard = 0;
    if (!ni || ic->ic_state != IEEE80211_S_RUN) {
        if (ni && signoff.asking) timeout_del(&ni->ni_sa_query_to);      /* (joining writes over the node: no clock may run in it) */
        signoff.asking = 0;
        return;
    }
    query = ni->ni_flags & IEEE80211_NODE_SA_QUERY ? QUERY_RUNS : ni->ni_flags & IEEE80211_NODE_SA_QUERY_FAILED ? QUERY_FAILED : QUERY_ANSWERED;
    switch (signoff_step(&signoff, C->time_ns() / 1000000, heard, query, dbg_rx_uni)) {
    case SIGNOFF_ASK: ieee80211_sa_query_request(ic, ni); break;
    case SIGNOFF_FAKE: dbg_fakes++; ni->ni_flags &= ~IEEE80211_NODE_SA_QUERY_FAILED; break;
    case SIGNOFF_REJOIN:
        dbg_rejoins++;
        timeout_del(&ni->ni_sa_query_to);
        printf("WiFi: the router does not know this PC any more (reason %d) -- joining again\n", signoff_reason);
        the_if->if_flags &= ~IFF_UP;                /* like do_connect: name and key are still set */
        set_flags_up();
        break;
    }
}

/* the poll loop: the card, due timeouts, queued tasks */
static void do_poll(void) {
    if (broken || !sc) return;
    clock_update();
    if (intr_fn) intr_fn(intr_arg);
    run_timeouts();
    run_tasks();
    signoff_check();
    if (the_if && the_if->if_watchdog && the_if->if_timer > 0) {     /* about once a second */
        static uint64_t last;
        uint64_t now = C->time_ns();
        if (now - last >= SEC_TO_NSEC(1)) { last = now; if (--the_if->if_timer == 0) the_if->if_watchdog(the_if); }
    }
}

static int do_attach(const WfCard *c, char *out, int out_len) {
    struct pci_attach_args pa;
    struct device parent;
    int r;
    report = out; report_n = 0; report_max = out_len; if (out_len) out[0] = 0;
    if (sc) { say("The WiFi card is already set up.\n"); report = 0; return 0; }
    card = *c;
    the_tag.bus = (int)c->bus; the_tag.dev = (int)c->dev; the_tag.fn = (int)c->fn;
    memset(&pa, 0, sizeof(pa));
    memset(&parent, 0, sizeof(parent));
    pa.pa_tag = &the_tag;
    pa.pa_id = c->vendor | c->device << 16;
    pa.pa_class = C->pci_read(c->bus, c->dev, c->fn, 8);
    clock_update();
    if (!iwx_ca.ca_match(&parent, 0, &pa)) { say("This WiFi card (%04x:%04x) is not one the Intel driver knows.\n", c->vendor, c->device); report = 0; return -1; }
    sc = malloc(iwx_ca.ca_devsize, M_DEVBUF, M_WAITOK | M_ZERO);
    if (!sc) { say("Not enough memory for the driver.\n"); report = 0; return -1; }
    strlcpy(((struct device *)sc)->dv_xname, "iwx0", sizeof(((struct device *)sc)->dv_xname));
    say("iwx0 at pci %u:%u.%u", c->bus, c->dev, c->fn);
    iwx_ca.ca_attach(&parent, (struct device *)sc, &pa);   /* ends with config_mountroot(...) */
    ic = &((struct iwx_softc_start *)sc)->sc_ic;
    orig_ampdu_rx_start = ic->ic_ampdu_rx_start;
    ic->ic_ampdu_rx_start = glue_ampdu_rx_start;
    if (ic->ic_set_key) { orig_set_key = ic->ic_set_key; ic->ic_set_key = glue_set_key; }
    if (!mountroot_fn) { say("The driver did not finish setting up the card.\n"); report = 0; return -1; }
    mountroot_fn(mountroot_dev);                    /* firmware into the card, read its MAC */
    mountroot_fn = 0;
    r = broken ? -1 : 0;
    if (!r) {
        u_char *a = ic->ic_myaddr;
        if (!(a[0] | a[1] | a[2] | a[3] | a[4] | a[5])) r = -1, say("The card did not start (no MAC address).\n");
        else say("WiFi card ready: MAC %02x:%02x:%02x:%02x:%02x:%02x\n", a[0], a[1], a[2], a[3], a[4], a[5]);
    }
    report = 0;
    return r;
}

/* scanning only: wish for a network name nobody has, so it keeps scanning */
static const char no_net[] = "\x01" "colibri-scan-only";
static int set_flags_up(void) {
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    the_if->if_flags |= IFF_UP;
    return the_if->if_ioctl(the_if, SIOCSIFFLAGS, (caddr_t)&ifr);
}
static void set_nwid(const char *name, int len) {
    struct ieee80211_nwid nwid;
    struct ifreq ifr;
    memset(&nwid, 0, sizeof(nwid));
    memset(&ifr, 0, sizeof(ifr));
    nwid.i_len = (uint8_t)len;
    memcpy(nwid.i_nwid, name, len);
    ifr.ifr_data = (caddr_t)&nwid;
    if (the_if->if_ioctl(the_if, SIOCS80211NWID, (caddr_t)&ifr) == ENETRESET && (the_if->if_flags & IFF_UP)) {
        the_if->if_flags &= ~IFF_UP;                 /* restart it like ifconfig does */
        set_flags_up();
    }
}
static int do_scan(void) {
    if (!sc || !the_if || broken) return -1;
    if (!up) {
        ic->ic_flags &= ~IEEE80211_F_AUTO_JOIN;
        memset(ic->ic_des_essid, 0, IEEE80211_NWID_LEN);
        memcpy(ic->ic_des_essid, no_net, sizeof(no_net) - 1);
        ic->ic_des_esslen = sizeof(no_net) - 1;
        int e = set_flags_up();
        if (e) { printf("WiFi: could not switch the card on (error %d, state %d)\n", e, ic->ic_state); return -1; }
        up = 1;
        return 0;
    }
    if (ic->ic_state == IEEE80211_S_INIT || ic->ic_state == IEEE80211_S_SCAN) return 0;   /* (scanning anyway) */
    return 0;
}

static int signal_of(struct ieee80211_node *ni) {
    int max = ic->ic_max_rssi ? ic->ic_max_rssi : 100, s = ni->ni_rssi * 100 / max;
    return s < 0 ? 0 : s > 100 ? 100 : s;
}
static int do_networks(WfNetwork *list, int max) {
    struct ieee80211_node *ni;
    int n = 0;
    if (!sc || broken) return 0;
    RBT_FOREACH(ni, ieee80211_tree, &ic->ic_tree) {
        WfNetwork *w;
        int i, dup = -1;
        if (!ni->ni_esslen || ni->ni_essid[0] == 0) continue;           /* hidden */
        for (i = 0; i < n; i++)                     /* one entry per name: the strongest */
            if (strlen(list[i].ssid) == ni->ni_esslen && !memcmp(list[i].ssid, ni->ni_essid, ni->ni_esslen)) dup = i;
        if (dup >= 0) { if (signal_of(ni) > list[dup].signal) list[dup].signal = signal_of(ni); continue; }
        if (n >= max) break;
        w = &list[n++];
        memset(w, 0, sizeof(*w));
        memcpy(w->ssid, ni->ni_essid, ni->ni_esslen);
        memcpy(w->bssid, ni->ni_bssid, 6);
        w->channel = (wfb_u8)ieee80211_chan2ieee(ic, ni->ni_chan);
        w->signal = signal_of(ni);
        if (!(ni->ni_capinfo & IEEE80211_CAPINFO_PRIVACY)) w->secure = 0;
        else if (ni->ni_rsnprotos & IEEE80211_PROTO_RSN) w->secure = (ni->ni_rsnakms & (IEEE80211_AKM_PSK | IEEE80211_AKM_SHA256_PSK)) ? 1 : 2;
        else w->secure = (ni->ni_rsnprotos & IEEE80211_PROTO_WPA) ? 1 : 2;
    }
    return n;
}

/* WPA passwords become the key with PBKDF2-SHA1 (4096 rounds), as in ifconfig */
static void pbkdf2_sha1(const char *pass, const uint8_t *salt, int salt_len, uint8_t *out, int out_len) {
    int block = 1;
    while (out_len > 0) {
        uint8_t u[SHA1_DIGEST_LENGTH], t[SHA1_DIGEST_LENGTH], s[64];
        HMAC_SHA1_CTX ctx;
        int i, j, k;
        memcpy(s, salt, salt_len);
        s[salt_len] = (uint8_t)(block >> 24); s[salt_len + 1] = (uint8_t)(block >> 16);
        s[salt_len + 2] = (uint8_t)(block >> 8); s[salt_len + 3] = (uint8_t)block;
        HMAC_SHA1_Init(&ctx, (const uint8_t *)pass, (u_int)strlen(pass));
        HMAC_SHA1_Update(&ctx, s, salt_len + 4);
        HMAC_SHA1_Final(u, &ctx);
        memcpy(t, u, sizeof(t));
        for (i = 1; i < 4096; i++) {
            HMAC_SHA1_Init(&ctx, (const uint8_t *)pass, (u_int)strlen(pass));
            HMAC_SHA1_Update(&ctx, u, sizeof(u));
            HMAC_SHA1_Final(u, &ctx);
            for (j = 0; j < SHA1_DIGEST_LENGTH; j++) t[j] ^= u[j];
        }
        k = out_len < SHA1_DIGEST_LENGTH ? out_len : SHA1_DIGEST_LENGTH;
        memcpy(out, t, k);
        out += k; out_len -= k; block++;
    }
}

static int do_connect(const char *ssid, const char *password) {
    int len = (int)strlen(ssid), was_up = up;
    if (!sc || !the_if || broken || len < 1 || len > 32) return -1;
    set_nwid(ssid, len);                            /* also switches WPA off */
    if (password && password[0]) {
        struct ieee80211_wpaparams wpa;
        struct ieee80211_wpapsk psk;
        int pl = (int)strlen(password);
        if (pl < 8 || pl > 63) { printf("WiFi: a WPA password has 8 to 63 characters\n"); return -2; }
        memset(&wpa, 0, sizeof(wpa));
        wpa.i_enabled = 1;
        wpa.i_protos = IEEE80211_WPA_PROTO_WPA2 | IEEE80211_WPA_PROTO_WPA1;
        wpa.i_akms = IEEE80211_WPA_AKM_PSK | IEEE80211_WPA_AKM_SHA256_PSK;
        wpa.i_ciphers = IEEE80211_WPA_CIPHER_CCMP | IEEE80211_WPA_CIPHER_TKIP;
        wpa.i_groupcipher = IEEE80211_WPA_CIPHER_CCMP;
        memset(&psk, 0, sizeof(psk));
        psk.i_enabled = 1;
        pbkdf2_sha1(password, (const uint8_t *)ssid, len, psk.i_psk, 32);
        the_if->if_ioctl(the_if, SIOCS80211WPAPARMS, (caddr_t)&wpa);
        the_if->if_ioctl(the_if, SIOCS80211WPAPSK, (caddr_t)&psk);
        explicit_bzero(&psk, sizeof(psk));
    }
    if (!was_up) {                                  /* the card was off: one start, straight to this network (it was
                                                       started twice -- once to look around, once to join: ~20 s) */
        if (set_flags_up()) { printf("WiFi: could not switch the card on (state %d)\n", ic->ic_state); return -1; }
        up = 1;
        return 0;
    }
    the_if->if_flags &= ~IFF_UP;                    /* restart: scan and join */
    set_flags_up();
    return 0;
}
static void do_disconnect(void) {
    if (!sc || !the_if) return;
    set_nwid(no_net, sizeof(no_net) - 1);
}
static void do_status(WfStatus *s) {
    memset(s, 0, sizeof(*s));
    snprintf(s->card, sizeof(s->card), "Intel WiFi (%04x)", card.device);
    if (!sc || broken) return;
    memcpy(s->mac, ic->ic_myaddr, 6);
    if (!up) { s->state = 1; return; }
    switch (ic->ic_state) {
    case IEEE80211_S_INIT: case IEEE80211_S_SCAN: s->state = 2; break;
    case IEEE80211_S_AUTH: case IEEE80211_S_ASSOC: s->state = 3; break;
    case IEEE80211_S_RUN:
        s->state = (ic->ic_flags & IEEE80211_F_RSNON) && !(ic->ic_bss && ic->ic_bss->ni_port_valid) ? 3 : 4;
        break;
    }
    if (ic->ic_bss && s->state >= 3) {
        memcpy(s->ssid, ic->ic_bss->ni_essid, ic->ic_bss->ni_esslen);
        s->signal = signal_of(ic->ic_bss);
    }
}
static int do_send(const void *frame, wfb_u32 len) {
    struct mbuf *m;
    if (!sc || !the_if || broken || ic->ic_state != IEEE80211_S_RUN || len > 1514) return 0;
    m = m_gethdr(M_DONTWAIT, MT_DATA);
    if (!m) return 0;
    if (!m_clget(m, M_DONTWAIT, len + 256)) { m_freem(m); return 0; }
    m->m_data += 128;                               /* room for the WiFi headers in front */
    memcpy(m->m_data, frame, len);
    m->m_len = m->m_pkthdr.len = (int)len;
    if (ifq_enqueue(&the_if->if_snd, m)) { dbg_tx_drop++; return 0; }
    dbg_tx++;
    if_start(the_if);
    return 1;
}
static int do_debug(char *out, int len) {
    struct ieee80211_stats *st;
    struct ieee80211_node *ni;
    int n = 0;
    if (!sc || !ic) return snprintf(out, len, "WiFi driver: not started.\n");
    st = &ic->ic_stats;
    ni = ic->ic_bss;
    n += snprintf(out + n, len - n, "To Colibri: %lu for me, %lu for all (ARP %lu, IP %lu, EAPOL %lu)\n",
                  dbg_rx_uni, dbg_rx_multi, dbg_rx_arp, dbg_rx_ip, dbg_rx_eapol);
    n += snprintf(out + n, len - n, "From Colibri: %lu sent, %lu dropped; card in %lu, errors in %lu, out %lu, errors out %lu\n",
                  dbg_tx, dbg_tx_drop, (unsigned long)the_if->if_ipackets, (unsigned long)the_if->if_ierrors,
                  (unsigned long)the_if->if_opackets, (unsigned long)the_if->if_oerrors);
    n += snprintf(out + n, len - n, "Thrown away: decrypt %u/%u replay %u, unencrypted %u, port %u, wrong bss %u, dup %u, decap %u, too short %u, not assoc %u\n",
                  st->is_ccmp_dec_errs, st->is_rx_wepfail, st->is_ccmp_replays, st->is_rx_unencrypted, st->is_rx_unauth,
                  st->is_rx_wrongbss, st->is_rx_dup, st->is_rx_decap, st->is_rx_tooshort, st->is_rx_notassoc);
    if (ni) n += snprintf(out + n, len - n, "Link: flags %x, cipher %x/%x, port %d, HT %d VHT %d, my %s",
                          ni->ni_flags, ni->ni_rsncipher, ni->ni_rsngroupcipher, ni->ni_port_valid,
                          !!(ni->ni_flags & IEEE80211_NODE_HT), !!(ni->ni_flags & IEEE80211_NODE_VHT), ether_sprintf(ic->ic_myaddr));
    if (ni) n += snprintf(out + n, len - n, ", router %s\n", ether_sprintf(ni->ni_macaddr));
    n += snprintf(out + n, len - n, "Bursts (Block Ack) asked by the router: %lu, %s; keys: %lu own, %lu group\n",
                  dbg_addba, allow_bursts ? "allowed" : "said no", dbg_keys_pair, dbg_keys_group);
    n += snprintf(out + n, len - n, "Signed off by the router: %lu times, last reason %d; %lu were no real ones, joined again %lu times\n",
                  dbg_signoffs, signoff_reason, dbg_fakes, dbg_rejoins);
    return n;
}

/* every way into the module: a crash inside jumps back here (see panic) */
static SYSV void m_poll(void) { if (__builtin_setjmp(panic_jump)) { guarded = 0; return; } guarded = 1; do_poll(); guarded = 0; }
static SYSV int m_attach(const WfCard *c, char *out, int out_len) { int r; if (__builtin_setjmp(panic_jump)) { guarded = 0; return -1; } guarded = 1; r = do_attach(c, out, out_len); guarded = 0; return r; }
static SYSV int m_scan(void) { int r; if (__builtin_setjmp(panic_jump)) { guarded = 0; return -1; } guarded = 1; r = do_scan(); guarded = 0; return r; }
static SYSV int m_networks(WfNetwork *list, int max) { int r; if (__builtin_setjmp(panic_jump)) { guarded = 0; return -1; } guarded = 1; r = do_networks(list, max); guarded = 0; return r; }
static SYSV int m_connect(const char *ssid, const char *password) { int r; if (__builtin_setjmp(panic_jump)) { guarded = 0; return -1; } guarded = 1; r = do_connect(ssid, password); guarded = 0; return r; }
static SYSV void m_disconnect(void) { if (__builtin_setjmp(panic_jump)) { guarded = 0; return; } guarded = 1; do_disconnect(); guarded = 0; }
static SYSV void m_status(WfStatus *s) { if (__builtin_setjmp(panic_jump)) { guarded = 0; return; } guarded = 1; do_status(s); guarded = 0; }
static SYSV int m_debug(char *out, int len) { int r; if (__builtin_setjmp(panic_jump)) { guarded = 0; return -1; } guarded = 1; r = do_debug(out, len); guarded = 0; return r; }
static SYSV int m_send(const void *frame, wfb_u32 len) { int r; if (__builtin_setjmp(panic_jump)) { guarded = 0; return -1; } guarded = 1; r = do_send(frame, len); guarded = 0; return r; }

static const WfModule module = {
    WIFIMOD_VERSION, m_attach, m_poll, m_scan, m_networks, m_connect, m_disconnect, m_status, m_send, m_debug,
};

SYSV const WfModule *wifimod_entry(const WfColibri *colibri) {
    if (!colibri || colibri->version != WIFIMOD_VERSION) return 0;
    C = colibri;
    clock_update();
    return &module;
}
