/* Colibri WiFi module -- the "OpenBSD kernel" that OpenBSD's WiFi code sees.

   OpenBSD's iwx driver (Intel AX200/AX210) and its WiFi stack (net80211)
   expect an OpenBSD kernel around them. Every header they include
   (<sys/mbuf.h>, <machine/bus.h>, ...) leads here; the functions behind
   these declarations are in drivers/wifi/glue.c and talk to Colibri through
   drivers/wifi/bridge.h. Only what the WiFi code really uses is here. */
#ifndef COLIBRI_WIFI_BSD_H
#define COLIBRI_WIFI_BSD_H

#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdbool.h>

#define _KERNEL 1
#define SMALL_KERNEL_NOT 1

/* --- Types ------------------------------------------------------------------ */
typedef unsigned char u_char;
typedef unsigned short u_short;
typedef unsigned int u_int;
typedef unsigned long u_long;
typedef uint8_t u_int8_t;
typedef uint16_t u_int16_t;
typedef uint32_t u_int32_t;
typedef uint64_t u_int64_t;
typedef long ssize_t;
typedef char *caddr_t;
typedef unsigned long paddr_t, vaddr_t, vsize_t, psize_t;
typedef unsigned long bus_addr_t, bus_size_t;
typedef long long time_t;
typedef int64_t off_t;
typedef uint32_t in_addr_t;
typedef uint8_t sa_family_t;
typedef unsigned int socklen_t;
typedef long register_t;
typedef int pid_t;
typedef int dev_t;
typedef uint32_t tcp_seq;

/* --- Small helpers ---------------------------------------------------------- */
#define __packed __attribute__((__packed__))
#define __aligned(x) __attribute__((__aligned__(x)))
#define __unused __attribute__((__unused__))
#define __used __attribute__((__used__))
#define __predict_true(x) __builtin_expect(!!(x), 1)
#define __predict_false(x) __builtin_expect(!!(x), 0)
#define __bounded(...)
#define __dead __attribute__((__noreturn__))
#define __BEGIN_DECLS
#define __END_DECLS
#define __KERNEL_RCSID(...)
#define __CONCAT(x, y) x ## y
#define __STRING(x) #x
#define __P(x) x
#define __inline inline
#define nitems(a) (sizeof(a) / sizeof((a)[0]))
#define howmany(x, y) (((x) + ((y) - 1)) / (y))
#define roundup(x, y) ((((x) + ((y) - 1)) / (y)) * (y))
#define rounddown(x, y) (((x) / (y)) * (y))
#define powerof2(x) ((((x) - 1) & (x)) == 0)
#define MIN(a, b) (((a) < (b)) ? (a) : (b))
#define MAX(a, b) (((a) > (b)) ? (a) : (b))
#define NBBY 8
#define setbit(a, i) (((unsigned char *)(a))[(i) / NBBY] |= 1 << ((i) % NBBY))
#define clrbit(a, i) (((unsigned char *)(a))[(i) / NBBY] &= ~(1 << ((i) % NBBY)))
#define isset(a, i) (((const unsigned char *)(a))[(i) / NBBY] & (1 << ((i) % NBBY)))
#define isclr(a, i) ((((const unsigned char *)(a))[(i) / NBBY] & (1 << ((i) % NBBY))) == 0)
#define PAGE_SIZE 4096
#define PAGE_SHIFT 12
#define PAGE_MASK (PAGE_SIZE - 1)
#define MAXCOMLEN 24
#define IFNAMSIZ 16
#define INT_MAX 0x7fffffff
#define UINT_MAX 0xffffffffU
#define UINT32_MAX_ 0xffffffffU
#define LONG_MAX 0x7fffffffffffffffL
#define CHAR_BIT 8
#define offsetof_(t, m) offsetof(t, m)
#define CTASSERT(x) _Static_assert(x, #x)
#define READ_ONCE(x) (*(volatile __typeof(x) *)&(x))
#define WRITE_ONCE(x, v) (*(volatile __typeof(x) *)&(x) = (v))

static inline int fls(int m) { return m ? 32 - __builtin_clz((unsigned)m) : 0; }
static inline int flsl(long m) { return m ? 64 - __builtin_clzl((unsigned long)m) : 0; }
static inline int ffs(int m) { return __builtin_ffs(m); }
static inline int ffsl(long m) { return __builtin_ffsl(m); }
struct arphdr { uint16_t ar_hrd, ar_pro; uint8_t ar_hln, ar_pln; uint16_t ar_op; };
static inline u_int min(u_int a, u_int b) { return a < b ? a : b; }
static inline u_int max(u_int a, u_int b) { return a > b ? a : b; }
static inline long lmin(long a, long b) { return a < b ? a : b; }
static inline long lmax(long a, long b) { return a > b ? a : b; }
static inline u_long ulmin(u_long a, u_long b) { return a < b ? a : b; }

