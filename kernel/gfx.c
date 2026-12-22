/* Colibri OS -- drawing (see gfx.h) */
#include "kernel.h"
#include "font_data.h"

int screen_w, screen_h;          /* size in points (what everyone else uses) */
int gfx_scale = 1;              /* Retina: 2 = every point is 2 x 2 pixels */
static int phys_w, phys_h;      /* real pixels of the screen */
static u32 *gfx_back;           /* drawing happens here */
static volatile u32 *gfx_fb;        /* the real framebuffer */
static int gfx_fb_pitch, gfx_fb_bgr;
static int gfx_dirty_x0, gfx_dirty_y0, gfx_dirty_x1, gfx_dirty_y1;  /* changed area, not shown yet */
static int gfx_clip_x0, gfx_clip_y0, gfx_clip_x1, gfx_clip_y1;      /* only draw inside this rectangle ("clip") */
static u32 *gfx_blur_buf;           /* scratch area for the blur */

u32 *gfx_buffer(void) { return gfx_back; }

static void pgfx_clip(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) { gfx_clip_x0 = 0; gfx_clip_y0 = 0; gfx_clip_x1 = phys_w; gfx_clip_y1 = phys_h; return; }
    gfx_clip_x0 = x < 0 ? 0 : x;
    gfx_clip_y0 = y < 0 ? 0 : y;
    gfx_clip_x1 = x + w > phys_w ? phys_w : x + w;
    gfx_clip_y1 = y + h > phys_h ? phys_h : y + h;
}

/* --- Mouse cursor (smooth image from tools/cursor.py) ------------------- */
#include "cursor_data.h"
static int gfx_cursor_x = -100, gfx_cursor_y = -100;    /* top left of the image */
static int gfx_cursor_hidden;                            /* an app hid it (cursor_hide) */
static int gfx_cursor_shape;                             /* 0 arrow, 1-4 double arrows, 5-9 text, hand, cross, move, busy (cursor_data.h), CURSOR_SHAPES: a program's own */
#define CURSOR_OWN_MAX 128                                /* a program's own pointer: at most this big (real pixels) */
static u32 gfx_cursor_own[CURSOR_OWN_MAX * CURSOR_OWN_MAX];
static int gfx_own_w, gfx_own_h, gfx_own_hx, gfx_own_hy;
/* the pointer drawn now: its size and tip in real pixels, and its picture */
static int cur_w(void) { return gfx_cursor_shape == CURSOR_SHAPES ? gfx_own_w : CURSOR_W * gfx_scale; }
static int cur_h(void) { return gfx_cursor_shape == CURSOR_SHAPES ? gfx_own_h : CURSOR_H * gfx_scale; }
static const u32 *cur_img(void) {
    if (gfx_cursor_shape == CURSOR_SHAPES) return gfx_cursor_own;
    return gfx_scale == 2 ? cursor_images_2x[gfx_cursor_shape] : cursor_images[gfx_cursor_shape];
}
static int gfx_mouse_x = -100, gfx_mouse_y = -100;      /* where the mouse really is (pixels) */

static inline u32 gfx_blend(u32 d, u32 s, u32 a) {
    u32 rb, g;
    if (a >= 255) return s;
    if (a == 0) return d;
    rb = (s & 0xFF00FF) * a + (d & 0xFF00FF) * (255 - a);
    rb = ((rb + 0x800080 + ((rb >> 8) & 0xFF00FF)) >> 8) & 0xFF00FF;
    g = (s & 0xFF00) * a + (d & 0xFF00) * (255 - a);
    g = ((g + 0x8000 + ((g >> 8) & 0xFF00)) >> 8) & 0xFF00;
    return rb | g;
}

static void gfx_mark_dirty(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    if (gfx_dirty_x1 <= gfx_dirty_x0) { gfx_dirty_x0 = x; gfx_dirty_y0 = y; gfx_dirty_x1 = x + w; gfx_dirty_y1 = y + h; return; }
    if (x < gfx_dirty_x0) gfx_dirty_x0 = x;
    if (y < gfx_dirty_y0) gfx_dirty_y0 = y;
    if (x + w > gfx_dirty_x1) gfx_dirty_x1 = x + w;
    if (y + h > gfx_dirty_y1) gfx_dirty_y1 = y + h;
}

/* Trim to the clip rectangle; 0 = nothing left */
static int gfx_clip_rect(int *x, int *y, int *w, int *h) {
    if (*x < gfx_clip_x0) { *w -= gfx_clip_x0 - *x; *x = gfx_clip_x0; }
    if (*y < gfx_clip_y0) { *h -= gfx_clip_y0 - *y; *y = gfx_clip_y0; }
    if (*x + *w > gfx_clip_x1) *w = gfx_clip_x1 - *x;
    if (*y + *h > gfx_clip_y1) *h = gfx_clip_y1 - *y;
    return *w > 0 && *h > 0;
}

int gfx_phys_w(void) { return phys_w; }
int gfx_phys_h(void) { return phys_h; }

/* The picture moves (the Nvidia driver shows it through the card now, stage 3b): same size, new place.
   (With the lock.) Everything is copied there again at the next present */
static u64 fw_fb;                           /* the firmware's picture (the one Colibri started with) */
static int fw_pitch, fw_bgr;
static void (*screen_give_back)(void);      /* the driver that shows the picture now: how it gives it back */
static volatile int screen_back;

/* A driver shows the picture now (gfx_screen_move), and says how to give the screen back to the firmware's picture */
void gfx_screen_lend(u64 fb_addr, int pitch, int bgr, void (*give_back)(void)) {
    gfx_screen_move(fb_addr, pitch, bgr);
    screen_give_back = give_back;
}
void gfx_screen_returned(void) { screen_back = 1; }   /* (the driver, when it has given it back) */

/* Back to the firmware's picture, which needs no driver (the emergency console): the driver is asked and has up
   to wait_ms (its worker does it; this waits without the kernel lock). Drawn there afterwards in any case.
   1 = the driver gave it back (or it was home already) */
int gfx_screen_home(int wait_ms) {
    void (*give_back)(void) = screen_give_back;
    int was_on = irq_enabled();
    u64 end;
    if (!give_back) return 1;
    screen_give_back = 0;
    screen_back = 0;
    give_back();
    end = ticks + (u64)wait_ms;
    if (!was_on) cli();
    while (!screen_back && ticks < end) { sti(); __asm__ volatile("hlt"); cli(); }   /* (sti gives the kernel lock away) */
    if (was_on) sti();
    gfx_screen_move(fw_fb, fw_pitch, fw_bgr);
    return screen_back;
}

void gfx_screen_move(u64 fb_addr, int pitch, int bgr) {
    gfx_fb = (volatile u32 *)fb_addr;
    gfx_fb_pitch = pitch;
    gfx_fb_bgr = bgr;
    gfx_invalidate_all();
}

