/* Wayland -- the windows of Linux programs become Colibri windows.

   Linux programs that draw windows (SDL and so pygame, GLFW, GTK, Qt, Xwayland for X11 programs) speak the
   Wayland protocol with a "compositor": over a local connection (/tmp/run/wayland-0) they say "here is my
   picture, in this shared memory", and they are told about the mouse and the keys. This program is that
   compositor for Colibri. It is always running (the kernel keeps it, like the desktop and the taskbar), and
   each window of a Linux program is an ordinary Colibri window of this program: title bar, glass, dock.

   It speaks the core of Wayland: wl_compositor, wl_shm (pictures in shared memory), wl_seat (mouse and
   keyboard), wl_output, xdg_wm_base (windows), server-side decorations, subsurfaces (parts of a window's
   picture: Firefox draws the page in one, video players the video), and an empty stand-in for the clipboard.
   Pictures are copied into the window (no GPU yet). Windows of Xwayland (X11 programs, rootless) have no window role: each picture of
   theirs becomes a window as it is.

   X11 programs: the X11 runtime brings Xwayland as a service of its own (runtimes/x11/service.txt); it is
   one more client here, like any Wayland program. When it connects, xwm.c becomes its window manager.

   Keys: Colibri gives characters (after the keyboard layout); a program gets the key of a US keyboard
   that makes the character, and German letters (äöüß €) on keys of their own (keymap below). */
#include <colibri.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <errno.h>
#include "wayland.h"

#define SOCKET_DIR  "/tmp/run"
#define SOCKET_PATH "/tmp/run/wayland-0"
#define MAX_CLIENTS 32
#define MAX_FDS     32

/* --- Linux calls the SDK has no function for: the system does them for every program -------------- */
enum { NR_POLL = 7, NR_SOCKET = 41, NR_ACCEPT4 = 288, NR_SENDMSG = 46, NR_RECVMSG = 47, NR_BIND = 49, NR_LISTEN = 50,
       NR_GETSOCKOPT = 55 };
typedef struct { int fd; short events, revents; } PollFd;
typedef struct { void *base; unsigned long len; } IoVec;
typedef struct { void *name; unsigned namelen; IoVec *iov; unsigned long iovlen; void *control; unsigned long controllen; int flags; } MsgHdr;
#define POLLIN 1
#define POLLOUT 4
#define POLLERR 8
#define POLLHUP 16
#define E_AGAIN 11

/* --- Objects -------------------------------------------------------------------------------------- */
enum { T_NONE, T_DISPLAY, T_REGISTRY, T_CALLBACK, T_COMPOSITOR, T_SURFACE, T_REGION, T_SHM, T_POOL, T_BUFFER,
       T_SEAT, T_POINTER, T_KEYBOARD, T_TOUCH, T_OUTPUT, T_XDG_WM, T_POSITIONER, T_XDG_SURFACE, T_TOPLEVEL, T_POPUP,
       T_DECO_MGR, T_DECO, T_SUBCOMP, T_SUBSURFACE, T_DATA_MGR, T_DATA_SOURCE, T_DATA_DEVICE, T_VIEWPORTER, T_VIEWPORT,
       T_SHAPE_MGR, T_SHAPE_DEV, T_KDE_DECO_MGR, T_KDE_DECO, T_DATA_OFFER };

static const struct { const char *name; int type, version; } globals[] = {
    {"wl_compositor", T_COMPOSITOR, 5},
    {"wl_shm", T_SHM, 1},
    {"wl_seat", T_SEAT, 7},
    {"wl_output", T_OUTPUT, 4},
    {"xdg_wm_base", T_XDG_WM, 5},
    {"zxdg_decoration_manager_v1", T_DECO_MGR, 1},
    {"wl_subcompositor", T_SUBCOMP, 1},
    {"wl_data_device_manager", T_DATA_MGR, 3},
    {"wp_viewporter", T_VIEWPORTER, 1},
    {"wp_cursor_shape_manager_v1", T_SHAPE_MGR, 1},         /* the program asks for Colibri's pointers by name */
    {"org_kde_kwin_server_decoration_manager", T_KDE_DECO_MGR, 1},   /* (GTK 3's way to ask for Colibri's title bar) */
};
#define GLOBALS ((int)(sizeof(globals) / sizeof(globals[0])))

typedef struct { int type, version; void *data; } Obj;

typedef struct Pool { int refs, fd; unsigned char *map; size_t size; } Pool;
typedef struct Client Client;
typedef struct { Client *c; unsigned id; Pool *pool; int off, w, h, stride, format; } Buffer;

enum { ROLE_NONE, ROLE_CURSOR, ROLE_TOPLEVEL, ROLE_POPUP, ROLE_SUB };
typedef struct Surface {
    Client *c;
    unsigned id;
    Buffer *pending, *shown;            /* attached, not yet committed; the last picture drawn */
    int attached, scale, pending_scale;
    unsigned frames[32];                /* frame callbacks: asked for (next commit) ... */
    int nframes;
    int role;
    unsigned xdg, top;                  /* the xdg_surface and xdg_toplevel objects */
    int configured;
    CWindow win;
    int open, want_w, want_h;           /* want: the size the window was told (configure) */
    int min_w, min_h, fullscreen, hide_cursor;
    unsigned xwin;                      /* Xwayland: the X11 window this is (xwm.c) */
    char title[128];
    struct Surface *parent;             /* a subsurface: the surface it is part of, and where in it */
    int sub_x, sub_y;
    struct Surface *kids[16];           /* its own subsurfaces, bottom first */
    int nkids;
    int geo_x, geo_y, geo_w, geo_h;     /* xdg window geometry: the part that is the window (no shadow around); w 0 = all */
    int view_w, view_h, pend_view_w, pend_view_h;   /* wp_viewport: the size its picture is shown at (0: the buffer's own) */
    uint32_t *cur_px;                   /* a pointer surface: its picture (copied: the buffer goes back at once) */
    int cur_w, cur_h;
} Surface;

struct Client {
    int used, fd, pid, xwayland;
    unsigned char in[65536];
    int in_n;
    int fds[MAX_FDS], nfds;             /* files that came along, in order */
    unsigned char out[65536];
    int out_n;
    int out_fds[8], out_nfds;
    Obj *obj;
    unsigned cap;
    unsigned pointers[8], keyboards[8], outputs[8], datadevs[8];
    int npointers, nkeyboards, noutputs, ndatadevs;
    Obj sobj[64];                       /* objects Colibri made for it (ids 0xFF000000 + n): clipboard offers */
    unsigned char out_close[8];         /* (out_fds) close ours once sent: a pipe's other end */
    unsigned cursor;                    /* its mouse pointer: a surface (0 = none), and where its tip is */
    int cursor_hx, cursor_hy;
    int shape;                          /* ... or one of Colibri's, asked by name (C_POINTER_... + 1; 0 = not asked) */
    int gone;
};

static Client clients[MAX_CLIENTS];
typedef struct { int text; char mime[64]; } DataSource;   /* a program's copied thing: its best kind of text */
static const char *const text_mimes[] = {"text/plain;charset=utf-8", "UTF8_STRING", "text/plain", "STRING", "TEXT"};
static void selection_offer(Client *c);         /* (the clipboard, below) */
static void selection_from(Client *c, unsigned src);
static void xfer_add(int fd, int out, char *buf, size_t n);
static unsigned serial = 1;
static int listen_fd = -1, event_fd = -1;
static int keymap_fd = -1;
static size_t keymap_size;
static CSysInfo screen;
static Surface *pointer_at, *keys_at;   /* where the mouse is, who has the keyboard */
static int buttons_now;

static void say(const char *fmt, const char *a, long b) {      /* into the system log (one line) */
    char t[200];
    int n = snprintf(t, sizeof(t), "Wayland: ");
    snprintf(t + n, sizeof(t) - (size_t)n, fmt, a, b);
    fprintf(stderr, "%s\n", t);
}
void wl_say(const char *text) { say("%s", text, 0); }

static Obj *obj_get(Client *c, unsigned id) {
    if (id >= 0xFF000000u) return id - 0xFF000000u < 64 && c->sobj[id - 0xFF000000u].type ? &c->sobj[id - 0xFF000000u] : 0;
    return id && id < c->cap && c->obj[id].type ? &c->obj[id] : 0;
}
static unsigned sobj_new(Client *c, int type, void *data) {      /* an object Colibri makes (0 = no room) */
    for (unsigned k = 0; k < 64; k++)
        if (!c->sobj[k].type) { c->sobj[k].type = type; c->sobj[k].version = 3; c->sobj[k].data = data; return 0xFF000000u + k; }
    return 0;
}
static void *obj_data(Client *c, unsigned id, int type) {
    Obj *o = obj_get(c, id);
    return o && o->type == type ? o->data : 0;
}
static int obj_new(Client *c, unsigned id, int type, int version, void *data) {
    if (!id || id >= 0xFF000000u || id > 65536) return 0;
    if (id >= c->cap) {
        unsigned n = c->cap ? c->cap : 64;
        Obj *o;
        while (n <= id) n *= 2;
        if (!(o = realloc(c->obj, n * sizeof(Obj)))) return 0;
        memset(o + c->cap, 0, (n - c->cap) * sizeof(Obj));
        c->obj = o;
        c->cap = n;
    }
    c->obj[id].type = type;
    c->obj[id].version = version;
    c->obj[id].data = data;
    return 1;
}

