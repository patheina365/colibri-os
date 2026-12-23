/* Colibri OS -- windows, desktop and glass.
   This is where the kernel puts the picture together: background, windows
   from back to front, the bar on top, the dock at the bottom, the start
   panel above it all. Glass parts blur what is already drawn beneath them.
   Only the area that changed gets drawn. */
#include "kernel.h"

#define MAX_WINDOWS 32
#define TITLE_H     40
#define RADIUS      14
#define BAR_H       32
static int cfg_dock_icon = 52;            /* the dock's icons (Settings > Appearance > Dock): the dock is 22 taller */
#define DOCK_H      (cfg_dock_icon + 22)
#define BLUR        36

typedef struct {
    int used, pid, flags;
    int x, y, w, h;                 /* x, y = outer top left corner; w, h = content */
    char title[64];
    u32 *buffer;
    u64 pages, user;
    int hidden, maximized;
    int old_x, old_y, old_w, old_h;
    int fullscreen;                 /* green button: the content covers the whole screen (see "Full screen") */
    int fs_asked;                   /* ... because the program asked (WINDOW_FULLSCREEN): Esc goes to it */
    int fs_x, fs_y, fs_w, fs_h;     /* where it was before */
    int anim, was_active;           /* running animation (ANIM_*) */
    u64 anim_start;
    GlassCache gc;                  /* its glass, remembered (see glass_forget) */
    int waiting;                    /* not shown yet: it first draws (and a panel moves to its place) */
    int glass_top;                  /* panel: top strip without glass (the dock: jumping icons) */
    int min_w, min_h;               /* the program's smallest size (0 = the usual 200 x 120) */
    u32 top_color;                  /* the title bar's colour, chosen by the program ... */
    int top_ok;                     /* ... if it chose one (otherwise glass as always) */
    u32 top_from;                   /* the colour before the last change: the bar glides over */
    u64 top_since;                  /* (when that change began, ms) */
    int for_pid;                    /* shows the work of this program (a Wayland client ...), 0 = its own */
    u32 *cur_px;                    /* its own mouse pointer over its content (0 = Colibri's): w x h points, tip */
    int cur_w, cur_h, cur_hx, cur_hy;
    int cur_shape;                  /* ... or one of Colibri's over it (C_POINTER_TEXT ...), 0 = the arrow */
} Window;

/* --- Animations ----------------------------------------------------------
   A window is drawn smaller/larger and mixed with what is behind it.
   Closed windows live on for a moment as "ghosts" so they can fade out. */
enum { ANIM_NONE, ANIM_OPEN, ANIM_CLOSE, ANIM_MINIMIZE, ANIM_RESTORE };
#define MAX_GHOSTS 8



static Window windows[MAX_WINDOWS];
static int menu_len[MAX_WINDOWS];      /* length of each window's menu text (menu_text below) */
static int order[MAX_WINDOWS], order_n;     /* from back to front */
static u32 *wallpaper;

static Window ghosts[MAX_GHOSTS];
static u32 *anim_save;
static int anim_running;

static int cfg_glass = 1, cfg_dark = 0;
static int glass_wanted = 1;     /* what the user chose (kept on the stick); cfg_glass = what this PC
                                    really draws -- a slow PC must not switch it off for a fast one */
static u32 cfg_accent = 0x2EC4B6;
/* Power saving (Settings > Battery & Power; for laptops like the Surface): at most
   30 pictures a second, no glass (blurring is the most work there is), and the
   kernel sleeps longer between its rounds -- the processor rests ("hlt" in the
   idle loop) whenever nobody needs it. */
static int cfg_power;
#define POWER_FRAME_MS 33

/* Game mode (Win+G): one program -- the game in front -- gets every core but
   core 0 for itself, glass is off, power saving pauses and notifications wait
   until the game is done. Ends by itself when the game closes. */
static int game_pid;            /* the game; 0 = game mode off */
static int game_held;           /* notifications kept back while playing */
static int game_cores;          /* how many cores the game got */
static int game_frames, game_fps;
static u64 game_second;
static int super_down, super_used;   /* Win held: a key with it (Win+G) means "not the start panel" */
static int power_now(void) { return cfg_power && !game_pid; }
int game_mode_pid(void) { return game_pid; }

static int dirty_x0, dirty_y0, dirty_x1, dirty_y1;     /* dirty area */
static int mx, my, mouse_buttons, mouse_mods;     /* mouse_mods: MOD_... held with the mouse */
static int locked;              /* lock screen up: only the password gets through */
int screen_locked(void) { return locked; }
static int setup_mode;          /* first start: only the setup app, no bar or dock */
static int drag_win = -1, drag_dx, drag_dy, resize_win = -1;
/* resizing: which edges move (1 left, 2 right, 4 top, 8 bottom), where it started */
static int rs_edges, rs_mx, rs_my, rs_x, rs_y, rs_w, rs_h, rs_sent_w, rs_sent_h;
static u64 rs_last;
static int clock_last_minute = -1;
static int device_status;
static int key_focus = -1;      /* desktop/taskbar window that gets the keys (-1: the front app) */
static int playbird_pid = -1;   /* the game menu (Win+G): its panel gets the keys */
static int press_win = -1;      /* window that got the last mouse down */
static void dnd_window_gone(int id);   /* drag and drop between programs: see below */
static void dnd_cancel(void);
static int hover_win = -1;      /* frameless window under the mouse */
static int buttons_hover = -1;  /* window whose close/minimize/zoom buttons are under the mouse */
static int windows_changed;     /* tell the taskbar on the next loop */
/* full screen (see "Full screen" below) */
static int fs_top, fs_dock;     /* 0..256: how far the menu bar (+ title bar) and the dock are slid in */
static int fs_peek;             /* Win pressed in full screen: both stay in until a click elsewhere, Esc or Win again */
static int fs_moving, fs_hover;
static int dock_away, dock_moving;      /* 0..256: how far the dock has made room for the capture bar */
static int fs_window(void);
static int fs_panel_dy(Window *w);
static int fs_title_y(void);
static void draw_fs_title(void);

/* Window kinds: frameless shell windows (desktop, taskbar) sit in their own layers */
#define FRAMELESS (WINDOW_BACKGROUND | WINDOW_PANEL | WINDOW_OVERLAY)
static int is_frameless(Window *w) { return (w->flags & FRAMELESS) != 0; }
static int top_h(Window *w) { return is_frameless(w) ? 0 : TITLE_H; }
/* layers: 0 desktop, 1 apps, 2 taskbar/panels, 3 overlays (over everything, even a
   full-screen game; clicks go through them -- window_at looks at 0..2 only) */
static int layer(Window *w) {
    return (w->flags & WINDOW_OVERLAY) ? 3 : (w->flags & WINDOW_BACKGROUND) ? 0 : (w->flags & WINDOW_PANEL) ? 2 : 1;
}
static int panel_radius(Window *w) { return w->h <= 40 || (w->w >= screen_w && w->h >= screen_h) ? 0 : 22; }   /* full screen: square */
/* A see-through panel over the whole screen (Settings darkens everything
   around its "Reset This PC" window with it): no glass, its own alpha only */
static int is_veil(Window *w) {
    if (w->flags & WINDOW_OVERLAY) return 1;            /* game overlays: their own picture only, no glass */
    return (w->flags & WINDOW_PANEL) && (w->flags & WINDOW_TRANSPARENT) && w->w >= screen_w && w->h >= screen_h;
}
static int has_panels(void) {
    for (int i = 0; i < MAX_WINDOWS; i++) if (windows[i].used && (windows[i].flags & WINDOW_PANEL)) return 1;
    return 0;
}
static int has_background(void) {
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].used && (windows[i].flags & WINDOW_BACKGROUND) && windows[i].w >= screen_w && windows[i].h >= screen_h) return 1;
    return 0;
}

static int anim_ms(Window *w) {
    if (w->flags & WINDOW_BACKGROUND) return 450;
    if (w->anim == ANIM_MINIMIZE || w->anim == ANIM_RESTORE) return 320;
    if (w->anim == ANIM_CLOSE) return 170;
    return (w->flags & WINDOW_PANEL) ? 190 : 230;
}
static int anim_progress(Window *w) {             /* 0..256 */
    u64 t = (ticks - w->anim_start) * 256 / anim_ms(w);
    return t > 256 ? 256 : (int)t;
}
static int ease_out(int t) { int u = 256 - t; return 256 - u * u / 256 * u / 256; }
static int ease_in_out(int t) { return t < 128 ? t * t / 128 : 256 - (256 - t) * (256 - t) / 128; }

/* Where and how big a window is drawn right now: outer rectangle, scale and opacity (0..256) */
static void anim_geometry(Window *w, int *X, int *Y, int *scale, int *alpha) {
    int oh = w->h + ((w->flags & (WINDOW_BACKGROUND | WINDOW_PANEL)) ? 0 : TITLE_H);
    int cx = w->x * 2 + w->w, cy = w->y * 2 + oh;      /* centre, doubled */
    int s = 256, a = 256, e;
    if (w->anim) {
        int t = anim_progress(w);
        if (w->anim == ANIM_OPEN) {
            e = ease_out(t);
            a = e;
            if (w->flags & WINDOW_PANEL) { s = 248 + 8 * e / 256; cy += 2 * 14 * (256 - e) / 256; }
            else if (!(w->flags & WINDOW_BACKGROUND)) s = 236 + 20 * e / 256;
        } else if (w->anim == ANIM_CLOSE) {
            e = ease_out(t);
            a = 256 - e;
            s = (w->flags & WINDOW_PANEL) ? 256 - 8 * e / 256 : 256 - 20 * e / 256;
            if (w->flags & WINDOW_PANEL) cy += 2 * 14 * e / 256;
        } else {                                        /* into the dock and back */
            int tx = screen_w, ty = (screen_h - 40) * 2;
            e = ease_in_out(t);
            if (w->anim == ANIM_RESTORE) e = 256 - e;
            s = 256 - 220 * e / 256;
            a = 256 - e * 3 / 4;
            cx += (tx - cx) * e / 256;
            cy += (ty - cy) * e / 256;
        }
    }
    *scale = s;
    *alpha = a;
    *X = (cx - w->w * s / 256) / 2;
    *Y = (cy - oh * s / 256) / 2;
    if (w->flags & WINDOW_PANEL) *Y += fs_panel_dy(w);     /* menu bar / dock hidden in full screen */
}

/* --- Colours depending on the settings ----------------------------------- */
static int force_quit_click(void);               /* forcequit.c: the window that ends programs when memory is full */
static int force_quit_key(InputEvent *e);
static void force_quit_tick(void);
static void draw_force_quit(void);
static void force_quit_glass(void);
static Color text_color(void) { return cfg_dark ? RGB(245, 246, 250) : RGB(24, 26, 32); }
static Color text_gray(void) { return cfg_dark ? RGB(170, 176, 190) : RGB(90, 96, 110); }
static Color glass_tint(int strong) {
    if (cfg_glass) return cfg_dark ? RGBA(26, 28, 36, strong ? 160 : 118) : RGBA(250, 251, 255, strong ? 150 : 108);
    return cfg_dark ? RGB(38, 41, 50) : RGB(243, 244, 247);
}
static Color edge_color(void) { return cfg_dark ? RGBA(255, 255, 255, 46) : RGBA(255, 255, 255, 160); }

static void glass_panel(int x, int y, int w, int h, int r, int strong) {
    if (cfg_glass) gfx_glass(x, y, w, h, r, glass_tint(strong), BLUR);
    else gfx_round_rect(x, y, w, h, r, glass_tint(strong));
}

static int quiet_dirty;          /* set while the kernel loop itself marks areas: no wake-up */
static void glass_forget(int x, int y, int w, int h, Window *below);
/* something changed that lies ABOVE all windows (toast, start panel, help box):
   no window's glass has to be blurred again */
static void mark_over(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (dirty_x1 <= dirty_x0) { dirty_x0 = x; dirty_y0 = y; dirty_x1 = x + w; dirty_y1 = y + h; }
    else {
        if (x < dirty_x0) dirty_x0 = x;
        if (y < dirty_y0) dirty_y0 = y;
        if (x + w > dirty_x1) dirty_x1 = x + w;
        if (y + h > dirty_y1) dirty_y1 = y + h;
    }
    if (!quiet_dirty) kernel_wake();
}
/* something changed at some height: every glass above it must be blurred again */
static void mark_dirty(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    glass_forget(x, y, w, h, 0);
    mark_over(x, y, w, h);
}
/* the content of window "from" changed: only glass ABOVE it is affected */
static void mark_from(Window *from, int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    glass_forget(x, y, w, h, from);
    mark_over(x, y, w, h);
}
static void mark_all_dirty(void) { mark_dirty(0, 0, screen_w, screen_h); }

static int window_outer_h(Window *w) { return w->h + top_h(w); }
static void window_mark_dirty(Window *w) {
    if (is_frameless(w)) mark_dirty(w->x - 30, w->y - 30, w->w + 60, w->h + 70);
    else mark_dirty(w->x - 40, w->y - 40, w->w + 80, window_outer_h(w) + 90);
    if (w->anim == ANIM_MINIMIZE || w->anim == ANIM_RESTORE) {      /* the whole way to the dock */
        int x0 = w->x < screen_w / 2 - 80 ? w->x - 40 : screen_w / 2 - 80;
        int x1 = w->x + w->w + 40 > screen_w / 2 + 80 ? w->x + w->w + 40 : screen_w / 2 + 80;
        mark_dirty(x0, w->y - 40, x1 - x0, screen_h - w->y + 40);
    }
}

/* --- Wallpaper: soft gradient with colour clouds ------------------------- */
static void build_wallpaper(void) {
    int pw = screen_w * gfx_scale, ph = screen_h * gfx_scale;     /* real pixels */
    struct { int x, y, r; int cr, cg, cb; } cloud[5] = {
        {pw * 15 / 100, ph * 20 / 100, pw * 45 / 100, 46, 196, 182},
        {pw * 85 / 100, ph * 15 / 100, pw * 40 / 100, 98, 70, 234},
        {pw * 70 / 100, ph * 90 / 100, pw * 50 / 100, 255, 107, 129},
        {pw * 20 / 100, ph * 95 / 100, pw * 35 / 100, 36, 99, 235},
        {pw * 50 / 100, ph * 50 / 100, pw * 30 / 100, 120, 90, 220},
    };
    int x, y, k;
    wallpaper = kmalloc((u64)pw * ph * 4);
    for (y = 0; y < ph; y++) {
        int t = y * 256 / ph;
        int br = 14 + (24 - 14) * t / 256, bg = 18 + (20 - 18) * t / 256, bb = 42 + (58 - 42) * t / 256;
        for (x = 0; x < pw; x++) {
            int r = br * 256, g = bg * 256, b = bb * 256;
            for (k = 0; k < 5; k++) {
                int ddx = x - cloud[k].x, ddy = y - cloud[k].y;
                i64 d2 = (i64)ddx * ddx + (i64)ddy * ddy, rr = (i64)cloud[k].r * cloud[k].r;
                if (d2 < rr) {
                    int s = 256 - (int)(d2 * 256 / rr);      /* 0..256 */
                    s = s * s / 256 * 200 / 256;             /* soft falloff, max ~78 % */
                    r += (cloud[k].cr * 256 - r / 256 * 256) * s / 256;
                    g += (cloud[k].cg * 256 - g / 256 * 256) * s / 256;
                    b += (cloud[k].cb * 256 - b / 256 * 256) * s / 256;
                }
            }
            /* a touch of noise against colour banding */
            k = ((x * 1103515245u + y * 12345u) >> 16) & 3;
            r = r / 256 + k - 1; g = g / 256 + k - 1; b = b / 256 + k - 1;
            if (r < 0) r = 0; if (g < 0) g = 0; if (b < 0) b = 0;
            if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255;
            wallpaper[(u64)y * pw + x] = (r << 16) | (g << 8) | b;
        }
    }
}

/* --- The chosen wallpaper ------------------------------------------------------
   The pictures lie on the stick packed (QOI: /system/wallpapers/<nr>-<name>.qoi,
   from build.py; about 1 MB instead of 16). The chosen one (setting
   system.wallpaper, Settings > Appearance) is unpacked here into the file
   /system/wallpaper.raw -- 8 bytes width + height, then 0xFFRRGGBB pixels --
   which the desktop, setup and the lock screen read. It lives only in memory:
   never saved to the stick. A touch of grain goes in while unpacking, so the
   soft gradients never show steps (the packed pictures have none: it would
   make them five times bigger). */
static int cfg_wallpaper = 1;
static u8 *wall_raw;
static u64 wall_raw_size;


static int qoi_unpack(const u8 *d, u64 n, u32 *out, u64 count, u32 w) {
    u8 idx[64][4];
    u8 r = 0, g = 0, b = 0, a = 255;
    u64 i = 14, px = 0;
    int run = 0;
    memset(idx, 0, sizeof(idx));
    while (px < count) {
        if (run) run--;
        else {
            u8 op;
            if (i >= n) return 0;
            op = d[i++];
            if (op == 0xFE) { if (i + 3 > n) return 0; r = d[i]; g = d[i + 1]; b = d[i + 2]; i += 3; }
            else if (op == 0xFF) { if (i + 4 > n) return 0; r = d[i]; g = d[i + 1]; b = d[i + 2]; a = d[i + 3]; i += 4; }
            else if ((op >> 6) == 0) { r = idx[op][0]; g = idx[op][1]; b = idx[op][2]; a = idx[op][3]; }
            else if ((op >> 6) == 1) { r += ((op >> 4) & 3) - 2; g += ((op >> 2) & 3) - 2; b += (op & 3) - 2; }
            else if ((op >> 6) == 2) {
                int dg = (op & 63) - 32;
                u8 rb;
                if (i >= n) return 0;
                rb = d[i++];
                r += dg + (rb >> 4) - 8; g += dg; b += dg + (rb & 15) - 8;
            } else run = op & 63;
            {
                u8 *e = idx[(r * 3 + g * 5 + b * 7 + a * 11) & 63];
                e[0] = r; e[1] = g; e[2] = b; e[3] = a;
            }
        }
        {   /* grain: -3..3, more often small (two dice), the same on all three colours */
            u32 x = (u32)(px % w), y = (u32)(px / w), h = x * 0x9E3779B1u ^ y * 0x85EBCA77u;
            int k, cr, cg, cb;
            h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12;
            k = (int)(h & 3) + (int)((h >> 2) & 3) - 3;
            cr = r + k; cg = g + k; cb = b + k;
            if (cr < 0) cr = 0; if (cg < 0) cg = 0; if (cb < 0) cb = 0;
            if (cr > 255) cr = 255; if (cg > 255) cg = 255; if (cb > 255) cb = 255;
            out[px++] = 0xFF000000u | (u32)cr << 16 | (u32)cg << 8 | (u32)cb;
        }
    }
    return 1;
}

/* /system/wallpapers/<nr>-....qoi */
static Node *wallpaper_file(int nr) {
    Node *dir = node_find("/system/wallpapers"), *k;
    if (!dir || !dir->is_dir) return 0;
    for (k = dir->child; k; k = k->next) {
        int v = 0, i = 0, len = (int)strlen(k->name);
        while (k->name[i] >= '0' && k->name[i] <= '9') v = v * 10 + k->name[i++] - '0';
        if (i && v == nr && k->name[i] == '-' && len > 4 && !memcmp(k->name + len - 4, ".qoi", 4) && !k->is_dir) return k;
    }
    return 0;
}