void gfx_init(int width, int height, int pitch, u64 fb_addr, int bgr) {
    phys_w = width;
    phys_h = height;
    /* Retina: a big screen (from 2560 x 1440) is drawn twice as fine --
       same size on screen, but 4 times as many pixels for text and shapes */
    gfx_scale = width >= 2560 && height >= 1440 ? 2 : 1;
    screen_w = width / gfx_scale;
    screen_h = height / gfx_scale;
    gfx_fb = (volatile u32 *)fb_addr;
    gfx_fb_pitch = pitch;
    gfx_fb_bgr = bgr;
    fw_fb = fb_addr; fw_pitch = pitch; fw_bgr = bgr;
    gfx_back = kmalloc((u64)width * height * 4);
    gfx_blur_buf = kmalloc((u64)width * height * 4);
    pgfx_clip(0, 0, 0, 0);
}

static void pgfx_fill(int x, int y, int w, int h, Color col) {
    int i, j;
    u32 a = col >> 24, c = col & 0xFFFFFF;
    if (!gfx_clip_rect(&x, &y, &w, &h)) return;
    gfx_mark_dirty(x, y, w, h);
    for (j = y; j < y + h; j++) {
        u32 *row = gfx_back + (u64)j * phys_w + x;
        if (a == 255) for (i = 0; i < w; i++) row[i] = c;
        else for (i = 0; i < w; i++) row[i] = gfx_blend(row[i], c, a);
    }
}

static void pgfx_gradient(int x, int y, int w, int h, Color top, Color bottom) {
    int j, k;
    for (j = 0; j < h; j++) {
        u32 col = 0xFF000000u;
        for (k = 0; k < 24; k += 8) {
            int a = (top >> k) & 255, b = (bottom >> k) & 255;
            col |= (u32)(a + (b - a) * j / (h > 1 ? h - 1 : 1)) << k;
        }
        pgfx_fill(x, y + j, w, 1, col);
    }
}

/* How much of pixel (px,py) lies inside the circle around (cx,cy) with radius r?
   Exact: distance from the pixel centre to the edge, in 1/256 pixel.
   Result 0..256 (256 = fully inside) -- smooth edges with 256 steps. */
static void gfx_plot(int x, int y, u32 c, u32 a) {
    if (x < gfx_clip_x0 || y < gfx_clip_y0 || x >= gfx_clip_x1 || y >= gfx_clip_y1 || a == 0) return;
    u32 *p = gfx_back + (u64)y * phys_w + x;
    *p = gfx_blend(*p, c, a);
}

/* Rounded rectangle with smooth corners */
static void pgfx_round_rect(int x, int y, int w, int h, int r, Color col) {
    int j, i;
    u32 a = col >> 24, c = col & 0xFFFFFF;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (r <= 0) { pgfx_fill(x, y, w, h, col); return; }
    pgfx_fill(x, y + r, w, h - 2 * r, col);
    for (j = 0; j < r; j++) {
        int ty = y + j, by = y + h - 1 - j;
        pgfx_fill(x + r, ty, w - 2 * r, 1, col);
        pgfx_fill(x + r, by, w - 2 * r, 1, col);
        for (i = 0; i < r; i++) {
            int d = c_circle_coverage(i, j, r, r, r);
            u32 aa = a * d / 256;
            gfx_plot(x + i, ty, c, aa);
            gfx_plot(x + w - 1 - i, ty, c, aa);
            gfx_plot(x + i, by, c, aa);
            gfx_plot(x + w - 1 - i, by, c, aa);
        }
    }
    gfx_mark_dirty(x, y, w, h);
}

/* Thin outline (1 pixel) with round corners */
static void pgfx_round_outline(int x, int y, int w, int h, int r, Color col) {
    int j, i;
    u32 a = col >> 24, c = col & 0xFFFFFF;
    pgfx_fill(x + r, y, w - 2 * r, 1, col);
    pgfx_fill(x + r, y + h - 1, w - 2 * r, 1, col);
    pgfx_fill(x, y + r, 1, h - 2 * r, col);
    pgfx_fill(x + w - 1, y + r, 1, h - 2 * r, col);
    for (j = 0; j < r; j++)
        for (i = 0; i < r; i++) {
            int d = c_circle_coverage(i, j, r, r, r) - c_circle_coverage(i, j, r, r, r - 1);
            u32 aa = a * (d < 0 ? 0 : d) / 256;
            gfx_plot(x + i, y + j, c, aa);
            gfx_plot(x + w - 1 - i, y + j, c, aa);
            gfx_plot(x + i, y + h - 1 - j, c, aa);
            gfx_plot(x + w - 1 - i, y + h - 1 - j, c, aa);
        }
}

/* Soft shadow: many semi-transparent layers going outwards */
static void pgfx_shadow(int x, int y, int w, int h, int r, int depth) {
    int i;
    for (i = depth; i >= 1; i--) {
        u32 a = 4 + (depth - i) * 3 / (depth > 6 ? depth / 6 : 1);
        if (a > 40) a = 40;
        pgfx_round_rect(x - i, y - i + depth / 3, w + 2 * i, h + 2 * i, r + i, RGBA(0, 0, 0, a));
    }
}

/* --- Glass --------------------------------------------------------------
   What is already drawn (everything behind) gets blurred, then covered
   with a colour. A "box filter" applied twice in each direction looks
   almost like a real soft blur. */
static void box_blur_rows(u32 *b, int w, int h, int r) {
    int x, y, n = 2 * r + 1, inv = 65536 / n;
    static u32 line[4096];
    for (y = 0; y < h; y++) {
        u32 *row = b + (u64)y * w;
        u32 sr = 0, sg = 0, sb = 0;
        if (w > 4096) return;
        for (x = -r; x <= r; x++) {
            u32 p = row[x < 0 ? 0 : x >= w ? w - 1 : x];
            sr += (p >> 16) & 255; sg += (p >> 8) & 255; sb += p & 255;
        }
        for (x = 0; x < w; x++) {
            u32 p, q;
            line[x] = ((sr * inv >> 16) << 16) | ((sg * inv >> 16) << 8) | (sb * inv >> 16);
            p = row[x + r + 1 >= w ? w - 1 : x + r + 1];
            q = row[x - r < 0 ? 0 : x - r];
            sr += ((p >> 16) & 255) - ((q >> 16) & 255);
            sg += ((p >> 8) & 255) - ((q >> 8) & 255);
            sb += (p & 255) - (q & 255);
        }
        memcpy(row, line, w * 4);
    }
}

static void box_blur_cols(u32 *b, int w, int h, int r) {
    int x, y, n = 2 * r + 1, inv = 65536 / n;
    static u32 column[4096];
    if (h > 4096) return;
    for (x = 0; x < w; x++) {
        u32 sr = 0, sg = 0, sb = 0;
        for (y = -r; y <= r; y++) {
            u32 p = b[(u64)(y < 0 ? 0 : y >= h ? h - 1 : y) * w + x];
            sr += (p >> 16) & 255; sg += (p >> 8) & 255; sb += p & 255;
        }
        for (y = 0; y < h; y++) {
            u32 p, q;
            column[y] = ((sr * inv >> 16) << 16) | ((sg * inv >> 16) << 8) | (sb * inv >> 16);
            p = b[(u64)(y + r + 1 >= h ? h - 1 : y + r + 1) * w + x];
            q = b[(u64)(y - r < 0 ? 0 : y - r) * w + x];
            sr += ((p >> 16) & 255) - ((q >> 16) & 255);
            sg += ((p >> 8) & 255) - ((q >> 8) & 255);
            sb += (p & 255) - (q & 255);
        }
        for (y = 0; y < h; y++) b[(u64)y * w + x] = column[y];
    }
}