/* byte order (x86 = little endian) */
#define LITTLE_ENDIAN 1234
#define BIG_ENDIAN 4321
#define BYTE_ORDER LITTLE_ENDIAN
#define _BYTE_ORDER BYTE_ORDER
#define _LITTLE_ENDIAN LITTLE_ENDIAN
#define _BIG_ENDIAN BIG_ENDIAN
#define swap16(x) __builtin_bswap16(x)
#define swap32(x) __builtin_bswap32(x)
#define swap64(x) __builtin_bswap64(x)
#define htole16(x) ((uint16_t)(x))
#define htole32(x) ((uint32_t)(x))
#define htole64(x) ((uint64_t)(x))
#define letoh16(x) ((uint16_t)(x))
#define letoh32(x) ((uint32_t)(x))
#define letoh64(x) ((uint64_t)(x))
#define le16toh(x) ((uint16_t)(x))
#define le32toh(x) ((uint32_t)(x))
#define le64toh(x) ((uint64_t)(x))
#define htobe16(x) __builtin_bswap16(x)
#define htobe32(x) __builtin_bswap32(x)
#define htobe64(x) __builtin_bswap64(x)
#define betoh16(x) __builtin_bswap16(x)
#define betoh32(x) __builtin_bswap32(x)
#define betoh64(x) __builtin_bswap64(x)
#define be16toh(x) __builtin_bswap16(x)
#define be32toh(x) __builtin_bswap32(x)
#define be64toh(x) __builtin_bswap64(x)
#define htons(x) __builtin_bswap16(x)
#define ntohs(x) __builtin_bswap16(x)
#define htonl(x) __builtin_bswap32(x)
#define ntohl(x) __builtin_bswap32(x)
static inline uint16_t bemtoh16(const void *p) { const uint8_t *b = p; return (uint16_t)(b[0] << 8 | b[1]); }
static inline uint32_t bemtoh32(const void *p) { const uint8_t *b = p; return (uint32_t)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]; }
static inline uint64_t bemtoh64(const void *p) { return (uint64_t)bemtoh32(p) << 32 | bemtoh32((const uint8_t *)p + 4); }
static inline uint16_t lemtoh16(const void *p) { const uint8_t *b = p; return (uint16_t)(b[0] | b[1] << 8); }
static inline uint32_t lemtoh32(const void *p) { const uint8_t *b = p; return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24; }
static inline uint64_t lemtoh64(const void *p) { return lemtoh32(p) | (uint64_t)lemtoh32((const uint8_t *)p + 4) << 32; }
static inline void htobem16(void *p, uint16_t v) { uint8_t *b = p; b[0] = v >> 8; b[1] = v; }
static inline void htobem32(void *p, uint32_t v) { uint8_t *b = p; b[0] = v >> 24; b[1] = v >> 16; b[2] = v >> 8; b[3] = v; }
static inline void htobem64(void *p, uint64_t v) { htobem32(p, v >> 32); htobem32((uint8_t *)p + 4, (uint32_t)v); }
static inline void htolem16(void *p, uint16_t v) { uint8_t *b = p; b[0] = v; b[1] = v >> 8; }
static inline void htolem32(void *p, uint32_t v) { uint8_t *b = p; b[0] = v; b[1] = v >> 8; b[2] = v >> 16; b[3] = v >> 24; }
static inline void htolem64(void *p, uint64_t v) { htolem32(p, (uint32_t)v); htolem32((uint8_t *)p + 4, v >> 32); }

/* --- Strings and memory ------------------------------------------------------- */
void *memcpy(void *, const void *, size_t);
void *memmove(void *, const void *, size_t);
void *memset(void *, int, size_t);
int memcmp(const void *, const void *, size_t);
size_t strlen(const char *);
size_t strlcpy(char *, const char *, size_t);
size_t strlcat(char *, const char *, size_t);
int strcmp(const char *, const char *);
int strncmp(const char *, const char *, size_t);
char *strchr(const char *, int);
int snprintf(char *, size_t, const char *, ...) __attribute__((format(printf, 3, 4)));
int vsnprintf(char *, size_t, const char *, va_list);
int printf(const char *, ...) __attribute__((format(printf, 1, 2)));
void log(int, const char *, ...) __attribute__((format(printf, 2, 3)));
__dead void panic(const char *, ...);
void explicit_bzero(void *, size_t);
int timingsafe_bcmp(const void *, const void *, size_t);
#define bcopy(s, d, n) memmove(d, s, n)
#define bzero(p, n) memset(p, 0, n)
#define bcmp(a, b, n) memcmp(a, b, n)
#define LOG_ERR 3
#define LOG_WARNING 4
#define LOG_NOTICE 5
#define LOG_INFO 6
#define LOG_DEBUG 7
#define KASSERT(e) do { if (!(e)) panic("KASSERT %s (%s:%d)", #e, __FILE__, __LINE__); } while (0)
#define KASSERTMSG(e, ...) KASSERT(e)
#define KDASSERT(e) ((void)0)
#define DIAGNOSTIC_ 0