/* --- Writing events ------------------------------------------------------------------------------- */
static Client *wc;
static int wat;
static void flush(Client *c);
static void w_begin(Client *c, unsigned id, int op) {
    if (c->out_n > (int)sizeof(c->out) - 4096) flush(c);
    if (c->out_n > (int)sizeof(c->out) - 4096) { c->gone = 1; c->out_n = 0; }     /* it reads nothing: let it go */
    wc = c;
    wat = c->out_n;
    memcpy(c->out + c->out_n, &id, 4);
    c->out_n += 8;
    *(unsigned *)(c->out + wat + 4) = (unsigned)op;
}
static void w_u32(unsigned v) { memcpy(wc->out + wc->out_n, &v, 4); wc->out_n += 4; }
static void w_i32(int v) { w_u32((unsigned)v); }
static void w_str(const char *s) {
    unsigned n = (unsigned)strlen(s) + 1;
    if (n > 1000) n = 1000;
    w_u32(n);
    memcpy(wc->out + wc->out_n, s, n - 1);
    wc->out[wc->out_n + n - 1] = 0;
    wc->out_n += (int)((n + 3) & ~3u);
    while (wc->out_n & 3) wc->out[wc->out_n++] = 0;
}
static void w_arr(const void *p, unsigned n) {
    w_u32(n);
    if (n) memcpy(wc->out + wc->out_n, p, n);
    wc->out_n += (int)((n + 3) & ~3u);
}
static void w_fd(int fd) { if (wc->out_nfds < 8) { wc->out_close[wc->out_nfds] = 0; wc->out_fds[wc->out_nfds++] = fd; } }
static void w_fd_close(int fd) {                    /* ... and close it here once it has been sent */
    if (wc->out_nfds < 8) { wc->out_close[wc->out_nfds] = 1; wc->out_fds[wc->out_nfds++] = fd; } else close(fd);
}
static void w_end(void) {
    unsigned op = *(unsigned *)(wc->out + wat + 4);
    *(unsigned *)(wc->out + wat + 4) = (unsigned)(wc->out_n - wat) << 16 | op;
}

static void flush(Client *c) {
    int done = 0;
    while (done < c->out_n && !c->gone) {
        IoVec v = {c->out + done, (unsigned long)(c->out_n - done)};
        unsigned char ctl[16 + 4 * 8 + 8];
        MsgHdr m;
        long r;
        memset(&m, 0, sizeof(m));
        m.iov = &v;
        m.iovlen = 1;
        if (c->out_nfds && !done) {
            *(unsigned long *)ctl = 16 + 4 * (unsigned long)c->out_nfds;
            *(int *)(ctl + 8) = 1;              /* SOL_SOCKET */
            *(int *)(ctl + 12) = 1;             /* SCM_RIGHTS */
            memcpy(ctl + 16, c->out_fds, 4 * (size_t)c->out_nfds);
            m.control = ctl;
            m.controllen = (16 + 4 * (unsigned long)c->out_nfds + 7) & ~7ul;
        }
        r = c_syscall(NR_SENDMSG, c->fd, (long)&m, 0x4000 /* MSG_NOSIGNAL */ | 0x40 /* MSG_DONTWAIT */, 0, 0);
        if (r == -E_AGAIN) break;
        if (r <= 0) { c->gone = 1; break; }
        if (m.control) {
            for (int i = 0; i < c->out_nfds; i++) if (c->out_close[i]) close(c->out_fds[i]);
            c->out_nfds = 0;
        }
        done += (int)r;
    }
    if (done) { memmove(c->out, c->out + done, (size_t)(c->out_n - done)); c->out_n -= done; }
}

/* --- Reading requests ----------------------------------------------------------------------------- */
typedef struct { const unsigned char *p, *end; Client *c; int bad; } R;
static unsigned r_u32(R *r) {
    unsigned v = 0;
    if (r->p + 4 > r->end) { r->bad = 1; return 0; }
    memcpy(&v, r->p, 4);
    r->p += 4;
    return v;
}
static int r_i32(R *r) { return (int)r_u32(r); }
static const char *r_str(R *r) {
    unsigned n = r_u32(r);
    const char *s = (const char *)r->p;
    if (!n) return "";
    if (r->p + ((n + 3) & ~3u) > r->end || s[n - 1]) { r->bad = 1; return ""; }
    r->p += (n + 3) & ~3u;
    return s;
}
static void r_skip_arr(R *r) { unsigned n = r_u32(r); r->p += (n + 3) & ~3u; if (r->p > r->end) r->bad = 1; }
static int r_fd(R *r) {
    Client *c = r->c;
    int fd;
    if (!c->nfds) { r->bad = 1; return -1; }
    fd = c->fds[0];
    memmove(c->fds, c->fds + 1, (size_t)(--c->nfds) * sizeof(int));
    return fd;
}

static void protocol_error(Client *c, unsigned id, unsigned code, const char *text) {
    w_begin(c, 1, 0); w_u32(id); w_u32(code); w_str(text); w_end();
    say("a program made a mistake: %s", text, 0);
    c->gone = 1;
}
static void delete_id(Client *c, unsigned id) {
    if (id >= 0xFF000000u) { if (id - 0xFF000000u < 64) memset(&c->sobj[id - 0xFF000000u], 0, sizeof(Obj)); return; }   /* (ours: no delete_id) */
    if (id < c->cap) memset(&c->obj[id], 0, sizeof(Obj));
    w_begin(c, 1, 1); w_u32(id); w_end();          /* wl_display.delete_id */
}

/* --- Windows -------------------------------------------------------------------------------------- */
static Surface *surface_of_window(int win) {
    for (int i = 0; i < MAX_CLIENTS; i++) {
        Client *c = &clients[i];
        if (!c->used) continue;
        for (unsigned id = 1; id < c->cap; id++)
            if (c->obj[id].type == T_SURFACE) {
                Surface *s = c->obj[id].data;
                if (s->open && s->win.id == win) return s;
            }
    }
    return 0;
}

static void configure(Surface *s, int w, int h) {
    unsigned states[3];
    int n = 0;
    if (!s->top) return;
    if (s->open) states[n++] = 4;                       /* activated */
    if (s->fullscreen) states[n++] = 2;
    s->want_w = w; s->want_h = h;
    w_begin(s->c, s->top, 0); w_i32(w); w_i32(h); w_arr(states, 4 * (unsigned)n); w_end();    /* xdg_toplevel.configure */
    w_begin(s->c, s->xdg, 0); w_u32(serial++); w_end();                                     /* xdg_surface.configure */
}

/* The picture of buffer b into the window (nearest pixel when the scales differ) */
/* The size a surface's picture is shown at, in points: what its viewport says, else the buffer by its scale */
static int pic_w(Surface *s, Buffer *b) { return s->view_w > 0 ? s->view_w : b->w / (s->scale > 0 ? s->scale : 1); }
static int pic_h(Surface *s, Buffer *b) { return s->view_h > 0 ? s->view_h : b->h / (s->scale > 0 ? s->scale : 1); }

static void draw_buffer(Surface *s, Buffer *b) {
    CWindow *w = &s->win;
    int bs = s->scale > 0 ? s->scale : 1, lw = pic_w(s, b), lh = pic_h(s, b);
    if (!b->pool || !b->pool->map || (size_t)b->off + (size_t)b->stride * (size_t)b->h > b->pool->size) return;
    if (lw < 1 || lh < 1) return;
    if (s->view_w > 0) {                                /* a viewport: the buffer stretched to its size (rare: the slow way) */
        for (int y = 0; y < w->ph; y++) {
            long sy = ((long)y + (long)s->geo_y * w->scale) * b->h / ((long)lh * w->scale);
            uint32_t *dst = w->pixels + (size_t)y * w->pw;
            const uint32_t *src = (const uint32_t *)(b->pool->map + b->off + (size_t)(sy < b->h ? sy : b->h - 1) * b->stride);
            for (int x = 0; x < w->pw; x++) {
                long sx = ((long)x + (long)s->geo_x * w->scale) * b->w / ((long)lw * w->scale);
                dst[x] = sy < b->h && sx < b->w ? src[sx] | 0xFF000000u : 0xFF000000u;
            }
        }
        return;
    }
    int gx = s->geo_x * bs, gy = s->geo_y * bs;         /* (the window geometry: the shadow around it stays out) */
    for (int y = 0; y < w->ph; y++) {
        int sy = y * bs / w->scale + gy;
        const uint32_t *src;
        uint32_t *dst = w->pixels + (size_t)y * w->pw;
        if (sy < 0 || sy >= b->h) { memset(dst, 0, (size_t)w->pw * 4); continue; }
        src = (const uint32_t *)(b->pool->map + b->off + (size_t)sy * b->stride);
        if (bs == w->scale && gx == 0 && b->w >= w->pw) {
            for (int x = 0; x < w->pw; x++) dst[x] = src[x] | 0xFF000000u;
        } else {
            for (int x = 0; x < w->pw; x++) {
                int sx = x * bs / w->scale + gx;
                dst[x] = sx >= 0 && sx < b->w ? src[sx] | 0xFF000000u : 0xFF000000u;
            }
        }
    }
}