/* Coverage of a pixel in a rectangle with round corners (0..256) */
static int round_rect_coverage(int lx, int ly, int w, int h, int r) {
    if (r <= 0) return 256;
    if (lx < r && ly < r) return c_circle_coverage(lx, ly, r, r, r);
    if (lx >= w - r && ly < r) return c_circle_coverage(w - 1 - lx, ly, r, r, r);
    if (lx < r && ly >= h - r) return c_circle_coverage(lx, h - 1 - ly, r, r, r);
    if (lx >= w - r && ly >= h - r) return c_circle_coverage(w - 1 - lx, h - 1 - ly, r, r, r);
    return 256;
}

/* Frosted glass like on the iPhone:
   1. take what is behind, shrink it (a quarter on a normal screen, an eighth on a fine one: the same
      look, a quarter of the work -- fast, and it blurs already)
   2. blur it strongly, make the colours a bit stronger ("vibrancy"), lay the tint on (on the small
      picture: the tint is the same everywhere, so it comes out the same as on the big one)
   3. scale it back up smoothly: each row of the small picture mixed once, then only sideways
   Steps 1 and 3 touch every pixel: the screen's helpers share them (helpers.c). */
#define GLASS_SCALE 4
static u32 *gfx_glass_small, *gfx_glass_row;

static u32 gfx_saturate(u32 p, int amount) {        /* amount 256 = unchanged */
    int r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
    int l = (r * 77 + g * 150 + b * 29) >> 8;
    r = l + (r - l) * amount / 256; g = l + (g - l) * amount / 256; b = l + (b - l) * amount / 256;
    if (r < 0) r = 0; if (g < 0) g = 0; if (b < 0) b = 0;
    if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255;
    return (u32)(r << 16 | g << 8 | b);
}

static u32 gfx_lerp(u32 a, u32 b, int f) {           /* f 0..256 */
    u32 rb = ((a & 0xFF00FF) * (256 - f) + (b & 0xFF00FF) * f) >> 8;
    u32 g = ((a & 0xFF00) * (256 - f) + (b & 0xFF00) * f) >> 8;
    return (rb & 0xFF00FF) | (g & 0xFF00);
}

/* What one glass needs while its parts are worked out (by the screen's core and its helpers: helpers.c) */
typedef struct { int x, y, w, h, r, rx, ry, rw, rh, ex, ey, ew, eh, sw, sh, gs, lg; } GlassJob;
#define GLASS_ROWS 8                                /* row scratch: the screen's core and up to 7 helpers */

/* 1. shrink: the average of each block (rows of the small picture). (Everything in locals: the compiler may not
   keep fields and globals in registers across the stores, and this runs for every pixel.) */
static void glass_shrink(int from, int to, void *arg, int who) {
    const GlassJob *g = arg;
    const int ex = g->ex, ey = g->ey, ew = g->ew, eh = g->eh, sw = g->sw, gs = g->gs, lg = g->lg, pw = phys_w;
    const u32 *back = gfx_back;
    u32 *small = gfx_glass_small;
    (void)who;
    for (int j = from; j < to; j++) {
        int y0 = ey + (j << lg), y1 = y0 + gs < ey + eh ? y0 + gs : ey + eh;
        for (int i = 0; i < sw; i++) {
            int x0 = ex + (i << lg), x1 = x0 + gs < ex + ew ? x0 + gs : ex + ew;
            u32 sr = 0, sg = 0, sb = 0, n = (u32)((x1 - x0) * (y1 - y0));
            for (int py = y0; py < y1; py++) {
                const u32 *row = back + (u64)py * pw;
                for (int px = x0; px < x1; px++) {
                    u32 p = row[px];
                    sr += (p >> 16) & 255; sg += (p >> 8) & 255; sb += p & 255;
                }
            }
            small[j * sw + i] = n ? ((sr / n) << 16) | ((sg / n) << 8) | (sb / n) : 0;
        }
    }
}

/* 3. scale up smoothly (bilinear): this row of the small picture once, then sideways; round corners only in
   the rows near the top and bottom (elsewhere every pixel is fully glass) */
static void glass_grow(int from, int to, void *arg, int who) {
    const GlassJob *g = arg;
    const int x = g->x, y = g->y, w = g->w, h = g->h, r = g->r, rx = g->rx, ry = g->ry, rw = g->rw;
    const int ex = g->ex, ey = g->ey, sw = g->sw, sh = g->sh, lg = g->lg, pw = phys_w;
    u32 *back = gfx_back;
    const u32 *small = gfx_glass_small;
    u32 *mixed = gfx_glass_row + (u64)who * (phys_w / GLASS_SCALE + 2);
    for (int j = from; j < to; j++) {
        u32 *row = back + (u64)(ry + j) * pw;
        const u32 *s0, *s1;
        int fy = (((ry + j - ey) * 256 + 128) >> lg) - 128, y0, y1, wy, ly = ry + j - y;
        int corner_row = ly < r || ly >= h - r;
        if (fy < 0) fy = 0;
        y0 = fy >> 8; wy = fy & 255;
        if (y0 >= sh) y0 = sh - 1;
        y1 = y0 + 1 < sh ? y0 + 1 : y0;
        s0 = small + y0 * sw;
        s1 = small + y1 * sw;
        for (int i = 0; i < sw; i++) mixed[i] = gfx_lerp(s0[i], s1[i], wy);
        for (int i = rx; i < rx + rw; i++) {
            int fx = (((i - ex) * 256 + 128) >> lg) - 128, x0, x1, d = 256;
            u32 p;
            if (corner_row && (d = round_rect_coverage(i - x, ly, w, h, r)) == 0) continue;
            if (fx < 0) fx = 0;
            x0 = fx >> 8;
            if (x0 >= sw) x0 = sw - 1;
            x1 = x0 + 1 < sw ? x0 + 1 : x0;
            p = gfx_lerp(mixed[x0], mixed[x1], fx & 255);
            row[i] = d >= 256 ? p : gfx_blend(row[i], p, d);
        }
    }
}

/* --- Glass on the graphics card -------------------------------------------------------------------------------
   A helper program (system/gpu-glass, with Nvidia's Vulkan) gives the kernel memory the card reaches: the screen is
   drawn there (gfx_back), and its last page is the mailbox (CGlassMail, sdk/abi.h). For a glass, the screen's core
   writes the job and waits until the card is done (1-2 ms for a whole screen, no system call on the helper's side:
   it can work while the screen's core holds the kernel lock). Not awake, too slow, failed: the processor, as always. */
static CGlassMail *glass_mail;
static u32 *gfx_own_back;                       /* the kernel's own picture (back to it when the helper ends) */
static int glass_owner;
static u64 glass_bad_until;
#define GLASS_GPU_WAIT_MS 25                    /* longest the screen waits for the card (else: the processor) */
#define GLASS_GPU_REST_MS 2000                  /* after that: so long on the processor before trying again */