/* errors */
#define EPERM 1
#define ENOENT 2
#define ESRCH 3
#define EINTR 4
#define EIO 5
#define ENXIO 6
#define E2BIG 7
#define ENOEXEC 8
#define EBADF 9
#define EAGAIN 35
#define EWOULDBLOCK EAGAIN
#define EINPROGRESS 36
#define EALREADY 37
#define ENOMEM 12
#define EACCES 13
#define EFAULT 14
#define EBUSY 16
#define EEXIST 17
#define ENODEV 19
#define EINVAL 22
#define ENOSPC 28
#define ERANGE 34
#define EMSGSIZE 40
#define EFBIG 27
#define ENOTSUP 91
#define EOPNOTSUPP 45
#define ENOBUFS 55
#define ENOTCONN 57
#define ETIMEDOUT 60
#define ENETRESET 52
#define ENETDOWN 50
#define ENOTTY 25
#define ENOMSG 83
#define ECANCELED 88
#define ERESTART -1

/* --- Memory ------------------------------------------------------------------ */
#define M_DEVBUF 2
#define M_TEMP 127
#define M_IFADDR 9
#define M_80211_CRYPTO 133
#define M_80211_NODE 134
#define M_80211_RA 135
#define M_WAITOK 0x0001
#define M_NOWAIT 0x0002
#define M_CANFAIL 0x0004
#define M_ZERO 0x0008
void *malloc(size_t size, int type, int flags);
void *mallocarray(size_t n, size_t size, int type, int flags);
void free(void *p, int type, size_t size);

/* --- Time ---------------------------------------------------------------------- */
struct timeval { long long tv_sec; long tv_usec; };
struct timespec { long long tv_sec; long tv_nsec; };
extern int hz;
extern int cold;
extern int ticks;
extern volatile time_t time_uptime, time_second;
uint64_t getnsecuptime(void);
uint64_t nsecuptime(void);
void getmicrouptime(struct timeval *);
void microuptime(struct timeval *);
void getmicrotime(struct timeval *);
void microtime(struct timeval *);
void nanouptime(struct timespec *);
void DELAY(unsigned int usec);
#define SEC_TO_NSEC(s) ((uint64_t)(s) * 1000000000ULL)
#define MSEC_TO_NSEC(m) ((uint64_t)(m) * 1000000ULL)
#define USEC_TO_NSEC(u) ((uint64_t)(u) * 1000ULL)
#define INFSLP UINT64_MAX
#define timercmp(a, b, cmp) (((a)->tv_sec == (b)->tv_sec) ? ((a)->tv_usec cmp (b)->tv_usec) : ((a)->tv_sec cmp (b)->tv_sec))
#define timersub(a, b, r) do { (r)->tv_sec = (a)->tv_sec - (b)->tv_sec; (r)->tv_usec = (a)->tv_usec - (b)->tv_usec; \
        if ((r)->tv_usec < 0) { (r)->tv_sec--; (r)->tv_usec += 1000000; } } while (0)
#define timeradd(a, b, r) do { (r)->tv_sec = (a)->tv_sec + (b)->tv_sec; (r)->tv_usec = (a)->tv_usec + (b)->tv_usec; \
        if ((r)->tv_usec >= 1000000) { (r)->tv_sec++; (r)->tv_usec -= 1000000; } } while (0)
#define USEC_TO_TIMEVAL(u, tv) ((tv)->tv_sec = (u) / 1000000, (tv)->tv_usec = (u) % 1000000)
#define timerclear(t) ((t)->tv_sec = (t)->tv_usec = 0)
#define timerisset(t) ((t)->tv_sec || (t)->tv_usec)

/* timeouts: run by glue.c from the poll loop */
struct timeout {
    void (*to_func)(void *);
    void *to_arg;
    uint64_t to_time;           /* ns since start */
    int to_flags;
    struct timeout *to_next;
};
#define TIMEOUT_ONQUEUE 0x02
#define TIMEOUT_INITIALIZED 0x04
#define TIMEOUT_PROC 0x01
#define TIMEOUT_INITIALIZER(f, a) { (f), (a), 0, TIMEOUT_INITIALIZED, 0 }
void timeout_set(struct timeout *, void (*)(void *), void *);
#define timeout_set_proc(t, f, a) timeout_set(t, f, a)
int timeout_add(struct timeout *, int ticks_);
int timeout_add_sec(struct timeout *, int);
int timeout_add_msec(struct timeout *, uint64_t);
int timeout_add_usec(struct timeout *, uint64_t);
int timeout_add_nsec(struct timeout *, uint64_t);
int timeout_del(struct timeout *);
#define timeout_del_barrier(t) timeout_del(t)
#define timeout_barrier(t) ((void)0)
#define timeout_pending(t) ((t)->to_flags & TIMEOUT_ONQUEUE)
#define timeout_initialized(t) ((t)->to_flags & TIMEOUT_INITIALIZED)

/* tasks: run by glue.c from the poll loop */
struct taskq;
struct task {
    void (*t_func)(void *);
    void *t_arg;
    unsigned int t_flags;
    struct task *t_next;
};
#define TASK_ONQUEUE 1
#define TASK_INITIALIZER(f, a) { (f), (a), 0, 0 }
extern struct taskq *const systq, *const systqmp, *const net_tq_;
#define net_tq(i) net_tq_
void task_set(struct task *, void (*)(void *), void *);
int task_add(struct taskq *, struct task *);
int task_del(struct taskq *, struct task *);
#define task_pending(t) ((t)->t_flags & TASK_ONQUEUE)
struct taskq *taskq_create(const char *, unsigned int, int, unsigned int);
void taskq_barrier(struct taskq *);
void taskq_del_barrier(struct taskq *, struct task *);
#define IPL_NET 6
#define IPL_NONE 0
#define IPL_MPSAFE 0x100
#define IPL_SOFTNET 5
#define TASKQ_MPSAFE 1

