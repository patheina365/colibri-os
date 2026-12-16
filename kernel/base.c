/* Colibri OS -- small helpers: copying memory, formatting text,
   log, serial port, clock. */
#include "kernel.h"

void *memset(void *dst, int value, size_t n) {
    u8 *d = dst;
    if (n >= 16 && !((u64)d & 7)) {
        u64 v = (u8)value * 0x0101010101010101ull, *d8 = (u64 *)d;
        while (n >= 8) { *d8++ = v; n -= 8; }
        d = (u8 *)d8;
    }
    while (n--) *d++ = (u8)value;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n) {
    void *d = dst;
    __asm__ volatile("rep movsb" : "+D"(d), "+S"(src), "+c"(n) :: "memory");
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    u8 *d = dst;
    const u8 *s = src;
    if (d < s || d >= s + n) { while (n--) *d++ = *s++; }
    else { d += n; s += n; while (n--) *--d = *--s; }
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const u8 *x = a, *y = b;
    for (; n; n--, x++, y++) if (*x != *y) return *x - *y;
    return 0;
}

size_t strlen(const char *s) { const char *p = s; while (*p) p++; return p - s; }
const char *strstr(const char *hay, const char *needle) {
    for (; *hay; hay++) {
        const char *a = hay, *b = needle;
        while (*a && *b && *a == *b) { a++; b++; }
        if (!*b) return hay;
    }
    return *needle ? 0 : hay;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (u8)*a - (u8)*b;
}

/* --- Formatting -------------------------------------------------------- */
int vformat(char *out, int max, const char *f, va_list va) {
    int n = 0;
/* c is worked out every time, also when it no longer fits: EMIT(*s++) must still move on
   (it did not, and a text too long for its place looped for ever) */
#define EMIT(c) do { char emit_c = (c); if (n < max - 1) out[n] = emit_c; n++; } while (0)
    while (*f) {
        char buf[24];
        int width = 0, zero = 0, is_long = 0, k = 0, minus = 0;
        u64 v;
        const char *s;
        if (*f != '%') { EMIT(*f++); continue; }
        f++;
        if (*f == '-') { minus = 1; f++; }
        if (*f == '0') { zero = 1; f++; }
        while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        while (*f == 'l') { is_long = 1; f++; }
        switch (*f) {
        case 'd': {
            i64 sv = is_long ? va_arg(va, i64) : (i64)va_arg(va, int);
            int neg = sv < 0;
            v = neg ? -(u64)sv : (u64)sv;
            do { buf[k++] = '0' + v % 10; v /= 10; } while (v);
            if (neg) buf[k++] = '-';
            goto output;
        }
        case 'u':
            v = is_long ? va_arg(va, u64) : (u64)va_arg(va, unsigned);
            do { buf[k++] = '0' + v % 10; v /= 10; } while (v);
            goto output;
        case 'x': case 'X': case 'p':
            v = (is_long || *f == 'p') ? va_arg(va, u64) : (u64)va_arg(va, unsigned);
            do { buf[k++] = "0123456789abcdef0123456789ABCDEF"[(v & 15) + (*f == 'X' ? 16 : 0)]; v >>= 4; } while (v);
            if (*f == 'p') { while (k < 16) buf[k++] = '0'; }
        output:
            if (!minus) while (k < width) { EMIT(zero ? '0' : ' '); width--; }
            { int b = k; while (k) EMIT(buf[--k]); if (minus) while (b++ < width) EMIT(' '); }
            break;
        case 's':
            s = va_arg(va, const char *);
            if (!s) s = "(null)";
            k = strlen(s);
            if (!minus) while (k < width--) EMIT(' ');
            while (*s) EMIT(*s++);
            if (minus) while (k++ < width) EMIT(' ');
            break;
        case 'c': EMIT((char)va_arg(va, int)); break;
        case '%': EMIT('%'); break;
        default: EMIT('?'); break;
        }
        if (*f) f++;
    }
    if (max > 0) out[n < max ? n : max - 1] = 0;
    return n;
#undef EMIT
}

/* A size for people, the same rule as the SDK's c_size_text (1024s, one decimal),
   so the kernel, df and Files all show the same number */
void size_text(char *out, int max, u64 n) {
    if (n < 1024) format(out, max, "%lu bytes", n);
    else if (n < (1ull << 20)) format(out, max, "%lu.%lu KB", n >> 10, (n & 1023) * 10 / 1024);
    else if (n < (1ull << 30)) format(out, max, "%lu.%lu MB", n >> 20, (n & ((1ull << 20) - 1)) * 10 >> 20);
    else format(out, max, "%lu.%lu GB", n >> 30, (n & ((1ull << 30) - 1)) * 10 >> 30);
}

