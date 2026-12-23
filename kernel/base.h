/* Colibri OS -- basics that every part of the kernel needs. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t i8;
typedef int16_t i16;
typedef int32_t i32;
typedef int64_t i64;

#define VERSION "0.9.9.6"  /* kept in step with the VERSION file by tools/release.py */
#define PAGE_SIZE 4096ull

/* --- I/O ports (how old PC hardware is talked to) ----------------------- */
static inline void outb(u16 port, u8 value) { __asm__ volatile("outb %0, %1" ::"a"(value), "Nd"(port)); }
static inline u8 inb(u16 port) { u8 v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void outw(u16 port, u16 v) { __asm__ volatile("outw %0, %1" ::"a"(v), "Nd"(port)); }
static inline u16 inw(u16 port) { u16 v; __asm__ volatile("inw %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void outl(u16 port, u32 v) { __asm__ volatile("outl %0, %1" ::"a"(v), "Nd"(port)); }
static inline u32 inl(u16 port) { u32 v; __asm__ volatile("inl %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void io_wait(void) { outb(0x80, 0); }           /* about 1 microsecond */

/* Interrupts off = "only I work in the kernel right now". With several cores
   that alone is not enough, so cli/sti also take and give back the big kernel
   lock (smp.c) once the other cores run. */
extern volatile int smp_lock_on;
void bkl_take(void);
int bkl_busy(void);
int bkl_hang_check(void);
void bkl_drop(void);
static inline void cli(void) { __asm__ volatile("cli" ::: "memory"); if (smp_lock_on) bkl_take(); }
static inline void sti(void) { if (smp_lock_on) bkl_drop(); __asm__ volatile("sti" ::: "memory"); }
/* Disable interrupts and return the old flags (for irq_restore) */
static inline u64 irq_save(void) {
    u64 f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    if (smp_lock_on) bkl_take();
    return f;
}
static inline void irq_restore(u64 f) {
    if (!(f & 0x200)) return;
    if (smp_lock_on) bkl_drop();
    __asm__ volatile("sti" ::: "memory");
}
static inline void halt_forever(void) { for (;;) __asm__ volatile("cli; hlt"); }

static inline u64 rdmsr(u32 nr) {
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(nr));
    return ((u64)hi << 32) | lo;
}
static inline void wrmsr(u32 nr, u64 v) {
    __asm__ volatile("wrmsr" ::"c"(nr), "a"((u32)v), "d"((u32)(v >> 32)));
}
static inline void cpuid(u32 leaf, u32 *a, u32 *b, u32 *c, u32 *d) {
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(0));
}

/* --- Memory and strings -------------------------------------------------- */
void *memset(void *dst, int value, size_t n);
void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
const char *strstr(const char *hay, const char *needle);

/* Small printf: %d %u %x %X %s %c %p, with width and 0, e.g. %08x;
   %d/%u/%x read an int unless an 'l' is given (%ld, %lu, %lx). */
int vformat(char *out, int max, const char *f, va_list va);
int format(char *out, int max, const char *f, ...);
int text_add(char *out, int max, int n, const char *f, ...);
void size_text(char *out, int max, u64 bytes);   /* "931.5 GB" -- same rule as the SDK's c_size_text */   /* append to a text n long; new length */
u32 crc32(const void *data, u64 n);          /* zip/PNG/GPT checksum */
int path_starts(const char *path, const char *prefix);

/* Kernel log: goes to the serial port (visible in the emulator)
   and into a ring buffer in memory. */
void klog(const char *f, ...);

/* --- Kernel parts -------------------------------------------------------- */
/* Register frame pushed by the interrupt / syscall entry */
typedef struct Frame {
    u64 r15, r14, r13, r12, r11, r10, r9, r8;
    u64 rbp, rdi, rsi, rdx, rcx, rbx, rax;
    u64 vector, error;
    u64 rip, cs, rflags, rsp, ss;
} Frame;

int panic_frame(Frame *f);          /* crash screen for a CPU exception; 1 = repaired, go on */
void panic(const char *reason);     /* crash screen with a text */
int klog_read(char *out, int max);  /* newest part of the log */
u64 klog_size(void);               /* grows with every line */

extern volatile u64 ticks;          /* milliseconds since boot */
void ticks_update(void);            /* catch ticks up with the processor counter */