/* sleeping: there is one thread; glue.c keeps the card's interrupt handler
   running while the driver "sleeps", until wakeup() or the time is up */
int tsleep_nsec(const volatile void *ident, int prio, const char *wmesg, uint64_t nsecs);
#define tsleep(i, p, w, t) tsleep_nsec(i, p, w, (uint64_t)(t) * 10000000ULL)
void wakeup(const volatile void *);
#define wakeup_one(i) wakeup(i)
#define PCATCH 0x100
#define PZERO 22
#define PWAIT 32

/* no other threads, no interrupts while the driver runs: locks do nothing */
static inline int splnet(void) { return 0; }
static inline int splsoftnet(void) { return 0; }
static inline int splvm(void) { return 0; }
static inline int splhigh(void) { return 0; }
static inline void splx(int s) { (void)s; }
#define splassert(x) ((void)0)
#define NET_ASSERT_LOCKED() ((void)0)
#define NET_LOCK() ((void)0)
#define NET_UNLOCK() ((void)0)
#define KERNEL_LOCK() ((void)0)
#define KERNEL_UNLOCK() ((void)0)
#define KERNEL_ASSERT_LOCKED() ((void)0)
struct rwlock { int rwl_owner; const char *rwl_name; };
#define RWLOCK_INITIALIZER(n) { 0, n }
#define rw_init(l, n) ((l)->rwl_owner = 0, (l)->rwl_name = (n))
#define rw_enter_write(l) ((l)->rwl_owner = 1)
#define rw_exit_write(l) ((l)->rwl_owner = 0)
#define rw_enter_read(l) ((void)0)
#define rw_exit_read(l) ((void)0)
#define rw_exit(l) ((l)->rwl_owner = 0)
#define rw_assert_wrlock(l) ((void)0)
#define rw_status(l) ((l)->rwl_owner ? RW_WRITE : 0)
static inline int rw_enter(struct rwlock *l, int how) { (void)how; l->rwl_owner = 1; return 0; }
#define RW_WRITE 0x01
#define RW_READ 0x02
#define RW_NOSLEEP 0x40
#define RW_INTR 0x10
struct mutex { int mtx_owner; };
#define MUTEX_INITIALIZER(ipl) { 0 }
#define mtx_init(m, ipl) ((m)->mtx_owner = 0)
#define mtx_enter(m) ((void)0)
#define mtx_leave(m) ((void)0)
struct refcnt { unsigned int r_refs; };
#define REFCNT_INITIALIZER() { 1 }
static inline void refcnt_init(struct refcnt *r) { r->r_refs = 1; }
static inline void refcnt_take(struct refcnt *r) { r->r_refs++; }
static inline int refcnt_rele(struct refcnt *r) { return --r->r_refs == 0; }
void refcnt_rele_wake(struct refcnt *r);
void refcnt_finalize(struct refcnt *r, const char *wmesg);
static inline unsigned int refcnt_read(struct refcnt *r) { return r->r_refs; }
#define membar_producer() __asm__ volatile("" ::: "memory")
#define membar_consumer() __asm__ volatile("" ::: "memory")
#define membar_sync() __asm__ volatile("mfence" ::: "memory")
#define atomic_inc_int(p) (++*(p))
#define atomic_dec_int(p) (--*(p))
#define atomic_setbits_int(p, b) (*(p) |= (b))
#define atomic_clearbits_int(p, b) (*(p) &= ~(b))
#define atomic_add_int(p, v) (*(p) += (v))
#define atomic_sub_int(p, v) (*(p) -= (v))
#define atomic_load_int(p) (*(volatile unsigned int *)(p))
#define atomic_store_int(p, v) (*(volatile unsigned int *)(p) = (v))

/* random numbers */
uint32_t arc4random(void);
uint32_t arc4random_uniform(uint32_t);
void arc4random_buf(void *, size_t);

/* the stick: "loading firmware" */
int loadfirmware(const char *name, u_char **buf, size_t *len);

/* --- Packets (mbufs) -------------------------------------------------------------
   One packet = one mbuf with one buffer (no chains are made here, but the
   code can follow m_next, which stays 0). */