/* The zip/PNG/GPT checksum */
u32 crc32(const void *data, u64 n) {
    static u32 table[256];                           /* what one byte does: 8 steps at once */
    const u8 *p = data;
    u32 c = 0xFFFFFFFF;
    if (!table[1])
        for (u32 i = 0; i < 256; i++) {
            u32 v = i;
            for (int k = 0; k < 8; k++) v = (v >> 1) ^ (0xEDB88320 & -(v & 1));
            table[i] = v;
        }
    while (n--) c = (c >> 8) ^ table[(c ^ *p++) & 0xFF];
    return ~c;
}

/* Does path begin with prefix? */
int path_starts(const char *path, const char *prefix) {
    for (; *prefix; path++, prefix++) if (*path != *prefix) return 0;
    return 1;
}

/* Append to a text that is n long so far; returns the new length (never past max - 1) */
int text_add(char *out, int max, int n, const char *f, ...) {
    va_list va;
    if (n >= max - 1) return n;
    va_start(va, f);
    n += vformat(out + n, max - n, f, va);
    va_end(va);
    return n < max ? n : max - 1;
}

int format(char *out, int max, const char *f, ...) {
    va_list va;
    int n;
    va_start(va, f);
    n = vformat(out, max, f, va);
    va_end(va);
    return n;
}

/* --- Serial port (COM1) ------------------------------------------------- */
static int serial_present;

void serial_init(void) {
    outb(0x3F9, 0);
    outb(0x3FB, 0x80);
    outb(0x3F8, 1);             /* 115200 baud */
    outb(0x3F9, 0);
    outb(0x3FB, 3);
    outb(0x3FA, 0xC7);
    outb(0x3FC, 3);
    serial_present = inb(0x3FD) != 0xFF;
}

void serial_putc(char c) {
    int i;
    if (!serial_present) return;
    for (i = 0; i < 20000 && !(inb(0x3FD) & 0x20); i++) ;
    outb(0x3F8, c);
}

/* --- Log ---------------------------------------------------------------- */
#define LOG_SIZE 16384
static char log_ring[LOG_SIZE];
static u64 log_pos;

void klog(const char *f, ...) {
    char line[256];
    va_list va;
    int i, n;
    u64 t, fl;
    ticks_update();
    t = ticks;
    n = format(line, 32, "[%5lu.%03lu] ", t / 1000, t % 1000);
    va_start(va, f);
    vformat(line + n, sizeof(line) - n - 1, f, va);
    va_end(va);
    fl = irq_save();                        /* one line at a time, whoever writes */
    for (i = 0; line[i]; i++) {
        log_ring[log_pos++ % LOG_SIZE] = line[i];
        if (line[i] == '\n') serial_putc('\r');
        serial_putc(line[i]);
    }
    log_ring[log_pos++ % LOG_SIZE] = '\n';
    serial_putc('\r');
    serial_putc('\n');
    irq_restore(fl);
}

u64 klog_size(void) { return log_pos; }

/* The newest part of the log, at most max-1 characters */
int klog_read(char *out, int max) {
    u64 n = log_pos < LOG_SIZE ? log_pos : LOG_SIZE, i;
    if ((u64)max - 1 < n) n = max - 1;
    for (i = 0; i < n; i++) out[i] = log_ring[(log_pos - n + i) % LOG_SIZE];
    out[n] = 0;
    return (int)n;
}

/* --- Clock on the mainboard (CMOS) -------------------------------------- */
static int cmos_read(int r) { outb(0x70, r); return inb(0x71); }

void rtc_read(Time *t) {
    int i, bcd;
    Time a;
    /* Read the same value twice so we never read in the middle of an update */
    for (i = 0; i < 5; i++) {
        while (cmos_read(0x0A) & 0x80) ;
        a.second = cmos_read(0); a.minute = cmos_read(2); a.hour = cmos_read(4);
        a.day = cmos_read(7); a.month = cmos_read(8); a.year = cmos_read(9);
        while (cmos_read(0x0A) & 0x80) ;
        if (a.second == cmos_read(0) && a.minute == cmos_read(2)) break;
    }
    bcd = !(cmos_read(0x0B) & 4);
#define BCD(v) (bcd ? ((v) & 15) + ((v) >> 4) * 10 : (v))
    t->second = BCD(a.second);
    t->minute = BCD(a.minute);
    t->hour = BCD(a.hour & 0x7F);
    if (!(cmos_read(0x0B) & 2) && (a.hour & 0x80)) t->hour = (t->hour % 12) + 12;
    t->day = BCD(a.day);
    t->month = BCD(a.month);
    t->year = 2000 + BCD(a.year);
#undef BCD
}