/* A subsurface's picture over the window at (x, y) (in the window's units): with its transparency
   (ARGB8888: premultiplied, as Wayland says), or as it is (XRGB8888) */
static void blend_buffer(Surface *root, Surface *k, Buffer *b, int x, int y) {
    CWindow *w = &root->win;
    int ws = w->scale, alpha = b->format == 0, lw = pic_w(k, b), lh = pic_h(k, b);   /* (its size in points: a viewport's, or by its scale) */
    int x0 = x * ws, y0 = y * ws, x1 = x0 + lw * ws, y1 = y0 + lh * ws;
    if (!b->pool || !b->pool->map || (size_t)b->off + (size_t)b->stride * (size_t)b->h > b->pool->size) return;
    if (lw < 1 || lh < 1) return;
    for (int Y = y0 < 0 ? 0 : y0; Y < y1 && Y < w->ph; Y++) {
        const uint32_t *src = (const uint32_t *)(b->pool->map + b->off + (size_t)((long)(Y - y0) * b->h / (y1 - y0)) * b->stride);
        uint32_t *dst = w->pixels + (size_t)Y * w->pw;
        for (int X = x0 < 0 ? 0 : x0; X < x1 && X < w->pw; X++) {
            uint32_t p = src[(long)(X - x0) * b->w / (x1 - x0)], a = p >> 24;
            if (!alpha || a == 255) dst[X] = p | 0xFF000000u;
            else if (a) {
                uint32_t d = dst[X], na = 255 - a;
                uint32_t r = (p >> 16 & 255) + (d >> 16 & 255) * na / 255, g = (p >> 8 & 255) + (d >> 8 & 255) * na / 255,
                         bl = (p & 255) + (d & 255) * na / 255;
                dst[X] = 0xFF000000u | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (bl > 255 ? 255 : bl);
            }
        }
    }
}

static void blend_kids(Surface *root, Surface *s, int x, int y) {
    for (int i = 0; i < s->nkids; i++) {
        Surface *k = s->kids[i];
        if (k->shown) blend_buffer(root, k, k->shown, x + k->sub_x, y + k->sub_y);
        blend_kids(root, k, x + k->sub_x, y + k->sub_y);
    }
}

/* The window's picture: its own surface, then its subsurfaces on top (Firefox draws the page in one) */
static void compose(Surface *s) {
    if (!s->open) return;
    if (s->shown) draw_buffer(s, s->shown);
    blend_kids(s, s, -s->geo_x, -s->geo_y);
    c_present(&s->win);
}

static Surface *root_of(Surface *s) {
    for (int n = 0; s->parent && n < 16; n++) s = s->parent;
    return s;
}

static void sub_detach(Surface *s) {
    Surface *p = s->parent;
    int i, k = 0;
    if (!p) return;
    for (i = 0; i < p->nkids; i++) if (p->kids[i] != s) p->kids[k++] = p->kids[i];
    p->nkids = k;
    s->parent = 0;
}

static void window_open(Surface *s, int w, int h) {
    int resizable = s->role == ROLE_TOPLEVEL;
    if (s->c->xwayland && !s->xwin) s->xwin = xwm_window_of(s->id, s->title, sizeof(s->title));
    if (c_window_open(&s->win, w, h, s->title[0] ? s->title : s->c->xwayland ? "X11" : "Linux", resizable ? WINDOW_RESIZABLE : 0) < 0) return;
    s->open = 1;
    if (s->c->pid > 0 && !s->c->xwayland) c_window_for(&s->win, s->c->pid);   /* the dock: Firefox's window is Firefox's */
    for (int i = 0; i < s->c->noutputs; i++) { w_begin(s->c, s->id, 0); w_u32(s->c->outputs[i]); w_end(); }   /* wl_surface.enter */
    if (s->min_w || s->min_h) c_window_min_size(&s->win, s->min_w, s->min_h);
    if (s->fullscreen) c_window_fullscreen(&s->win, 1);
    if (resizable && (s->win.w != w || s->win.h != h)) configure(s, s->win.w, s->win.h);   /* it was made smaller to fit */
}

/* The program's own mouse pointer onto the window under the mouse (Colibri draws it over that window) */
static void cursor_apply(Client *c) {
    Surface *cs = c->cursor ? obj_data(c, c->cursor, T_SURFACE) : 0;
    if (!pointer_at || pointer_at->c != c || !pointer_at->open) return;
    if (c->shape) c_cursor_shape(&pointer_at->win, c->shape - 1);
    else if (cs && cs->cur_px) c_cursor_image(&pointer_at->win, cs->cur_px, cs->cur_w, cs->cur_h, c->cursor_hx, c->cursor_hy);
    else c_cursor_image(&pointer_at->win, 0, 0, 0, 0, 0);
}

/* A pointer surface's new picture: kept in points (a fine buffer, scale 2, is taken every other pixel) */
static void cursor_keep(Surface *s, Buffer *b) {
    int bs = s->scale > 0 ? s->scale : 1, w = b->w / bs, h = b->h / bs;
    if (!b->pool || !b->pool->map || (size_t)b->off + (size_t)b->stride * (size_t)b->h > b->pool->size) return;
    if (w < 1 || h < 1 || w > 64 || h > 64) return;
    free(s->cur_px);
    if (!(s->cur_px = malloc((size_t)w * h * 4))) return;
    for (int y = 0; y < h; y++) {
        const uint32_t *src = (const uint32_t *)(b->pool->map + b->off + (size_t)(y * bs) * b->stride);
        for (int x = 0; x < w; x++) s->cur_px[y * w + x] = b->format == 1 ? src[x * bs] | 0xFF000000u : src[x * bs];
    }
    s->cur_w = w;
    s->cur_h = h;
}

static void release(Buffer *b) {
    if (!b) return;
    w_begin(b->c, b->id, 0); w_end();                 /* wl_buffer.release: the program may draw into it again */
}

static void commit(Surface *s) {
    Buffer *b = s->pending;
    if (s->attached) s->scale = s->pending_scale;
    s->view_w = s->pend_view_w;                         /* (a viewport's size counts from this commit on) */
    s->view_h = s->pend_view_h;
    if (s->role == ROLE_TOPLEVEL && !s->configured) {   /* the first commit: tell it its size (0, 0: its own choice) */
        s->configured = 1;
        configure(s, 0, 0);
    }
    if (s->attached && b && (s->role == ROLE_TOPLEVEL || (s->role == ROLE_NONE && s->c->xwayland))) {
        int w = s->geo_w > 0 ? s->geo_w : pic_w(s, b), h = s->geo_h > 0 ? s->geo_h : pic_h(s, b);
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        if (!s->open) window_open(s, w, h);
        else if (s->win.w != w || s->win.h != h) c_window_resize(&s->win, w, h);
        s->shown = b;
        compose(s);
    } else if (s->attached && b && s->role == ROLE_CURSOR) {   /* a mouse pointer's picture */
        cursor_keep(s, b);
        for (int i = 0; i < MAX_CLIENTS; i++) if (clients[i].used && clients[i].cursor == s->id && &clients[i] == s->c) cursor_apply(s->c);
    } else if (s->attached && s->role == ROLE_SUB) {    /* a part of a window: the window is drawn again */
        s->shown = b;
        compose(root_of(s));
    } else if (s->attached && !b && s->open) {           /* no picture any more: the window goes */
        c_window_close(&s->win);
        s->open = 0;
        s->shown = 0;
        if (pointer_at == s) pointer_at = 0;
        if (keys_at == s) keys_at = 0;
    }
    if (s->attached && b) release(b);
    s->attached = 0;
    s->pending = 0;
    for (int i = 0; i < s->nframes; i++) {              /* "draw the next one now" */
        w_begin(s->c, s->frames[i], 0); w_u32((unsigned)c_millis()); w_end();
        delete_id(s->c, s->frames[i]);
    }
    s->nframes = 0;
}

static void surface_gone(Surface *s) {
    free(s->cur_px);
    s->cur_px = 0;
    if (s->open) c_window_close(&s->win);
    sub_detach(s);
    for (int i = 0; i < s->nkids; i++) s->kids[i]->parent = 0;
    if (pointer_at == s) pointer_at = 0;
    if (keys_at == s) keys_at = 0;
    free(s);
}