#define MCLBYTES 2048
#define MHLEN 200
#define MLEN 224
#define MAXMCLBYTES (64 * 1024)
#define MT_DATA 1
#define MT_HEADER 2
#define MT_CONTROL 6
#define M_EXT 0x0001
#define M_PKTHDR 0x0002
#define M_EOR 0x0004
#define M_EXTWR 0x0008
#define M_PROTO1 0x0010
#define M_VLANTAG 0x0020
#define M_LOOP 0x0040
#define M_BCAST 0x0100
#define M_MCAST 0x0200
#define M_CONF 0x0400
#define M_AUTH 0x0800
#define M_TUNNEL 0x1000
#define M_ZEROIZE 0x2000
#define M_COPYALL 1000000000
#define M_DONTWAIT M_NOWAIT
#define M_WAIT M_WAITOK
struct ifnet;
struct pkthdr {
    int len;
    unsigned int ph_ifidx, ph_rtableid;
    uint16_t ph_flowid;
    uint16_t ether_vtag;
    uint16_t csum_flags;
    uint8_t ph_loopcnt;
    uint16_t pf_prio_;
    struct { uint8_t prio; } pf;
    void *ph_cookie;
};
struct mbuf {
    struct mbuf *m_next, *m_nextpkt;
    caddr_t m_data;
    unsigned int m_len;
    short m_type;
    unsigned short m_flags;
    struct pkthdr m_pkthdr;
    struct { caddr_t ext_buf; unsigned int ext_size; } m_ext;   /* the buffer */
};
#define m_ext_ { 0 }
#define M_EXTWR_ 0
#define mtod(m, t) ((t)((m)->m_data))
#define M_LEADINGSPACE(m) ((int)((m)->m_data - (m)->m_ext.ext_buf))
#define M_TRAILINGSPACE(m) ((int)((m)->m_ext.ext_buf + (m)->m_ext.ext_size - ((m)->m_data + (m)->m_len)))
#define M_READONLY(m) 0
#define M_ALIGN(m, len) ((m)->m_data += (MLEN - (len)) & ~(sizeof(long) - 1))
#define MH_ALIGN(m, len) ((m)->m_data += (MHLEN - (len)) & ~(sizeof(long) - 1))
#define m_align(m, len) M_ALIGN(m, len)
struct mbuf *m_get(int how, int type);
struct mbuf *m_gethdr(int how, int type);
#define MGET(m, how, type) ((m) = m_get(how, type))
#define MGETHDR(m, how, type) ((m) = m_gethdr(how, type))
struct mbuf *m_clget(struct mbuf *m, int how, unsigned int size);
#define MCLGET(m, how) (void)m_clget((m), (how), MCLBYTES)
#define MCLGETL(m, how, size) m_clget((m), (how), (size))
void m_freem(struct mbuf *);
struct mbuf *m_free(struct mbuf *);
void m_adj(struct mbuf *, int);
struct mbuf *m_pullup(struct mbuf *, int);
struct mbuf *m_copym(struct mbuf *, int, int, int);
void m_copydata(struct mbuf *, int, int, void *);
int m_copyback(struct mbuf *, int, int, const void *, int);
struct mbuf *m_prepend(struct mbuf *, int, int);
#define M_PREPEND(m, plen, how) ((m) = m_prepend((m), (plen), (how)))
struct mbuf *m_makespace(struct mbuf *, int, int, int *);
int m_defrag(struct mbuf *, int);
struct mbuf *m_getptr(struct mbuf *, int, int *);
struct mbuf *m_dup_pkt(struct mbuf *, unsigned int, int);
void m_cat(struct mbuf *, struct mbuf *);
struct mbuf *m_split(struct mbuf *, int, int);
int m_dup_pkthdr(struct mbuf *, struct mbuf *, int);
unsigned int m_length(struct mbuf *);
struct mbuf_list { struct mbuf *ml_head, *ml_tail; unsigned int ml_len; };
#define MBUF_LIST_INITIALIZER() { 0, 0, 0 }
#define ml_init(l) ((l)->ml_head = (l)->ml_tail = 0, (l)->ml_len = 0)
#define ml_empty(l) ((l)->ml_len == 0)
#define ml_len(l) ((l)->ml_len)
void ml_enqueue(struct mbuf_list *, struct mbuf *);
struct mbuf *ml_dequeue(struct mbuf_list *);
void ml_purge(struct mbuf_list *);
#define MBUF_LIST_FOREACH(ml, m) for ((m) = (ml)->ml_head; (m) != 0; (m) = (m)->m_nextpkt)
struct mbuf_queue { struct mbuf_list mq_list; unsigned int mq_maxlen, mq_drops; };
#define MBUF_QUEUE_INITIALIZER(m, i) { MBUF_LIST_INITIALIZER(), (m), 0 }
#define mq_init(q, m, i) (ml_init(&(q)->mq_list), (q)->mq_maxlen = (m), (q)->mq_drops = 0)
int mq_enqueue(struct mbuf_queue *, struct mbuf *);
struct mbuf *mq_dequeue(struct mbuf_queue *);
#define mq_len(q) ((q)->mq_list.ml_len)
#define mq_empty(q) ((q)->mq_list.ml_len == 0)
#define mq_full(q) ((q)->mq_list.ml_len >= (q)->mq_maxlen)
#define mq_drops(q) ((q)->mq_drops)
unsigned int mq_purge(struct mbuf_queue *);
#define PKTHDR_ALIGN_ 0