int gfx_glass_attach(struct CGpuGlass *q, int pid) {
    u64 screen = ((u64)phys_w * phys_h * 4 + PAGE_SIZE - 1) & ~(u64)(PAGE_SIZE - 1), need = screen + PAGE_SIZE, base = 0;
    q->width = (u32)phys_w;
    q->height = (u32)phys_h;
    q->screen_bytes = (u32)screen;
    if (!q->buffer) { q->bytes = need; return 0; }
    if (!q->bytes) { if (pid == glass_owner) gfx_glass_gone(pid); return 0; }
    if (glass_mail) return -C_EBUSY;
    if (q->bytes < need || (q->buffer & (PAGE_SIZE - 1))) return -C_EINVAL;
    for (u64 a = 0; a < need; a += PAGE_SIZE) {             /* every page there, one piece of real memory */
        u64 p = current_user_phys(q->buffer + a);
        if (!p) return -C_EFAULT;
        if (!a) base = p;
        else if (p != base + a) { klog("Glass: the helper's memory is not one piece -- stays on the processor"); return -C_EINVAL; }
    }
    memcpy((void *)base, gfx_back, (u64)phys_w * phys_h * 4);
    gfx_own_back = gfx_back;
    gfx_back = (u32 *)base;
    glass_mail = (CGlassMail *)(base + screen);
    glass_mail->seq = glass_mail->done = glass_mail->failed = glass_mail->cancel = 0;
    glass_owner = pid;
    glass_bad_until = 0;
    klog("Glass: drawn on the graphics card from now on (helper program, pid %d)", pid);
    return 0;
}

void gfx_glass_gone(int pid) {
    if (!glass_mail || pid != glass_owner) return;
    memcpy(gfx_own_back, gfx_back, (u64)phys_w * phys_h * 4);
    gfx_back = gfx_own_back;
    glass_mail = 0;
    glass_owner = 0;
    klog("Glass: back on the processor");
}

/* 1 = the card drew it */
static int glass_on_card(const GlassJob *g, Color tint, int blur) {
    CGlassMail *m = glass_mail;
    u32 seq;
    u64 end;
    if (!m) return 0;
    m->wanted = 1;
    if (!m->awake || time_ms() < glass_bad_until) return 0;
    {
        const int *v = &g->x;                           /* x .. lg, in the order of CGlassMail.job */
        for (int i = 0; i < 17; i++) m->job[i] = v[i];
    }
    m->job[17] = phys_w;
    m->job[18] = blur > 0 ? (blur / (2 * g->gs) > 0 ? blur / (2 * g->gs) : 1) : 0;
    m->job[19] = (int)tint;
    seq = m->seq + 1;
    __atomic_store_n(&m->seq, seq, __ATOMIC_RELEASE);
    end = time_ms() + GLASS_GPU_WAIT_MS;
    while (__atomic_load_n(&m->done, __ATOMIC_ACQUIRE) != seq) {
        if (time_ms() > end) {
            m->cancel = seq;
            glass_bad_until = time_ms() + GLASS_GPU_REST_MS;
            klog("Glass: the graphics card did not answer in %d ms -- the processor draws it for now", GLASS_GPU_WAIT_MS);
            return 0;
        }
        __asm__ volatile("pause");
    }
    return !m->failed;
}

static void pgfx_glass(int x, int y, int w, int h, int r, Color tint, int blur) {
    GlassJob g;
    int i, margin = blur + blur / 2;
    u32 ta = tint >> 24, tc = tint & 0xFFFFFF;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    g.x = x; g.y = y; g.w = w; g.h = h; g.r = r;
    g.rx = x; g.ry = y; g.rw = w; g.rh = h;
    if (!gfx_clip_rect(&g.rx, &g.ry, &g.rw, &g.rh)) return;
    g.gs = GLASS_SCALE * gfx_scale;                     /* the small grid: 4 or 8 pixels */
    g.lg = g.gs == 8 ? 3 : g.gs == 16 ? 4 : 2;
    /* Area plus a margin for the blur, aligned to the small grid */
    g.ex = (g.rx - margin) & ~(g.gs - 1); g.ey = (g.ry - margin) & ~(g.gs - 1);
    if (g.ex < 0) g.ex = 0;
    if (g.ey < 0) g.ey = 0;
    g.ew = g.rx + g.rw + margin - g.ex; g.eh = g.ry + g.rh + margin - g.ey;
    if (g.ex + g.ew > phys_w) g.ew = phys_w - g.ex;
    if (g.ey + g.eh > phys_h) g.eh = phys_h - g.ey;
    g.sw = (g.ew + g.gs - 1) >> g.lg;
    g.sh = (g.eh + g.gs - 1) >> g.lg;
    if (glass_on_card(&g, tint, blur)) { gfx_mark_dirty(g.rx, g.ry, g.rw, g.rh); return; }
    if (!gfx_glass_small) gfx_glass_small = kmalloc((u64)(phys_w / GLASS_SCALE + 2) * (phys_h / GLASS_SCALE + 2) * 4);
    if (!gfx_glass_row) gfx_glass_row = kmalloc((u64)(phys_w / GLASS_SCALE + 2) * GLASS_ROWS * 4);
    if (!gfx_glass_small || !gfx_glass_row) return;     /* memory full: plain instead of glass */
    gfx_parallel(glass_shrink, g.sh, &g);
    /* 2. blur three times (looks like a real soft blur), strengthen colours, tint (all on the small picture:
       the tint is the same everywhere, so it comes out the same as on the big one) */
    if (blur > 0) {
        int k = blur / (2 * g.gs) > 0 ? blur / (2 * g.gs) : 1;
        for (i = 0; i < 3; i++) {
            box_blur_rows(gfx_glass_small, g.sw, g.sh, k);
            box_blur_cols(gfx_glass_small, g.sw, g.sh, k);
        }
    }
    for (i = 0; i < g.sw * g.sh; i++) gfx_glass_small[i] = gfx_blend(gfx_saturate(gfx_glass_small[i], 400), tc, ta) & 0xFFFFFF;
    gfx_parallel(glass_grow, g.rh, &g);
    gfx_mark_dirty(g.rx, g.ry, g.rw, g.rh);
}

/* For fading: keep a copy of an area, later mix the new picture with it */
static void pgfx_save_region(int x, int y, int w, int h, u32 *out) {
    int j;
    if (!gfx_clip_rect(&x, &y, &w, &h)) return;
    for (j = 0; j < h; j++) memcpy(out + (u64)j * w, gfx_back + (u64)(y + j) * phys_w + x, w * 4);
}
static void pgfx_fade_region(int x, int y, int w, int h, const u32 *saved, int alpha) {
    int i, j;
    if (!gfx_clip_rect(&x, &y, &w, &h)) return;
    if (alpha >= 255) return;
    for (j = 0; j < h; j++) {
        u32 *row = gfx_back + (u64)(y + j) * phys_w + x;
        const u32 *old = saved + (u64)j * w;
        for (i = 0; i < w; i++) row[i] = gfx_blend(old[i], row[i], alpha < 0 ? 0 : alpha);
    }
    gfx_mark_dirty(x, y, w, h);
}