static void pool_unref(Pool *p) {
    if (!p || --p->refs > 0) return;
    if (p->map) c_shared_unmap(p->map, p->size);
    if (p->fd >= 0) close(p->fd);
    free(p);
}

/* --- Requests, object by object --------------------------------------------------------------------- */
static void send_globals(Client *c, unsigned registry) {
    for (int i = 0; i < GLOBALS; i++) {
        w_begin(c, registry, 0); w_u32((unsigned)i + 1); w_str(globals[i].name); w_u32((unsigned)globals[i].version); w_end();
    }
}

static void bound(Client *c, unsigned id, int type, int version) {
    if (type == T_SHM) {
        w_begin(c, id, 0); w_u32(0); w_end();           /* ARGB8888 */
        w_begin(c, id, 0); w_u32(1); w_end();           /* XRGB8888 */
    } else if (type == T_SEAT) {
        w_begin(c, id, 0); w_u32(3); w_end();           /* pointer + keyboard */
        if (version >= 2) { w_begin(c, id, 1); w_str("seat0"); w_end(); }
    } else if (type == T_OUTPUT) {
        if (c->noutputs < 8) c->outputs[c->noutputs++] = id;
        w_begin(c, id, 0); w_i32(0); w_i32(0); w_i32(screen.screen_w * 254 / 960); w_i32(screen.screen_h * 254 / 960);
        w_i32(0); w_str("Colibri"); w_str("Screen"); w_i32(0); w_end();                           /* geometry */
        w_begin(c, id, 1); w_u32(3); w_i32(screen.screen_w * c_scale()); w_i32(screen.screen_h * c_scale()); w_i32(60000); w_end();   /* mode: real pixels */
        if (version >= 2) { w_begin(c, id, 3); w_i32(c_scale()); w_end(); }   /* scale: 2 on a fine screen -- programs draw twice
                                                                                  as fine (set_buffer_scale), not blown up and blurry */
        if (version >= 4) {
            w_begin(c, id, 4); w_str("COLIBRI-1"); w_end();
            w_begin(c, id, 5); w_str("Colibri screen"); w_end();
        }
        if (version >= 2) { w_begin(c, id, 2); w_end(); }                                           /* done */
    } else if (type == T_KDE_DECO_MGR) {
        w_begin(c, id, 0); w_u32(2); w_end();           /* default_mode: the server's (Colibri draws the title bar) */
    }
}

/* wp_cursor_shape_device_v1.set_shape: the names (1 default ... 34 zoom_out) -> Colibri's pointers */
static int pointer_by_name(unsigned shape) {
    static const unsigned char map[35] = {
        C_POINTER_ARROW, C_POINTER_ARROW, C_POINTER_ARROW, C_POINTER_ARROW, C_POINTER_HAND, C_POINTER_BUSY, C_POINTER_BUSY,
        C_POINTER_CROSS, C_POINTER_CROSS, C_POINTER_TEXT, C_POINTER_TEXT, C_POINTER_ARROW, C_POINTER_ARROW, C_POINTER_MOVE,
        C_POINTER_ARROW, C_POINTER_ARROW, C_POINTER_HAND, C_POINTER_HAND, C_POINTER_LEFT_RIGHT, C_POINTER_UP_DOWN,
        C_POINTER_DIAGONAL2, C_POINTER_DIAGONAL, C_POINTER_UP_DOWN, C_POINTER_DIAGONAL, C_POINTER_DIAGONAL2,
        C_POINTER_LEFT_RIGHT, C_POINTER_LEFT_RIGHT, C_POINTER_UP_DOWN, C_POINTER_DIAGONAL2, C_POINTER_DIAGONAL,
        C_POINTER_LEFT_RIGHT, C_POINTER_UP_DOWN, C_POINTER_MOVE, C_POINTER_ARROW, C_POINTER_ARROW};
    return shape < 35 ? map[shape] : C_POINTER_ARROW;
}

static void keyboard_new(Client *c, unsigned id, int version) {
    if (c->nkeyboards < 8) c->keyboards[c->nkeyboards++] = id;
    if (keymap_fd >= 0) {
        w_begin(c, id, 0); w_u32(1); w_fd(keymap_fd); w_u32((unsigned)keymap_size); w_end();       /* keymap (xkb v1) */
    }
    if (version >= 4) { w_begin(c, id, 5); w_i32(0); w_i32(0); w_end(); }                         /* repeat: Colibri repeats itself */
    if (keys_at && keys_at->c == c) {
        w_begin(c, id, 1); w_u32(serial++); w_u32(keys_at->id); w_arr(0, 0); w_end();
    }
}

static void list_drop(unsigned *list, int *n, unsigned id) {
    for (int i = 0; i < *n; i++) if (list[i] == id) { list[i] = list[--*n]; return; }
}

