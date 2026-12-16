/* Test (on the Mac): does drivers/acpi/surface.c speak the Surface chip's language?
   A pretend chip sits at the other end of the line: it checks every message we send
   and answers, with noise, broken and lost messages in between.

     cc -Wall -DSURFACE_TEST -Idrivers/acpi/uacpi/include -o /tmp/st tests/mac/surface_test.c && /tmp/st */
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#undef memset
#undef memcpy
#undef memcmp
#define memset t_memset                 /* (the module brings its own) */
#define memcpy t_memcpy
#define memcmp t_memcmp
#include "../../drivers/acpi/surface.c"
#undef memset
#undef memcpy
#undef memcmp

const AcColibri *C;
void *t_memset(void *d, int c, uacpi_size n) { return memset(d, c, n); }
void *t_memcpy(void *d, const void *s, uacpi_size n) { return memcpy(d, s, n); }
void say(const char *f, ...) { va_list v; va_start(v, f); vprintf(f, v); va_end(v); puts(""); }
static uacpi_u64 ms;
uacpi_u64 now_ms(void) { static int n; if (++n % 50 == 0) ms++; return ms; }
void uacpi_kernel_sleep(uacpi_u64 n) { ms += n; }
void uacpi_kernel_stall(uacpi_u8 n) { (void)n; }
uacpi_status uacpi_find_devices(const char *h, uacpi_iteration_callback c, void *u) { (void)h; (void)c; (void)u; return UACPI_STATUS_NOT_FOUND; }
uacpi_status uacpi_for_each_device_resource(Node *n, const char *m, uacpi_resource_iteration_callback c, void *u) { (void)n; (void)m; (void)c; (void)u; return UACPI_STATUS_NOT_FOUND; }
uacpi_status uacpi_namespace_node_find(Node *p, const char *s, Node **o) { (void)p; (void)s; (void)o; return UACPI_STATUS_NOT_FOUND; }
uacpi_status uacpi_eval_adr(Node *n, uacpi_u64 *o) { (void)n; (void)o; return UACPI_STATUS_NOT_FOUND; }
uacpi_status uacpi_execute_simple(Node *n, const char *m) { (void)n; (void)m; return UACPI_STATUS_OK; }
uacpi_status uacpi_install_address_space_handler(Node *n, enum uacpi_address_space s, uacpi_region_handler h, uacpi_handle c) { (void)n; (void)s; (void)h; (void)c; return UACPI_STATUS_OK; }

/* --- The pretend chip ---------------------------------------------------------- */
static unsigned char line[65536];       /* chip -> us */
static int line_r, line_w, mode, bad, questions, acks;
static void put(const void *p, int n) { memcpy(line + line_w, p, (size_t)n); line_w += n; }
static unsigned crc(const unsigned char *p, int n) {    /* written differently on purpose */
    unsigned c = 0xFFFF;
    for (int i = 0; i < n * 8; i++) {
        unsigned bit = (p[i / 8] >> (7 - i % 8)) & 1, top = c >> 15;
        c = (c << 1) & 0xFFFF;
        if (bit != top) c ^= 0x1021;
    }
    return c;
}
static void chip_send(int type, int nr, const unsigned char *p, int n, int damage) {
    unsigned char m[400] = {0xAA, 0x55, (unsigned char)type, (unsigned char)n, 0, (unsigned char)nr};
    unsigned c = crc(m + 2, 4);
    m[6] = c & 255; m[7] = c >> 8;
    if (n) memcpy(m + 8, p, (size_t)n);
    c = crc(m + 8, n);
    m[8 + n] = c & 255; m[9 + n] = c >> 8;
    if (damage) m[8 + n / 2] ^= 4;
    put(m, n + 10);
}
static void chip_hears(const unsigned char *m, int n) {
    int len = m[3] | m[4] << 8;
    static int dropped;
    if (crc(m + 2, 4) != (m[6] | m[7] << 8u) || crc(m + 8, len) != (m[8 + len] | m[9 + len] << 8u) || n != len + 10) { bad++; return; }
    if (m[2] == 0x40) { acks++; return; }
    if (m[2] == 0x04) return;                           /* "once more": the whole answer is already on its way */
    if (m[2] != 0x80 || len != 8 || m[8] != 0x80 || m[9] != 2 || m[10] != 1 || m[11] != 0) { bad++; return; }
    questions++;
    if (mode == 1 && !dropped) { dropped = 1; return; }                 /* lost on the way: no ACK */
    if (mode == 2) put("\x00\xAA\x12\x55garbage\xAA", 13);              /* noise */
    chip_send(0x40, m[5], 0, 0, 0);
    if (mode == 2) {                                                    /* the chip tells something by itself */
        unsigned char ev[10] = {0x80, 2, 0, 1, 1, 2, 0, 0x16, 1, 2};
        chip_send(0x80, 77, ev, 10, 0);
    }
    if (mode == 4) return;                                              /* taken, but never answered */
    {
        unsigned char a[24] = {0x80, 2, 0, 1, m[12], m[13], m[14], m[15]};
        for (int i = 0; i < 16; i++) a[8 + i] = (unsigned char)(i * 3 + (i == 5 ? 0xAA - 15 : 0));
        if (mode == 3) chip_send(0x80, 9, a, 24, 1);                    /* damaged; then whole */
        chip_send(0x80, 9, a, 24, 0);
    }
}
uacpi_u32 reg(int r) {
    if (r == U_LSR) return LSR_ROOM | (line_r < line_w ? LSR_DATA : 0);
    return r == U_DATA && line_r < line_w ? line[line_r++] : 0;
}
void reg_set(int r, uacpi_u32 v) {
    static unsigned char m[400];
    static int n;
    if (r != U_DATA) return;
    m[n++] = (unsigned char)v;
    if (n >= 10 && n == (m[3] | m[4] << 8) + 10) { chip_hears(m, n); n = 0; }
}

int main(void) {
    static const char *what[] = {"all well", "first question lost", "noise and an event in between", "answer damaged once", "never answered"};
    int wrong = 0;
    if (crc((const unsigned char *)"123456789", 9) != 0x29B1 || crc16((const uacpi_u8 *)"123456789", 9) != 0x29B1) { puts("crc WRONG"); return 1; }
    for (mode = 0; mode < 5; mode++)
        for (int k = 0; k < 300; k++) {
            uacpi_u8 got[255];
            uacpi_u64 t = ms;
            int n, good;
            line_r = line_w = 0;
            n = sam_ask(2, 1, 1, 3, 1, got, 255);
            good = mode == 4 ? n == -1 && ms - t < 5000 : n == 16;
            if (good && n == 16) for (int i = 0; i < 16; i++) good &= got[i] == (uacpi_u8)(i * 3 + (i == 5 ? 0xAA - 15 : 0));
            if (!good) wrong++;
            if (k == 299 || !good) { if (k == 299) printf("%-32s %s\n", what[mode], wrong ? "WRONG" : "ok"); else if (wrong < 4) printf("  mode %d, try %d: %d after %llu ms\n", mode, k, n, (unsigned long long)(ms - t)); }
            if (mode == 4 && k > 5) k = k < 298 ? 298 : k;
        }
    printf("%d questions, %d answers confirmed, %d malformed messages\n", questions, acks, bad);
    return wrong || bad;
}