static int wallpaper_cover(u32 *out, int dim);
static int wallpaper_unpack(int nr) {
    Node *src = wallpaper_file(nr), *dst;
    u32 w, h;
    u64 need;
    if (!src || src->size < 22 || memcmp(src->data, "qoif", 4)) return 0;
    w = c_be32(src->data + 4);
    h = c_be32(src->data + 8);
    if (!w || !h || w > 8192 || h > 8192) return 0;
    need = 8 + (u64)w * h * 4;
    if (need > wall_raw_size) {                     /* all pictures have the same size: once */
        u8 *m = kmalloc(need);
        if (!m) return 0;
        wall_raw = m;
        wall_raw_size = need;
    }
    if (!qoi_unpack(src->data, src->size, (u32 *)(wall_raw + 8), (u64)w * h, w)) {
        klog("Wallpaper: %s is broken", src->name);
        return 0;
    }
    *(u32 *)wall_raw = w;
    *(u32 *)(wall_raw + 4) = h;
    dst = node_find("/system/wallpaper.raw");
    if (!dst) dst = node_create("/system/wallpaper.raw", 0);
    if (!dst) return 0;
    if (dst->fm) { fm_unref(dst->fm); dst->fm = 0; }
    else if (dst->capacity) pages_free((u64)dst->data, dst->capacity / PAGE_SIZE);
    dst->data = wall_raw;
    dst->size = need;
    dst->capacity = 0;                              /* not its own memory (see Node) */
    dst->dirty = 0;                                 /* only in memory, never onto the stick */
    klog("Wallpaper: %s (%u x %u)", src->name, w, h);
    wallpaper_cover(wallpaper, 256);                /* also what shows while the desktop (re)starts */
    return 1;
}

/* The picture in wallpaper.raw scaled to cover the whole screen (any size, any
   shape: Retina, 16:9, 3:2 ...), cut off evenly at the sides or top and bottom
   -- never bars or tiles. dim: 256 = as it is, less = darker. 0 = no picture. */
static int wallpaper_cover(u32 *out, int dim) {
    int pw = screen_w * gfx_scale, ph = screen_h * gfx_scale, x, y;
    Node *n = node_find("/system/wallpaper.raw");
    u32 w, h;
    u64 uw, uh, ox = 0, oy = 0;                         /* the part of the picture used */
    const u32 *src;
    if (!out || !n || n->size <= 8) return 0;
    w = *(u32 *)n->data;
    h = *(u32 *)(n->data + 4);
    if (!w || !h || n->size < 8 + (u64)w * h * 4) return 0;
    src = (const u32 *)(n->data + 8);
    uw = w; uh = h;
    if ((u64)w * ph > (u64)h * pw) { uw = (u64)h * pw / ph; ox = (w - uw) / 2; }
    else { uh = (u64)w * ph / pw; oy = (h - uh) / 2; }
    if (!uw) uw = 1;
    if (!uh) uh = 1;
    for (y = 0; y < ph; y++) {
        const u32 *row = src + (oy + (u64)y * uh / ph) * w + ox;
        u32 *o = out + (u64)y * pw;
        for (x = 0; x < pw; x++) {
            u32 c = row[(u64)x * uw / pw];
            if (dim < 256) c = ((((c >> 16) & 255) * dim / 256) << 16) | ((((c >> 8) & 255) * dim / 256) << 8) | ((c & 255) * dim / 256);
            o[x] = 0xFF000000u | c;
        }
    }
    return 1;
}

static void wallpaper_choose_at_start(void) {
    cfg_wallpaper = (int)prefs_get_int("system.wallpaper", 1);
    if (wallpaper_unpack(cfg_wallpaper)) return;
    if (cfg_wallpaper != 1 && wallpaper_unpack(1)) cfg_wallpaper = 1;   /* that one is gone: the first */
}

/* --- Finding apps (/apps/<name>/<Name>.app) ------------------------------- */
/* --- Settings ------------------------------------------------------------- */
/* Speed test at the start: how long does a whole screen of glass take here?
   Too slow (weak processor, big screen -- the Surface: 2736 x 1824 pixels)
   and the glass look makes everything stutter. Then it is switched off and
   hidden in Settings; "sudo glass on" in the terminal turns it on anyway. */
#define GLASS_SLOW_MS 45
static int glass_speed_ms, glass_slow;

static int glass_measure(void) {
    int best = 1 << 30;
    gfx_clip(0, 0, 0, 0);
    for (int k = 0; k < 3; k++) {                       /* a quarter of the screen, the best of 3 */
        u64 t = time_ms();
        int d;
        gfx_glass(0, 0, screen_w / 2, screen_h / 2, 0, RGBA(250, 251, 255, 108), BLUR);
        d = (int)(time_ms() - t) * 4;
        if (d < best) best = d;
    }
    return best;
}

static void glass_decide(int best) {
    glass_speed_ms = best;
    glass_slow = best > GLASS_SLOW_MS;
    klog("Glass: a whole screen of glass takes about %d ms here -- %s", best,
         !glass_slow ? "fast enough" : prefs_get_int("system.glass_anyway", 0) ? "too slow, but on anyway (sudo glass on)" : "too slow, glass look off");
}
static void glass_speed_test(void) { glass_decide(glass_measure()); }
static int glass_locked(void) { return glass_slow && !prefs_get_int("system.glass_anyway", 0); }
static int glass_now(void) { return glass_wanted && !glass_locked() && !power_now() && !game_pid; }   /* what is really drawn */

int setting_get(int nr) {
    if (nr == SET_GLASS) return cfg_glass;
    if (nr == SET_GLASS_LOCKED) return glass_locked();
    if (nr == SET_GLASS_SPEED) return glass_speed_ms;
    if (nr == SET_DARK) return cfg_dark;
    if (nr == SET_ACCENT) return cfg_accent;
    if (nr == SET_SCALE) return gfx_scale;
    if (nr == SET_WALLPAPER) return cfg_wallpaper;
    if (nr == SET_POWER_SAVE) return cfg_power;
    if (nr == SET_BRIGHTNESS) return brightness_get();
    if (nr == SET_BRIGHTNESS_REAL) return brightness_real();
    if (nr == SET_LANGUAGE) return lang_get();
    if (nr == SET_KEYBOARD) return input_layout();
    if (nr == SET_DOCK_SIZE) return cfg_dock_icon;
    if (nr == SET_VOLUME) return sound_volume();
    if (nr == SET_MUTE) return sound_muted();
    return 0;
}

static void broadcast_event(int type) {
    int i;
    CEvent e;
    memset(&e, 0, sizeof(e));
    e.type = type;
    for (i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].used) { e.window = i; process_post_event(windows[i].pid, &e); }
}

void setting_set(int nr, int value) {
    if (nr == SET_BRIGHTNESS) { brightness_set(value); return; }    /* (saved by itself, nobody has to draw again) */
    if (nr == SET_VOLUME) { sound_volume_set(value); return; }
    if (nr == SET_MUTE) { sound_mute_set(value); return; }
    if (nr == SET_KEYBOARD) {                           /* only the keys change, nothing to draw */
        if (value < 0 || value >= C_KEYS_COUNT) return;
        input_layout_set(value);
        prefs_set_int("system.keyboard", C_PREF_INT, value);
        klog("Keyboard layout: %s", value == C_KEYS_US ? "US" : "German");
        return;
    }
    if (nr == SET_LANGUAGE) {                           /* every window draws its texts again */
        if (value == lang_get() || !lang_set(value)) return;
        broadcast_event(EV_REDRAW);
        mark_all_dirty();
        return;
    }
    if (nr == SET_DOCK_SIZE) {                          /* the dock draws itself anew, windows keep clear of it */
        if (value < 36) value = 36;
        if (value > 72) value = 72;
        if (value == cfg_dock_icon) return;
        cfg_dock_icon = value;
        prefs_set_int("system.dock_size", C_PREF_INT, value);
        broadcast_event(EV_REDRAW);
        mark_all_dirty();
        return;
    }
    if (nr == SET_WALLPAPER) {                          /* unpack it, then everyone draws again */
        if (value == cfg_wallpaper || !wallpaper_unpack(value)) return;
        cfg_wallpaper = value;
        prefs_set_int("system.wallpaper", C_PREF_INT, value);
        broadcast_event(EV_REDRAW);
        mark_all_dirty();
        return;
    }
    if (nr == SET_GLASS) {
        if (!glass_locked() && !cfg_power) glass_wanted = value != 0;   /* too slow / saving power: the wish stays as it was */
        cfg_glass = glass_now();
    }
    else if (nr == SET_POWER_SAVE) {
        cfg_power = value != 0;
        cfg_glass = glass_now();
        prefs_set_int("system.power_save", C_PREF_BOOL, cfg_power);
        klog("Power saving %s", cfg_power ? "on" : "off");
    }
    else if (nr == SET_DARK) cfg_dark = value != 0;
    else if (nr == SET_ACCENT) cfg_accent = value & 0xFFFFFF;
    else return;
    prefs_set_int("system.glass", C_PREF_BOOL, glass_wanted);   /* kept for the next start */
    prefs_set_int("system.dark", C_PREF_BOOL, cfg_dark);
    prefs_set_int("system.accent", C_PREF_COLOR, cfg_accent);
    broadcast_event(EV_REDRAW);
    mark_all_dirty();
}

static void load_settings(void) {
    prefs_load();
    users_init();                       /* who uses this PC (needs the settings) */
    lang_init();
    glass_wanted = prefs_get_int("system.glass", 1) != 0;
    cfg_power = prefs_get_int("system.power_save", 0) != 0;
    cfg_glass = glass_now();
    cfg_dark = prefs_get_int("system.dark", 0) != 0;
    cfg_accent = (u32)prefs_get_int("system.accent", 0x2EC4B6) & 0xFFFFFF;
    input_layout_set((int)prefs_get_int("system.keyboard", C_KEYS_DE));
    cfg_dock_icon = (int)prefs_get_int("system.dock_size", 52);
    if (cfg_dock_icon < 36 || cfg_dock_icon > 72) cfg_dock_icon = 52;
}

/* --- Notifications: cards at the top right, like on the Mac ---------------
   Newest on top. A card slides in from the right and shows the whole message
   (as many lines as it needs); it stays 5 seconds and longer for a long text,
   and as long as the mouse is on it, then slides out again. The mouse on it
   shows an x; a click anywhere on it closes it at once. The same message again
   only makes it stay longer. */
#define NOTE_MAX   4
#define NOTE_W     380
#define NOTE_GAP   10
#define NOTE_LIFE  5000
#define NOTE_SLIDE 260
#define NOTE_LINES 6
#define NOTE_TEXT_W (NOTE_W - 92)
typedef struct { int used, lines; char title[40], text[256], app[64]; short cut[NOTE_LINES]; u64 born, until; } Note;
static Note notes[NOTE_MAX];
static int notes_moving, note_hover = -1;

/* where the message breaks into lines (at spaces; a word too long for a line is cut) -> how many lines */
static int note_wrap(Note *n) {
    char line[256];
    int start = 0, k = 0;
    n->lines = 0;
    while (n->text[start] && n->lines < NOTE_LINES) {
        int cut = 0, len = 0;
        for (k = start; n->text[k]; k++) {
            len = k - start + 1;
            memcpy(line, n->text + start, len);
            line[len] = 0;
            if (text_width(line, FONT_NORMAL) > NOTE_TEXT_W) break;
            if (n->text[k] == ' ') cut = k;
        }
        if (!n->text[k]) cut = k;                           /* the rest fits */
        else if (!cut) cut = k > start + 1 ? k - 1 : k;     /* one long word */
        n->cut[n->lines++] = (short)cut;
        start = cut;
        while (n->text[start] == ' ') start++;
    }
    return n->lines;
}

static void notes_dirty(void) { mark_over(screen_w - NOTE_W - 60, BAR_H, NOTE_W + 60, NOTE_MAX * (41 + NOTE_LINES * 21 + NOTE_GAP) + 40); }

static void notify(const char *app, const char *title, const char *text) {
    int i;
    if (game_pid && strcmp(title, "Game mode")) { game_held++; return; }   /* playing: later */
    if (setup_mode) { klog("Not shown during the setup: %s", text); return; }
    for (i = 0; i < NOTE_MAX; i++)
        if (notes[i].used && (strlen(text) < sizeof(notes[i].text) ? !strcmp(notes[i].text, text) : !memcmp(notes[i].text, text, sizeof(notes[i].text) - 1)) && !strcmp(notes[i].title, title)) {
            notes[i].until = ticks + NOTE_LIFE + 40 * (u64)strlen(notes[i].text);
            return;
        }
    memmove(&notes[1], &notes[0], sizeof(Note) * (NOTE_MAX - 1));
    memset(&notes[0], 0, sizeof(Note));
    notes[0].used = 1;
    for (i = 0; title[i] && i < 39; i++) notes[0].title[i] = title[i];
    for (i = 0; text[i] && i < (int)sizeof(notes[0].text) - 1; i++) notes[0].text[i] = text[i];
    for (i = 0; app[i] && i < 63; i++) notes[0].app[i] = app[i];
    note_wrap(&notes[0]);
    note_hover = -1;
    notes[0].born = ticks;
    notes[0].until = ticks + NOTE_LIFE + 40 * (u64)i;          /* (a long text: longer, to read it) */
    notes_moving = 1;
    notes_dirty();
    kernel_wake();
}

void toast(const char *text) { notify("", "Colibri", text); }

/* sudo shutdown -r +10: switch off / restart later (with a warning a minute before) */
static u64 power_at;
static int power_mode, power_warned;
int compositor_power_later(int mode, int seconds) {
    char t[96];
    if (mode == -1) return power_at ? (int)((power_at - ticks + 999) / 1000) : 0;
    if (mode == 0) {
        if (!power_at) return -C_ENOENT;
        power_at = 0;
        toast(tr(power_mode == 2 ? "The planned restart was cancelled" : "The planned shutdown was cancelled"));
        return 0;
    }
    if ((mode != 1 && mode != 2) || seconds < 0 || seconds > 7 * 24 * 3600) return -C_EINVAL;
    power_mode = mode;
    power_at = ticks + (u64)seconds * 1000;
    power_warned = seconds <= 60;
    if (seconds < 120) format(t, sizeof(t), tr(mode == 2 ? "Colibri restarts in %d seconds" : "Colibri switches off in %d seconds"), seconds);
    else format(t, sizeof(t), tr(mode == 2 ? "Colibri restarts in %d minutes" : "Colibri switches off in %d minutes"), (seconds + 30) / 60);
    toast(t);
    klog("%s planned in %d s", mode == 2 ? "Restart" : "Shutdown", seconds);
    return 0;
}

static void power_check(void) {
    if (!power_at) return;
    if (!power_warned && power_at - ticks <= 60000 && power_at > ticks) {
        power_warned = 1;
        toast(tr(power_mode == 2 ? "Colibri restarts in 1 minute -- save your work" : "Colibri switches off in 1 minute -- save your work"));
    }
    if (ticks < power_at) return;
    power_at = 0;
    klog("Planned %s now", power_mode == 2 ? "restart" : "shutdown");
    power_down(power_mode == 2);
}

/* from a program (SYS_NOTIFY): its icon and name come from /apps/<name>/ */
void notify_from_program(const char *program_path, const char *name, const char *text) {
    char app[64] = "", title[40];
    int i, slash = 0;
    if (!memcmp(program_path, "/apps/", 6) || !memcmp(program_path, "/system/core/", 13)) {
        for (i = program_path[1] == 'a' ? 6 : 13; program_path[i] && program_path[i] != '/' && i < 63; i++) ;
        slash = i;
        memcpy(app, program_path, slash);
        app[slash] = 0;
    }
    format(title, sizeof(title), "%s", name);
    if (*app) {
        char p[96];
        Node *n;
        format(p, sizeof(p), "%s/name.txt", app);
        n = node_find(p);
        if (n && n->size) {
            for (i = 0; i < (int)n->size && i < 39 && n->data[i] != '\n' && n->data[i] != '\r'; i++) title[i] = n->data[i];
            title[i] = 0;
        }
    }
    if (title[0] >= 'a' && title[0] <= 'z') title[0] -= 32;
    notify(app, title, text);
}

static int note_h(Note *n) { return 41 + (n->lines < 1 ? 1 : n->lines) * 21; }

/* where card i is right now (x includes the slide) */
static void note_rect(int i, int *x, int *y, int *h) {
    int k, yy = BAR_H + 10;
    u64 age = ticks - notes[i].born, left = notes[i].until > ticks ? notes[i].until - ticks : 0, q = 0;
    for (k = 0; k < i; k++) if (notes[k].used) yy += note_h(&notes[k]) + NOTE_GAP;
    if (age < NOTE_SLIDE) q = NOTE_SLIDE - age;
    else if (left < NOTE_SLIDE) q = NOTE_SLIDE - left;
    *x = screen_w - NOTE_W - 14 + (int)(q * q * (NOTE_W + 30) / (NOTE_SLIDE * NOTE_SLIDE));
    *y = yy;
    *h = note_h(&notes[i]);
}

static int window_at(int x, int y);
static int note_at(int px, int py) {
    {                                                   /* a menu of the bar (or an overlay) lies over it there */
        int top = window_at(px, py);
        if (top >= 0 && layer(&windows[top]) >= 2) return -1;
    }
    int i, x, y, h;
    for (i = 0; i < NOTE_MAX; i++) {
        if (!notes[i].used) continue;
        note_rect(i, &x, &y, &h);
        if ((px >= x && px < x + NOTE_W && py >= y && py < y + h) || (px >= x - 7 && px < x + 15 && py >= y - 7 && py < y + 15)) return i;   /* (or its x) */
    }
    return -1;
}

static void note_remove(int i) {
    note_hover = -1;
    memmove(&notes[i], &notes[i + 1], sizeof(Note) * (NOTE_MAX - 1 - i));
    memset(&notes[NOTE_MAX - 1], 0, sizeof(Note));
    notes_dirty();
}

static void notes_step(void) {
    int i, moving = 0, hover = note_at(mx, my);
    if (hover != note_hover) { note_hover = hover; notes_dirty(); }
    if (hover >= 0 && notes[hover].until < ticks + NOTE_SLIDE + 1500) notes[hover].until = ticks + NOTE_SLIDE + 1500;   /* read in peace */
    for (i = 0; i < NOTE_MAX; i++) {
        if (!notes[i].used) continue;
        if (ticks >= notes[i].until) { note_remove(i); i--; continue; }
        if (ticks - notes[i].born < NOTE_SLIDE + 20 || notes[i].until - ticks < NOTE_SLIDE) moving = 1;
    }
    if (moving || notes_moving) notes_dirty();
    notes_moving = moving;
}

/* --- Windows for programs ------------------------------------------------- */
static int bring_to_front(int id) {
    int i, j;
    for (i = 0; i < order_n; i++)
        if (order[i] == id) {
            for (j = i; j < order_n - 1; j++) order[j] = order[j + 1];
            order[order_n - 1] = id;
            return 1;
        }
    return 0;
}

static int topmost(void) {
    int i;
    for (i = order_n - 1; i >= 0; i--) if (!windows[order[i]].hidden && !is_frameless(&windows[order[i]])) return order[i];
    return -1;
}

/* --- The pointer hidden by an app (SYS_CURSOR) ------------------------------
   Only while it owns the top window, or a panel over the whole screen that
   no other panel covers. cursor_check (every picture) shows it again as
   soon as that is no longer so: a crashed app cannot leave it hidden. */
static int cursor_win = -1, cursor_pid;
static int top_panel(void) {
    for (int i = order_n - 1; i >= 0; i--) {
        Window *w = &windows[order[i]];
        if (!w->hidden && (w->flags & WINDOW_PANEL)) return order[i];
    }
    return -1;
}
static int may_hide_cursor(int id, int pid) {
    Window *w;
    if (id < 0 || id >= MAX_WINDOWS) return 0;
    w = &windows[id];
    if (!w->used || w->pid != pid || w->hidden) return 0;
    if (setup_mode && (w->flags & WINDOW_BACKGROUND)) return 1;    /* the setup: it is the whole screen */
    if (w->flags & WINDOW_PANEL) return id == top_panel() && w->w >= screen_w && w->h >= screen_h;
    return id == topmost();
}
static void cursor_check(void) {
    if (cursor_win >= 0 && !may_hide_cursor(cursor_win, cursor_pid)) {
        cursor_win = -1;
        cursor_hide(0);
    }
}
int window_cursor_show(int pid, int visible) {
    int id;
    if (visible) {
        if (cursor_win >= 0 && cursor_pid == pid) { cursor_win = -1; cursor_hide(0); }
        return 0;
    }
    id = top_panel();
    if (!may_hide_cursor(id, pid)) id = topmost();
    for (int k = 0; setup_mode && !may_hide_cursor(id, pid) && k < MAX_WINDOWS; k++) id = k;   /* (the setup's own window) */
    if (!may_hide_cursor(id, pid)) return -C_EPERM;
    cursor_win = id;
    cursor_pid = pid;
    cursor_hide(1);
    return 0;
}