static void request(Client *c, unsigned id, int op, R *r) {
    Obj *o = obj_get(c, id);
    if (!o) { if (id >= c->cap || id == 0) protocol_error(c, 1, 0, "no such object"); return; }   /* (a just deleted one: ignore) */
    switch (o->type) {
    case T_DISPLAY:
        if (op == 0) {                                  /* sync(callback) */
            unsigned cb = r_u32(r);
            w_begin(c, cb, 0); w_u32(serial++); w_end();
            delete_id(c, cb);
        } else if (op == 1) {                           /* get_registry */
            unsigned reg = r_u32(r);
            if (obj_new(c, reg, T_REGISTRY, 1, 0)) send_globals(c, reg);
        }
        break;
    case T_REGISTRY:
        if (op == 0) {                                  /* bind(name, interface, version, id) */
            unsigned name = r_u32(r), version, nid;
            const char *iface = r_str(r);
            version = r_u32(r);
            nid = r_u32(r);
            if (r->bad || !name || name > GLOBALS || strcmp(iface, globals[name - 1].name)) { protocol_error(c, id, 0, "bad bind"); return; }
            if (version > (unsigned)globals[name - 1].version) version = (unsigned)globals[name - 1].version;
            if (obj_new(c, nid, globals[name - 1].type, (int)version, 0)) bound(c, nid, globals[name - 1].type, (int)version);
        }
        break;
    case T_COMPOSITOR:
        if (op == 0) {                                  /* create_surface */
            unsigned nid = r_u32(r);
            Surface *s = calloc(1, sizeof(Surface));
            if (!s) return;
            s->c = c; s->id = nid; s->scale = s->pending_scale = 1;
            if (!obj_new(c, nid, T_SURFACE, o->version, s)) free(s);
        } else if (op == 1) obj_new(c, r_u32(r), T_REGION, 1, 0);
        break;
    case T_REGION:
        if (op == 0) delete_id(c, id);
        break;
    case T_SURFACE: {
        Surface *s = o->data;
        switch (op) {
        case 0: surface_gone(s); delete_id(c, id); break;                          /* destroy */
        case 1: {                                                                  /* attach(buffer, x, y) */
            unsigned b = r_u32(r);
            s->pending = b ? obj_data(c, b, T_BUFFER) : 0;
            s->attached = 1;
            break;
        }
        case 3: {                                                                  /* frame(callback) */
            unsigned cb = r_u32(r);
            if (s->nframes < 32 && obj_new(c, cb, T_CALLBACK, 1, 0)) s->frames[s->nframes++] = cb;
            break;
        }
        case 6: commit(s); break;
        case 8: s->pending_scale = r_i32(r); break;                                /* set_buffer_scale */
        default: break;                                                            /* damage, regions, transform, offset */
        }
        break;
    }
    case T_SHM:
        if (op == 0) {                                  /* create_pool(id, fd, size) */
            unsigned nid = r_u32(r);
            int fd = r_fd(r), size = r_i32(r);
            Pool *p = calloc(1, sizeof(Pool));
            if (r->bad || !p || size <= 0) { if (fd >= 0) close(fd); free(p); protocol_error(c, id, 0, "bad pool"); return; }
            p->fd = fd; p->size = (size_t)size; p->refs = 1;
            p->map = c_shared_map(fd, p->size);
            if (!p->map) { pool_unref(p); protocol_error(c, id, 2, "the memory could not be mapped"); return; }
            obj_new(c, nid, T_POOL, 1, p);
        } else if (op == 1) delete_id(c, id);
        break;
    case T_POOL: {
        Pool *p = o->data;
        if (op == 0) {                                  /* create_buffer(id, offset, width, height, stride, format) */
            Buffer *b = calloc(1, sizeof(Buffer));
            if (!b) return;
            b->c = c; b->id = r_u32(r); b->off = r_i32(r); b->w = r_i32(r); b->h = r_i32(r); b->stride = r_i32(r); b->format = r_i32(r);
            if (b->w <= 0 || b->h <= 0 || b->stride < b->w * 4 || b->off < 0) { free(b); protocol_error(c, id, 0, "bad buffer"); return; }
            b->pool = p;
            p->refs++;
            obj_new(c, b->id, T_BUFFER, 1, b);
        } else if (op == 1) { pool_unref(p); delete_id(c, id); }
        else if (op == 2) {                             /* resize(size): it only grows */
            int size = r_i32(r);
            if (size > (int)p->size) {
                unsigned char *m = c_shared_map(p->fd, (size_t)size);
                if (m) { c_shared_unmap(p->map, p->size); p->map = m; p->size = (size_t)size; }
            }
        }
        break;
    }
    case T_BUFFER:
        if (op == 0) {                                  /* destroy */
            Buffer *b = o->data;
            for (unsigned k = 1; k < c->cap; k++)       /* (no surface may point at it any more) */
                if (c->obj[k].type == T_SURFACE) {
                    Surface *s = c->obj[k].data;
                    if (s->pending == b) s->pending = 0;
                    if (s->shown == b) s->shown = 0;
                }
            pool_unref(b->pool);
            free(b);
            delete_id(c, id);
        }
        break;
    case T_SEAT:
        if (op == 0) {
            unsigned nid = r_u32(r);
            if (obj_new(c, nid, T_POINTER, o->version, 0) && c->npointers < 8) c->pointers[c->npointers++] = nid;
        } else if (op == 1) {
            unsigned nid = r_u32(r);
            if (obj_new(c, nid, T_KEYBOARD, o->version, 0)) keyboard_new(c, nid, o->version);
        } else if (op == 2) obj_new(c, r_u32(r), T_TOUCH, o->version, 0);
        else if (op == 3) delete_id(c, id);
        break;
    case T_POINTER:
        if (op == 0) {                                  /* set_cursor(serial, surface, x, y) */
            unsigned sid;
            Surface *cs;
            r_u32(r);
            sid = r_u32(r);
            cs = sid ? obj_data(c, sid, T_SURFACE) : 0;
            if (cs && cs->role == ROLE_NONE) cs->role = ROLE_CURSOR;
            c->cursor = sid;
            c->shape = 0;
            c->cursor_hx = r_i32(r);
            c->cursor_hy = r_i32(r);
            if (pointer_at && pointer_at->c == c) {     /* no picture: it hides the mouse (games). Not for X11: Xwayland
                                                           says "none" for every window without a pointer of its own */
                pointer_at->hide_cursor = !sid && !c->xwayland;
                c_cursor_show(!pointer_at->hide_cursor);
                cursor_apply(c);
            }
        } else if (op == 1) { list_drop(c->pointers, &c->npointers, id); delete_id(c, id); }
        break;
    case T_KEYBOARD:
        if (op == 0) { list_drop(c->keyboards, &c->nkeyboards, id); delete_id(c, id); }
        break;
    case T_TOUCH:
    case T_OUTPUT:
        if (op == 0 && o->type == T_OUTPUT) list_drop(c->outputs, &c->noutputs, id);
        if (op == 0) delete_id(c, id);
        break;
    case T_XDG_WM:
        if (op == 0) delete_id(c, id);
        else if (op == 1) obj_new(c, r_u32(r), T_POSITIONER, 1, 0);
        else if (op == 2) {                             /* get_xdg_surface(id, surface) */
            unsigned nid = r_u32(r), sid = r_u32(r);
            Surface *s = obj_data(c, sid, T_SURFACE);
            if (!s) { protocol_error(c, id, 0, "no surface"); return; }
            s->xdg = nid;
            obj_new(c, nid, T_XDG_SURFACE, o->version, s);
        }
        break;
    case T_POSITIONER:
        if (op == 0) delete_id(c, id);
        break;
    case T_XDG_SURFACE: {
        Surface *s = o->data;
        if (op == 0) { s->xdg = 0; delete_id(c, id); }
        else if (op == 1) {                             /* get_toplevel */
            unsigned nid = r_u32(r);
            s->role = ROLE_TOPLEVEL;
            s->top = nid;
            obj_new(c, nid, T_TOPLEVEL, o->version, s);
        } else if (op == 2) {                           /* get_popup: (menus: not shown yet) */
            unsigned nid = r_u32(r);
            s->role = ROLE_POPUP;
            obj_new(c, nid, T_POPUP, o->version, s);
            w_begin(c, nid, 0); w_i32(0); w_i32(0); w_i32(1); w_i32(1); w_end();
            w_begin(c, s->xdg, 0); w_u32(serial++); w_end();
        }
        else if (op == 3) {                             /* set_window_geometry(x, y, w, h): the window without its shadow */
            s->geo_x = r_i32(r); s->geo_y = r_i32(r); s->geo_w = r_i32(r); s->geo_h = r_i32(r);
            if (s->geo_w <= 0 || s->geo_h <= 0) s->geo_x = s->geo_y = s->geo_w = s->geo_h = 0;
        }
        break;                                          /* (ack_configure) */
    }
    case T_TOPLEVEL: {
        Surface *s = o->data;
        switch (op) {
        case 0: s->top = 0; if (s->open) { c_window_close(&s->win); s->open = 0; } s->role = ROLE_NONE; delete_id(c, id); break;
        case 2: {                                       /* set_title */
            const char *t = r_str(r);
            snprintf(s->title, sizeof(s->title), "%s", t);
            if (s->open) c_window_title(&s->win, s->title);
            break;
        }
        case 8: s->min_w = r_i32(r); s->min_h = r_i32(r); if (s->open) c_window_min_size(&s->win, s->min_w, s->min_h); break;
        case 11: s->fullscreen = 1; if (s->open) c_window_fullscreen(&s->win, 1); else configure(s, screen.screen_w, screen.screen_h); break;
        case 12: s->fullscreen = 0; if (s->open) c_window_fullscreen(&s->win, 0); break;
        default: break;                                 /* parent, app id, menu, move, resize, max size, (un)maximize, minimize */
        }
        break;
    }
    case T_POPUP:
        if (op == 0) { Surface *s = o->data; s->role = ROLE_NONE; delete_id(c, id); }
        break;
    case T_DECO_MGR:
        if (op == 0) delete_id(c, id);
        else if (op == 1) {                             /* get_toplevel_decoration: Colibri draws the title bar */
            unsigned nid = r_u32(r);
            if (obj_new(c, nid, T_DECO, 1, 0)) { w_begin(c, nid, 0); w_u32(2); w_end(); }
        }
        break;
    case T_SHAPE_MGR:
        if (op == 0) delete_id(c, id);
        else if (op == 1 || op == 2) obj_new(c, r_u32(r), T_SHAPE_DEV, 1, 0);   /* get_pointer / get_tablet_tool_v2 */
        break;
    case T_SHAPE_DEV:
        if (op == 0) delete_id(c, id);
        else if (op == 1) {                             /* set_shape(serial, shape) */
            r_u32(r);
            c->shape = pointer_by_name(r_u32(r)) + 1;
            c->cursor = 0;
            if (pointer_at && pointer_at->c == c) {
                pointer_at->hide_cursor = 0;
                c_cursor_show(1);
                cursor_apply(c);
            }
        }
        break;
    case T_KDE_DECO_MGR:
        if (op == 0) {                                  /* create(id, surface) */
            unsigned nid = r_u32(r);
            if (obj_new(c, nid, T_KDE_DECO, 1, 0)) { w_begin(c, nid, 0); w_u32(2); w_end(); }   /* mode: the server's */
        }
        break;
    case T_KDE_DECO:
        if (op == 0) delete_id(c, id);                  /* release */
        else if (op == 1) { r_u32(r); w_begin(c, id, 0); w_u32(2); w_end(); }   /* request_mode: still ours */
        break;
    case T_DECO:
        if (op == 0) delete_id(c, id);
        else if (op == 1 || op == 2) { w_begin(c, id, 0); w_u32(2); w_end(); }   /* (asked for its own: still ours) */
        break;
    case T_SUBCOMP:
        if (op == 0) delete_id(c, id);
        else if (op == 1) {                             /* get_subsurface(id, surface, parent): a part of parent's picture */
            unsigned nid = r_u32(r), sid = r_u32(r), pid = r_u32(r);
            Surface *s = obj_data(c, sid, T_SURFACE), *p = obj_data(c, pid, T_SURFACE);
            if (!s || !p || s == p || s->parent || p->nkids == 16) { protocol_error(c, id, 0, "bad subsurface"); return; }
            s->role = ROLE_SUB;
            s->parent = p;
            p->kids[p->nkids++] = s;                    /* (on top of its siblings) */
            obj_new(c, nid, T_SUBSURFACE, 1, s);
        }
        break;
    case T_SUBSURFACE: {
        Surface *s = o->data, *p = s ? s->parent : 0;
        if (op == 0) {                                  /* destroy: no longer part of the picture */
            if (s) { Surface *root = root_of(s); sub_detach(s); s->role = ROLE_NONE; compose(root); }
            delete_id(c, id);
        } else if (op == 1 && s) {                      /* set_position(x, y) (in the parent's units) */
            s->sub_x = r_i32(r);
            s->sub_y = r_i32(r);
        } else if ((op == 2 || op == 3) && p) {         /* place_above / place_below(sibling or the parent) */
            Surface *other = obj_data(c, r_u32(r), T_SURFACE);
            int at = -1, k = 0;
            Surface *list[16];
            for (int i = 0; i < p->nkids; i++) if (p->kids[i] != s) list[k++] = p->kids[i];
            if (other == p) at = op == 2 ? 0 : 0;       /* (just above the parent = at the bottom) */
            else for (int i = 0; i < k; i++) if (list[i] == other) at = op == 2 ? i + 1 : i;
            if (at < 0) break;
            for (int i = k; i > at; i--) list[i] = list[i - 1];
            list[at] = s;
            memcpy(p->kids, list, sizeof(Surface *) * (size_t)(k + 1));
        }                                               /* set_sync / set_desync: every commit is drawn at once */
        break;
    }
    case T_VIEWPORTER:
        if (op == 0) delete_id(c, id);
        else if (op == 1) {                             /* get_viewport(id, surface): it says the size the picture is shown at */
            unsigned nid = r_u32(r), sid = r_u32(r);
            if (!obj_data(c, sid, T_SURFACE)) { protocol_error(c, id, 0, "no such surface"); return; }
            obj_new(c, nid, T_VIEWPORT, 1, (void *)(uintptr_t)sid);    /* (the surface by its id: it may go first) */
        }
        break;
    case T_VIEWPORT: {
        Surface *s = obj_data(c, (unsigned)(uintptr_t)o->data, T_SURFACE);
        if (op == 0) {                                  /* destroy: the buffer's own size again */
            if (s) s->pend_view_w = s->pend_view_h = 0;
            delete_id(c, id);
        } else if (op == 2 && s) {                      /* set_destination(w, h); -1, -1: none */
            int w = r_i32(r), h = r_i32(r);
            s->pend_view_w = w > 0 ? w : 0;
            s->pend_view_h = h > 0 ? h : 0;
        }                                               /* set_source (a part of the buffer): the whole one is shown */
        break;
    }
    case T_DATA_SOURCE:
        if (op == 0) {                                  /* offer(mime): remember the best kind of text */
            DataSource *d = o->data;
            const char *mime = r_str(r);
            for (int k = 0; d && k < 5; k++)
                if (!strcmp(mime, text_mimes[k]) && (!d->text || k < d->text - 1)) { d->text = k + 1; snprintf(d->mime, sizeof(d->mime), "%s", mime); }
        } else if (op == 1) { free(o->data); delete_id(c, id); }
        break;
    case T_DATA_MGR:
        if (op == 0) {
            unsigned nid = r_u32(r);
            DataSource *d = calloc(1, sizeof(DataSource));
            if (!d || !obj_new(c, nid, T_DATA_SOURCE, o->version, d)) free(d);
        } else if (op == 1) {
            unsigned nid = r_u32(r);
            if (obj_new(c, nid, T_DATA_DEVICE, o->version, 0) && c->ndatadevs < 8) c->datadevs[c->ndatadevs++] = nid;
            if (keys_at && keys_at->c == c) selection_offer(c);   /* (it has the keyboard already) */
        }
        break;
    case T_DATA_DEVICE:
        if (op == 1) { selection_from(c, r_u32(r)); r_u32(r); }        /* set_selection(source, serial): it copied */
        else if (op == 2) { list_drop(c->datadevs, &c->ndatadevs, id); delete_id(c, id); }
        break;
    case T_DATA_OFFER:
        if (op == 1) {                                  /* receive(mime, fd): the text into its pipe */
            size_t n = 0;
            int fd;
            char *t;
            r_str(r);
            fd = r_fd(r);
            if (fd < 0) break;
            t = c_paste_text(&n);
            if (t && n) xfer_add(fd, 1, t, n);
            else { free(t); close(fd); }
        } else if (op == 2) delete_id(c, id);           /* destroy */
        break;
    default:
        break;
    }
}

