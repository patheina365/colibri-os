/* Test of apps/wayland with the Wayland protocol itself (no libwayland): a window with a blue picture and,
   as a subsurface, a half see-through red square at (50, 40) over it. Not part of the system:
   tests/build_tests.py builds it, run it in the Terminal of a test stick and look at the screen:
   blue window, a darker purple-red square in it = plain windows and subsurfaces both work.
   It stays 30 s, then ends. Prints what it does. */
#include <stdio.h>
#include <string.h>

typedef unsigned long u64;
typedef unsigned int u32;

static long sc6(long nr, long a, long b, long c, long d, long e, long f) {
    long r;
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    register long r9 __asm__("r9") = f;
    __asm__ volatile("syscall" : "=a"(r) : "a"(nr), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
    return r;
}
#define SC(n, a, b, c) sc6(n, (long)(a), (long)(b), (long)(c), 0, 0, 0)

#define W 200
#define H 150
#define SW 80
#define SH 60

static int fd = -1;
static u32 out[1024];
static int on;

static void begin(u32 id, u32 op) { on = 2; out[0] = id; out[1] = op; }
static void put(u32 v) { out[on++] = v; }
static void put_str(const char *s) {
    u32 n = (u32)strlen(s) + 1;
    put(n);
    memset(&out[on], 0, (n + 3) & ~3u);
    memcpy(&out[on], s, n);
    on += (int)((n + 3) / 4);
}
static void send_msg(int pass_fd) {
    struct { long base, len; } iov = {(long)out, on * 4};
    struct { long name, namelen; void *iov; long iovlen; void *ctl; long ctllen; int flags; } m = {0};
    char ctl[24];
    out[1] |= (u32)(on * 4) << 16;
    m.iov = &iov; m.iovlen = 1;
    if (pass_fd >= 0) {
        *(long *)ctl = 20; *(int *)(ctl + 8) = 1; *(int *)(ctl + 12) = 1; *(int *)(ctl + 16) = pass_fd;
        m.ctl = ctl; m.ctllen = 24;
    }
    sc6(46, fd, (long)&m, 0, 0, 0, 0);
}

static unsigned char in[65536];
static int in_n;
static u32 names[8];                    /* compositor, shm, xdg_wm_base, subcompositor: their global names */
static const char *wanted[] = {"wl_compositor", "wl_shm", "xdg_wm_base", "wl_subcompositor"};
static u32 configure_serial;
static int sync_done;

/* Read what came and act on it (globals, ping, configure, sync done) */
static void read_events(void) {
    long r = SC(0, fd, in + in_n, sizeof(in) - in_n);
    int at = 0;
    if (r <= 0) return;
    in_n += (int)r;
    while (in_n - at >= 8) {
        u32 *m = (u32 *)(in + at), id = m[0], op = m[1] & 0xFFFF, size = m[1] >> 16;
        if (size < 8 || at + (int)size > in_n) break;
        if (id == 2 && op == 0) {                               /* wl_registry.global(name, interface, version) */
            const char *iface = (const char *)&m[4];
            for (int k = 0; k < 4; k++) if (!strcmp(iface, wanted[k])) names[k] = m[2];
        } else if (id == 3 && op == 0) sync_done = 1;           /* wl_callback.done */
        else if (id == 6 && op == 0) { begin(6, 3); put(m[2]); send_msg(-1); }   /* xdg_wm_base.ping -> pong */
        else if (id == 9 && op == 0) configure_serial = m[2];  /* xdg_surface.configure(serial) */
        else if (id == 1 && op == 0) printf("protocol error: object %u code %u: %s\n", m[2], m[3], (const char *)&m[5]);
        at += (int)size;
    }
    memmove(in, in + at, (unsigned long)(in_n - at));
    in_n -= at;
}

static void wait_ms(long ms) { long ts[2] = {ms / 1000, (ms % 1000) * 1000000}; SC(35, ts, 0, 0); }

static void bind(u32 name, const char *iface, u32 version, u32 id) {
    begin(2, 0); put(name); put_str(iface); put(version); put(id); send_msg(-1);
}

int main(void) {
    struct { unsigned short family; char path[108]; } addr = {1, "/tmp/run/wayland-0"};
    u32 *pix;
    long mem;
    int tries;
    fd = (int)SC(41, 1, 1 | 0x800, 0);                       /* (not waiting: read_events looks) */
    if (SC(42, fd, &addr, sizeof(addr)) < 0) { printf("FAIL  no Wayland at /tmp/run/wayland-0\n"); return 1; }
    begin(1, 1); put(2); send_msg(-1);                          /* wl_display.get_registry(2) */
    begin(1, 0); put(3); send_msg(-1);                          /* wl_display.sync(3) */
    for (tries = 0; !sync_done && tries < 200; tries++) { read_events(); wait_ms(10); }
    for (int k = 0; k < 4; k++) if (!names[k]) { printf("FAIL  no %s\n", wanted[k]); return 1; }
    printf("ok    globals: compositor, shm, xdg_wm_base, subcompositor\n");
    bind(names[0], wanted[0], 4, 4);
    bind(names[1], wanted[1], 1, 5);
    bind(names[2], wanted[2], 1, 6);
    bind(names[3], wanted[3], 1, 7);
    begin(4, 0); put(8); send_msg(-1);                          /* create_surface(8) */
    begin(6, 2); put(9); put(8); send_msg(-1);                  /* get_xdg_surface(9, 8) */
    begin(9, 1); put(10); send_msg(-1);                         /* get_toplevel(10) */
    begin(10, 2); put_str("Wayland test"); send_msg(-1);        /* set_title */
    begin(8, 6); send_msg(-1);                                  /* commit: "configure me" */
    for (tries = 0; !configure_serial && tries < 300; tries++) { read_events(); wait_ms(10); }
    if (!configure_serial) { printf("FAIL  no configure\n"); return 1; }
    begin(9, 4); put(configure_serial); send_msg(-1);           /* ack_configure */

    mem = SC(319, "wayland-test", 0, 0);                        /* the pictures: blue XRGB, then red ARGB */
    SC(77, mem, W * H * 4 + SW * SH * 4, 0);
    pix = (u32 *)sc6(9, 0, W * H * 4 + SW * SH * 4, 3, 1, mem, 0);
    if ((long)pix < 0) { printf("FAIL  mmap of the shared memory\n"); return 1; }
    for (int i = 0; i < W * H; i++) pix[i] = 0x002060FF;
    for (int i = 0; i < SW * SH; i++) pix[W * H + i] = 0x80800000;   /* red at half: premultiplied */
    begin(5, 0); put(11); put(W * H * 4 + SW * SH * 4); send_msg((int)mem);   /* create_pool(11, fd, size) */
    begin(11, 0); put(12); put(0); put(W); put(H); put(W * 4); put(1); send_msg(-1);             /* XRGB8888 */
    begin(11, 0); put(13); put(W * H * 4); put(SW); put(SH); put(SW * 4); put(0); send_msg(-1); /* ARGB8888 */
    begin(4, 0); put(14); send_msg(-1);                         /* create_surface(14) */
    begin(7, 1); put(15); put(14); put(8); send_msg(-1);        /* get_subsurface(15, 14, parent 8) */
    begin(15, 1); put(50); put(40); send_msg(-1);               /* set_position(50, 40) */
    begin(14, 1); put(13); put(0); put(0); send_msg(-1);        /* attach the red picture */
    begin(14, 6); send_msg(-1);
    begin(8, 1); put(12); put(0); put(0); send_msg(-1);         /* attach the blue picture */
    begin(8, 6); send_msg(-1);
    printf("ok    window drawn: blue, a half see-through red square at (50, 40) -- look at the screen\n");
    for (int t = 0; t < 300; t++) { read_events(); wait_ms(100); }
    return 0;
}