/* Window content drawn at another size (for animations), smooth (bilinear) */
static void pgfx_blit_scaled(int x, int y, int dw, int dh, const u32 *src, int sw, int sh, int src_pitch,
                     int bottom_radius, int use_alpha) {
    int rx = x, ry = y, rw = dw, rh = dh, i, j;
    if (dw <= 0 || dh <= 0 || !gfx_clip_rect(&rx, &ry, &rw, &rh)) return;
    for (j = ry; j < ry + rh; j++) {
        u32 *row = gfx_back + (u64)j * phys_w;
        int ly = j - y, fy = (int)((i64)ly * sh * 256 / dh), y0 = fy >> 8, y1 = y0 + 1 < sh ? y0 + 1 : y0;
        int corner = bottom_radius > 0 && ly >= dh - bottom_radius;
        for (i = rx; i < rx + rw; i++) {
            int lx = i - x, fx = (int)((i64)lx * sw * 256 / dw), x0 = fx >> 8, x1 = x0 + 1 < sw ? x0 + 1 : x0;
            u32 p00 = src[(u64)y0 * src_pitch + x0], p01 = src[(u64)y0 * src_pitch + x1];
            u32 p10 = src[(u64)y1 * src_pitch + x0], p11 = src[(u64)y1 * src_pitch + x1];
            u32 p = gfx_lerp(gfx_lerp(p00, p01, fx & 255), gfx_lerp(p10, p11, fx & 255), fy & 255);
            u32 a = 255;
            if (use_alpha) {
                u32 a0 = ((p00 >> 24) * (256 - (fx & 255)) + (p01 >> 24) * (fx & 255)) >> 8;
                u32 a1 = ((p10 >> 24) * (256 - (fx & 255)) + (p11 >> 24) * (fx & 255)) >> 8;
                a = (a0 * (256 - (fy & 255)) + a1 * (fy & 255)) >> 8;
            }
            if (corner) {
                int d = 256;
                if (lx < bottom_radius) d = c_circle_coverage(lx, dh - 1 - ly, bottom_radius, bottom_radius, bottom_radius);
                else if (lx >= dw - bottom_radius) d = c_circle_coverage(dw - 1 - lx, dh - 1 - ly, bottom_radius, bottom_radius, bottom_radius);
                a = a * d / 256;
            }
            row[i] = gfx_blend(row[i], p & 0xFFFFFF, a);
        }
    }
    gfx_mark_dirty(rx, ry, rw, rh);
}

/* Copy in window content (round corners at the bottom, optionally with transparency) */
static void pgfx_blit(int x, int y, int w, int h, const u32 *src, int src_pitch,
              int bottom_radius, int use_alpha) {
    int rx = x, ry = y, rw = w, rh = h, i, j;
    if (!gfx_clip_rect(&rx, &ry, &rw, &rh)) return;
    for (j = ry; j < ry + rh; j++) {
        const u32 *q = src + (u64)(j - y) * src_pitch - x;
        u32 *row = gfx_back + (u64)j * phys_w;
        int ly = j - y, corner = bottom_radius > 0 && ly >= h - bottom_radius;
        if (!corner && !use_alpha) { memcpy(row + rx, q + rx, rw * 4); continue; }
        for (i = rx; i < rx + rw; i++) {
            u32 p = q[i], a = use_alpha ? p >> 24 : 255;
            if (corner) {
                int lx = i - x, d = 256;
                if (lx < bottom_radius) d = c_circle_coverage(lx, h - 1 - ly, bottom_radius, bottom_radius, bottom_radius);
                else if (lx >= w - bottom_radius) d = c_circle_coverage(w - 1 - lx, h - 1 - ly, bottom_radius, bottom_radius, bottom_radius);
                a = a * d / 256;
            }
            row[i] = gfx_blend(row[i], p & 0xFFFFFF, a);
        }
    }
    gfx_mark_dirty(rx, ry, rw, rh);
}

/* Draw a program icon (square, with transparency) scaled.
   Shrinking averages all source pixels of a target pixel (clean, no jaggies). */
static void pgfx_icon(int x, int y, int size, const u32 *src, int src_size) {
    int i, j;
    for (j = 0; j < size; j++) {
        int py = y + j, y0 = j * src_size / size, y1 = (j + 1) * src_size / size;
        if (py < gfx_clip_y0 || py >= gfx_clip_y1) continue;
        if (y1 <= y0) y1 = y0 + 1;
        for (i = 0; i < size; i++) {
            int px = x + i, x0 = i * src_size / size, x1 = (i + 1) * src_size / size, a, b;
            u32 sa = 0, sr = 0, sg = 0, sb = 0, n = 0;
            if (px < gfx_clip_x0 || px >= gfx_clip_x1) continue;
            if (x1 <= x0) x1 = x0 + 1;
            for (b = y0; b < y1; b++)
                for (a = x0; a < x1; a++, n++) {
                    u32 c = src[b * src_size + a], al = c >> 24;
                    sa += al;
                    sr += ((c >> 16) & 255) * al; sg += ((c >> 8) & 255) * al; sb += (c & 255) * al;
                }
            if (!sa) continue;
            gfx_back[(u64)py * phys_w + px] = gfx_blend(gfx_back[(u64)py * phys_w + px],
                ((sr / sa) << 16) | ((sg / sa) << 8) | (sb / sa), sa / n);
        }
    }
    gfx_mark_dirty(x, y, size, size);
}

/* A grey picture (0..255 = how much) in one colour, e.g. the dead hummingbird */
static void pgfx_mask(int x, int y, int w, int h, const u8 *a, Color c) {
    int i, j;
    for (j = 0; j < h; j++) {
        int py = y + j;
        if (py < gfx_clip_y0 || py >= gfx_clip_y1) continue;
        for (i = 0; i < w; i++) {
            int px = x + i;
            u32 al = a[j * w + i];
            if (!al || px < gfx_clip_x0 || px >= gfx_clip_x1) continue;
            gfx_back[(u64)py * phys_w + px] = gfx_blend(gfx_back[(u64)py * phys_w + px], c, al);
        }
    }
    gfx_mark_dirty(x, y, w, h);
}

static int gfx_isqrt(u32 n) {
    u32 r = 0, b = 1u << 30;
    while (b > n) b >>= 2;
    while (b) {
        if (n >= r + b) { n -= r + b; r = (r >> 1) + b; }
        else r >>= 1;
        b >>= 2;
    }
    return r;
}