/* --- The clipboard ---------------------------------------------------------------------------------
   Colibri's clipboard (c_copy_text / c_paste_text) is the one clipboard for every program, Linux ones too.
   Copying in a Linux program (wl_data_device.set_selection): Colibri asks it for the text through a pipe
   (wl_data_source.send) and puts what comes into Colibri's clipboard. Pasting: when a window of a Linux
   program gets the keyboard, it is offered what Colibri's clipboard holds (wl_data_offer) and gets it
   through a pipe it hands over (receive). Text only, for now. Each pipe is waited on in the main loop. */
#define XFERS 8
static struct { int fd, out; char *buf; size_t n, at, cap; } xfers[XFERS];   /* out: to a program (paste), else from it */

static void xfer_add(int fd, int out, char *buf, size_t n) {
    for (int i = 0; i < XFERS; i++)
        if (!xfers[i].buf && !xfers[i].fd) {
            fcntl(fd, F_SETFL, O_NONBLOCK);
            xfers[i].fd = fd; xfers[i].out = out; xfers[i].buf = buf; xfers[i].n = n; xfers[i].at = 0; xfers[i].cap = n;
            return;
        }
    close(fd);
    free(buf);
}
static void xfer_end(int i) {
    if (!xfers[i].out && xfers[i].n) c_copy_text(xfers[i].buf, xfers[i].n);   /* copied in a Linux program */
    close(xfers[i].fd);
    free(xfers[i].buf);
    memset(&xfers[i], 0, sizeof(xfers[i]));
}
static void xfer_work(int i) {
    if (xfers[i].out) {
        long r = write(xfers[i].fd, xfers[i].buf + xfers[i].at, xfers[i].n - xfers[i].at);
        if (r > 0) xfers[i].at += (size_t)r;
        if (r < 0 && errno != EAGAIN) { xfer_end(i); return; }
        if (xfers[i].at >= xfers[i].n) xfer_end(i);
        return;
    }
    for (;;) {
        long r;
        if (xfers[i].n + 4096 > xfers[i].cap) {
            size_t cap = xfers[i].cap ? xfers[i].cap * 2 : 16384;
            char *b = cap <= C_CLIPBOARD_MAX ? realloc(xfers[i].buf, cap) : 0;
            if (!b) { xfer_end(i); return; }
            xfers[i].buf = b; xfers[i].cap = cap;
        }
        r = read(xfers[i].fd, xfers[i].buf + xfers[i].n, xfers[i].cap - xfers[i].n);
        if (r > 0) { xfers[i].n += (size_t)r; continue; }
        if (r < 0 && errno == EAGAIN) return;
        xfer_end(i);                                    /* the end (or broken): what came is copied */
        return;
    }
}

/* a program copied (set_selection): ask its source for text */
static void selection_from(Client *c, unsigned src) {
    DataSource *d = src ? obj_data(c, src, T_DATA_SOURCE) : 0;
    int fds[2];
    if (!d || !d->text || pipe(fds) < 0) return;
    w_begin(c, src, 1); w_str(d->mime); w_fd_close(fds[1]); w_end();          /* wl_data_source.send */
    xfer_add(fds[0], 0, 0, 0);
}

/* the keyboard came to this program: offer it what Colibri's clipboard holds */
static void selection_offer(Client *c) {
    size_t n = 0;
    char *t = c_paste_text(&n);
    int has = t && n;
    free(t);
    for (int i = 0; i < c->ndatadevs; i++) {
        unsigned dev = c->datadevs[i], offer = has ? sobj_new(c, T_DATA_OFFER, 0) : 0;
        if (offer) {
            w_begin(c, dev, 0); w_u32(offer); w_end();                               /* data_offer (new id) */
            for (int k = 0; k < 3; k++) { w_begin(c, offer, 0); w_str(text_mimes[k]); w_end(); }   /* offer */
        }
        w_begin(c, dev, 5); w_u32(offer); w_end();                                   /* selection */
    }
}

/* --- Connections ---------------------------------------------------------------------------------- */
static void client_drop(Client *c) {
    for (unsigned id = 1; id < c->cap; id++) {
        Obj *o = &c->obj[id];
        if (o->type == T_SURFACE) surface_gone(o->data);
        else if (o->type == T_POOL) pool_unref(o->data);
        else if (o->type == T_BUFFER) { pool_unref(((Buffer *)o->data)->pool); free(o->data); }
        else if (o->type == T_DATA_SOURCE) free(o->data);   /* (what it offered to copy) */
    }
    for (int i = 0; i < c->nfds; i++) close(c->fds[i]);
    free(c->obj);
    close(c->fd);
    memset(c, 0, sizeof(*c));
}

static int program_path(int pid, char *out, int max) {     /* which program is at the other end */
    static CProcess list[64];
    int n = c_processes(list, 64);
    for (int i = 0; i < n; i++) if (list[i].pid == pid) { snprintf(out, (size_t)max, "%s", list[i].path); return 1; }
    return 0;
}