/* The pointer for where the mouse is: a double arrow on an edge or corner, a program's own over its content,
   else the arrow */
static int window_at(int x, int y);
static int window_edge_at(int x, int y, int *edges);
static void pointer_shape_now(void) {
    int e = 0, shape = 0, id;
    if (window_edge_at(mx, my, &e) >= 0) {
        if ((e & 3) && (e & 12)) shape = ((e & 1) && (e & 4)) || ((e & 2) && (e & 8)) ? 3 : 4;
        else shape = (e & 3) ? 1 : 2;
    } else if ((id = window_at(mx, my)) >= 0 && (windows[id].cur_px || windows[id].cur_shape)) {
        Window *w = &windows[id];
        int top = w->y + top_h(w);
        if (mx >= w->x && mx < w->x + w->w && my >= top && my < top + w->h) {
            if (w->cur_px) { cursor_own(w->cur_px, w->cur_w, w->cur_h, w->cur_hx, w->cur_hy); return; }
            shape = w->cur_shape;
        }
    }
    cursor_shape(shape);
}

static void notify_focus(int old, int new_id) {
    CEvent e;
    if (old == new_id) return;
    windows_changed = 1;
    memset(&e, 0, sizeof(e));
    e.type = EV_FOCUS;
    if (old >= 0 && windows[old].used) { e.window = old; e.x = 0; process_post_event(windows[old].pid, &e); }
    if (new_id >= 0) { e.window = new_id; e.x = 1; process_post_event(windows[new_id].pid, &e); }
}

static Window *owned_window(int pid, int id) {
    if (id < 0 || id >= MAX_WINDOWS || !windows[id].used || windows[id].pid != pid) return 0;
    return &windows[id];
}

static u64 alloc_window_buffer(int pid, int w, int h, u32 **kernel_buf, u64 *pages) {
    u64 n = ((u64)w * gfx_scale * h * gfx_scale * 4 + PAGE_SIZE - 1) / PAGE_SIZE   /* real pixels */, p = pages_alloc(n), u;
    if (!p) return 0;
    memset((void *)p, 0, n * PAGE_SIZE);
    u = user_map_phys(pid, p, n);
    if (!u) { pages_free(p, n); return 0; }
    *kernel_buf = (u32 *)p;
    *pages = n;
    return u;
}

static void fullscreen_turn(int id, int on, int asked);
/* A panel as big as the screen covers everything, and nothing of the system is left to get away from it: only
   the system's own programs may have one (the lock of Settings' questions too). Any other gets full screen, with
   the system's ways out. */
static int may_cover_screen(int pid) { return process_path_starts(pid, "/system/core/") || process_path_starts(pid, "/apps/settings/"); }

int window_create(int pid, int width, int height, const char *title, u64 *user_buf) {
    int id, flags = width & 0x7FFF0000, old = topmost(), n, had_panels = has_panels();
    Window *w;
    width &= 0xFFFF;
    if ((flags & WINDOW_PANEL) && width >= screen_w && height >= screen_h && !may_cover_screen(pid)) {
        flags = (flags & ~WINDOW_PANEL) | WINDOW_FULLSCREEN;
        klog("A program that may not cover the screen opened a panel as big as it: full screen instead (%s)", title);
    }
    if ((flags & WINDOW_FULLSCREEN) && (flags & FRAMELESS)) return -C_EINVAL;
    if (flags & WINDOW_FULLSCREEN) {
        if (width < 80 || height < 40 || width > screen_w || height > screen_h) return -C_EINVAL;
    } else if (flags & FRAMELESS) {
        if (width < 8 || height < 8 || width > screen_w || height > screen_h) return -C_EINVAL;
    } else if (width < 80 || height < 40 || width > screen_w || height > screen_h - BAR_H - TITLE_H) return -C_EINVAL;
    for (id = 0; id < MAX_WINDOWS && windows[id].used; id++) ;
    if (id == MAX_WINDOWS) return -C_ENOMEM;
    w = &windows[id];
    memset(w, 0, sizeof(*w));
    w->user = alloc_window_buffer(pid, width, height, &w->buffer, &w->pages);
    if (!w->user) return -C_ENOMEM;
    w->used = 1;
    w->pid = pid;
    w->flags = flags;
    w->w = width;
    w->h = height;
    for (n = 0; title[n] && n < 63; n++) w->title[n] = title[n];
    /* New windows slightly offset, so that all of them can be seen */
    n = order_n % 6;
    w->x = (screen_w - width) / 2 + n * 28 - 70;
    w->y = BAR_H + (screen_h - BAR_H - DOCK_H - height - TITLE_H) / 2 + n * 28 - 70;
    if (w->x < 8) w->x = 8;
    if (w->y < BAR_H + 8) w->y = BAR_H + 8;
    order[order_n++] = id;
    *user_buf = w->user;
    w->anim = ANIM_OPEN;
    w->anim_start = ticks;
    anim_running = 1;
    menu_len[id] = 0;
    w->waiting = 1;                         /* every window appears with its first picture: the app is ready */
    if (flags & FRAMELESS) {                /* placed at 0,0; panels move themselves */
        w->x = 0;
        w->y = 0;
        w->waiting = 1;                     /* shown (and its animation starts) with its first picture */
        if (!had_panels && (flags & WINDOW_PANEL)) mark_all_dirty();   /* the built-in bar and dock disappear */
        if ((flags & WINDOW_PANEL) && (pid == playbird_pid || pid == capture_bar())) key_focus = id;   /* the game menu, the capture bar: Esc reaches them */
        return id;
    }
    key_focus = -1;
    windows_changed = 1;
    notify_focus(old, id);
    if (flags & WINDOW_FULLSCREEN) {                /* windowed later: a size that fits */
        fullscreen_turn(id, 1, 1);
        if (w->fs_w > screen_w - 24) w->fs_w = screen_w - 24;
        if (w->fs_h > screen_h - BAR_H - TITLE_H - DOCK_H - 20) w->fs_h = screen_h - BAR_H - TITLE_H - DOCK_H - 20;
        w->fs_x = (screen_w - w->fs_w) / 2;
        w->fs_y = BAR_H + 8;
    }
    if (!(flags & WINDOW_FULLSCREEN)) {     /* it ends above the dock (the offset for "several windows" may not push it under) */
        int bottom = screen_h - DOCK_H - 14 - TITLE_H - height;
        if (w->y > bottom) w->y = bottom;
        if (w->y < BAR_H + 8) w->y = BAR_H + 8;
    }
    window_mark_dirty(w);
    mark_dirty(0, screen_h - DOCK_H - 30, screen_w, DOCK_H + 30);
    return id;
}

/* The title bar's colour right now: gliding from the old colour to the new one */
#define TOP_GLIDE_MS 320
static int top_gliding(Window *w) { return w->top_since && time_ms() - w->top_since < TOP_GLIDE_MS; }
static u32 title_color_now(Window *w, u32 target) {
    int p, i;
    u32 c = 0;
    if (!top_gliding(w)) return target;
    p = (int)(time_ms() - w->top_since) * 256 / TOP_GLIDE_MS;
    p = 256 - (256 - p) * (256 - p) / 256;                     /* fast at first, gentle at the end */
    for (i = 0; i < 24; i += 8) {
        int a = (w->top_from >> i) & 255, b = (target >> i) & 255;
        c |= (u32)(a + (b - a) * p / 256) << i;
    }
    return c;
}

/* The program picks its title bar's colour (0 = glass as always), e.g. PowerBird orange */
int window_title_color(int pid, int id, u32 color) {
    Window *win = owned_window(pid, id);
    int ok = color != 0;
    if (!win) return -C_EINVAL;
    color &= 0xFFFFFF;
    if (ok == win->top_ok && (!ok || color == win->top_color)) return 0;
    if (ok && win->top_ok && !win->waiting) {               /* glide from what is shown now */
        win->top_from = title_color_now(win, win->top_color);
        win->top_since = time_ms();
        anim_running = 1;
    } else win->top_since = 0;
    win->top_ok = ok;
    win->top_color = color;
    mark_from(win, win->x, win->y, win->w, TITLE_H);
    return 0;
}

int window_present(int pid, int id, int x, int y, int w, int h) {
    Window *win = owned_window(pid, id);
    if (!win) return -C_EINVAL;
    if (win->hidden) return 0;
    if (pid == game_pid) game_frames++;                 /* game mode counts its pictures a second */
    if (w <= 0 || h <= 0) { x = 0; y = 0; w = win->w; h = win->h; }
    if (win->waiting) {                     /* first picture: now it appears, where it belongs */
        win->waiting = 0;
        win->anim_start = ticks;
        anim_running = 1;
        if (!is_frameless(win)) windows_changed = 1;      /* the dock stops jumping */
        window_mark_dirty(win);
        return 0;
    }
    mark_from(win, win->x + x, win->y + top_h(win) + y, w, h);
    return 0;
}

static void window_remove(int id) {
    Window *w = &windows[id];
    int i, j, old = topmost(), g;
    window_mark_dirty(w);
    gfx_glass_cache_free(&w->gc);           /* (the fading copy below must not share it) */
    kfree(w->cur_px);                       /* its own mouse pointer */
    w->cur_px = 0;
    user_unmap_phys(w->pid, w->user, w->pages);
    /* keep the picture for a short fade-out (not for the desktop or hidden windows) */
    for (g = 0; g < MAX_GHOSTS && ghosts[g].used; g++) ;
    if (g < MAX_GHOSTS && !(w->flags & WINDOW_BACKGROUND) && !w->hidden) {
        ghosts[g] = *w;
        ghosts[g].pid = -1;
        ghosts[g].was_active = old == id;
        ghosts[g].anim = ANIM_CLOSE;
        ghosts[g].anim_start = ticks;
        anim_running = 1;
    } else pages_free((u64)w->buffer, w->pages);
    w->used = 0;
    for (i = 0, j = 0; i < order_n; i++) if (order[i] != id) order[j++] = order[i];
    order_n = j;
    if (drag_win == id) drag_win = -1;
    dnd_window_gone(id);
    if (resize_win == id) resize_win = -1;
    if (press_win == id) press_win = -1;
    if (buttons_hover == id) buttons_hover = -1;
    if (hover_win == id) hover_win = -1;
    if (key_focus >= 0 && (key_focus == id || windows[key_focus].pid == w->pid)) key_focus = -1;
    if (old == id) notify_focus(-1, topmost());
    if (is_frameless(w)) mark_all_dirty();  /* built-in bar/dock may come back */
    else windows_changed = 1;
    mark_dirty(0, screen_h - DOCK_H - 30, screen_w, DOCK_H + 30);
}

int window_close(int pid, int id) {
    if (!owned_window(pid, id)) return -C_EINVAL;
    window_remove(id);
    return 0;
}

int window_set_title(int pid, int id, const char *title) {
    Window *w = owned_window(pid, id);
    int n;
    if (!w) return -C_EINVAL;
    for (n = 0; title[n] && n < 63; n++) w->title[n] = title[n];
    w->title[n] = 0;
    if (!is_frameless(w)) windows_changed = 1;
    mark_from(w, w->x, w->y, w->w, TITLE_H);
    mark_dirty(0, 0, screen_w, BAR_H);
    return 0;
}

int window_resize(int pid, int id, int width, int height, u64 *user_buf) {
    Window *w = owned_window(pid, id);
    u32 *buf;
    u64 pages, u;
    if (!w) return -C_EINVAL;
    if (is_frameless(w)) {
        if (width < 8 || height < 8 || width > screen_w || height > screen_h) return -C_EINVAL;
    } else if (width < 80 || height < 40 || width > screen_w || height > (w->fullscreen ? screen_h : screen_h - BAR_H - TITLE_H)) return -C_EINVAL;
    u = alloc_window_buffer(pid, width, height, &buf, &pages);
    if (!u) return -C_ENOMEM;
    window_mark_dirty(w);
    {                                                 /* keep the old picture until the app draws anew */
        int S = gfx_scale, cw = (width < w->w ? width : w->w) * S, ch = (height < w->h ? height : w->h) * S;
        for (int row = 0; row < ch; row++)
            memcpy(buf + (u64)row * width * S, w->buffer + (u64)row * w->w * S, (u64)cw * 4);   /* real pixels */
    }
    user_unmap_phys(w->pid, w->user, w->pages);
    pages_free((u64)w->buffer, w->pages);
    w->buffer = buf;
    w->pages = pages;
    w->user = u;
    w->w = width;
    w->h = height;
    window_mark_dirty(w);
    *user_buf = u;
    return 0;
}

/* --- For the taskbar: move panels, list and switch windows ------------------- */
int window_move(int pid, int id, int x, int y) {
    Window *w = owned_window(pid, id);
    if (!w || !(w->flags & (WINDOW_PANEL | WINDOW_OVERLAY))) return -C_EINVAL;
    window_mark_dirty(w);
    w->x = x;
    w->y = y;
    window_mark_dirty(w);
    return 0;
}

/* An app that takes long for its first picture: show it after 4 seconds anyway */
static void windows_waiting_check(void) {
    int i;
    for (i = 0; i < MAX_WINDOWS; i++) {
        Window *w = &windows[i];
        if (w->used && w->waiting && !is_frameless(w) && ticks - w->anim_start > 4000) {
            w->waiting = 0;
            w->anim_start = ticks;
            anim_running = 1;
            windows_changed = 1;
            window_mark_dirty(w);
        }
    }
}

static void send_to_window(int id, int type, int x, int y);

/* The smallest size the program wants (content, in points). A window that
   is smaller now grows to it. */
/* A program's own mouse pointer over its window's content (pixels 0: Colibri's arrow again) */
#define CURSOR_OWN_POINTS 64
/* SYS_WINDOW_FOR: the window shows another program's work (the Wayland app draws Firefox's windows):
   the dock and the window list count it as that program's app */
int window_shown_for(int pid, int id, int for_pid) {
    Window *win = owned_window(pid, id);
    char tmp[4];
    if (!win || (for_pid && process_name(for_pid, tmp, sizeof(tmp)) < 0)) return -C_EINVAL;
    win->for_pid = for_pid;
    windows_changed = 1;
    return 0;
}

int window_cursor_image(int pid, int id, const u32 *px, int w, int h, int hx, int hy) {
    Window *win = owned_window(pid, id);
    if (!win) return -C_EINVAL;
    kfree(win->cur_px);
    win->cur_px = 0;
    win->cur_shape = !px && w > 0 && w < CURSOR_SHAPES ? w : 0;    /* (no picture: w is one of Colibri's shapes) */
    if (px) {
        if (w < 1 || h < 1 || w > CURSOR_OWN_POINTS || h > CURSOR_OWN_POINTS || hx < 0 || hy < 0 || hx >= w || hy >= h) return -C_EINVAL;
        if (!(win->cur_px = kmalloc((u64)w * h * 4))) return -C_ENOMEM;
        memcpy(win->cur_px, px, (u64)w * h * 4);
        win->cur_w = w; win->cur_h = h; win->cur_hx = hx; win->cur_hy = hy;
    }
    pointer_shape_now();
    return 0;
}

int window_min_size(int pid, int id, int mw, int mh) {
    Window *w = owned_window(pid, id);
    int nw, nh;
    if (!w || mw < 0 || mh < 0) return -C_EINVAL;
    if (mw > screen_w) mw = screen_w;
    if (mh > screen_h - BAR_H - TITLE_H) mh = screen_h - BAR_H - TITLE_H;
    w->min_w = mw;
    w->min_h = mh;
    nw = w->w < mw ? mw : w->w;
    nh = w->h < mh ? mh : w->h;
    if (nw != w->w || nh != w->h) send_to_window(id, EV_RESIZE, nw, nh);
    return 0;
}

int window_glass_top(int pid, int id, int px) {
    Window *w = owned_window(pid, id);
    if (!w || !is_frameless(w) || px < 0 || px > w->h) return -C_EINVAL;   /* px = h: no glass at all (a dragged icon) */
    w->glass_top = px;
    window_mark_dirty(w);
    return 0;
}

/* --- Menus for the menu bar (drawn by the taskbar, like on the Mac) ---------
   Text, one item per line: menu TAB item TAB shortcut TAB number
   (item "-" = a line). Kept here; the taskbar reads the front window's. */
static char menu_text[MAX_WINDOWS][4096];
int window_menu_set(int pid, int id, const char *text, int len) {
    Window *w = owned_window(pid, id);
    if (!w || len < 0 || len >= 4096) return -C_EINVAL;
    memcpy(menu_text[id], text, len);
    menu_text[id][len] = 0;
    menu_len[id] = len;
    windows_changed = 1;
    return 0;
}

int window_menu_get(int id, char *out, int max) {
    if (id < 0 || id >= MAX_WINDOWS || !windows[id].used) return -C_EINVAL;
    if (menu_len[id] >= max) return -C_EINVAL;
    memcpy(out, menu_text[id], menu_len[id] + 1);
    return menu_len[id];
}

int window_menu_pick(int id, int item) {
    CEvent e;
    if (id < 0 || id >= MAX_WINDOWS || !windows[id].used || is_frameless(&windows[id])) return -C_EINVAL;
    memset(&e, 0, sizeof(e));
    e.type = EV_MENU;
    e.window = id;
    e.x = item;
    process_post_event(windows[id].pid, &e);
    return 0;
}

int windows_list(CWindowInfo *list, int max) {
    int i, n = 0, top = topmost();
    for (i = 0; i < order_n && n < max; i++) {
        Window *w = &windows[order[i]];
        CWindowInfo *o = &list[n];
        if (is_frameless(w) || w->waiting) continue;
        memset(o, 0, sizeof(*o));
        o->id = order[i];
        o->pid = w->for_pid ? w->for_pid : w->pid;
        o->x = w->x; o->y = w->y; o->w = w->w; o->h = w->h;
        o->minimized = w->hidden;
        o->focused = order[i] == top && key_focus < 0;
        memcpy(o->title, w->title, sizeof(o->title) - 1);
        process_app(o->pid, o->app, sizeof(o->app));
        n++;
    }
    return n;
}

int window_action(int id, int action) {
    Window *w;
    int old = topmost();
    if (id < 0 || id >= MAX_WINDOWS || !windows[id].used || is_frameless(&windows[id])) return -C_EINVAL;
    w = &windows[id];
    if (action == WA_ACTIVATE) {
        if (w->hidden) { w->anim = ANIM_RESTORE; w->anim_start = ticks; anim_running = 1; }
        w->hidden = 0;
        bring_to_front(id);
        key_focus = -1;
        notify_focus(old, id);
    } else if (action == WA_MINIMIZE) {
        if (!w->hidden) { w->anim = ANIM_MINIMIZE; w->anim_start = ticks; anim_running = 1; }
        w->hidden = 1;
        notify_focus(old, topmost());
    } else if (action == WA_CLOSE) {
        CEvent e;
        memset(&e, 0, sizeof(e));
        e.type = EV_CLOSE;
        e.window = id;
        process_post_event(w->pid, &e);
        return 0;
    } else return -C_EINVAL;
    windows_changed = 1;
    mark_all_dirty();
    return 0;
}

void windows_remove_process(int pid) {
    int i;
    for (i = 0; i < MAX_WINDOWS; i++) if (windows[i].used && windows[i].pid == pid) window_remove(i);
}

/* --- Drawing --------------------------------------------------------------- */
static void draw_circle(int x, int y, int d, Color c) { gfx_round_rect(x, y, d, d, d / 2, c); }