/* Soft shadow only OUTSIDE a rounded rectangle (fast) */
static void pgfx_drop_shadow(int x, int y, int w, int h, int r, int spread, int strength, int offset) {
    int i, j, ax = x - spread, ay = y - spread + offset, aw = w + 2 * spread, ah = h + 2 * spread;
    int rx = ax, ry = ay, rw = aw, rh = ah;
    y += offset;
    if (!gfx_clip_rect(&rx, &ry, &rw, &rh)) return;
    for (j = ry; j < ry + rh; j++) {
        u32 *row = gfx_back + (u64)j * phys_w;
        for (i = rx; i < rx + rw; i++) {
            int dx = 0, dy = 0, d;
            /* Distance to the rounded rectangle (in pixels, *4 for finer steps) */
            int cx = i < x + r ? x + r : i > x + w - 1 - r ? x + w - 1 - r : i;
            int cy = j < y + r ? y + r : j > y + h - 1 - r ? y + h - 1 - r : j;
            dx = i - cx; dy = j - cy;
            d = gfx_isqrt((u32)(dx * dx + dy * dy) * 16) - r * 4;
            if (d <= 0) {
                /* inside: lies under the window -- still darken slightly
                   in case the window does not fully cover it (round corners) */
                if (i >= x + r && i < x + w - r && j < y - offset + h) { i = x + w - r - 1; continue; }
                d = 0;
            }
            if (d >= spread * 4) continue;
            {
                int t = spread * 4 - d;
                u32 a = (u32)strength * t * t / (spread * spread * 16);
                row[i] = gfx_blend(row[i], 0, a);
            }
        }
    }
    gfx_mark_dirty(rx, ry, rw, rh);
}

/* --- Text -------------------------------------------------------------- */
static int glyph_index(int c) {
    int i;
    if (c >= 32 && c < 127) return c - 32;
    for (i = 95; i < CHAR_COUNT; i++)
        if ((int)char_list[i] == c) return i;
    return '?' - 32;
}

static int p_text_width(const char *t, int font) {
    int w = 0;
    while (*t) w += fonts[font].g[glyph_index(c_utf8_step(&t))].adv;
    return w;
}

static int pgfx_text(int x, int y, const char *t, int font, Color col) {
    const Font *fn = &fonts[font];
    int start = x, baseline = y + fn->ascent;
    u32 a = col >> 24, c = col & 0xFFFFFF;
    while (*t) {
        const Glyph *g = &fn->g[glyph_index(c_utf8_step(&t))];
        int gx = x + g->x0, gy = baseline + g->y0, i, j;
        for (j = 0; j < g->h; j++) {
            int py = gy + j;
            if (py < gfx_clip_y0 || py >= gfx_clip_y1) continue;
            const u8 *q = fn->a + g->pos + j * g->w;
            u32 *row = gfx_back + (u64)py * phys_w;
            for (i = 0; i < g->w; i++) {
                int px = gx + i;
                if (q[i] && px >= gfx_clip_x0 && px < gfx_clip_x1) row[px] = gfx_blend(row[px], c, q[i] * a / 255);
            }
        }
        x += g->adv;
    }
    gfx_mark_dirty(start, y, x - start + 4, fn->height + 2);
    return x - start;
}

/* --- Putting it on the screen ------------------------------------------ */
static u32 gfx_light = 256;
static inline u32 dimmed(u32 p) {
    return ((p & 0xFF00FF) * gfx_light >> 8 & 0xFF00FF) | ((p & 0xFF00) * gfx_light >> 8 & 0xFF00);
}
static void present_line(int y, int x0, int x1) {
    u32 *q = gfx_back + (u64)y * phys_w;
    volatile u32 *d = gfx_fb + (u64)y * gfx_fb_pitch;
    int x;
    int cr = y - gfx_cursor_y;
    if (gfx_light < 256) {
        for (x = x0; x < x1; x++) {
            u32 p = dimmed(q[x]);
            d[x] = gfx_fb_bgr ? p : ((p & 0xFF) << 16) | (p & 0xFF00) | ((p >> 16) & 0xFF);
        }
    } else if (gfx_fb_bgr) {
        for (x = x0; x < x1; x++) d[x] = q[x];
    } else {
        for (x = x0; x < x1; x++) {
            u32 p = q[x];
            d[x] = ((p & 0xFF) << 16) | (p & 0xFF00) | ((p >> 16) & 0xFF);
        }
    }
    /* Mouse cursor on top, blended softly with the picture */
    if (cr >= 0 && cr < cur_h() && !gfx_cursor_hidden) {
        int cw = cur_w();
        const u32 *img = cur_img() + cr * cw;
        for (x = 0; x < cw; x++) {
            int px = gfx_cursor_x + x;
            u32 c = img[x], p;
            if (!(c >> 24) || px < x0 || px >= x1) continue;
            p = gfx_blend(q[px], c & 0xFFFFFF, c >> 24);
            if (gfx_light < 256) p = dimmed(p);
            if (!gfx_fb_bgr) p = ((p & 0xFF) << 16) | (p & 0xFF00) | ((p >> 16) & 0xFF);
            d[px] = p;
        }
    }
}

static int gfx_closed;
/* Nobody may write to the card's memory while its driver starts it: the picture stands
   still meanwhile (everything is still drawn, in gfx_back). Opening shows it all. */
void gfx_close(int on) {
    if (gfx_closed == on) return;
    gfx_closed = on;
    if (!on) { gfx_invalidate_all(); gfx_present(); }
}

static void present_area(int x0, int y0, int x1, int y1) {
    int y;
    if (gfx_closed) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > phys_w) x1 = phys_w;
    if (y1 > phys_h) y1 = phys_h;
    for (y = y0; y < y1; y++) present_line(y, x0, x1);
}

void gfx_present(void) {
    if (gfx_dirty_x1 <= gfx_dirty_x0) return;
    present_area(gfx_dirty_x0, gfx_dirty_y0, gfx_dirty_x1, gfx_dirty_y1);
    capture_damage(gfx_dirty_x0, gfx_dirty_y0, gfx_dirty_x1, gfx_dirty_y1);
    gfx_dirty_x0 = gfx_dirty_x1 = 0;
}

void gfx_invalidate_all(void) { gfx_mark_dirty(0, 0, phys_w, phys_h); }
void gfx_dim(int light) {
    u32 l = light < 16 ? 16 : light > 256 ? 256 : (u32)light;
    if (l == gfx_light) return;
    gfx_light = l;
    gfx_invalidate_all();
}

/* --- Pixel look (crash screen, emergency console) ------------------------
   Between begin and end everything is drawn on a small screen (about 850-960
   pixels wide, plain 1x fonts) in the top left corner; end blows it up with
   big square pixels until it covers the whole screen. */
static int pix_k, pix_scale, pix_sw, pix_sh;
void gfx_pixel_begin(void) {
    int k = (phys_w + 300) / 860;              /* 2560 wide: 3 x 3 pixels per dot, 1920: 2 x 2 */
    if (k < 1) k = 1;
    pix_k = k; pix_scale = gfx_scale; pix_sw = screen_w; pix_sh = screen_h;
    gfx_scale = 1;
    screen_w = phys_w / k;
    screen_h = phys_h / k;
}
void gfx_pixel_end(void) {
    int k = pix_k, x, y;
    if (k > 1)                                  /* backwards, so nothing is overwritten before it is read */
        for (y = phys_h - 1; y >= 0; y--) {
            int sy = y / k < screen_h ? y / k : screen_h - 1;            /* the last few rows/columns: */
            u32 *d = gfx_back + (u64)y * phys_w, *s = gfx_back + (u64)sy * phys_w;   /* (2560 / 3 is not even) */
            for (x = phys_w - 1; x >= 0; x--) d[x] = s[x / k < screen_w ? x / k : screen_w - 1];
        }
    gfx_scale = pix_scale; screen_w = pix_sw; screen_h = pix_sh;
    pgfx_clip(0, 0, 0, 0);
}