static void client_new(int fd) {
    int cred[3] = {0, 0, 0};
    unsigned len = 12;
    char exe[96] = "a program";
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (!clients[i].used) {
            Client *c = &clients[i];
            memset(c, 0, sizeof(*c));
            c->used = 1;
            c->fd = fd;
            if (c_syscall(NR_GETSOCKOPT, fd, 1, 17 /* SO_PEERCRED */, (long)cred, (long)&len) == 0) c->pid = cred[0];
            if (program_path(c->pid, exe, sizeof(exe)) && strstr(exe, "Xwayland")) c->xwayland = 1;
            if (c->xwayland) xwm_start();               /* X11 programs: their window manager (xwm.c) */
            obj_new(c, 1, T_DISPLAY, 1, 0);
            return;
        }
    close(fd);                                          /* too many */
}

static void client_read(Client *c) {
    unsigned char ctl[16 + 4 * 16 + 8];
    IoVec v = {c->in + c->in_n, sizeof(c->in) - (unsigned long)c->in_n};
    MsgHdr m;
    long n;
    int at = 0;
    memset(&m, 0, sizeof(m));
    m.iov = &v;
    m.iovlen = 1;
    m.control = ctl;
    m.controllen = sizeof(ctl);
    n = c_syscall(NR_RECVMSG, c->fd, (long)&m, 0x40000000 /* MSG_CMSG_CLOEXEC */ | 0x40, 0, 0);
    if (n == -E_AGAIN) return;
    if (n <= 0) { c->gone = 1; return; }
    if (m.controllen >= 16 && *(int *)(ctl + 8) == 1 && *(int *)(ctl + 12) == 1) {
        int k = (int)((*(unsigned long *)ctl - 16) / 4);
        for (int i = 0; i < k; i++) {
            int fd = *(int *)(ctl + 16 + 4 * i);
            if (c->nfds < MAX_FDS) c->fds[c->nfds++] = fd;
            else close(fd);
        }
    }
    c->in_n += (int)n;
    while (c->in_n - at >= 8 && !c->gone) {
        unsigned id, word, size;
        R r;
        memcpy(&id, c->in + at, 4);
        memcpy(&word, c->in + at + 4, 4);
        size = word >> 16;
        if (size < 8 || (size & 3)) { protocol_error(c, 1, 1, "bad message"); break; }
        if ((int)size > c->in_n - at) break;
        r.p = c->in + at + 8; r.end = c->in + at + size; r.c = c; r.bad = 0;
        request(c, id, (int)(word & 0xFFFF), &r);
        at += (int)size;
    }
    if (at) { memmove(c->in, c->in + at, (size_t)(c->in_n - at)); c->in_n -= at; }
}

/* --- Mouse and keys ------------------------------------------------------------------------------- */
static unsigned now_ms(void) { return (unsigned)c_millis(); }

static void pointer_enter(Surface *s, int x, int y) {
    if (pointer_at == s) return;
    if (pointer_at && pointer_at->c->used)
        for (int i = 0; i < pointer_at->c->npointers; i++) {
            w_begin(pointer_at->c, pointer_at->c->pointers[i], 1); w_u32(serial++); w_u32(pointer_at->id); w_end();
            if (obj_get(pointer_at->c, pointer_at->c->pointers[i])->version >= 5) { w_begin(pointer_at->c, pointer_at->c->pointers[i], 5); w_end(); }
        }
    pointer_at = s;
    c_cursor_show(!s || !s->hide_cursor);               /* (the mouse left our windows: it is everyone's again) */
    if (!s) return;
    cursor_apply(s->c);                                 /* its program's own pointer over this window too */
    for (int i = 0; i < s->c->npointers; i++) {
        w_begin(s->c, s->c->pointers[i], 0); w_u32(serial++); w_u32(s->id); w_i32((x + s->geo_x) * 256); w_i32((y + s->geo_y) * 256); w_end();
        if (obj_get(s->c, s->c->pointers[i])->version >= 5) { w_begin(s->c, s->c->pointers[i], 5); w_end(); }
    }
}

static void pointer_event(Surface *s, const CEvent *e) {
    Client *c = s->c;
    pointer_enter(s, e->x, e->y);
    for (int i = 0; i < c->npointers; i++) {
        unsigned p = c->pointers[i];
        int v = obj_get(c, p)->version;
        if (e->type == EV_WHEEL) {
            if (v >= 5) { w_begin(c, p, 6); w_u32(0); w_end(); }                     /* axis_source: wheel */
            if (v >= 5 && v < 8) { w_begin(c, p, 8); w_u32(0); w_i32(-e->wheel); w_end(); }   /* axis_discrete */
            w_begin(c, p, 4); w_u32(now_ms()); w_u32(0); w_i32(-e->wheel * 15 * 256); w_end();   /* (15 a notch, as on Linux) */
        } else {
            w_begin(c, p, 2); w_u32(now_ms()); w_i32((e->x + s->geo_x) * 256); w_i32((e->y + s->geo_y) * 256); w_end();   /* motion */
            if (e->type != EV_MOUSE_MOVE || e->buttons != buttons_now) {
                static const unsigned code[3] = {0x110, 0x111, 0x112};                   /* BTN_LEFT, RIGHT, MIDDLE */
                for (int k = 0; k < 3; k++)
                    if (((e->buttons ^ buttons_now) >> k) & 1) {
                        w_begin(c, p, 3); w_u32(serial++); w_u32(now_ms()); w_u32(code[k]); w_u32((e->buttons >> k) & 1); w_end();
                    }
            }
        }
        if (v >= 5) { w_begin(c, p, 5); w_end(); }                                    /* frame */
    }
    if (e->type != EV_WHEEL) buttons_now = e->buttons;
}

/* Keys of a US keyboard (Linux key numbers), and German letters on keys of their own (F13 ...: the keymap) */
static int key_code(int ch, int *shift) {
    static const char plain[] = "\0" "\x1b" "1234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./";
    static const char shifted[] = "\0\0!@#$%^&*()_+\0\0QWERTYUIOP{}\0\0ASDFGHJKL:\"~\0|ZXCVBNM<>?";
    static const struct { int key, code; } special[] = {
        {K_ESC, 1}, {K_ENTER, 28}, {K_BACKSPACE, 14}, {K_TAB, 15}, {K_LEFT, 105}, {K_RIGHT, 106}, {K_UP, 103},
        {K_DOWN, 108}, {K_DELETE, 111}, {K_HOME, 102}, {K_END, 107}, {K_PAGE_UP, 104}, {K_PAGE_DOWN, 109},
        {K_F1, 59}, {K_F2, 60}, {K_F3, 61}, {K_F4, 62}, {K_F5, 63}, {K_F6, 64}, {K_F7, 65}, {K_F8, 66},
        {K_F9, 67}, {K_F10, 68}, {K_F11, 87}, {K_F12, 88}, {' ', 57}, {'\n', 28}, {'\r', 28},
        {0xE4, 183}, {0xC4, 183}, {0xF6, 184}, {0xD6, 184}, {0xFC, 185}, {0xDC, 185}, {0xDF, 186}, {0x20AC, 187},
        {0xB0, 188}, {0xA7, 189}, {0xB4, 190}, {0xB5, 191}, {0xB2, 192}, {0xB3, 193},
    };
    *shift = 0;
    for (unsigned i = 0; i < sizeof(special) / sizeof(special[0]); i++)
        if (special[i].key == ch) { *shift = ch == 0xC4 || ch == 0xD6 || ch == 0xDC; return special[i].code; }
    if (ch > 0 && ch < 128) {
        for (int i = 1; i < (int)sizeof(plain); i++) if (plain[i] == ch) return i;
        for (int i = 1; i < (int)sizeof(shifted); i++) if (shifted[i] == ch) { *shift = 1; return i; }
    }
    return 0;
}

static void send_mods(Client *c, int mods) {
    unsigned m = (mods & MOD_SHIFT ? 1 : 0) | (mods & MOD_CTRL ? 4 : 0) | (mods & MOD_ALT ? 8 : 0);
    for (int i = 0; i < c->nkeyboards; i++) {
        w_begin(c, c->keyboards[i], 4); w_u32(serial++); w_u32(m); w_u32(0); w_u32(0); w_u32(0); w_end();
    }
}

static void keys_to(Surface *s) {
    if (keys_at == s) return;
    if (keys_at && keys_at->c->used)
        for (int i = 0; i < keys_at->c->nkeyboards; i++) { w_begin(keys_at->c, keys_at->c->keyboards[i], 2); w_u32(serial++); w_u32(keys_at->id); w_end(); }
    keys_at = s;
    if (s) {
        selection_offer(s->c);                          /* (before the keys come: what it may paste) */
        for (int i = 0; i < s->c->nkeyboards; i++) { w_begin(s->c, s->c->keyboards[i], 1); w_u32(serial++); w_u32(s->id); w_arr(0, 0); w_end(); }
        send_mods(s->c, 0);
    }
}