static int is_ghost(Window *w) { return w >= ghosts && w < ghosts + MAX_GHOSTS; }
/* a window's glass: remembered while it stands still */
static void window_glass(Window *w, int X, int Y, int W, int H, int r, Color tint, int sc) {
    if (sc == 256 && !w->anim && !is_ghost(w)) gfx_glass_cached(&w->gc, X, Y, W, H, r, tint, BLUR);
    else {                                  /* opening, closing, flying to the dock: blurring every
                                               in-between picture is too slow for weak processors and
                                               hardly visible -- frosted colour instead */
        u32 a = (tint >> 24) + 80;
        gfx_round_rect(X, Y, W, H, r, (tint & 0xFFFFFF) | ((a > 240 ? 240 : a) << 24));
        (void)sc;
    }
}

static void draw_frameless_at(Window *w, int X, int Y, int sc) {
    int W = w->w * sc / 256, H = w->h * sc / 256, r = panel_radius(w) * sc / 256;
    int transparent = (w->flags & WINDOW_TRANSPARENT) != 0, glass = transparent && !is_veil(w) && w->glass_top < w->h;
    int gt = w->glass_top * sc / 256, GY = Y + gt, GH = H - gt;     /* the glass part */
    if (glass) {
        int strong = w->h > 200;
        if (r) gfx_drop_shadow(X, GY, W, GH, r, 26, 70, 8);
        if (cfg_glass) window_glass(w, X, GY, W, GH, r, glass_tint(strong), sc);
        else gfx_round_rect(X, GY, W, GH, r, glass_tint(strong));
    }
    /* (with a free top strip the picture is not cut round: icons may jump into it) */
    if (sc == 256) gfx_blit(X, Y, W, H, w->buffer, w->w * gfx_scale, glass && !gt ? r : 0, transparent);
    else gfx_blit_scaled(X, Y, W, H, w->buffer, w->w * gfx_scale, w->h * gfx_scale, w->w * gfx_scale, glass && !gt ? r : 0, transparent);
    if (glass && cfg_glass) {
        if (r) {
            gfx_round_outline(X, GY, W, GH, r, edge_color());
            gfx_fill(X + r, GY + 1, W - 2 * r, 1, cfg_dark ? RGBA(255, 255, 255, 20) : RGBA(255, 255, 255, 110));  /* light edge */
        } else gfx_fill(X, Y + H - 1, W, 1, cfg_dark ? RGBA(255, 255, 255, 18) : RGBA(0, 0, 0, 20));
    }
}

/* The three window buttons: close (x), minimise (-), full screen (+).
   Smooth circles with a fine darker rim and smooth symbols (gfx_disc/gfx_line
   work in 1/256 point), sharp on normal and Retina screens.
   (X, Y) = top left of the title bar; lit = in colour; hover = symbols. */
#define P256(v) ((v) * 256)
static Color darker(Color c, int k) {      /* k/256 of the brightness */
    return (c & 0xFF000000u) | ((((c >> 16) & 255) * k / 256) << 16) | ((((c >> 8) & 255) * k / 256) << 8) | ((c & 255) * k / 256);
}
static void draw_window_buttons(int X, int Y, int lit, int hover, int resizable) {
    static const Color on[3] = {RGB(255, 95, 87), RGB(254, 188, 46), RGB(40, 200, 64)};
    static const Color sym[3] = {RGBA(90, 8, 4, 200), RGBA(110, 60, 0, 200), RGBA(0, 90, 10, 200)};
    Color off = cfg_dark ? RGB(80, 84, 96) : RGB(205, 207, 213);
    int i;
    for (i = 0; i < 3; i++) {
        int cx = P256(X + 22 + i * 22) + 128, cy = P256(Y + 20) + 128;   /* same place as always: 13 points wide */
        int usable = i < 2 || resizable;
        Color c = lit && usable ? on[i] : off;
        gfx_disc(cx, cy, 6 * 256 + 128, darker(c, cfg_dark && !(lit && usable) ? 200 : 218));   /* the rim ... */
        gfx_disc(cx, cy, 6 * 256, c);                                                              /* ... and the face */
        if (!hover || !usable) continue;
        if (i == 0) {
            gfx_line(cx - 640, cy - 640, cx + 640, cy + 640, 330, sym[0]);
            gfx_line(cx - 640, cy + 640, cx + 640, cy - 640, 330, sym[0]);
        } else {
            gfx_line(cx - 870, cy, cx + 870, cy, 330, sym[i]);
            if (i == 2) gfx_line(cx, cy - 870, cx, cy + 870, 330, sym[2]);
        }
    }
}

static void draw_window_at(Window *w, int active, int X, int Y, int sc) {
    int W = w->w * sc / 256, th = TITLE_H * sc / 256, H = w->h * sc / 256, oh = th + H;
    int R = RADIUS * sc / 256, tw, i, hover = buttons_hover >= 0 && w == &windows[buttons_hover], title_light = 0;
    if (is_frameless(w)) { draw_frameless_at(w, X, Y, sc); return; }
    if (w->fullscreen && sc == 256 && !w->anim && !is_ghost(w)) {    /* full screen: only the content */
        int tr = (w->flags & WINDOW_TRANSPARENT) != 0;
        if (tr || w->w < screen_w || w->h < screen_h)                    /* (solid behind it; or the app is not there yet) */
            gfx_fill(0, 0, screen_w, screen_h, tr ? (cfg_dark ? RGB(38, 41, 50) : RGB(243, 244, 247)) : RGB(0, 0, 0));
        gfx_blit(X, Y + TITLE_H, W, H, w->buffer, w->w * gfx_scale, 0, tr);
        return;
    }
    if (R < 4) R = 4;
    gfx_drop_shadow(X, Y, W, oh, R, active ? 36 : 22, active ? 120 : 70, active ? 14 : 6);

    if (w->flags & WINDOW_TRANSPARENT) {
        /* one piece of glass for the whole window, the content lies on top */
        if (cfg_glass) window_glass(w, X, Y, W, oh, R, glass_tint(active), sc);
        else gfx_round_rect(X, Y, W, oh, R, glass_tint(active));
        if (sc == 256) gfx_blit(X, Y + th, W, H, w->buffer, w->w * gfx_scale, R, 1);
        else gfx_blit_scaled(X, Y + th, W, H, w->buffer, w->w * gfx_scale, w->h * gfx_scale, w->w * gfx_scale, R, 1);
    } else {
        /* title bar made of glass, content opaque */
        if (cfg_glass) window_glass(w, X, Y, W, th + R, R, glass_tint(active), sc);
        else gfx_round_rect(X, Y, W, th + R, R, glass_tint(active));
        if (sc == 256) gfx_blit(X, Y + th, W, H, w->buffer, w->w * gfx_scale, R, 0);
        else gfx_blit_scaled(X, Y + th, W, H, w->buffer, w->w * gfx_scale, w->h * gfx_scale, w->w * gfx_scale, R, 0);
    }
    /* a coloured bar if the program chose one, otherwise a fine separator line */
    if (w->top_ok) {                            /* the program's own colour for the bar */
        u32 c = title_color_now(w, w->top_color);
        int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
        gfx_round_rect(X, Y, W, 2 * R, R, RGB(r, g, b));        /* the round top corners ... */
        gfx_fill(X, Y + R, W, th - R, RGB(r, g, b));             /* ... and the rest of the bar */
        title_light = (r * 299 + g * 587 + b * 114) / 1000 < 150;
    } else gfx_fill(X, Y + th - 1, W, 1, cfg_dark ? RGBA(0, 0, 0, 90) : RGBA(0, 0, 0, 18));
    if (cfg_glass) gfx_fill(X + R, Y + 1, W - 2 * R, 1, cfg_dark ? RGBA(255, 255, 255, 24) : RGBA(255, 255, 255, 120));
    gfx_round_outline(X, Y, W, oh, R, active ? edge_color() : (cfg_dark ? RGBA(255, 255, 255, 25) : RGBA(0, 0, 0, 40)));
    if (sc < 240) return;                       /* small during an animation: no details */

    /* three buttons: close, hide, full screen (symbols when the mouse is over them) */
    draw_window_buttons(X, Y, active || hover, hover, (w->flags & WINDOW_RESIZABLE) != 0);
    tw = text_width(w->title, FONT_BOLD);
    gfx_text(X + (W - tw) / 2, Y + 11, w->title, FONT_BOLD,
             title_light ? (active ? RGB(255, 255, 255) : RGBA(255, 255, 255, 170)) : active ? text_color() : text_gray());
    /* grip for resizing */
    if (w->flags & WINDOW_RESIZABLE) {
        for (i = 0; i < 3; i++)
            gfx_fill(X + W - 6 - i * 4, Y + oh - 6, 2, 2, RGBA(128, 128, 128, 120));
    }
}

/* Draw a window (or ghost) as it looks right now, animation included */
static void draw_animated(Window *w, int active) {
    int X, Y, sc, a, W, oh, rx, ry, rw, rh;
    anim_geometry(w, &X, &Y, &sc, &a);
    if (!w->anim) { draw_window_at(w, active, X, Y, 256); return; }
    if (a <= 0) return;
    W = w->w * sc / 256;
    oh = window_outer_h(w) * sc / 256;
    rx = X - 44; ry = Y - 44; rw = W + 88; rh = oh + 104;
    if (a < 256) gfx_save_region(rx, ry, rw, rh, anim_save);
    draw_window_at(w, active, X, Y, sc);
    if (a < 256) gfx_fade_region(rx, ry, rw, rh, anim_save, a * 255 / 256);
}

static void draw_window(int id) { draw_animated(&windows[id], id == topmost()); }

/* glass part of a window as drawn right now */
static void include_window_glass(Window *w);

/* --- The bar that shows the brightness or the volume after a key (brightness.c, sound.c) --- */
#define LIGHT_W 260
#define LIGHT_H 52
static int light_drawn = -1;                                    /* the percent on the screen, -1 = not there */
static int light_sound, light_muted;                            /* it is the volume (a speaker), muted */
static int light_x(void) { return (screen_w - LIGHT_W) / 2; }
static int light_y(void) { return screen_h - DOCK_H - 40 - LIGHT_H; }
static void light_step(void) {
    int muted = 0, v = sound_shown(&muted), sound = v >= 0, p = sound ? v : brightness_shown();
    if (p == light_drawn && sound == light_sound && muted == light_muted) return;
    light_drawn = p;
    light_sound = sound;
    light_muted = muted;
    mark_over(light_x() - 10, light_y() - 10, LIGHT_W + 20, LIGHT_H + 30);
}
static void draw_light(void) {
    int x = light_x(), y = light_y(), cx = x + 30, cy = y + LIGHT_H / 2, w = LIGHT_W - 76;
    static const signed char ray[8][2] = {{10, 0}, {7, 7}, {0, 10}, {-7, 7}, {-10, 0}, {-7, -7}, {0, -10}, {7, -7}};
    if (light_drawn < 0) return;
    glass_panel(x, y, LIGHT_W, LIGHT_H, 18, 1);
    if (cfg_glass) gfx_round_outline(x, y, LIGHT_W, LIGHT_H, 18, edge_color());
    int level = light_sound && light_muted ? 0 : light_drawn;
    if (light_sound) {                                          /* a speaker: box, cone, waves (or a cross: muted) */
        static const short wave[5][2] = {{181, -181}, {236, -98}, {256, 0}, {236, 98}, {181, 181}};   /* (cos, sin) * 256 */
        int waves = level <= 0 ? 0 : level <= 50 ? 1 : 2;
        gfx_round_rect(cx - 10, cy - 4, 6, 8, 1, text_color());
        for (int i = 0; i < 7; i++) gfx_line((cx - 5 + i) * 256, (cy - 4 - i) * 256, (cx - 5 + i) * 256, (cy + 4 + i) * 256, 300, text_color());
        if (light_muted) {
            gfx_line((cx + 5) * 256, (cy - 4) * 256, (cx + 13) * 256, (cy + 4) * 256, 400, text_color());
            gfx_line((cx + 13) * 256, (cy - 4) * 256, (cx + 5) * 256, (cy + 4) * 256, 400, text_color());
        } else
            for (int r = 5; r <= 5 * waves; r += 5)
                for (int i = 0; i < 4; i++)
                    gfx_line((cx + 1) * 256 + wave[i][0] * r, cy * 256 + wave[i][1] * r, (cx + 1) * 256 + wave[i + 1][0] * r,
                             cy * 256 + wave[i + 1][1] * r, 400, text_color());
    } else {
        gfx_disc(cx * 256, cy * 256, 5 * 256, text_color());    /* a sun */
        for (int i = 0; i < 8; i++)
            gfx_line((cx * 256) + ray[i][0] * 256 * 8 / 10, (cy * 256) + ray[i][1] * 256 * 8 / 10,
                     (cx * 256) + ray[i][0] * 256 * 11 / 10, (cy * 256) + ray[i][1] * 256 * 11 / 10, 400, text_color());
    }
    gfx_round_rect(x + 54, cy - 3, w, 6, 3, cfg_dark ? RGBA(255, 255, 255, 60) : RGBA(0, 0, 0, 40));
    if (level > 0) gfx_round_rect(x + 54, cy - 3, w * level / 100 < 6 ? 6 : w * level / 100, 6, 3, text_color());
}



static void draw_notes(void) {
    int i;
    for (i = NOTE_MAX - 1; i >= 0; i--) {
        Note *n = &notes[i];
        int x, y, h, tx, cut, k;
        char line[256];
        Node *icon = 0;
        if (!n->used) continue;
        note_rect(i, &x, &y, &h);
        glass_panel(x, y, NOTE_W, h, 18, 1);
        if (cfg_glass) gfx_round_outline(x, y, NOTE_W, h, 18, edge_color());
        if (*n->app) {
            char p[96];
            format(p, sizeof(p), "%s/icon.rgba", n->app);
            icon = node_find(p);
            if (icon && icon->size != C_ICON_SIZE * C_ICON_SIZE * 4) icon = 0;
        }
        if (icon) gfx_icon(x + 14, y + (h - 40) / 2, 40, (u32 *)icon->data, C_ICON_SIZE);
        else {                                  /* Colibri itself: the hummingbird dot */
            draw_circle(x + 18, y + (h - 32) / 2, 32, RGB((cfg_accent >> 16) & 255, (cfg_accent >> 8) & 255, cfg_accent & 255));
            draw_circle(x + 28, y + (h - 32) / 2 + 10, 12, cfg_dark ? RGB(30, 32, 40) : RGB(250, 250, 252));
        }
        tx = x + 68;
        gfx_text(tx, y + 11, n->title, FONT_BOLD, text_color());
        for (k = 0, cut = 0; k < n->lines; k++) {            /* the whole message, line by line (note_wrap) */
            int len = n->cut[k] - cut;
            memcpy(line, n->text + cut, len);
            line[len] = 0;
            gfx_text(tx, y + 33 + k * 21, line, FONT_NORMAL, text_color());
            cut = n->cut[k];
            while (n->text[cut] == ' ') cut++;
        }
        if (i == note_hover) {                              /* the x: a click closes it */
            draw_circle(x - 7, y - 7, 22, cfg_dark ? RGB(70, 72, 82) : RGB(236, 237, 241));
            gfx_round_outline(x - 7, y - 7, 22, 22, 11, edge_color());
            gfx_text(x - 7 + (22 - text_width("\xC3\x97", FONT_BOLD)) / 2, y - 7 + (22 - font_height(FONT_BOLD)) / 2 - 1, "\xC3\x97", FONT_BOLD, text_color());
        }
    }
}

/* --- Game mode and the game menu (Win+G) ----------------------------------
   Win+G opens the game menu -- its own program, /system/core/playbird: game
   mode on/off, the PC's numbers, overlays. The kernel only keeps game mode
   itself (cores, glass, notifications) and counts the game's pictures. */
static int game_front;          /* the program in front when Win+G was pressed: the game */
static char playbird_path[128];

static void game_menu_toggle(void) {
    int id = topmost();
    CEvent c;
    if (id >= 0 && windows[id].pid != playbird_pid) game_front = windows[id].pid;
    if (playbird_pid > 0 && process_path_is(playbird_pid, playbird_path)) {   /* running: it shows or hides itself */
        memset(&c, 0, sizeof(c));
        c.type = EV_KEY;
        c.window = -1;
        c.key = K_GAME_MENU;
        process_post_event(playbird_pid, &c);
        return;
    }
    if (!app_program("/system/core/playbird", playbird_path, sizeof(playbird_path))) { toast(tr("The game menu does not open: a part of Colibri is missing. Hold F8 for 5 seconds to repair it.")); return; }
    playbird_pid = process_start(playbird_path);
}

/* Switch game mode on (for the program in front) or off */
static void game_set(int on, int pid) {
    char name[64], msg[128];
    if (on && !pid) { int id = topmost(); pid = id >= 0 ? windows[id].pid : 0; }
    if (on && game_pid == pid) return;
    if (game_pid) {                                     /* off (or over to another game) */
        int held = game_held;
        cores_game(0);
        game_pid = 0;
        cfg_glass = glass_now();
        klog("Game mode off");
        if (held) { format(msg, sizeof(msg), tr(held == 1 ? "%d notification came while you played" : "%d notifications came while you played"), held); notify("", "Game mode", msg); }
    }
    if (on) {
        int got = pid ? cores_game(pid) : -1;
        if (got < 0) { notify("", "Game mode", tr("Open your game first, then Win+G")); return; }
        game_pid = pid;
        game_cores = got;
        game_held = game_frames = game_fps = 0;
        game_second = time_ms();
        cfg_glass = glass_now();
        process_name(pid, name, sizeof(name));
        klog("Game mode on for %s: %d core(s) of its own", name, got);
    }
    broadcast_event(EV_REDRAW);
    mark_all_dirty();
}

/* Once a round: the game's pictures a second, and is it still there? */
static void game_check(void) {
    char name[64];
    u64 now = time_ms();
    if (!game_pid) return;
    if (process_name(game_pid, name, sizeof(name)) < 0) { game_set(0, 0); return; }   /* the game closed */
    if (now - game_second >= 1000) {
        game_fps = (int)((u64)game_frames * 1000 / (now - game_second));
        game_frames = 0;
        game_second = now;
    }
}

/* SYS_GAME_MODE (C_GAME_... in abi.h): on for me / for the game the menu was opened
   over, off (the game, the game menu or sudo), or ask: who, pictures a second, front */
int game_mode_syscall(int pid, int what, int sudo) {
    int menu = pid == playbird_pid && playbird_pid > 0;
    if (what == C_GAME_WHO) return game_pid;
    if (what == C_GAME_FPS) return game_pid ? game_fps : 0;
    if (what == C_GAME_FRONT_PID) return process_name(game_front, (char[8]){0}, 8) < 0 ? 0 : game_front;
    if (what == C_GAME_OFF) { if (game_pid && (pid == game_pid || menu || sudo)) game_set(0, 0); return 0; }
    if (what == C_GAME_FRONT) {
        if (!menu && !sudo) return -C_EPERM;
        pid = game_front;
    } else if (what != C_GAME_ME) return -C_EINVAL;
    game_set(1, pid);
    return game_pid == pid ? game_cores : -C_EPERM;
}