static void p_cursor_set(int x, int y) {
    int ox = gfx_cursor_x, oy = gfx_cursor_y;
    gfx_mouse_x = x;
    gfx_mouse_y = y;
    x -= gfx_cursor_shape == CURSOR_SHAPES ? gfx_own_hx : cursor_hot[gfx_cursor_shape][0] * gfx_scale;   /* the tip (or middle) */
    y -= gfx_cursor_shape == CURSOR_SHAPES ? gfx_own_hy : cursor_hot[gfx_cursor_shape][1] * gfx_scale;   /* is at the mouse */
    if (x == gfx_cursor_x && y == gfx_cursor_y) return;
    gfx_cursor_x = x;
    gfx_cursor_y = y;
    present_area(ox, oy, ox + CURSOR_OWN_MAX, oy + CURSOR_OWN_MAX);   /* old spot: restore (as big as a pointer can be) */
    present_area(x, y, x + cur_w(), y + cur_h());                     /* new spot: draw */
}

/* --- Smooth shapes anywhere (positions in 1/256 pixel) ----------------------
   For small round things (window buttons and their symbols): the edge of every
   pixel is mixed by how much of it the shape really covers, so they look the
   same at any position and on Retina screens. */
static u32 edge_cover(i64 d) { d += 128; return d <= 0 ? 0 : d >= 256 ? 256 : (u32)d; }   /* d: distance inside, 1/256 px */

/* the pixels (x0..x1, y0..y1) a shape may touch, cut to the clip; 0 = none */
static int shape_box(i64 left, i64 top, i64 right, i64 bottom, int *x0, int *y0, int *x1, int *y1) {
    *x0 = (int)(left >> 8) - 1; *y0 = (int)(top >> 8) - 1;
    *x1 = (int)(right >> 8) + 1; *y1 = (int)(bottom >> 8) + 1;
    if (*x0 < gfx_clip_x0) *x0 = gfx_clip_x0;
    if (*y0 < gfx_clip_y0) *y0 = gfx_clip_y0;
    if (*x1 >= gfx_clip_x1) *x1 = gfx_clip_x1 - 1;
    if (*y1 >= gfx_clip_y1) *y1 = gfx_clip_y1 - 1;
    if (*x1 < *x0 || *y1 < *y0) return 0;
    gfx_mark_dirty(*x0, *y0, *x1 - *x0 + 1, *y1 - *y0 + 1);
    return 1;
}

/* filled circle: centre (cx, cy), radius r */
static void pgfx_disc(i64 cx, i64 cy, i64 r, Color col) {
    u32 a = col >> 24, c = col & 0xFFFFFF;
    int x, y, x0, y0, x1, y1;
    if (r <= 0 || !shape_box(cx - r, cy - r, cx + r, cy + r, &x0, &y0, &x1, &y1)) return;
    for (y = y0; y <= y1; y++)
        for (x = x0; x <= x1; x++) {
            i64 dx = (i64)x * 256 + 128 - cx, dy = (i64)y * 256 + 128 - cy;
            u32 k = edge_cover(r - (i64)c_isqrt64((u64)(dx * dx + dy * dy)));
            if (k) gfx_plot(x, y, c, a * k / 256);
        }
}

/* line from (ax, ay) to (bx, by), "width" thick, with round ends */
static void pgfx_line(i64 ax, i64 ay, i64 bx, i64 by, i64 width, Color col) {
    u32 a = col >> 24, c = col & 0xFFFFFF;
    i64 half = width / 2, ex = bx - ax, ey = by - ay, len2 = ex * ex + ey * ey;
    int x, y, x0, y0, x1, y1;
    if (half <= 0 || !shape_box((ax < bx ? ax : bx) - half, (ay < by ? ay : by) - half,
                                (ax > bx ? ax : bx) + half, (ay > by ? ay : by) + half, &x0, &y0, &x1, &y1)) return;
    for (y = y0; y <= y1; y++)
        for (x = x0; x <= x1; x++) {
            i64 px = (i64)x * 256 + 128 - ax, py = (i64)y * 256 + 128 - ay, t = 0, qx, qy;
            u32 k;
            if (len2) {                                 /* nearest point on the line */
                t = px * ex + py * ey;
                if (t < 0) t = 0;
                if (t > len2) t = len2;
            }
            qx = px - (len2 ? ex * t / len2 : 0);
            qy = py - (len2 ? ey * t / len2 : 0);
            k = edge_cover(half - (i64)c_isqrt64((u64)(qx * qx + qy * qy)));
            if (k) gfx_plot(x, y, c, a * k / 256);
        }
}

/* --- The public functions: everything in points --------------------------
   Everyone outside this file thinks in points (screen_w x screen_h). Here
   they become real pixels: times gfx_scale. Text uses the double-size font,
   so it is really sharp, not just enlarged. Window buffers (src) already
   have real pixels -- their pitch and size are given in pixels. */
#define S gfx_scale
static int hires(int font) { return S == 2 ? font + FONT_HIRES : font; }