static void key_event(Surface *s, const CEvent *e) {
    int shift, code = key_code(e->key, &shift), down = e->type == EV_KEY, mods;
    Client *c = s->c;
    keys_to(s);
    if (!code) return;
    /* A character: Shift exactly as the US key needs it, whatever was held on this keyboard ("/" is
       Shift+7 on a German one, but the US "/" key without Shift: with it, it would be "?").
       Other keys (arrows, Tab, F1 ...) keep the Shift that is held (Shift+Tab, selecting with Shift). */
    mods = e->key >= 0x20 && e->key != 0x7F && (e->key < K_ESC || e->key > 0x1FF)       /* (K_ESC ... : special keys) */
         ? (e->mods & ~MOD_SHIFT) | (shift ? MOD_SHIFT : 0) : e->mods | (shift ? MOD_SHIFT : 0);
    if (mods != e->mods) send_mods(c, mods);
    for (int i = 0; i < c->nkeyboards; i++) {
        w_begin(c, c->keyboards[i], 3); w_u32(serial++); w_u32(now_ms()); w_u32((unsigned)code); w_u32((unsigned)down); w_end();
    }
    if (mods != e->mods) send_mods(c, e->mods);
}

static void mods_event(Surface *s, const CEvent *e) {
    static int held;
    static const struct { int mod, code; } keys[] = {{MOD_SHIFT, 42}, {MOD_CTRL, 29}, {MOD_ALT, 56}};
    Client *c = s->c;
    keys_to(s);
    for (int k = 0; k < 3; k++)                         /* Shift, Ctrl, Alt as keys of their own (games ask for them) */
        if ((held ^ e->mods) & keys[k].mod)
            for (int i = 0; i < c->nkeyboards; i++) {
                w_begin(c, c->keyboards[i], 3); w_u32(serial++); w_u32(now_ms()); w_u32((unsigned)keys[k].code); w_u32(e->mods & keys[k].mod ? 1 : 0); w_end();
            }
    held = e->mods;
    send_mods(c, e->mods);
}

static void window_event(const CEvent *e) {
    Surface *s = surface_of_window(e->window);
    if (!s) return;
    switch (e->type) {
    case EV_MOUSE_MOVE: case EV_MOUSE_DOWN: case EV_MOUSE_UP: case EV_RIGHT_CLICK: case EV_WHEEL:
        if (e->x == C_MOUSE_GONE) { pointer_enter(0, 0, 0); break; }
        pointer_event(s, e);
        break;
    case EV_KEY: case EV_KEY_UP: key_event(s, e); break;
    case EV_MODS: mods_event(s, e); break;
    case EV_FOCUS:
        keys_to(e->x ? s : keys_at == s ? 0 : keys_at);
        if (e->x && s->xwin) xwm_focus(s->xwin);
        break;
    case EV_CLOSE:
        if (s->top) { w_begin(s->c, s->top, 1); w_end(); }        /* xdg_toplevel.close: the program decides */
        else if (s->xwin) xwm_close(s->xwin);
        break;
    case EV_RESIZE:
        c_window_resize(&s->win, e->x, e->y);
        compose(s);
        if (s->role == ROLE_TOPLEVEL) configure(s, e->x, e->y);
        break;
    case EV_REDRAW:
        compose(s);
        break;
    default: break;
    }
}

/* --- Start ---------------------------------------------------------------------------------------- */
/* The keyboard for the programs: a US keyboard, and the German letters on F13 ... F24 (key_code) */
static const char keymap_text[] =
    "xkb_keymap {\n"
    " xkb_keycodes { include \"evdev+aliases(qwerty)\" };\n"
    " xkb_types { include \"complete\" };\n"
    " xkb_compat { include \"complete\" };\n"
    " xkb_symbols { include \"pc+us+inet(evdev)\"\n"
    "  key <FK13> { [ adiaeresis, Adiaeresis ] };\n"
    "  key <FK14> { [ odiaeresis, Odiaeresis ] };\n"
    "  key <FK15> { [ udiaeresis, Udiaeresis ] };\n"
    "  key <FK16> { [ ssharp ] };\n"
    "  key <FK17> { [ EuroSign ] };\n"
    "  key <FK18> { [ degree ] };\n"
    "  key <FK19> { [ section ] };\n"
    "  key <FK20> { [ acute ] };\n"
    "  key <FK21> { [ mu ] };\n"
    "  key <FK22> { [ twosuperior ] };\n"
    "  key <FK23> { [ threesuperior ] };\n"
    " };\n"
    "};\n";

static void keymap_make(void) {
    void *p;
    keymap_size = sizeof(keymap_text);                  /* (with its 0 at the end) */
    if ((keymap_fd = c_shared_make(keymap_size)) < 0) return;
    if (!(p = c_shared_map(keymap_fd, keymap_size))) { close(keymap_fd); keymap_fd = -1; return; }
    memcpy(p, keymap_text, keymap_size);
}

static int listen_make(const char *path) {
    struct { unsigned short family; char path[108]; } a;
    int fd = (int)c_syscall(NR_SOCKET, 1 /* AF_UNIX */, 1 /* SOCK_STREAM */ | 0x800 /* NONBLOCK */ | 0x80000 /* CLOEXEC */, 0, 0, 0);
    long len;
    if (fd < 0) return -1;
    memset(&a, 0, sizeof(a));
    a.family = 1;
    snprintf(a.path, sizeof(a.path), "%s", path);
    len = 2 + (long)strlen(path) + 1;
    if (c_syscall(NR_BIND, fd, (long)&a, len, 0, 0) < 0 || c_syscall(NR_LISTEN, fd, 16, 0, 0, 0) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}



int main(void) {
    c_sysinfo(&screen);
    mkdir("/tmp", 0755);
    mkdir(SOCKET_DIR, 0700);
    keymap_make();
    listen_fd = listen_make(SOCKET_PATH);
    event_fd = c_event_fd();
    if (listen_fd < 0 || event_fd < 0) { say("could not listen on %s", SOCKET_PATH, 0); return 1; }
    c_keep_on_broken_pipe();
    for (;;) {
        PollFd p[3 + MAX_CLIENTS + XFERS];
        int n = 0, who[MAX_CLIENTS], first, xw = -1, xf[XFERS], nx = 0;
        CEvent e;
        p[n].fd = event_fd; p[n].events = POLLIN; p[n++].revents = 0;
        p[n].fd = listen_fd; p[n].events = POLLIN; p[n++].revents = 0;
        if (xwm_fd() >= 0) { xw = n; p[n].fd = xwm_fd(); p[n].events = POLLIN | (xwm_wants_out() ? POLLOUT : 0); p[n++].revents = 0; }
        first = n;
        for (int i = 0; i < MAX_CLIENTS; i++)
            if (clients[i].used) {
                who[n - first] = i;
                p[n].fd = clients[i].fd;
                p[n].events = POLLIN | (clients[i].out_n ? POLLOUT : 0);
                p[n++].revents = 0;
            }
        int cend = n;                                   /* (the clients end here) */
        for (int i = 0; i < XFERS; i++)                 /* the clipboard's pipes */
            if (xfers[i].fd) { xf[nx++] = i; p[n].fd = xfers[i].fd; p[n].events = xfers[i].out ? POLLOUT : POLLIN; p[n++].revents = 0; }
        if (c_syscall(NR_POLL, (long)p, n, -1, 0, 0) < 0) continue;
        for (int k = 0; k < nx; k++)
            if (p[n - nx + k].revents) xfer_work(xf[k]);
        while (c_event(&e, 0)) window_event(&e);
        if (xw >= 0 && (p[xw].revents & (POLLIN | POLLHUP | POLLERR))) xwm_read();
        else if (xw >= 0 && (p[xw].revents & POLLOUT)) xwm_write();
        if (p[1].revents & POLLIN)
            for (;;) {
                long fd = c_syscall(NR_ACCEPT4, listen_fd, 0, 0, 0x800 | 0x80000, 0);
                if (fd < 0) break;
                client_new((int)fd);
            }
        for (int k = first; k < cend; k++) {
            Client *c = &clients[who[k - first]];
            if (!c->used) continue;
            if (p[k].revents & POLLIN) client_read(c);
            else if (p[k].revents & (POLLHUP | POLLERR)) c->gone = 1;
        }
        for (int i = 0; i < MAX_CLIENTS; i++) {
            Client *c = &clients[i];
            if (!c->used) continue;
            if (c->out_n && !c->gone) flush(c);
            if (c->gone) client_drop(c);
        }
    }
}

/* --- X11 windows (xwm.c tells) -------------------------------------------------------------------- */
static Surface *xwayland_surface(unsigned id) {
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i].used && clients[i].xwayland) return obj_data(&clients[i], id, T_SURFACE);
    return 0;
}
void wl_xwindow_paired(unsigned surface, unsigned win, const char *title) {
    Surface *s = xwayland_surface(surface);
    if (!s) return;                                     /* (its picture comes later: window_open asks) */
    s->xwin = win;
    if (title[0]) wl_xwindow_title(surface, title);
}
void wl_xwindow_title(unsigned surface, const char *title) {
    Surface *s = xwayland_surface(surface);
    if (!s) return;
    snprintf(s->title, sizeof(s->title), "%s", title);
    if (s->open) c_window_title(&s->win, s->title);
}