/* --- Network interface (a small "struct ifnet") ----------------------------------- */
struct sockaddr { uint8_t sa_len; sa_family_t sa_family; char sa_data[14]; };
struct sockaddr_dl { uint8_t sdl_len, sdl_family; uint16_t sdl_index; uint8_t sdl_type, sdl_nlen, sdl_alen, sdl_slen; char sdl_data[24]; };
#define LLADDR(s) ((caddr_t)((s)->sdl_data + (s)->sdl_nlen))
struct in_addr { in_addr_t s_addr; };
struct in6_addr { uint8_t s6_addr[16]; };
#define AF_UNSPEC 0
#define AF_INET 2
#define AF_LINK 18
#define AF_INET6 24
struct ifqueue_ { int x; };
struct ifqueue {
    struct mbuf_list ifq_list;
    unsigned int ifq_maxlen;
    int ifq_oactive;
    struct ifnet *ifq_if;
};
#define ifq_len(q) ((q)->ifq_list.ml_len)
#define ifq_empty(q) ((q)->ifq_list.ml_len == 0)
#define ifq_is_oactive(q) ((q)->ifq_oactive)
#define ifq_set_oactive(q) ((q)->ifq_oactive = 1)
#define ifq_clr_oactive(q) ((q)->ifq_oactive = 0)
#define ifq_set_maxlen(q, n) ((q)->ifq_maxlen = (n))
#define ifq_restart(q) ((void)0)
struct mbuf *ifq_dequeue(struct ifqueue *);
int ifq_enqueue(struct ifqueue *, struct mbuf *);
void ifq_purge(struct ifqueue *);
#define IFQ_SET_MAXLEN(q, n) ifq_set_maxlen(q, n)
#define IFQ_SET_READY(q) ((void)0)
#define IFQ_DEQUEUE(q, m) ((m) = ifq_dequeue(q))
#define IFQ_LEN(q) ifq_len(q)
#define IFQ_IS_EMPTY(q) ifq_empty(q)

struct ifmediareq;
struct ifreq;
struct rtentry;
struct netstack;
struct ifnet {
    void *if_softc;
    char if_xname[IFNAMSIZ];
    int if_pcount;
    void *if_bpf;
    unsigned int if_index;
    short if_timer;
    unsigned short if_flags;
    int if_xflags;
    struct ifqueue if_snd;
    uint64_t if_baudrate;
    uint8_t if_type, if_addrlen, if_hdrlen, if_link_state;
    uint32_t if_mtu, if_hardmtu;
    uint32_t if_capabilities;
    uint8_t if_priority;
    uint64_t if_ipackets, if_ierrors, if_opackets, if_oerrors, if_ibytes, if_obytes, if_imcasts, if_omcasts, if_iqdrops, if_noproto;
    struct sockaddr_dl *if_sadl;
    int (*if_output)(struct ifnet *, struct mbuf *, struct sockaddr *, struct rtentry *);
    void (*if_input)(struct ifnet *, struct mbuf *);
    void (*if_start)(struct ifnet *);
    int (*if_ioctl)(struct ifnet *, u_long, caddr_t);
    void (*if_watchdog)(struct ifnet *);
    int (*if_enqueue)(struct ifnet *, struct mbuf *);
    void *if_bridgeidx_;
    unsigned int if_bridgeidx;
    char if_description[64];
    void *if_l2_;
};
#define IFF_UP 0x1
#define IFF_BROADCAST 0x2
#define IFF_DEBUG 0x4
#define IFF_LOOPBACK 0x8
#define IFF_POINTOPOINT 0x10
#define IFF_STATICARP 0x20
#define IFF_RUNNING 0x40
#define IFF_NOARP 0x80
#define IFF_PROMISC 0x100
#define IFF_ALLMULTI 0x200
#define IFF_OACTIVE 0x400
#define IFF_SIMPLEX 0x800
#define IFF_LINK0 0x1000
#define IFF_LINK1 0x2000
#define IFF_LINK2 0x4000
#define IFF_MULTICAST 0x8000
#define IFXF_MPSAFE 0x1
#define LINK_STATE_UNKNOWN 0
#define LINK_STATE_INVALID 1
#define LINK_STATE_DOWN 2
#define LINK_STATE_KALIVE_DOWN 3
#define LINK_STATE_UP 4
#define LINK_STATE_HALF_DUPLEX 5
#define LINK_STATE_FULL_DUPLEX 6
#define LINK_STATE_IS_UP(s) ((s) >= LINK_STATE_UP || (s) == LINK_STATE_UNKNOWN)
#define IFT_ETHER 0x06
#define IFT_IEEE80211 0x47
#define IFCAP_VLAN_MTU 0x10
#define IF_Mbps(x) ((uint64_t)(x) * 1000 * 1000)
#define IFQ_MAXLEN 256
#define ETHERMTU_ 1500
void if_attach(struct ifnet *);
void if_detach(struct ifnet *);
void if_deactivate(struct ifnet *);
void if_input(struct ifnet *, struct mbuf_list *);
void if_link_state_change(struct ifnet *);
int if_setlladdr(struct ifnet *, const uint8_t *);
void if_addgroup_(struct ifnet *, const char *);
#define if_addgroup(i, n) 0
int if_enqueue(struct ifnet *, struct mbuf *);
void if_start(struct ifnet *);
void if_purge_(void);
struct ifnet *if_get(unsigned int);
void if_put(struct ifnet *);
#define if_ih_insert(...) ((void)0)
#define if_ih_remove(...) ((void)0)
#define IFNET_SLOWTIMO 1
struct ifaddr;
struct ifreq { char ifr_name[IFNAMSIZ]; union { struct sockaddr ifru_addr; short ifru_flags; int ifru_metric; uint32_t ifru_mtu; caddr_t ifru_data; } ifr_ifru; };
#define ifr_addr ifr_ifru.ifru_addr
#define ifr_flags ifr_ifru.ifru_flags
#define ifr_mtu ifr_ifru.ifru_mtu
#define ifr_data ifr_ifru.ifru_data
int copyin(const void *, void *, size_t);
int copyout(const void *, void *, size_t);
int copyinstr(const void *, void *, size_t, size_t *);
struct proc;
extern struct proc *curproc;
int suser(struct proc *);
#define IOC_OUT 0x40000000
#define IOC_IN 0x80000000
#define IOC_INOUT (IOC_IN | IOC_OUT)
#define IOCPARM_MASK 0x1fff
#define _IOC(inout, group, num, len) ((unsigned long)((inout) | (((len) & IOCPARM_MASK) << 16) | ((group) << 8) | (num)))
#define _IOW(g, n, t) _IOC(IOC_IN, (g), (n), sizeof(t))
#define _IOR(g, n, t) _IOC(IOC_OUT, (g), (n), sizeof(t))
#define _IOWR(g, n, t) _IOC(IOC_INOUT, (g), (n), sizeof(t))
#define SIOCSIFADDR _IOW('i', 12, struct ifreq)
#define SIOCSIFFLAGS _IOW('i', 16, struct ifreq)
#define SIOCADDMULTI _IOW('i', 49, struct ifreq)
#define SIOCDELMULTI _IOW('i', 50, struct ifreq)
#define SIOCSIFMTU _IOW('i', 127, struct ifreq)
#define SIOCGIFMEDIA _IOWR('i', 56, struct ifmediareq)
#define SIOCSIFMEDIA _IOWR('i', 55, struct ifreq)
#define SIOCSIFLLADDR _IOW('i', 31, struct ifreq)
#define SIOCG80211_ 0
#define ENETUNREACH 51