void gfx_clip(int x, int y, int w, int h) { pgfx_clip(x * S, y * S, w * S, h * S); }
void gfx_fill(int x, int y, int w, int h, Color c) { pgfx_fill(x * S, y * S, w * S, h * S, c); }
void gfx_round_rect(int x, int y, int w, int h, int r, Color c) { pgfx_round_rect(x * S, y * S, w * S, h * S, r * S, c); }
void gfx_round_outline(int x, int y, int w, int h, int r, Color c) {
    pgfx_round_outline(x * S, y * S, w * S, h * S, r * S, c);
    if (S == 2) pgfx_round_outline(x * S + 1, y * S + 1, w * S - 2, h * S - 2, r * S - 1, c);   /* keep it 1 point thick */
}
void gfx_disc(int cx, int cy, int r, Color c) { pgfx_disc((i64)cx * S, (i64)cy * S, (i64)r * S, c); }
void gfx_line(int x0, int y0, int x1, int y1, int width, Color c) {
    pgfx_line((i64)x0 * S, (i64)y0 * S, (i64)x1 * S, (i64)y1 * S, (i64)width * S, c);
}
void gfx_gradient(int x, int y, int w, int h, Color top, Color bottom) { pgfx_gradient(x * S, y * S, w * S, h * S, top, bottom); }
void gfx_shadow(int x, int y, int w, int h, int r, int depth) { pgfx_shadow(x * S, y * S, w * S, h * S, r * S, depth * S); }
void gfx_glass(int x, int y, int w, int h, int r, Color tint, int blur) { pgfx_glass(x * S, y * S, w * S, h * S, r * S, tint, blur * S); }
int gfx_glass_cache_ok(const GlassCache *c, int x, int y, int w, int h, int r, Color tint, int blur) {
    return c->valid && c->px && c->x == x && c->y == y && c->w == w && c->h == h && c->r == r && c->tint == tint && c->blur == blur;
}
void gfx_glass_cache_free(GlassCache *c) {
    if (c->px) pages_free((u64)c->px, c->pages);
    memset(c, 0, sizeof(*c));
}
void gfx_glass_cached(GlassCache *c, int x, int y, int w, int h, int r, Color tint, int blur) {
    int rx = x * S, ry = y * S, rw = w * S, rh = h * S, j;     /* the part on the screen, real pixels */
    if (rx < 0) { rw += rx; rx = 0; }
    if (ry < 0) { rh += ry; ry = 0; }
    if (rx + rw > phys_w) rw = phys_w - rx;
    if (ry + rh > phys_h) rh = phys_h - ry;
    if (rw <= 0 || rh <= 0) return;
    if (gfx_glass_cache_ok(c, x, y, w, h, r, tint, blur)) {   /* remembered: just copy the part asked for */
        int ax = rx, ay = ry, aw = rw, ah = rh;
        if (!gfx_clip_rect(&ax, &ay, &aw, &ah)) return;
        for (j = 0; j < ah; j++)
            memcpy(gfx_back + (u64)(ay + j) * phys_w + ax, c->px + (u64)(ay + j - ry) * rw + (ax - rx), (u64)aw * 4);
        gfx_mark_dirty(ax, ay, aw, ah);
        return;
    }
    pgfx_glass(x * S, y * S, w * S, h * S, r * S, tint, blur * S);
    c->valid = 0;
    if (gfx_clip_x0 <= rx && gfx_clip_y0 <= ry && gfx_clip_x1 >= rx + rw && gfx_clip_y1 >= ry + rh) {   /* all of it drawn: keep it */
        u64 pages = ((u64)rw * rh * 4 + PAGE_SIZE - 1) / PAGE_SIZE;
        if (c->pages != pages) {
            if (c->px) pages_free((u64)c->px, c->pages);
            c->px = (u32 *)pages_alloc(pages);
            c->pages = c->px ? pages : 0;
        }
        if (!c->px) return;
        for (j = 0; j < rh; j++) memcpy(c->px + (u64)j * rw, gfx_back + (u64)(ry + j) * phys_w + rx, (u64)rw * 4);
        c->x = x; c->y = y; c->w = w; c->h = h; c->r = r; c->tint = tint; c->blur = blur; c->valid = 1;
    }
}
void gfx_save_region(int x, int y, int w, int h, u32 *out) { pgfx_save_region(x * S, y * S, w * S, h * S, out); }
void gfx_fade_region(int x, int y, int w, int h, const u32 *saved, int alpha) { pgfx_fade_region(x * S, y * S, w * S, h * S, saved, alpha); }
void gfx_blit(int x, int y, int w, int h, const u32 *src, int src_pitch, int bottom_radius, int use_alpha) {
    pgfx_blit(x * S, y * S, w * S, h * S, src, src_pitch, bottom_radius * S, use_alpha);
}
void gfx_blit_scaled(int x, int y, int dw, int dh, const u32 *src, int sw, int sh, int src_pitch,
                     int bottom_radius, int use_alpha) {
    pgfx_blit_scaled(x * S, y * S, dw * S, dh * S, src, sw, sh, src_pitch, bottom_radius * S, use_alpha);
}
void gfx_icon(int x, int y, int size, const u32 *src, int src_size) { pgfx_icon(x * S, y * S, size * S, src, src_size); }
void gfx_drop_shadow(int x, int y, int w, int h, int r, int spread, int strength, int offset) {
    pgfx_drop_shadow(x * S, y * S, w * S, h * S, r * S, spread * S, strength, offset * S);
}
int gfx_text(int x, int y, const char *t, int font, Color c) { return (pgfx_text(x * S, y * S, t, hires(font), c) + S - 1) / S; }
int text_width(const char *t, int font) { return (p_text_width(t, hires(font)) + S - 1) / S; }
int font_height(int font) { return fonts[hires(font)].height / S; }
/* a1 is the picture for normal screens (w1 x h1 points), a2 the one twice as fine */
void gfx_mask(int x, int y, int w1, int h1, const u8 *a1, int w2, int h2, const u8 *a2, Color c) {
    if (S == 2 && a2) pgfx_mask(x * 2, y * 2, w2, h2, a2, c);
    else pgfx_mask(x * S, y * S, w1, h1, a1, c);
}
void cursor_set(int x, int y) { p_cursor_set(x * S, y * S); }
int cursor_where(int *x, int *y) { *x = gfx_mouse_x; *y = gfx_mouse_y; return !gfx_cursor_hidden; }
void cursor_hide(int hidden) {
    hidden = !!hidden;
    if (hidden == gfx_cursor_hidden) return;
    gfx_cursor_hidden = hidden;
    present_area(gfx_cursor_x, gfx_cursor_y, gfx_cursor_x + cur_w(), gfx_cursor_y + cur_h());
}
/* 0 arrow, 1 left-right, 2 up-down, 3 top-left/bottom-right, 4 top-right/bottom-left */
void cursor_shape(int shape) {
    int ox = gfx_cursor_x, oy = gfx_cursor_y;
    if (shape < 0 || shape >= CURSOR_SHAPES || shape == gfx_cursor_shape) return;
    gfx_cursor_shape = shape;
    gfx_cursor_x = -100000;                                   /* (so p_cursor_set draws it again) */
    p_cursor_set(gfx_mouse_x, gfx_mouse_y);
    present_area(ox, oy, ox + CURSOR_OWN_MAX, oy + CURSOR_OWN_MAX);
}
/* A program's own pointer (over its window): w x h points, tip at hx, hy; drawn twice as big on a fine screen.
   The same picture again costs nothing (it is compared). */
void cursor_own(const u32 *px, int w, int h, int hx, int hy) {
    int S2 = gfx_scale, ox = gfx_cursor_x, oy = gfx_cursor_y;
    if (w < 1 || h < 1 || w * S2 > CURSOR_OWN_MAX || h * S2 > CURSOR_OWN_MAX) return;
    if (gfx_cursor_shape == CURSOR_SHAPES && gfx_own_w == w * S2 && gfx_own_h == h * S2 &&
        gfx_own_hx == hx * S2 && gfx_own_hy == hy * S2) {
        int same = 1;
        for (int j = 0; j < h && same; j++)
            for (int i = 0; i < w && same; i++) same = gfx_cursor_own[(j * S2) * gfx_own_w + i * S2] == px[j * w + i];
        if (same) return;
    }
    for (int j = 0; j < h * S2; j++)
        for (int i = 0; i < w * S2; i++) gfx_cursor_own[j * (w * S2) + i] = px[(j / S2) * w + i / S2];
    gfx_own_w = w * S2; gfx_own_h = h * S2; gfx_own_hx = hx * S2; gfx_own_hy = hy * S2;
    gfx_cursor_shape = CURSOR_SHAPES;
    gfx_cursor_x = -100000;
    p_cursor_set(gfx_mouse_x, gfx_mouse_y);
    present_area(ox, oy, ox + CURSOR_OWN_MAX, oy + CURSOR_OWN_MAX);
}
#undef S