/* A USB keyboard or mouse plugged in while running: may it be used? */
#define TRUST_W 540
#define TRUST_H 210
static void draw_trust(void) {
    char what[64], code[8], line[120];
    int kind = usb_trust_pending(what, sizeof(what), code), x = (screen_w - TRUST_W) / 2, y = (screen_h - TRUST_H) / 2 - 40;
    if (!kind) return;
    gfx_drop_shadow(x, y, TRUST_W, TRUST_H, 20, 30, 120, 10);
    glass_panel(x, y, TRUST_W, TRUST_H, 20, 1);
    gfx_text(x + 28, y + 24, tr(kind == 2 ? "New keyboard plugged in" : "New mouse plugged in"), FONT_LARGE, text_color());
    format(line, sizeof(line), tr("%s -- it can only be used once you allow it."), what);
    gfx_text(x + 28, y + 64, line, FONT_NORMAL, text_color());
    if (kind == 2) {
        gfx_text(x + 28, y + 92, tr("Type this number on the NEW keyboard, then Enter:"), FONT_NORMAL, text_color());
        gfx_text(x + 28, y + 118, code, FONT_TITLE, RGB((cfg_accent >> 16) & 255, (cfg_accent >> 8) & 255, cfg_accent & 255));
        gfx_text(x + 28, y + TRUST_H - 34, tr("Esc on your old keyboard blocks it."), FONT_NORMAL, RGB(110, 112, 125));
    } else {
        gfx_text(x + 28, y + 96, tr("Allow it?  Enter = yes,  Esc = block"), FONT_BOLD, text_color());
        gfx_text(x + 28, y + TRUST_H - 34, tr("(Only you at the old keyboard can answer.)"), FONT_NORMAL, RGB(110, 112, 125));
    }
}

/* No keyboard works (e.g. our USB driver does not get along with this PC):
   show what USB found, so a photo of the screen tells what went wrong.
   Goes away with the first key press. */
#define HELP_W 1000
#define HELP_H 420
static int key_seen;
static int help_showing(void) { return !key_seen && time_ms() > 12000 && !usb_keyboards() && !usb_trust_pending((char[64]){0}, 64, (char[8]){0}); }
static void draw_no_keyboard(void) {
    static char log[16384], usb[1024];
    char *lines[64], *p;
    int n = 0, x = (screen_w - HELP_W) / 2, y = screen_h - HELP_H - 24, ly;
    if (!help_showing()) return;
    gfx_drop_shadow(x, y, HELP_W, HELP_H, 16, 24, 110, 8);
    gfx_round_rect(x, y, HELP_W, HELP_H, 16, RGB(250, 250, 252));
    gfx_text(x + 22, y + 16, tr("No keyboard found yet"), FONT_LARGE, RGB(200, 40, 40));
    gfx_text(x + 22, y + 48, tr("Keyboard works? Press any key. If not: take a photo of this box."), FONT_NORMAL, RGB(30, 30, 36));
    usb_list(usb, sizeof(usb));
    ly = y + 80;
    {
        int col = 0, top = ly;
        for (p = usb; *p && col < 2;) {                 /* the devices, in two columns */
            char *e = p;
            while (*e && *e != '\n') e++;
            if (*e) *e++ = 0;
            gfx_text(x + 22 + col * 480, ly, p, FONT_BOLD, RGB(30, 30, 36));
            ly += 20;
            if (ly > top + 100) { col++; if (col < 2) ly = top; }
            p = e;
        }
        if (col) ly = top + 120;
    }
    if (!usb[0]) { gfx_text(x + 22, ly, tr("(no USB devices found)"), FONT_BOLD, RGB(30, 30, 36)); ly += 20; }
    klog_read(log, sizeof(log));                        /* the USB lines of the log, newest last */
    for (p = log; *p;) {
        char *e = p;
        while (*e && *e != '\n') e++;
        if (*e) *e++ = 0;
        if ((strstr(p, "USB") || strstr(p, "Stick") || strstr(p, "Keyboard")) && n < 64) lines[n++] = p;
        p = e;
    }
    ly += 6;
    for (int i = n > 12 ? n - 12 : 0; i < n && ly < y + HELP_H - 20; i++) {
        const char *t = lines[i];
        if (t[0] == '[' && strstr(t, "] ")) t = strstr(t, "] ") + 2;   /* without the time */
        gfx_text(x + 22, ly, t, FONT_NORMAL, RGB(80, 82, 95));
        ly += 19;
    }
}

/* Grow a rectangle until every glass area it touches lies completely
   inside it (otherwise seams show in the blur) */
static int touches_dirty(int x, int y, int w, int h) { return x < dirty_x1 && x + w > dirty_x0 && y < dirty_y1 && y + h > dirty_y0; }
static void include_glass(int x, int y, int w, int h) {
    if (touches_dirty(x, y, w, h)) {
        int a = BLUR + BLUR / 2;
        if (x - a < dirty_x0) dirty_x0 = x - a;
        if (y - a < dirty_y0) dirty_y0 = y - a;
        if (x + w + a > dirty_x1) dirty_x1 = x + w + a;
        if (y + h + a > dirty_y1) dirty_y1 = y + h + a;
    }
}

static void include_window_glass(Window *w) {
    int X, Y, sc, a, W, H, gh, r;
    Color tint;
    anim_geometry(w, &X, &Y, &sc, &a);
    if (sc != 256 || w->anim || is_ghost(w)) return;   /* moving: frosted colour, no blur (window_glass) */
    if (w->fullscreen) return;                          /* full screen: no frame, no glass */
    W = w->w * sc / 256;
    H = window_outer_h(w) * sc / 256;
    if (is_frameless(w)) {
        int gt = w->glass_top * sc / 256;
        if (!(w->flags & WINDOW_TRANSPARENT) || is_veil(w) || w->glass_top >= w->h) return;
        Y += gt;
        H -= gt;
        gh = H; r = panel_radius(w) * sc / 256; tint = glass_tint(w->h > 200);
    } else {
        r = RADIUS * sc / 256;
        if (r < 4) r = 4;
        gh = (w->flags & WINDOW_TRANSPARENT) ? H : (TITLE_H + RADIUS) * sc / 256;
        tint = glass_tint(!is_ghost(w) && w == &windows[topmost()]);
    }
    /* remembered glass that still fits: nothing beneath needs drawing again */
    if (sc == 256 && !w->anim && !is_ghost(w) && gfx_glass_cache_ok(&w->gc, X, Y, W, gh, r, tint, BLUR)) return;
    w->gc.valid = 0;
    include_glass(X, Y, W, gh);
}

/* where a window is in the drawing order (higher = drawn later = on top) */
static int draw_rank(Window *w) {
    for (int i = 0; i < order_n; i++) if (&windows[order[i]] == w) return layer(w) * 64 + i;
    return -1;
}
/* An area changed: the glass of every window above it (with the blur's
   reach) must be blurred again. below = the window whose content changed
   (its own glass and the glass of windows under it stay), 0 = all. */
static void glass_forget(int x, int y, int w, int h, Window *below) {
    int a = BLUR + BLUR / 2, rank = below ? draw_rank(below) : -1;
    x -= a; y -= a; w += 2 * a; h += 2 * a;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        Window *v = &windows[i];
        if (!v->used || !v->gc.valid) continue;
        if (v->x >= x + w || v->x + v->w <= x || v->y >= y + h || v->y + window_outer_h(v) <= y) continue;
        if (below && draw_rank(v) <= rank) continue;
        v->gc.valid = 0;
    }
}

/* unlocking: the lock screen (as a picture) slides up and away, the desktop shows underneath */
static u32 *unlock_snap;
static u64 unlock_start;
#define UNLOCK_MS 450
/* locking: the reverse -- the lock screen comes down over the desktop (a picture of it in lock_desk) */
static u32 *lock_desk, *lock_pic;
static u64 lock_start;
#define LOCK_MS 380

/* advance animations: redraw their area, end finished ones */
#define LOCK_ANIM_MS 200
static u64 lock_menu_since, lock_sel_since;     /* the lock screen: when its menu opened/closed, when someone else was picked */
static int lock_menu_open, lock_prev_sel = -1;
static void lock_power_dirty(void);
static int lock_avatar_y(void);
/* 0..256 of an animation that started then: fast at first, gentle at the end */
static int ease_since(u64 since, int ms) {
    u64 t = since ? time_ms() - since : (u64)ms;
    int p = t >= (u64)ms ? 256 : (int)(t * 256 / ms);
    return 256 - (256 - p) * (256 - p) / 256;
}
static void anim_step(void) {
    int i, any = 0;
    if (!anim_running) return;
    quiet_dirty = 1;            /* the loop runs again after its short sleep anyway */
    for (i = 0; i < MAX_WINDOWS; i++) {
        Window *w = &windows[i];
        if (!w->used || !w->anim) continue;
        window_mark_dirty(w);
        if (anim_progress(w) >= 256) w->anim = ANIM_NONE;
        else any = 1;
    }
    for (i = 0; i < MAX_WINDOWS; i++) {           /* title bars gliding to a new colour */
        Window *w = &windows[i];
        if (!w->used || !w->top_since) continue;
        mark_from(w, w->x, w->y, w->w, TITLE_H);
        if (top_gliding(w)) any = 1;
        else w->top_since = 0;
    }
    for (i = 0; i < MAX_GHOSTS; i++) {
        Window *g = &ghosts[i];
        if (!g->used) continue;
        window_mark_dirty(g);
        if (anim_progress(g) >= 256) { pages_free((u64)g->buffer, g->pages); g->used = 0; }
        else any = 1;
    }
    if (lock_menu_since) {                        /* the lock screen's menu fading in or out */
        lock_power_dirty();
        if (time_ms() - lock_menu_since >= LOCK_ANIM_MS) lock_menu_since = 0; else any = 1;
    }
    if (lock_sel_since) {                         /* someone else picked: the circles grow and shrink */
        mark_dirty(0, lock_avatar_y() - 10, screen_w, 130);
        if (time_ms() - lock_sel_since >= LOCK_ANIM_MS + 60) lock_sel_since = 0; else any = 1;
    }
    if (lock_start) {                             /* the lock screen coming down */
        mark_dirty(0, 0, screen_w, screen_h);
        if (time_ms() - lock_start >= LOCK_MS) lock_start = 0;
        else any = 1;
    }
    if (unlock_start) {                           /* the lock screen sliding away */
        mark_dirty(0, 0, screen_w, screen_h);
        if (time_ms() - unlock_start >= UNLOCK_MS) unlock_start = 0;
        else any = 1;
    }
    anim_running = any;
    quiet_dirty = 0;
}

/* --- Lock screen -------------------------------------------------------------
   The wallpaper, the time, your name and a password field. Lives in the kernel:
   no program can draw over it or read the keys typed into it. */
static u32 *lock_bg;
static char lock_pw[64];
static int lock_len;
static const char *lock_msg;
static u64 lock_msg_until;

static int lock_avatar_y(void) { return screen_h * 56 / 100; }

static void build_lock_bg(void) {               /* wallpaper.raw filling the screen, a bit darker */
    int pw = screen_w * gfx_scale, ph = screen_h * gfx_scale;
    if (!lock_bg) lock_bg = kmalloc((u64)pw * ph * 4);
    if (!lock_bg) return;
    if (!wallpaper_cover(lock_bg, 190)) memcpy(lock_bg, wallpaper, (u64)pw * ph * 4);
}

/* Who signs in: with several users, all who may sign in stand in a row;
   a click or the arrow keys pick one. lock_sel = the picked one (users.c index). */
static int lock_sel = -1;
static int lock_people[8], lock_people_n;
static void lock_people_find(void) {
    lock_people_n = 0;
    for (int i = 0; i < users_count() && lock_people_n < 8; i++)
        if (users_rights(i) & C_RIGHT_LOGIN) lock_people[lock_people_n++] = i;
    if (lock_sel < 0 || lock_sel >= users_count() || !(users_rights(lock_sel) & C_RIGHT_LOGIN)) lock_sel = users_current();
}
/* the screen can lock: someone has a password, or there are several to choose from */
static int lock_possible(void) {
    int n = 0;
    for (int i = 0; i < users_count(); i++) if (users_rights(i) & C_RIGHT_LOGIN) n++;
    return n > 1 || users_has_pw(users_current());
}
static void lock_name(char *out, int max) {
    int type;
    if (users_count()) { format(out, max, "%s", users_name(lock_sel)); return; }
    if (prefs_get("system.user_name", &type, out, max) < 0 || type != C_PREF_TEXT || !out[0]) format(out, max, "Colibri");
}
#define LOCK_STEP 132                   /* from one person to the next in the row */
static int lock_person_x(int k) { return screen_w / 2 + (k * 2 - (lock_people_n - 1)) * LOCK_STEP / 2; }
static void draw_person(int k, int ay, Color accent) {
    char init[2];
    const char *name = users_name(lock_people[k]);
    int picked = lock_people[k] == lock_sel, x = lock_person_x(k), w;
    int e = ease_since(lock_sel_since, LOCK_ANIM_MS + 60), was = lock_people[k] == lock_prev_sel;
    int grow = picked ? (was ? 256 : e) : (was ? 256 - e : 0);       /* 0 = small, 256 = big (picked) */
    int size = 56 + 20 * grow / 256, y = ay + 10 - 10 * grow / 256;
    Color white = RGB(255, 255, 255);
    draw_circle(x - size / 2, y, size, grow > 128 ? accent : RGBA(255, 255, 255, 60));
    init[0] = name[0] >= 'a' && name[0] <= 'z' ? name[0] - 32 : name[0];
    init[1] = 0;
    w = text_width(init, picked ? FONT_TITLE : FONT_LARGE);
    gfx_text(x - w / 2, y + (size - font_height(picked ? FONT_TITLE : FONT_LARGE)) / 2, init, picked ? FONT_TITLE : FONT_LARGE, white);
    w = text_width(name, picked ? FONT_LARGE : FONT_NORMAL);
    gfx_text(x - w / 2, ay + 88, name, picked ? FONT_LARGE : FONT_NORMAL, picked ? white : RGBA(255, 255, 255, 170));
}

/* the power button at the bottom right of the lock screen: a click opens a
   small menu (Shut Down / Restart) right above it */
static i64 lock_wait_shown;
#define LOCK_BTN 44
static void lock_power_rect(int *x, int *y) { *x = screen_w - 28 - LOCK_BTN; *y = screen_h - 28 - LOCK_BTN; }
static void draw_power_symbol(int cx, int cy, int r, Color c) {
    static const short pt[15][2] = {{643, 766}, {866, 500}, {985, 174}, {985, -174}, {866, -500}, {643, -766}, {342, -940}, {0, -1000},
                                    {-342, -940}, {-643, -766}, {-866, -500}, {-985, -174}, {-985, 174}, {-866, 500}, {-643, 766}};
    int X = cx * 256, Y = cy * 256, R = r * 256;   /* gfx_line works in 1/256 points */
    for (int i = 0; i + 1 < 15; i++)            /* the ring, open at the top */
        gfx_line(X + R * pt[i][0] / 1000, Y - R * pt[i][1] / 1000, X + R * pt[i + 1][0] / 1000, Y - R * pt[i + 1][1] / 1000, 470, c);
    gfx_line(X, Y - R - 400, X, Y - 200, 470, c);  /* the line in it */
}
static void lock_power_draw(void) {
    int x, y;
    lock_power_rect(&x, &y);
    int e = ease_since(lock_menu_since, LOCK_ANIM_MS), vis = lock_menu_open ? e : 256 - e;    /* 0..256: how much of the menu shows */
    gfx_round_rect(x, y, LOCK_BTN, LOCK_BTN, LOCK_BTN / 2, RGBA(255, 255, 255, 45 + 45 * vis / 256));
    draw_power_symbol(x + LOCK_BTN / 2, y + LOCK_BTN / 2 + 1, 9, RGB(255, 255, 255));
    if (vis > 0) {                                  /* it fades in and rises a little, like the bar's menus */
        int mw = 170, mh = 2 * 36 + 12, mx0 = x + LOCK_BTN - mw, my0 = y - 10 - mh + 8 * (256 - vis) / 256;
        int hover = mx >= mx0 && mx < mx0 + mw && my >= my0 + 6 && my < my0 + 6 + 72 && lock_menu_open ? 1 + (my >= my0 + 6 + 36) : 0;
        gfx_drop_shadow(mx0, my0, mw, mh, 12, 16, 60 * vis / 256, 6);
        gfx_round_rect(mx0, my0, mw, mh, 12, RGBA(30, 32, 40, 220 * vis / 256));
        if (hover) gfx_round_rect(mx0 + 6, my0 + 6 + (hover - 1) * 36, mw - 12, 36, 8, RGBA(255, 255, 255, 34 * vis / 256));
        gfx_text(mx0 + 18, my0 + 6 + (36 - font_height(FONT_NORMAL)) / 2, tr("Shut Down"), FONT_NORMAL, RGBA(255, 255, 255, 255 * vis / 256));
        gfx_fill(mx0 + 12, my0 + 6 + 36, mw - 24, 1, RGBA(255, 255, 255, 40 * vis / 256));
        gfx_text(mx0 + 18, my0 + 6 + 36 + (36 - font_height(FONT_NORMAL)) / 2, tr("Restart"), FONT_NORMAL, RGBA(255, 255, 255, 255 * vis / 256));
    }
}
static void lock_power_dirty(void) {
    int x, y;
    lock_power_rect(&x, &y);
    mark_over(x + LOCK_BTN - 180, y - 120, 190, 120 + LOCK_BTN + 4);
}
/* Someone else picked (a click or the arrow keys): the circles grow and shrink, the password starts empty */
static void lock_pick(int person) {
    lock_prev_sel = lock_sel;
    lock_sel = person;
    lock_sel_since = time_ms() ? time_ms() : 1;
    anim_running = 1;
    memset(lock_pw, 0, sizeof(lock_pw));
    lock_len = 0;
    lock_msg_until = 0;
    mark_dirty(0, 0, screen_w, screen_h);
}
static void lock_menu_toggle(void) {
    lock_menu_open = !lock_menu_open;
    lock_menu_since = time_ms() ? time_ms() : 1;
    anim_running = 1;
    lock_power_dirty();
}
static void lock_click(void) {
    int x, y;
    lock_power_rect(&x, &y);
    if (mx >= x && mx < x + LOCK_BTN && my >= y && my < y + LOCK_BTN) { lock_menu_toggle(); return; }
    if (lock_people_n > 1 && !lock_menu_open) {                  /* a click on a person picks them */
        int ay = lock_avatar_y();
        for (int k = 0; k < lock_people_n; k++)
            if (mx >= lock_person_x(k) - 50 && mx < lock_person_x(k) + 50 && my >= ay - 4 && my < ay + 112 && lock_people[k] != lock_sel) {
                lock_pick(lock_people[k]);
                return;
            }
    }
    if (lock_menu_open) {
        int mw = 170, mh = 2 * 36 + 12, mx0 = x + LOCK_BTN - mw, my0 = y - 10 - mh;
        lock_menu_toggle();
        if (mx >= mx0 && mx < mx0 + mw && my >= my0 + 6 && my < my0 + 6 + 72) {
            int restart = my >= my0 + 6 + 36;
            klog(restart ? "Lock screen: restart" : "Lock screen: shut down");
            power_down(restart);
        }
    }
}

/* the blinking text cursor in the password field: on for 530 ms, off for 530 ms; on right after a key */
static u64 lock_typed_at;
static int lock_caret_on(void) { return ((time_ms() - lock_typed_at) / 530) % 2 == 0; }