/* ethernet helpers from OpenBSD's ether layer */
struct arpcom;
void ether_ifattach(struct ifnet *);
void ether_ifdetach(struct ifnet *);
int ether_ioctl(struct ifnet *, struct arpcom *, u_long, caddr_t);

/* bpf (packet sniffing): never on */
#define BPF_DIRECTION_IN 1
#define BPF_DIRECTION_OUT 2
#define bpf_mtap(...) 0
#define bpf_mtap_hdr(...) 0
#define bpf_mtap_ether(...) 0
#define bpfattach(...) ((void)0)

/* sysctl: not used */
#define CTL_NET_ 0

/* --- PCI and the card's registers ------------------------------------------------ */
typedef int bus_space_tag_t;
typedef unsigned long bus_space_handle_t;
typedef int bus_dma_tag_t;
typedef struct { bus_addr_t ds_addr; bus_size_t ds_len; } bus_dma_segment_t;
struct bus_dmamap {
    bus_size_t dm_mapsize;
    int dm_nsegs;
    int _dm_maxsegs;
    bus_size_t _dm_size;
    bus_dma_segment_t dm_segs[16];
};
typedef struct bus_dmamap *bus_dmamap_t;
#define BUS_DMA_WAITOK 0x0000
#define BUS_DMA_NOWAIT 0x0001
#define BUS_DMA_ALLOCNOW 0x0002
#define BUS_DMA_COHERENT 0x0004
#define BUS_DMA_ZERO 0x0008
#define BUS_DMA_READ 0x0200
#define BUS_DMA_WRITE 0x0400
#define BUS_DMA_64BIT 0x0800
#define BUS_DMASYNC_PREREAD 0x01
#define BUS_DMASYNC_POSTREAD 0x02
#define BUS_DMASYNC_PREWRITE 0x04
#define BUS_DMASYNC_POSTWRITE 0x08
#define BUS_SPACE_BARRIER_READ 0x01
#define BUS_SPACE_BARRIER_WRITE 0x02
int bus_dmamap_create(bus_dma_tag_t, bus_size_t, int, bus_size_t, bus_size_t, int, bus_dmamap_t *);
void bus_dmamap_destroy(bus_dma_tag_t, bus_dmamap_t);
int bus_dmamap_load(bus_dma_tag_t, bus_dmamap_t, void *, bus_size_t, struct proc *, int);
int bus_dmamap_load_mbuf(bus_dma_tag_t, bus_dmamap_t, struct mbuf *, int);
int bus_dmamap_load_raw(bus_dma_tag_t, bus_dmamap_t, bus_dma_segment_t *, int, bus_size_t, int);
void bus_dmamap_unload(bus_dma_tag_t, bus_dmamap_t);
#define bus_dmamap_sync(t, m, o, l, op) __asm__ volatile("mfence" ::: "memory")
int bus_dmamem_alloc(bus_dma_tag_t, bus_size_t, bus_size_t, bus_size_t, bus_dma_segment_t *, int, int *, int);
void bus_dmamem_free(bus_dma_tag_t, bus_dma_segment_t *, int);
int bus_dmamem_map(bus_dma_tag_t, bus_dma_segment_t *, int, size_t, caddr_t *, int);
void bus_dmamem_unmap(bus_dma_tag_t, caddr_t, size_t);
static inline uint32_t bus_space_read_4(bus_space_tag_t t, bus_space_handle_t h, bus_size_t o) { (void)t; return *(volatile uint32_t *)(h + o); }
static inline void bus_space_write_4(bus_space_tag_t t, bus_space_handle_t h, bus_size_t o, uint32_t v) { (void)t; *(volatile uint32_t *)(h + o) = v; }
static inline uint8_t bus_space_read_1(bus_space_tag_t t, bus_space_handle_t h, bus_size_t o) { (void)t; return *(volatile uint8_t *)(h + o); }
static inline void bus_space_write_1(bus_space_tag_t t, bus_space_handle_t h, bus_size_t o, uint8_t v) { (void)t; *(volatile uint8_t *)(h + o) = v; }
#define bus_space_barrier(t, h, o, l, f) __asm__ volatile("mfence" ::: "memory")
void bus_space_unmap(bus_space_tag_t, bus_space_handle_t, bus_size_t);