static void draw_lock(void) {
    static const char *days[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char *months[] = {"January", "February", "March", "April", "May", "June", "July",
                                   "August", "September", "October", "November", "December"};
    char t[64], init[2];
    Time tm;
    int w, cx = screen_w / 2, ay = lock_avatar_y(), big = gfx_scale == 1 ? FONT_TITLE_2X : FONT_TITLE, fy = ay + 130, i, n = 0;
    Color white = RGB(255, 255, 255), accent = RGB((cfg_accent >> 16) & 255, (cfg_accent >> 8) & 255, cfg_accent & 255);
    if (lock_bg) gfx_blit(0, 0, screen_w, screen_h, lock_bg, screen_w * gfx_scale, 0, 0);
    else gfx_blit(0, 0, screen_w, screen_h, wallpaper, screen_w * gfx_scale, 0, 0);
    clock_read(&tm);
    clock_last_minute = tm.minute;
    format(t, sizeof(t), tr("%s, %d %s"), tr(days[weekday(&tm)]), tm.day, tr(months[(tm.month + 11) % 12]));
    w = text_width(t, FONT_LARGE);
    gfx_text(cx - w / 2, screen_h * 11 / 100, t, FONT_LARGE, RGBA(255, 255, 255, 225));
    format(t, sizeof(t), "%d:%02d", tm.hour, tm.minute);
    w = text_width(t, big);
    gfx_text(cx - w / 2, screen_h * 11 / 100 + 40, t, big, white);
    /* who: a circle with the first letter, the name -- several users: all in a row */
    lock_people_find();
    if (lock_people_n > 1) {
        for (i = 0; i < lock_people_n; i++) draw_person(i, ay, accent);
    } else {
        lock_name(t, sizeof(t));
        draw_circle(cx - 38, ay, 76, accent);
        init[0] = t[0] >= 'a' && t[0] <= 'z' ? t[0] - 32 : t[0];
        init[1] = 0;
        w = text_width(init, FONT_TITLE);
        gfx_text(cx - w / 2, ay + (76 - font_height(FONT_TITLE)) / 2, init, FONT_TITLE, white);
        w = text_width(t, FONT_LARGE);
        gfx_text(cx - w / 2, ay + 88, t, FONT_LARGE, white);
    }
    lock_power_draw();
    if (sudo_locked_out()) {                    /* 10 wrong passwords: only the emergency console still takes it */
        const char *a = tr("Locked after 10 wrong passwords"), *b = tr("Hold F8 for 5 seconds to open the emergency console");
        w = text_width(a, FONT_BOLD);
        gfx_text(cx - w / 2, fy + 8, a, FONT_BOLD, RGB(255, 190, 190));
        w = text_width(b, FONT_NORMAL);
        gfx_text(cx - w / 2, fy + 40, b, FONT_NORMAL, RGBA(255, 255, 255, 170));
        return;
    }
    if ((lock_wait_shown = sudo_wait_seconds()) > 0) {   /* too many wrong ones: a countdown */
        i64 sec = lock_wait_shown;
        if (sec >= 3600) format(t, sizeof(t), tr("Try again in %ld:%02ld:%02ld"), sec / 3600, sec / 60 % 60, sec % 60);
        else format(t, sizeof(t), tr("Try again in %ld:%02ld"), sec / 60, sec % 60);
        gfx_round_rect(cx - 130, fy, 260, 38, 19, RGBA(255, 255, 255, 30));
        w = text_width(t, FONT_BOLD);
        gfx_text(cx - w / 2, fy + (38 - font_height(FONT_BOLD)) / 2, t, FONT_BOLD, RGBA(255, 255, 255, 200));
        format(t, sizeof(t), tr("%d wrong passwords -- after 10 the PC locks"), sudo_fails());
        w = text_width(t, FONT_NORMAL);
        gfx_text(cx - w / 2, fy + 52, t, FONT_NORMAL, RGB(255, 190, 190));
        return;
    }
    /* the password field */
    gfx_round_rect(cx - 130, fy, 260, 38, 19, RGBA(255, 255, 255, 52));
    gfx_round_outline(cx - 130, fy, 260, 38, 19, RGBA(255, 255, 255, 70));
    for (i = 0; i < lock_len; i++) if ((lock_pw[i] & 0xC0) != 0x80) n++;
    if (users_count() && !users_has_pw(lock_sel)) {               /* an account without a password */
        const char *a = tr("No password -- press Enter");
        w = text_width(a, FONT_NORMAL);
        gfx_text(cx - w / 2, fy + (38 - font_height(FONT_NORMAL)) / 2, a, FONT_NORMAL, RGBA(255, 255, 255, 200));
    } else if (!n) {
        w = text_width(tr("Enter Password"), FONT_NORMAL);
        gfx_text(cx - w / 2, fy + (38 - font_height(FONT_NORMAL)) / 2, tr("Enter Password"), FONT_NORMAL, RGBA(255, 255, 255, 160));
        if (lock_caret_on()) gfx_round_rect(cx - w / 2 - 6, fy + 9, 2, 20, 1, white);     /* where typing begins */
    } else {
        int shown = n > 16 ? 16 : n, x0 = cx - (shown * 14 - 6) / 2;
        for (i = 0; i < shown; i++) draw_circle(x0 + i * 14, fy + 15, 8, white);
        if (lock_caret_on()) gfx_round_rect(x0 + shown * 14 - 2, fy + 9, 2, 20, 1, white);
    }
    if (lock_msg && ticks < lock_msg_until) {
        w = text_width(tr(lock_msg), FONT_BOLD);
        gfx_text(cx - w / 2, fy + 52, tr(lock_msg), FONT_BOLD, RGB(255, 190, 190));
    } else {
        const char *hint = tr(lock_people_n > 1 ? "Pick who you are (click or arrow keys), type the password, then Enter"
                                                : "Type your password, then Enter");
        w = text_width(hint, FONT_NORMAL);
        gfx_text(cx - w / 2, fy + 52, hint, FONT_NORMAL, RGBA(255, 255, 255, 140));
    }
}

static void lock_dirty(void) { mark_over(screen_w / 2 - 260, lock_avatar_y() + 120, 520, 100); }

int compositor_lock(void) {
    if (!users_count() || !prefs_get_int("system.setup_done", 0)) return -C_EPERM;   /* (lock_possible: only at switch-on --
                                                                   asked for, the screen always locks: without a password Enter opens it) */
    if (locked) return 0;
    lock_sel = users_current();
    build_lock_bg();
    {   /* the desktop as it is now: the lock screen comes down over it */
        u64 px = (u64)screen_w * gfx_scale * screen_h * gfx_scale * 4;
        if (!lock_desk) lock_desk = kmalloc(px);
        if (!lock_pic) lock_pic = kmalloc(px);
        if (lock_desk && lock_pic) {
            gfx_save_region(0, 0, screen_w, screen_h, lock_desk);
            lock_start = time_ms();
            anim_running = 1;
        }
    }
    locked = 1;
    lock_len = 0;
    memset(lock_pw, 0, sizeof(lock_pw));
    lock_msg_until = 0;
    dnd_cancel();
    drag_win = resize_win = press_win = -1;
    mark_dirty(0, 0, screen_w, screen_h);
    klog("Screen locked");
    return 0;
}

static void lock_key(InputEvent *e) {
    int k = e->key;
    if (lock_menu_open && k == K_ESC) { lock_menu_toggle(); return; }
    if (sudo_locked_out() || sudo_wait_seconds() > 0) { memset(lock_pw, 0, sizeof(lock_pw)); lock_len = 0; return; }   /* no typing now */
    if ((k == K_LEFT || k == K_RIGHT) && lock_people_n > 1) {          /* the next / the one before in the row */
        int at = 0;
        for (int j = 0; j < lock_people_n; j++) if (lock_people[j] == lock_sel) at = j;
        at = (at + (k == K_RIGHT ? 1 : lock_people_n - 1)) % lock_people_n;
        lock_pick(lock_people[at]);
        return;
    }
    if (k == K_ENTER) {
        int r;
        if (!lock_len && (!users_count() || users_has_pw(lock_sel))) return;
        r = users_count() ? sudo_check_user(lock_sel, lock_pw) : sudo_check(lock_pw);
        if (r > 0) {
            if (users_count() && lock_sel != users_current()) users_switch(lock_sel);   /* someone else: their desktop */
            int pw = screen_w * gfx_scale, ph = screen_h * gfx_scale;
            if (!unlock_snap) unlock_snap = kmalloc((u64)pw * ph * 4);
            if (unlock_snap) {                          /* the lock screen as it is now: it slides away */
                memset(lock_pw, 0, sizeof(lock_pw));
                lock_len = 0;
                draw_lock();
                gfx_save_region(0, 0, screen_w, screen_h, unlock_snap);
                unlock_start = time_ms();
                anim_running = 1;
            }
            locked = 0;
            lock_start = 0;
            memset(lock_pw, 0, sizeof(lock_pw));
            lock_len = 0;
            windows_changed = 1;
            mark_dirty(0, 0, screen_w, screen_h);
            klog("Screen unlocked");
            capture_unlocked();
            return;
        }
        lock_msg = r == -2 ? "Locked after 10 wrong passwords" : r < 0 ? "Wait a moment, then try again"
                 : sudo_fails() >= 7 ? "Wrong password -- a few more and the PC locks" : "Wrong password";
        lock_msg_until = ticks + 2500;
        if (r == 0) { memset(lock_pw, 0, sizeof(lock_pw)); lock_len = 0; }
    } else if (k == K_BACKSPACE) {
        while (lock_len > 0 && (lock_pw[lock_len - 1] & 0xC0) == 0x80) lock_len--;
        if (lock_len > 0) lock_len--;
        lock_pw[lock_len] = 0;
    } else if (k == K_ESC) {
        memset(lock_pw, 0, sizeof(lock_pw));
        lock_len = 0;
    } else if (k >= 32 && k != 127 && (k < 0x100 || k >= 0x1000) && lock_len < (int)sizeof(lock_pw) - 5) {
        if (k < 0x80) lock_pw[lock_len++] = (char)k;               /* as UTF-8 */
        else if (k < 0x800) { lock_pw[lock_len++] = (char)(0xC0 | (k >> 6)); lock_pw[lock_len++] = (char)(0x80 | (k & 63)); }
        else { lock_pw[lock_len++] = (char)(0xE0 | (k >> 12)); lock_pw[lock_len++] = (char)(0x80 | ((k >> 6) & 63)); lock_pw[lock_len++] = (char)(0x80 | (k & 63)); }
        lock_pw[lock_len] = 0;
    } else return;
    lock_typed_at = time_ms();
    lock_dirty();
}

/* The kernel draws the screen itself for a while (the "Reset This PC" bar):
   the windows stay out of the way until the restart */
static int screen_held;
static int work_shown;                 /* work_screen: how far the bar is already */
void compositor_hold(int on) {
    screen_held = on;
    work_shown = -1;
    if (!on) compositor_redraw_all();
}

/* The kernel alone has the screen (reset.c, update.c): black, a line of text, a bar that
   shows how far it is (0 .. 1000, never back) and a small line below */
void work_screen(int permille, const char *text, const char *note) {
    static u64 last;
    int bw = 320, bh = 6, x = (screen_w - bw) / 2, y = screen_h / 2 + 10, p;
    if (permille > 1000) permille = 1000;
    if (permille <= work_shown || (permille < 1000 && permille - work_shown < 10 && time_ms() - last < 60)) return;
    guard_pet();                                        /* (the bar moved: long work, not a hang) */
    work_shown = permille;
    last = time_ms();
    gfx_clip(0, 0, 0, 0);
    gfx_fill(0, 0, screen_w, screen_h, RGB(0, 0, 0));
    gfx_text((screen_w - text_width(text, FONT_LARGE)) / 2, y - 52, text, FONT_LARGE, RGB(255, 255, 255));
    gfx_text((screen_w - text_width(note, FONT_NORMAL)) / 2, y + 26, note, FONT_NORMAL, RGB(120, 120, 126));
    gfx_round_rect(x, y, bw, bh, bh / 2, RGB(52, 52, 58));
    p = bw * permille / 1000;
    if (p > 0) gfx_round_rect(x, y, p < bh ? bh : p, bh, bh / 2, RGB(255, 255, 255));
    cursor_set(-100, -100);
    gfx_present();
}

/* --- Drag and drop between programs ------------------------------------------
   A program starts it while the left button is down in its window
   (c_drag_start: what is carried, as text -- paths, one per line -- and a
   small picture, which is drawn here under the mouse above everything).
   From then on the window under the mouse hears EV_DRAG_OVER (x, y; x =
   C_MOUSE_GONE: it left) and, when the button comes up, EV_DROP. That program reads
   what it got with c_drag_get and answers with c_drag_accept; the program it
   came from hears the answer as EV_DRAG_END (x = 1 taken, 0 not). The one
   that takes it does the work itself (moves the file, keeps the app in the
   dock ...): the kernel only carries the words. Esc or the lock screen end
   it with "not taken"; no answer within 3 seconds counts as "no". */
static struct {
    int state;                      /* 0 none, 1 carried, 2 dropped: waiting for the answer */
    int src, src_pid;               /* the window and program it came from */
    int over, over_pid;             /* the window under it / the one it was dropped on */
    int kind, len;
    char text[C_DRAG_TEXT];
    int img;                        /* picture size in points, 0 = none */
    u64 until;                      /* (dropped) no answer by then: "no" */
} dnd = {0, -1, -1, -1, -1, 0, 0, "", 0, 0};
static u32 dnd_pixels[C_DRAG_PICTURE * 2 * C_DRAG_PICTURE * 2];

static int window_at(int x, int y);
static void send_to_window(int id, int type, int x, int y);

static void dnd_mark_at(int x, int y) {        /* where the picture is (to draw that part again) */
    if (dnd.state == 1 && dnd.img) mark_over(x - dnd.img / 2, y - dnd.img / 2, dnd.img, dnd.img);
}

static void draw_dnd(void) {
    if (dnd.state == 1 && dnd.img)
        gfx_blit(mx - dnd.img / 2, my - dnd.img / 2, dnd.img, dnd.img, dnd_pixels, dnd.img * gfx_scale, 0, 1);
}

static int dnd_alive(int id, int pid) { return id >= 0 && windows[id].used && windows[id].pid == pid; }

static void dnd_over(int id) {                 /* the window under the mouse now (-1: none) */
    if (id != dnd.over && dnd_alive(dnd.over, dnd.over_pid)) send_to_window(dnd.over, EV_DRAG_OVER, C_MOUSE_GONE, C_MOUSE_GONE);
    dnd.over = id;
    dnd.over_pid = id >= 0 ? windows[id].pid : -1;
    if (id >= 0) {
        Window *w = &windows[id];
        send_to_window(id, EV_DRAG_OVER, mx - w->x, my - w->y - top_h(w));
    }
}

static void dnd_finish(int taken) {
    dnd_mark_at(mx, my);
    if (dnd_alive(dnd.src, dnd.src_pid)) send_to_window(dnd.src, EV_DRAG_END, taken, 0);
    dnd.state = 0;
    dnd.over = dnd.src = -1;
}

static void dnd_cancel(void) {                 /* Esc, the lock screen */
    if (!dnd.state) return;
    if (dnd.state == 1 && dnd_alive(dnd.over, dnd.over_pid)) send_to_window(dnd.over, EV_DRAG_OVER, C_MOUSE_GONE, C_MOUSE_GONE);
    dnd_finish(0);
}

static void dnd_drop(void) {                   /* the button came up */
    int id = window_at(mx, my);
    dnd_mark_at(mx, my);
    if (id != dnd.over && dnd_alive(dnd.over, dnd.over_pid)) send_to_window(dnd.over, EV_DRAG_OVER, C_MOUSE_GONE, C_MOUSE_GONE);
    if (id < 0) { dnd_finish(0); return; }
    dnd.state = 2;
    dnd.over = id;
    dnd.over_pid = windows[id].pid;
    dnd.until = time_ms() + 3000;
    send_to_window(id, EV_DROP, mx - windows[id].x, my - windows[id].y - top_h(&windows[id]));
}

static void dnd_window_gone(int id) {
    if (dnd.state == 2 && id == dnd.over) dnd_finish(0);
    else if (id == dnd.over) dnd.over = -1;
}

/* SYS_DRAG_START: (pointers already checked; text and picture are copied now) */
int dnd_start(int pid, int kind, const char *text, int len, const u32 *pixels, int size) {
    int n;
    if (locked || dnd.state || !(mouse_buttons & 1) || press_win < 0 || windows[press_win].pid != pid) return -C_EPERM;
    if (kind < 1 || kind > 2 || len < 0 || len >= C_DRAG_TEXT || size < 0 || size > C_DRAG_PICTURE || gfx_scale > 2) return -C_EINVAL;
    memcpy(dnd.text, text, len);
    dnd.text[len] = 0;
    dnd.len = len;
    dnd.kind = kind;
    dnd.img = pixels ? size : 0;
    n = dnd.img * gfx_scale;
    if (dnd.img) memcpy(dnd_pixels, pixels, (u64)n * n * 4);
    dnd.src = press_win;
    dnd.src_pid = pid;
    dnd.over = -1;
    dnd.state = 1;
    press_win = -1;                             /* the mouse is the drag's now, not the window's */
    dnd_over(window_at(mx, my));
    dnd_mark_at(mx, my);
    return 0;
}
int dnd_image_bytes(int size) { return size * gfx_scale * size * gfx_scale * 4; }

/* SYS_DRAG_GET: only the window it is over (or was dropped on) may read it */
int dnd_get(int pid, int *kind, char *out, int max) {
    int n;
    if (!dnd.state || dnd.over < 0 || dnd.over_pid != pid || max <= 0) return -C_EPERM;
    n = dnd.len < max - 1 ? dnd.len : max - 1;
    memcpy(out, dnd.text, n);
    out[n] = 0;
    if (kind) *kind = dnd.kind;
    return dnd.len;
}

/* SYS_DRAG_ACCEPT: the answer to EV_DROP */
int dnd_accept(int pid, int yes) {
    if (dnd.state != 2 || dnd.over_pid != pid) return -C_EPERM;
    dnd_finish(yes != 0);
    return 0;
}

static void compose(void) {
    int i, j, k;
    if (screen_held || dirty_x1 <= dirty_x0) return;
    if (cfg_glass) {
        for (j = 0; j < 2; j++) {
            {
                int n, x, y, h;
                for (n = 0; n < NOTE_MAX; n++) if (notes[n].used) { note_rect(n, &x, &y, &h); include_glass(x, y, NOTE_W, h); }
            }
            {
                char w_[64], c_[8];
                if (usb_trust_pending(w_, sizeof(w_), c_)) include_glass((screen_w - TRUST_W) / 2, (screen_h - TRUST_H) / 2 - 40, TRUST_W, TRUST_H);
                force_quit_glass();
            }
            for (i = 0; i < order_n; i++) {
                Window *w = &windows[order[i]];
                if ((!w->hidden || w->anim == ANIM_MINIMIZE) && !w->waiting) include_window_glass(w);
            }
            for (i = 0; i < MAX_GHOSTS; i++) if (ghosts[i].used) include_window_glass(&ghosts[i]);
            if (fs_top && fs_window() >= 0) include_glass(0, fs_title_y(), screen_w, TITLE_H);
        }
    }
    if (dirty_x0 < 0) dirty_x0 = 0;
    if (dirty_y0 < 0) dirty_y0 = 0;
    if (dirty_x1 > screen_w) dirty_x1 = screen_w;
    if (dirty_y1 > screen_h) dirty_y1 = screen_h;
    gfx_clip(dirty_x0, dirty_y0, dirty_x1 - dirty_x0, dirty_y1 - dirty_y0);
    if (locked) {                                               /* nothing of the apps shows */
        draw_lock();
        if (lock_start && lock_desk && lock_pic) {              /* coming down over the desktop, slower at the end */
            u64 t = (time_ms() - lock_start) * 256 / LOCK_MS;
            int dy, S = gfx_scale;
            if (t > 256) t = 256;
            dy = (int)((u64)screen_h * (256 * 256 - (256 - t) * (256 - t)) / (256 * 256));
            gfx_clip(0, 0, 0, 0);
            gfx_save_region(0, 0, screen_w, screen_h, lock_pic);
            gfx_blit(0, 0, screen_w, screen_h, lock_desk, screen_w * S, 0, 0);
            if (dy > 0) gfx_blit(0, 0, screen_w, dy, lock_pic + (u64)(screen_h - dy) * S * screen_w * S, screen_w * S, 0, 0);
        }
        draw_light();
        draw_trust();
        draw_no_keyboard();
        gfx_clip(0, 0, 0, 0);
        dirty_x0 = dirty_x1 = 0;
        gfx_present();
        return;
    }
    if (!has_background()) gfx_blit(0, 0, screen_w, screen_h, wallpaper, screen_w * gfx_scale, 0, 0);   /* emergency wallpaper */
    for (k = 0; k < 4; k++) {                                   /* desktop, apps, taskbar, overlays */
        if (k == 2) draw_fs_title();                            /* full screen: the title bar slid in */
        if (k == 2) draw_notes();                               /* notifications: over the apps, under the bar's menus */
        for (i = 0; i < order_n; i++) {
            Window *w = &windows[order[i]];
            if ((!w->hidden || w->anim == ANIM_MINIMIZE) && !w->waiting && layer(w) == k) draw_window(order[i]);
        }
        for (i = 0; i < MAX_GHOSTS; i++)                        /* closed windows fading out */
            if (ghosts[i].used && layer(&ghosts[i]) == k) draw_animated(&ghosts[i], ghosts[i].was_active);
    }
    draw_dnd();                                                 /* something carried from one program to another */
    draw_force_quit();
    draw_light();
    draw_trust();
    draw_no_keyboard();
    if (unlock_start && unlock_snap) {                          /* the lock screen slides up, faster and faster */
        u64 t = (time_ms() - unlock_start) * 256 / UNLOCK_MS;
        int dy;
        if (t > 256) t = 256;
        dy = (int)((u64)screen_h * (t * t) / (256 * 256));
        if (dy < screen_h)
            gfx_blit(0, 0, screen_w, screen_h - dy, unlock_snap + (u64)dy * gfx_scale * screen_w * gfx_scale, screen_w * gfx_scale, 0, 0);
    }
    gfx_clip(0, 0, 0, 0);
    dirty_x0 = dirty_x1 = 0;
    gfx_present();
}

/* --- Dispatching mouse and keyboard ---------------------------------------- */
#define EDGE_OUT 8                                   /* grab a window edge this far outside ... */
#define EDGE_IN 3                                    /* ... and this far inside */
#define CORNER 22

/* Is (x, y) on the edge of a resizable window? Returns the window and the edges. */
static int window_edge_at(int x, int y, int *edges) {
    int i, k;
    for (k = 2; k >= 0; k--)
        for (i = order_n - 1; i >= 0; i--) {
            Window *w = &windows[order[i]];
            int oh, e = 0;
            if (w->hidden || w->waiting || layer(w) != k || fs_panel_dy(w)) continue;
            oh = window_outer_h(w);
            if (x < w->x - EDGE_OUT || x >= w->x + w->w + EDGE_OUT || y < w->y - EDGE_OUT || y >= w->y + oh + EDGE_OUT) continue;
            if (is_frameless(w) || !(w->flags & WINDOW_RESIZABLE) || w->fullscreen) return -1;   /* the top window here cannot be resized */
            if (x < w->x + EDGE_IN) e |= 1;
            if (x >= w->x + w->w - EDGE_IN) e |= 2;
            if (y < w->y + 4) e |= 4;                   /* top: only a thin line (the title bar moves the window) */
            if (y >= w->y + oh - EDGE_IN) e |= 8;
            /* near a corner: both edges */
            if ((e & 3) && (y < w->y + CORNER)) e |= 4;
            if ((e & 3) && (y >= w->y + oh - CORNER)) e |= 8;
            if ((e & 12) && x < w->x + CORNER) e |= 1;
            if ((e & 12) && x >= w->x + w->w - CORNER) e |= 2;
            if (!e) return -1;
            *edges = e;
            return order[i];
        }
    return -1;
}

static void send_to_window(int id, int type, int x, int y);

/* The new size while resizing: send it to the app (not more often than every 30 ms) */
static void resize_follow(int final) {
    Window *w = &windows[resize_win];
    int dx = mx - rs_mx, dy = my - rs_my, nx = rs_x, ny = rs_y, nw = rs_w, nh = rs_h;
    int max_h = screen_h - BAR_H - TITLE_H;
    if (rs_edges & 2) nw = rs_w + dx;
    if (rs_edges & 1) nw = rs_w - dx;
    if (rs_edges & 8) nh = rs_h + dy;
    if (rs_edges & 4) nh = rs_h - dy;
    if (nw < (w->min_w ? w->min_w : 200)) nw = w->min_w ? w->min_w : 200;
    if (nh < (w->min_h ? w->min_h : 120)) nh = w->min_h ? w->min_h : 120;
    if (nw > screen_w) nw = screen_w;
    if (nh > max_h) nh = max_h;
    if (rs_edges & 1) nx = rs_x + rs_w - nw;         /* the right edge stays */
    if (rs_edges & 4) {
        ny = rs_y + rs_h - nh;                        /* the bottom edge stays */
        if (ny < BAR_H) { ny = BAR_H; nh = rs_y + rs_h - BAR_H; }
    }
    if (nw == rs_sent_w && nh == rs_sent_h && nx == w->x && ny == w->y) return;
    if (!final && ticks - rs_last < 30) return;
    rs_last = ticks;
    window_mark_dirty(w);
    w->x = nx;
    w->y = ny;
    w->maximized = 0;
    window_mark_dirty(w);
    if (nw != rs_sent_w || nh != rs_sent_h) {
        rs_sent_w = nw;
        rs_sent_h = nh;
        send_to_window(resize_win, EV_RESIZE, nw, nh);
    }
}

static int window_at(int x, int y) {
    int i, k;
    for (k = 2; k >= 0; k--)
        for (i = order_n - 1; i >= 0; i--) {
            Window *w = &windows[order[i]];
            if (w->hidden || w->waiting || layer(w) != k || fs_panel_dy(w)) continue;    /* (a hidden menu bar/dock: not there) */
            if (x >= w->x && x < w->x + w->w && y >= w->y + w->glass_top && y < w->y + window_outer_h(w)) return order[i];
        }
    return -1;
}

static void send_to_window(int id, int type, int x, int y) {
    CEvent e;
    memset(&e, 0, sizeof(e));
    e.type = type;
    e.window = id;
    e.x = x;
    e.y = y;
    e.buttons = mouse_buttons;
    e.mods = mouse_mods;
    process_post_event(windows[id].pid, &e);
}

/* a click elsewhere: the taskbar closes its start panel */
static void tell_panels_click_outside(int clicked) {
    int i, pid = clicked >= 0 ? windows[clicked].pid : -1;
    for (i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].used && (windows[i].flags & WINDOW_PANEL) && windows[i].pid != pid) {
            CEvent e;
            memset(&e, 0, sizeof(e));
            e.type = EV_FOCUS;
            e.window = i;
            process_post_event(windows[i].pid, &e);
        }
}