typedef uint32_t pcireg_t;
typedef struct { int bus, dev, fn; } pcitag_t_;
typedef pcitag_t_ *pcitag_t;
typedef void *pci_chipset_tag_t;
typedef struct { int line; } pci_intr_handle_t;
struct device { char dv_xname[16]; void *dv_parent; int dv_unit; };
struct pci_attach_args {
    pci_chipset_tag_t pa_pc;
    pcitag_t pa_tag;
    bus_dma_tag_t pa_dmat;
    bus_space_tag_t pa_memt;
    pcireg_t pa_id, pa_class;
    pcireg_t pa_subsys_;
};
pcireg_t pci_conf_read(pci_chipset_tag_t, pcitag_t, int);
void pci_conf_write(pci_chipset_tag_t, pcitag_t, int, pcireg_t);
int pci_get_capability(pci_chipset_tag_t, pcitag_t, int, int *, pcireg_t *);
pcireg_t pci_mapreg_type(pci_chipset_tag_t, pcitag_t, int);
int pci_mapreg_map(struct pci_attach_args *, int, pcireg_t, int, bus_space_tag_t *, bus_space_handle_t *, bus_addr_t *, bus_size_t *, bus_size_t);
int pci_intr_map(struct pci_attach_args *, pci_intr_handle_t *);
int pci_intr_map_msi(struct pci_attach_args *, pci_intr_handle_t *);
int pci_intr_map_msix(struct pci_attach_args *, int, pci_intr_handle_t *);
const char *pci_intr_string(pci_chipset_tag_t, pci_intr_handle_t);
void *pci_intr_establish(pci_chipset_tag_t, pci_intr_handle_t, int, int (*)(void *), void *, const char *);
void pci_intr_disestablish(pci_chipset_tag_t, void *);
struct cfdata;
struct cfattach { size_t ca_devsize; int (*ca_match)(struct device *, void *, void *); void (*ca_attach)(struct device *, struct device *, void *); int (*ca_detach)(struct device *, int); int (*ca_activate)(struct device *, int); };
struct cfdriver { void *cd_devs; const char *cd_name; int cd_class; };
#define DV_IFNET 2
#define DVACT_QUIESCE 0
#define DVACT_SUSPEND 1
#define DVACT_RESUME 2
#define DVACT_WAKEUP 3
#define DVACT_POWERDOWN 4
struct pci_matchid { uint16_t pm_vid, pm_pid; };
int pci_matchbyid(struct pci_attach_args *, const struct pci_matchid *, int);
void config_mountroot(struct device *, void (*)(struct device *));

#include <dev/pci/pcireg.h>
#include <dev/pci/pcidevs.h>

/* --- odds and ends net80211 uses ---------------------------------------------- */
struct ifmediareq { char ifm_name[IFNAMSIZ]; uint64_t ifm_current, ifm_mask, ifm_status, ifm_active; int ifm_count; uint64_t *ifm_ulist; };
#define MINCLSIZE (MHLEN + 1)
#define m_trailingspace(m) M_TRAILINGSPACE(m)
#define m_leadingspace(m) M_LEADINGSPACE(m)
int ratecheck(struct timeval *, const struct timeval *);
struct if_ieee80211_data { uint8_t ifie_channel, ifie_nwid_len; uint32_t ifie_flags; uint64_t ifie_xflags; uint8_t ifie_nwid[32]; uint8_t ifie_addr[6]; };
#define rtm_80211info(ifp, d) ((void)0)
struct m_tag { int m_tag_id; int m_tag_len; };
#define PACKET_TAG_DLT 0x0100
#define m_tag_find(m, t, p) ((struct m_tag *)0)
#define DLT_IEEE802_11 105
#define DLT_IEEE802_11_RADIO 127
typedef long suseconds_t;
static inline int abs(int a) { return a < 0 ? -a : a; }
#define ISSET(t, f) ((t) & (f))
#define SET(t, f) ((t) |= (f))
#define CLR(t, f) ((t) &= ~(f))
#define ALIGNED_POINTER(p, t) 1
time_t getuptime(void);
#define IF_WIRELESS_DEFAULT_PRIORITY 4
typedef uint8_t u_char_;

#endif