/* --- Full screen ---------------------------------------------------------------
   The green button: the window's content covers the whole screen -- no title
   bar, no menu bar, no dock. Touch the top edge with the mouse: the menu bar
   slides in, and below it the window's title bar with its buttons (green =
   back to normal). Touch the bottom edge: the dock. Esc or F11 ends it too.
   Another window in front (opened from the dock, say): everything is back as
   usual until the full-screen window is in front again. */
#define FS_SLIDE_MS 170
static u64 fs_last;

static int fs_window(void) {             /* the full-screen window in front, -1 = none */
    int t = locked || setup_mode ? -1 : topmost();
    return t >= 0 && windows[t].fullscreen ? t : -1;
}

/* 1 = the menu bar, 2 = the dock: these hide (start panel, menus, Wi-Fi do not) */
static int fs_panel_kind(Window *w) {
    if (!(w->flags & WINDOW_PANEL)) return 0;
    if (w->y <= 0 && w->h <= 48 && w->w >= screen_w - 2) return 1;
    if (w->y > screen_h / 2 && w->y + w->h >= screen_h - 40) return 2;
    return 0;
}

/* how far a panel is pushed out of the screen right now (0 = where it belongs) */
static int fs_panel_dy(Window *w) {
    int k = fs_panel_kind(w);
    if (!k) return 0;
    if (k == 2 && dock_away) {                          /* the capture bar stands where the dock was */
        int dy = (screen_h - w->y + 4) * ease_out(dock_away) / 256, fs = fs_window() < 0 ? 0 : (screen_h - w->y + 4) * (256 - ease_out(fs_dock)) / 256;
        return dy > fs ? dy : fs;
    }
    if (fs_window() < 0) return 0;
    if (k == 1) return -(w->y + w->h + 4) * (256 - ease_out(fs_top)) / 256;
    return (screen_h - w->y + 4) * (256 - ease_out(fs_dock)) / 256;
}

static int fs_title_y(void) { return BAR_H - (BAR_H + TITLE_H + 12) * (256 - ease_out(fs_top)) / 256; }

static void draw_fs_title(void) {
    int id = fs_window(), Y, tw;
    if (id < 0 || !fs_top) return;
    Y = fs_title_y();
    gfx_drop_shadow(0, Y, screen_w, TITLE_H, 0, 10, 50, 2);
    glass_panel(0, Y, screen_w, TITLE_H, 0, 1);
    gfx_fill(0, Y + TITLE_H - 1, screen_w, 1, cfg_dark ? RGBA(0, 0, 0, 90) : RGBA(0, 0, 0, 30));
    draw_window_buttons(0, Y, 1, fs_hover, 1);
    tw = text_width(windows[id].title, FONT_BOLD);
    gfx_text((screen_w - tw) / 2, Y + 11, windows[id].title, FONT_BOLD, text_color());
}

static void fullscreen_set(int id, int on) { fullscreen_turn(id, on, 0); }
/* asked: the program wants it (also without WINDOW_RESIZABLE); Esc then goes to it */
static void fullscreen_turn(int id, int on, int asked) {
    Window *w = &windows[id];
    if (on == w->fullscreen || is_frameless(w) || (on && !asked && !(w->flags & WINDOW_RESIZABLE))) return;
    w->fs_asked = on && asked;
    if (on) {
        w->fs_x = w->x; w->fs_y = w->y; w->fs_w = w->w; w->fs_h = w->h;
        w->x = 0;
        w->y = -TITLE_H;                                /* the title bar above the screen */
        w->fullscreen = 1;
        send_to_window(id, EV_RESIZE, screen_w, screen_h);
    } else {
        w->fullscreen = 0;
        w->x = w->fs_x;
        w->y = w->fs_y;
        send_to_window(id, EV_RESIZE, w->fs_w, w->fs_h);
    }
    gfx_glass_cache_free(&w->gc);
    fs_top = fs_dock = 0;
    fs_hover = 0;
    windows_changed = 1;
    mark_all_dirty();
    klog("Full screen %s: %s", on ? "on" : "off", w->title);
}

int window_fullscreen_ask(int pid, int id, int on) {
    if (id < 0 || id >= MAX_WINDOWS || !windows[id].used || windows[id].pid != pid || is_frameless(&windows[id])) return -C_EINVAL;
    fullscreen_turn(id, on, 1);
    return 0;
}

/* the old green button: as big as possible between the menu bar and the dock
   (now Alt + click on green, or a double click on the title bar) */
static void maximize_toggle(int id) {
    Window *w = &windows[id];
    if (!(w->flags & WINDOW_RESIZABLE) || w->fullscreen) return;
    if (!w->maximized) {
        w->old_x = w->x; w->old_y = w->y; w->old_w = w->w; w->old_h = w->h;
        w->x = 0; w->y = BAR_H; w->maximized = 1;
        send_to_window(id, EV_RESIZE, screen_w, screen_h - BAR_H - TITLE_H - DOCK_H - 20);
    } else {
        w->x = w->old_x; w->y = w->old_y; w->maximized = 0;
        send_to_window(id, EV_RESIZE, w->old_w, w->old_h);
    }
    mark_all_dirty();
}

/* every loop: the dock makes room while the capture bar is open, and comes back */
static void dock_step(void) {
    static u64 last;
    u64 now = time_ms();
    int want = 0, pid = capture_bar_slides(), y = screen_h, step;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (!windows[i].used) continue;
        if (windows[i].pid == pid && (windows[i].flags & WINDOW_PANEL)) want = 256;
        if (fs_panel_kind(&windows[i]) == 2 && windows[i].y < y) y = windows[i].y;
    }
    dock_moving = dock_away != want;
    if (!dock_moving) { last = 0; return; }
    step = last && now - last < 60 ? (int)(now - last) * 256 / FS_SLIDE_MS : 256 * 16 / FS_SLIDE_MS;
    last = now;
    if (step < 1) step = 1;
    if (dock_away < want) { dock_away += step; if (dock_away > want) dock_away = want; }
    else { dock_away -= step; if (dock_away < want) dock_away = want; }
    quiet_dirty = 1;
    mark_dirty(0, y - 40, screen_w, screen_h - y + 40);
    quiet_dirty = 0;
}

/* every loop: slide the menu bar / title bar and the dock in or out */
static void fs_step(void) {
    static int was = -1;
    int id = fs_window(), dock_y = screen_h, over, want_top, want_dock, step, i;
    u64 now = time_ms();
    if (id != was) {                                    /* full screen began or ended (or another window came in front) */
        if (id >= 0 || was >= 0) mark_all_dirty();
        was = id;
        fs_top = fs_dock = fs_hover = fs_peek = 0;
    }
    fs_moving = 0;
    if (id < 0) { fs_last = 0; return; }
    for (i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].used && fs_panel_kind(&windows[i]) == 2 && windows[i].y + windows[i].glass_top < dock_y)
            dock_y = windows[i].y + windows[i].glass_top;
    over = window_at(mx, my);                           /* in a menu or the start panel: keep everything out */
    over = over >= 0 && (windows[over].flags & WINDOW_PANEL) && !fs_panel_kind(&windows[over]);
    if (mouse_buttons & 1) { want_top = fs_top == 256; want_dock = fs_dock == 256; }   /* dragging: no change */
    else {
        want_top = fs_peek || my <= 1 || (fs_top && (my < BAR_H + TITLE_H + 6 || over));
        want_dock = fs_peek || my >= screen_h - 2 || (fs_dock && (my >= dock_y - 16 || over));
    }
    step = fs_last && now - fs_last < 60 ? (int)(now - fs_last) * 256 / FS_SLIDE_MS : 256 * 16 / FS_SLIDE_MS;
    if (step < 1) step = 1;
    fs_last = now;
    quiet_dirty = 1;                                    /* the loop comes back soon anyway (fs_moving) */
    if (fs_top != (want_top ? 256 : 0)) {
        fs_top += want_top ? step : -step;
        if (fs_top > 256) fs_top = 256;
        if (fs_top < 0) fs_top = 0;
        mark_dirty(0, 0, screen_w, BAR_H + TITLE_H + 30);
    }
    if (fs_dock != (want_dock ? 256 : 0)) {
        fs_dock += want_dock ? step : -step;
        if (fs_dock > 256) fs_dock = 256;
        if (fs_dock < 0) fs_dock = 0;
        mark_dirty(0, dock_y - 40, screen_w, screen_h - dock_y + 40);
    }
    quiet_dirty = 0;
    fs_moving = fs_top != (want_top ? 256 : 0) || fs_dock != (want_dock ? 256 : 0);
    if (!fs_moving) fs_last = 0;
}

/* a click on the slid-in title bar of a full-screen window (1 = it was there) */
static int fs_title_click(void) {
    int id = fs_window(), k = (mx - 10) / 22, ly;
    if (id < 0 || fs_top != 256 || my < BAR_H || my >= BAR_H + TITLE_H) return 0;
    ly = my - BAR_H;
    tell_panels_click_outside(-1);
    if (ly >= 8 && ly < 28 && mx >= 10 && k < 3) {
        if (k == 0) send_to_window(id, EV_CLOSE, 0, 0);
        else if (k == 1) window_action(id, WA_MINIMIZE);
        else fullscreen_set(id, 0);
    }
    return 1;
}

static void mouse_down(void) {
    int id;
    if (locked) { lock_click(); return; }
    if (force_quit_click()) return;
    if (fs_peek && ((id = window_at(mx, my)) < 0 || !(windows[id].flags & WINDOW_PANEL)) && !(fs_top == 256 && my < BAR_H + TITLE_H)) fs_peek = 0;
    if ((id = note_at(mx, my)) >= 0) { note_remove(id); return; }   /* a click closes a notification (not under a menu) */
    if (fs_title_click()) return;
    {
        int edges = 0, rid = window_edge_at(mx, my, &edges);
        if (rid >= 0) {
            Window *w = &windows[rid];
            int old = topmost();
            tell_panels_click_outside(rid);
            if (key_focus >= 0) { key_focus = -1; windows_changed = 1; }
            if (bring_to_front(rid)) notify_focus(old, rid);
            window_mark_dirty(w);
            resize_win = rid;
            rs_edges = edges;
            rs_mx = mx; rs_my = my;
            rs_x = w->x; rs_y = w->y; rs_w = w->w; rs_h = w->h;
            rs_sent_w = w->w; rs_sent_h = w->h;
            rs_last = 0;
            return;
        }
    }
    id = window_at(mx, my);
    tell_panels_click_outside(id);
    if (id < 0) return;
    if (is_frameless(&windows[id])) {
        /* a click on the desktop takes the keyboard (Enter opens files);
           a click on the taskbar does not -- the app in front stays active */
        press_win = id;
        if ((windows[id].flags & WINDOW_BACKGROUND) && key_focus != id) {
            key_focus = id;
            windows_changed = 1;
            mark_all_dirty();
        }
        send_to_window(id, EV_MOUSE_DOWN, mx - windows[id].x, my - windows[id].y);
        return;
    }
    if (key_focus >= 0) { key_focus = -1; windows_changed = 1; }
    {
        Window *w = &windows[id];
        int old = topmost(), lx = mx - w->x, ly = my - w->y;
        if (bring_to_front(id)) notify_focus(old, id);
        window_mark_dirty(w);
        mark_dirty(0, 0, screen_w, BAR_H);
        if (ly < TITLE_H) {
            int k = (lx - 10) / 22;
            if (ly >= 8 && ly < 28 && lx >= 10 && k < 3 && lx < 10 + 3 * 22) {
                if (k == 0) {                                   /* close */
                    send_to_window(id, EV_CLOSE, 0, 0);
                } else if (k == 1) {                            /* hide */
                    w->hidden = 1;
                    w->anim = ANIM_MINIMIZE;
                    w->anim_start = ticks;
                    anim_running = 1;
                    notify_focus(id, topmost());
                    mark_all_dirty();
                } else if (w->flags & WINDOW_RESIZABLE) {       /* full screen (Alt: the old maximize) */
                    if (mouse_mods & MOD_ALT) maximize_toggle(id);
                    else fullscreen_set(id, 1);
                }
                return;
            }
            {                                                   /* double click on the title bar: maximize */
                static int last_id = -1;
                static u64 last_at;
                if (last_id == id && ticks - last_at < 450) { last_id = -1; maximize_toggle(id); return; }
                last_id = id;
                last_at = ticks;
            }
            drag_win = id;
            drag_dx = lx;
            drag_dy = ly;
            return;
        }
        press_win = id;
        send_to_window(id, EV_MOUSE_DOWN, lx, ly - TITLE_H);
    }
}

/* Right mouse button: the window under the mouse comes to the front and gets
   EV_RIGHT_CLICK (programs show their context menu). Not on title bars. */
static void right_down(void) {
    int id;
    if (locked) return;
    id = window_at(mx, my);
    tell_panels_click_outside(id);
    if (id < 0) return;
    if (is_frameless(&windows[id])) {
        if ((windows[id].flags & WINDOW_BACKGROUND) && key_focus != id) {
            key_focus = id;
            windows_changed = 1;
            mark_all_dirty();
        }
        send_to_window(id, EV_RIGHT_CLICK, mx - windows[id].x, my - windows[id].y);
        return;
    }
    if (key_focus >= 0) { key_focus = -1; windows_changed = 1; }
    {
        Window *w = &windows[id];
        int old = topmost(), ly = my - w->y;
        if (bring_to_front(id)) notify_focus(old, id);
        window_mark_dirty(w);
        mark_dirty(0, 0, screen_w, BAR_H);
        if (ly >= TITLE_H) send_to_window(id, EV_RIGHT_CLICK, mx - w->x, ly - TITLE_H);
    }
}

static void mouse_up(void) {
    int id;
    if (locked) return;
    if (dnd.state == 1) { dnd_drop(); return; }          /* something carried: it lands here */
    if (resize_win >= 0) {
        if (windows[resize_win].used) resize_follow(1);
        resize_win = -1;
        return;
    }
    if (drag_win >= 0) { drag_win = -1; return; }
    id = press_win >= 0 && windows[press_win].used ? press_win : topmost();
    if (id >= 0) {
        Window *w = &windows[id];
        send_to_window(id, EV_MOUSE_UP, mx - w->x, my - w->y - top_h(w));
    }
    press_win = -1;
}

static void mouse_moved(int old_x, int old_y) {
    int id;
    if (locked) return;
    if (dnd.state == 1) {                               /* carrying: the picture follows, the window below hears it */
        dnd_mark_at(old_x, old_y);
        dnd_mark_at(mx, my);
        dnd_over(window_at(mx, my));
        return;
    }
    if (drag_win >= 0) {
        Window *w = &windows[drag_win];
        window_mark_dirty(w);
        w->x = mx - drag_dx;
        w->y = my - drag_dy;
        if (w->y < BAR_H) w->y = BAR_H;
        if (w->y > screen_h - 60) w->y = screen_h - 60;
        if (w->x + w->w < 80) w->x = 80 - w->w;
        if (w->x > screen_w - 80) w->x = screen_w - 80;
        w->maximized = 0;
        window_mark_dirty(w);
        return;
    }
    if (resize_win >= 0) {
        if (windows[resize_win].used) resize_follow(0);
        return;
    }
    pointer_shape_now();
    id = window_at(mx, my);
    if (fs_window() >= 0) {                                     /* the slid-in title bar's buttons light up */
        int h = fs_top == 256 && my >= BAR_H + 6 && my < BAR_H + 32 && mx >= 10 && mx < 10 + 3 * 22;
        if (h != fs_hover) { fs_hover = h; mark_over(0, BAR_H, 100, TITLE_H); }
    }
    {                                                           /* window buttons light up */
        int hb = -1;
        if (id >= 0 && !is_frameless(&windows[id])) {
            int lx = mx - windows[id].x, ly = my - windows[id].y;
            if (ly >= 6 && ly < 32 && lx >= 10 && lx < 10 + 3 * 22) hb = id;
        }
        if (hb != buttons_hover) {
            if (buttons_hover >= 0 && windows[buttons_hover].used) mark_from(&windows[buttons_hover], windows[buttons_hover].x, windows[buttons_hover].y, 90, TITLE_H);
            if (hb >= 0) mark_from(&windows[hb], windows[hb].x, windows[hb].y, 90, TITLE_H);
            buttons_hover = hb;
        }
    }
    if (hover_win >= 0 && hover_win != id && windows[hover_win].used)
        send_to_window(hover_win, EV_MOUSE_MOVE, C_MOUSE_GONE, C_MOUSE_GONE);     /* mouse left the panel */
    hover_win = id >= 0 && is_frameless(&windows[id]) ? id : -1;
    if (mouse_buttons && press_win >= 0 && windows[press_win].used) {  /* dragging inside a window */
        Window *w = &windows[press_win];
        send_to_window(press_win, EV_MOUSE_MOVE, mx - w->x, my - w->y - top_h(w));
        return;
    }
    if (id >= 0 && is_frameless(&windows[id])) {
        send_to_window(id, EV_MOUSE_MOVE, mx - windows[id].x, my - windows[id].y);
        return;
    }
    if (id >= 0 && (id == topmost() || mouse_buttons)) {
        Window *w = &windows[id];
        int ly = my - w->y - TITLE_H;
        if (ly >= 0 || mouse_buttons) send_to_window(id, EV_MOUSE_MOVE, mx - w->x, ly);
    }
    (void)old_x; (void)old_y;
}

static void key_to_window(InputEvent *e, int type);
static void handle_key(InputEvent *e) {
    int id;
    if (!key_seen) {
        key_seen = 1;
        mark_over((screen_w - HELP_W) / 2 - 40, screen_h - HELP_H - 64, HELP_W + 80, HELP_H + 64);
    }
    {   /* a new USB device waits: the answer comes from a keyboard we already trust */
        char w_[64], c_[8];
        int kind = usb_trust_pending(w_, sizeof(w_), c_);
        if (kind && e->key == K_ESC) { usb_trust_answer(0); return; }
        if (kind == 1 && e->key == K_ENTER) { usb_trust_answer(1); return; }
    }
    if (locked) { lock_key(e); return; }
    if (force_quit_key(e)) return;
    if (dnd.state == 1 && e->key == K_ESC) { dnd_cancel(); return; }   /* carrying: Esc lets it go nowhere */
    if ((e->key == 'l' || e->key == 'L') && e->ctrl && e->alt) {   /* Ctrl+Alt+L: lock */
        compositor_lock();
        return;
    }
    if (setup_mode && (e->key == K_SUPER || e->key == K_SUPER_OPEN || (e->key == ' ' && e->alt))) return;
    if (e->key == K_SUPER) { super_down = 1; super_used = 0; return; }   /* the start panel: when Win is let go alone */
    if (super_down) {                                   /* Win + another key */
        super_used = 1;
        if (e->key == 'g' || e->key == 'G') game_menu_toggle();
        if (e->key == 'i' || e->key == 'I') capture_bar_open(1);
        return;
    }
    if (e->key == K_SUPER_OPEN || (e->key == ' ' && e->alt)) {
        if (fs_window() >= 0) fs_peek = !fs_peek;      /* full screen: Win brings the menu bar and the dock, too */
        if (has_panels()) {                 /* the taskbar opens its start panel */
            for (id = 0; id < MAX_WINDOWS; id++)
                if (windows[id].used && (windows[id].flags & WINDOW_PANEL)) {
                    CEvent c;
                    memset(&c, 0, sizeof(c));
                    c.type = EV_KEY;
                    c.window = id;
                    c.key = K_SUPER;
                    process_post_event(windows[id].pid, &c);
                    key_focus = id;
                    break;
                }
        }
        return;
    }
    if (e->key == K_F4 && e->alt) {
        id = topmost();
        if (id >= 0) send_to_window(id, EV_CLOSE, 0, 0);
        return;
    }
    if (e->key == K_ESC && fs_peek) { fs_peek = 0; return; }
    if (!setup_mode && key_focus < 0 && (e->key == K_F11 || (e->key == K_ESC && fs_window() >= 0 && !windows[fs_window()].fs_asked))) {
        id = topmost();                                 /* F11: full screen on/off; Esc: off */
        if (id >= 0 && (windows[id].fullscreen || (windows[id].flags & WINDOW_RESIZABLE))) {
            fullscreen_set(id, !windows[id].fullscreen);
            return;
        }
    }
    key_to_window(e, EV_KEY);
}

/* The window that has the keyboard: the one asked for, else the top one, else the desktop */
static int key_window(void) {
    int id = key_focus >= 0 && windows[key_focus].used ? key_focus : topmost();
    if (id < 0)                                     /* no app window: the desktop (or the setup) gets the keys */
        for (int i = 0; i < MAX_WINDOWS; i++) if (windows[i].used && (windows[i].flags & WINDOW_BACKGROUND)) { id = i; break; }
    return id;
}

static void key_to_window(InputEvent *e, int type) {
    int id = key_window();
    if (id >= 0) {
        CEvent c;
        memset(&c, 0, sizeof(c));
        c.type = type;
        c.window = id;
        c.key = e->key;
        c.mods = (e->shift ? 1 : 0) | (e->ctrl ? 2 : 0) | (e->alt ? 4 : 0);
        process_post_event(windows[id].pid, &c);
    }
}

/* --- Main loop of the kernel ------------------------------------------------ */
void compositor_init(void) {
    load_settings();
    glass_speed_test();
    cfg_glass = glass_now();
    build_wallpaper();
    wallpaper_choose_at_start();
    anim_save = kmalloc((u64)screen_w * screen_h * gfx_scale * gfx_scale * 4);
    mx = screen_w / 2;
    my = screen_h / 2;
    if (lock_possible() && prefs_get_int("system.setup_done", 0)) compositor_lock();   /* start locked */
    mark_all_dirty();
}

void compositor_set_devices(int devices) { device_status = devices; }

/* --- Shell keeper: the services (desktop, taskbar, Wayland ... kernel/services.c) and SSH -------------- */
static u64 shell_next_check;

/* First start: the setup app runs alone until it sets system.setup_done.
   1 = setup is running (desktop and taskbar wait) */
static int setup_pid = -1, setup_fails;
static char setup_path[128];
static int setup_check(void) {
    if (prefs_get_int("system.setup_done", 0) || setup_fails >= 3 || !app_program("/system/core/setup", setup_path, sizeof(setup_path))) {
        if (setup_mode) { setup_mode = 0; mark_dirty(0, 0, screen_w, screen_h); }
        return 0;
    }
    if (setup_pid <= 0 || !process_path_is(setup_pid, setup_path)) {
        if (setup_pid > 0 && ++setup_fails >= 3) { klog("Setup keeps ending -- starting normally"); return 0; }
        setup_pid = process_start(setup_path);
    }
    if (!setup_mode) memset(notes, 0, sizeof(notes));       /* (said before the setup came: not over it) */
    setup_mode = 1;
    return 1;
}

static void shell_keep_alive(void) {
    if (ticks < shell_next_check) return;
    shell_next_check = ticks + 1000;
    if (setup_check()) { packages_tick(); return; }   /* (the setup waits for what Colibri brings along) */
    ssh_service();
    services_tick();
    force_quit_tick();
}

static volatile int redraw_all_wanted;
void compositor_redraw_all(void) { redraw_all_wanted = 1; kernel_wake(); }

/* power saving: at most one picture every POWER_FRAME_MS; returns the ms
   still to wait (0 = draw now) */
static int power_frame_wait(void) {
    static u64 last_frame;
    u64 now = time_ms();
    if (dirty_x1 <= dirty_x0) return 0;
    if (power_now() && now - last_frame < POWER_FRAME_MS) return (int)(last_frame + POWER_FRAME_MS - now);
    last_frame = now;
    return 0;
}

/* One mouse message: move the pointer, buttons, wheel. ax, ay: where it was at the start of the round */
static void mouse_event(const InputEvent *e, int ax, int ay, int *moved) {
    int old_buttons = mouse_buttons;
    mx += e->dx;
    my += e->dy;
    if (mx < 0) mx = 0;
    if (my < 0) my = 0;
    if (mx >= screen_w) mx = screen_w - 1;
    if (my >= screen_h) my = screen_h - 1;
    mouse_buttons = e->buttons;
    mouse_mods = (e->shift ? MOD_SHIFT : 0) | (e->ctrl ? MOD_CTRL : 0) | (e->alt ? MOD_ALT : 0);
    if (e->dx || e->dy) { mouse_moved(ax, ay); *moved = 1; }
    if ((mouse_buttons & 1) && !(old_buttons & 1)) mouse_down();
    if (!(mouse_buttons & 1) && (old_buttons & 1)) mouse_up();
    if ((mouse_buttons & 2) && !(old_buttons & 2) && !(mouse_buttons & 1)) right_down();
    if (e->wheel && !locked) {
        int id = window_at(mx, my);
        if (id >= 0) {
            CEvent c;
            memset(&c, 0, sizeof(c));
            c.type = EV_WHEEL;
            c.window = id;
            c.wheel = e->wheel;
            c.mods = mouse_mods;
            c.x = mx - windows[id].x;
            c.y = my - windows[id].y - top_h(&windows[id]);
            process_post_event(windows[id].pid, &c);
        }
    }
}

/* Every input message that waits: mouse, keys */
static void input_round(int ax, int ay, int *moved) {
    InputEvent e;
    while (input_poll(&e)) {
        if (e.type == IN_MOUSE) {
            mouse_event(&e, ax, ay, moved);
        } else if (e.type == IN_KEY) {
            handle_key(&e);
        } else if (e.type == IN_KEY_UP && e.key == K_SUPER) {   /* Win let go: alone, it opens the start panel */
            int alone = super_down && !super_used;
            super_down = 0;
            if (alone && !locked) { e.type = IN_KEY; e.key = K_SUPER_OPEN; handle_key(&e); }
        } else if ((e.type == IN_KEY_UP || e.type == IN_MODS) && !locked) {   /* games: what is held */
            key_to_window(&e, e.type == IN_KEY_UP ? EV_KEY_UP : EV_MODS);
        }
    }
}

/* A new minute: the clock (and the lock screen) is drawn again */
static void clock_step(void) {
    Time t;
    rtc_read(&t);
    if (t.minute != clock_last_minute) {           /* (the taskbar draws its own clock) */
        clock_last_minute = t.minute;
        mark_dirty(screen_w - 300, 0, 300, BAR_H);
        if (locked) mark_dirty(0, 0, screen_w, screen_h / 2);
    }
}

/* the "no keyboard" box: appear, and keep its USB lines fresh */
static void help_box_step(void) {
    static int was;
    static u64 next;
    int now = help_showing();
    if (now != was || (now && time_ms() > next)) {
        was = now;
        next = time_ms() + 2000;
        mark_over((screen_w - HELP_W) / 2 - 40, screen_h - HELP_H - 64, HELP_W + 80, HELP_H + 64);
    }
}

/* windows came or went: tell the taskbar */
static void taskbar_tell(void) {
    int i;
    CEvent c;
    windows_changed = 0;
    memset(&c, 0, sizeof(c));
    c.type = EV_WINDOWS;
    for (i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].used && (windows[i].flags & WINDOW_PANEL)) { c.window = i; process_post_event(windows[i].pid, &c); }
    mark_dirty(0, 0, screen_w, BAR_H);
}

/* Draw the picture. Slow pictures are the first suspect when typing feels late:
   every 10 s with slow pictures, one line in the log */
static void compose_timed(void) {
    static u64 st_next, st_n, st_sum, st_max, st_slow;
    u64 t0 = time_ms(), dt;
    int had = dirty_x1 > dirty_x0;
    compose();
    dt = time_ms() - t0;
    if (had) { st_n++; st_sum += dt; if (dt > st_max) st_max = dt; if (dt > 25) st_slow++; }
    if (t0 >= st_next) {
        if (st_slow) klog("Screen: %lu pictures, %lu slow, average %lu ms, slowest %lu ms", st_n, st_slow, st_sum / st_n, st_max);
        st_n = st_sum = st_max = st_slow = 0;
        st_next = t0 + 10000;
    }
}

/* Once the other cores take part (helpers.c): measure again, with the helpers awake (they wake while the screen
   pauses, so: wake them, then measure at a later round). The glass may be fast enough now. */
static void glass_retest(void) {
    static int stage;
    if (stage == 2 || !gfx_helpers() || time_ms() < 4000) return;
    if (gfx_helpers_wake() == 0) { stage = 1; return; }
    if (stage != 1) return;
    stage = 2;
    {                                                   /* with the helpers and without: the faster way stays */
        int shared = glass_measure(), alone;
        gfx_helpers_use(0);
        alone = glass_measure();
        gfx_helpers_use(shared < alone);
        klog("Screen: glass with %d helper cores %d ms, alone %d ms -- %s", gfx_helpers(), shared, alone,
             shared < alone ? "shared from now on" : "the screen's core alone (sharing does not pay here)");
        glass_decide(shared < alone ? shared : alone);
    }
    cfg_glass = glass_now();
    redraw_all_wanted = 1;                              /* (the test drew over the screen) */
}

/* Where the kernel loop's time goes (it holds the kernel lock all the while): each part's longest run, said every
   10 s when one took 15 ms or more -- to know which part to take off the lock first */
enum { LP_INPUT, LP_NOTES, LP_USB, LP_HARDWARE, LP_NET, LP_FILES, LP_UPDATE, LP_GPU, LP_REAP, LP_ANIM, LP_DRAW, LP_CURSOR, LP_N };
static const char *const lp_name[LP_N] = {"input", "notes/light/power", "USB", "hardware", "network", "saving files",
                                          "updates", "graphics card", "ended programs", "animations", "drawing", "pointer"};
static u64 lp_max[LP_N], lp_next, lp_at;
static void lp_mark(int part) {                     /* the time since the last mark goes to this part */
    u64 now = time_ns();
    if (lp_at && now - lp_at > lp_max[part]) lp_max[part] = now - lp_at;
    lp_at = now;
}
static void lp_report(void) {
    char t[400];
    int n = 0, any = 0;
    if (time_ms() < lp_next) return;
    lp_next = time_ms() + 10000;
    for (int i = 0; i < LP_N; i++) if (lp_max[i] >= 15000000ull) any = 1;
    if (any) {
        for (int i = 0; i < LP_N && n < (int)sizeof(t) - 40; i++)
            if (lp_max[i] >= 2000000ull) n += format(t + n, (int)sizeof(t) - n, "%s%s %lu ms", n ? ", " : "", lp_name[i], lp_max[i] / 1000000);
        klog("Kernel loop, longest parts in 10 s: %s", t);
    }
    for (int i = 0; i < LP_N; i++) lp_max[i] = 0;
}

void compositor_loop(void) {
    for (;;) {
        int moved = 0, ax = mx, ay = my, frame_wait;
        cli();
        lp_at = time_ns();
        input_round(ax, ay, &moved);
        game_check();
        if (redraw_all_wanted) {
            redraw_all_wanted = 0;
            gfx_clip(0, 0, 0, 0);
            mark_dirty(0, 0, screen_w, screen_h);
        }
        glass_retest();
        if (input_f8_held_ms() >= 5000) {               /* F8 held: emergency console */
            rescue_console(0);
            mark_dirty(0, 0, screen_w, screen_h);
        }
        lp_mark(LP_INPUT);
        notes_step();
        light_step();
        power_check();
        windows_waiting_check();
        clock_step();
        if (locked && lock_msg_until && ticks > lock_msg_until) { lock_msg_until = 0; lock_dirty(); }
        if (locked && (sudo_wait_seconds() != lock_wait_shown)) lock_dirty();         /* the countdown */
        if (locked) {                                                                 /* the text cursor blinks */
            static int caret_was = -1;
            if (lock_caret_on() != caret_was) { caret_was = lock_caret_on(); lock_dirty(); }
        }
        lp_mark(LP_NOTES);
        usb_service();
        lp_mark(LP_USB);
        hardware_service();
        lp_mark(LP_HARDWARE);
        net_service();
        lp_mark(LP_NET);
        fat_service();
        lp_mark(LP_FILES);
        update_service();
        lp_mark(LP_UPDATE);
        gpu_service();
        lp_mark(LP_GPU);
        guard_heartbeat();                              /* the watchdog: the kernel loop is alive */
        help_box_step();
        if (dnd.state == 2 && time_ms() > dnd.until) dnd_finish(0);   /* dropped, but no answer */
        if (apps_changed && time_ms() - apps_changed_at > 400) {   /* installed / removed: everyone looks again */
            apps_changed = 0;
            broadcast_event(EV_REDRAW);
            mark_all_dirty();
        }
        process_reap();
        shell_keep_alive();
        lp_mark(LP_REAP);
        anim_step();
        if (windows_changed) taskbar_tell();
        fs_step();
        dock_step();
        frame_wait = power_frame_wait();
        lp_mark(LP_ANIM);
        if (!frame_wait) compose_timed();
        lp_mark(LP_DRAW);
        cursor_check();
        if (!screen_held) cursor_set(mx, my);
        lp_mark(LP_CURSOR);
        lp_report();
        (void)moved;
        /* a safe moment for pending interrupts (clock, keys), even if
           something woke us again right away */
        sti();
        __asm__ volatile("nop");
        cli();
        {   /* sleep until the next round: short while something moves, long when all is quiet */
            u64 wait = (anim_running || notes_moving || fs_moving || dock_moving) ? (power_now() ? POWER_FRAME_MS : 12)
                     : net_busy() == 2 ? 1 : net_busy() ? 5 : notes[0].used ? 100 : power_now() ? 500 : 250;
            if (frame_wait && (u64)frame_wait < wait) wait = (u64)frame_wait;
            kernel_wait(ticks + wait);
        }
    }
}
