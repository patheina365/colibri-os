/* Wayland -- the window manager for X11 programs (Xwayland, rootless).

   Xwayland shows an X11 window only when a window manager has taken the windows over ("redirected" them,
   as Linux desktops do). When Xwayland connects to this compositor, this part connects to it as an X11
   program of its own and does the least a window manager must:

     - redirects the windows (Composite): each X11 window becomes a picture of its own, a Colibri window
     - lets windows appear when they ask (MapRequest) and take the size they ask for (ConfigureRequest)
     - learns which X11 window belongs to which picture (WL_SURFACE_ID), for its title (WM_NAME,
       _NET_WM_NAME) and for closing it (the ✕: WM_DELETE_WINDOW; a second ✕ ends the program)
     - gives the keyboard to the window that has it in Colibri

   It speaks the X11 protocol itself (no libxcb): a handful of requests, little-endian. */
#include <colibri.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "wayland.h"

#define X_SOCKET "/tmp/.X11-unix/X0"
#define MAX_XWIN 64

enum { NR_SOCKET = 41, NR_CONNECT = 42 };
enum { A_WL_SURFACE_ID, A_WM_PROTOCOLS, A_WM_DELETE_WINDOW, A_NET_WM_NAME, A_UTF8_STRING, ATOMS };
static const char *const atom_names[ATOMS] = {"WL_SURFACE_ID", "WM_PROTOCOLS", "WM_DELETE_WINDOW", "_NET_WM_NAME", "UTF8_STRING"};
#define XA_WM_NAME 39

static int fd = -1, ready;
static unsigned root, atoms[ATOMS], composite;
static unsigned short seq;                  /* requests sent (replies carry it) */
static unsigned char in[65536], out[16384];
static int in_n, out_n;
static struct { unsigned short seq; int kind; unsigned win; } waiting[64];   /* replies we wait for */
static int nwaiting;
enum { R_ATOM, R_EXTENSION, R_COMPOSITE, R_TITLE, R_TITLE_NET };

static struct { unsigned win, surface; char title[128]; unsigned long long closed_at; } wins[MAX_XWIN];

static void x_send(const void *p, int n) {
    if (out_n + n > (int)sizeof(out)) return;
    memcpy(out + out_n, p, (size_t)n);
    out_n += n;
    seq++;
}
static void x_wait(int kind, unsigned win) {
    if (nwaiting < 64) { waiting[nwaiting].seq = seq; waiting[nwaiting].kind = kind; waiting[nwaiting++].win = win; }
}
static void x_flush(void) {
    while (out_n > 0) {
        long r = write(fd, out, (size_t)out_n);
        if (r <= 0) break;
        memmove(out, out + r, (size_t)(out_n - r));
        out_n -= (int)r;
    }
}

static int slot(unsigned win, int make) {
    int free_ = -1;
    for (int i = 0; i < MAX_XWIN; i++) {
        if (wins[i].win == win) return i;
        if (!wins[i].win && free_ < 0) free_ = i;
    }
    if (!make || free_ < 0) return -1;
    memset(&wins[free_], 0, sizeof(wins[free_]));
    wins[free_].win = win;
    return free_;
}

static void ask_title(unsigned win) {
    unsigned r[6];
    r[0] = 20 | 6 << 16;                                 /* GetProperty, 6 words */
    r[1] = win; r[2] = atoms[A_NET_WM_NAME]; r[3] = 0; r[4] = 0; r[5] = 64;
    x_send(r, 24); x_wait(R_TITLE_NET, win);
    r[2] = XA_WM_NAME;
    x_send(r, 24); x_wait(R_TITLE, win);
}

static void title_got(unsigned win, int net, const unsigned char *rep, int len) {
    int k = slot(win, 0), n = (int)(*(const unsigned *)(rep + 16));     /* (format 8: bytes) */
    char t[128];
    if (k < 0 || rep[1] != 8 || n <= 0 || len < 32 + n) return;
    if (!net && wins[k].title[0]) return;              /* _NET_WM_NAME (UTF-8) goes first */
    if (n > 127) n = 127;
    memcpy(t, rep + 32, (size_t)n);
    t[n] = 0;
    snprintf(wins[k].title, sizeof(wins[k].title), "%s", t);
    if (wins[k].surface) wl_xwindow_title(wins[k].surface, wins[k].title);
}

static void setup(void) {
    unsigned char r[64];
    unsigned w[4];
    for (int i = 0; i < ATOMS; i++) {                   /* InternAtom */
        int n = (int)strlen(atom_names[i]), words = 2 + (n + 3) / 4;
        memset(r, 0, sizeof(r));
        r[0] = 16; r[1] = 0; *(unsigned short *)(r + 2) = (unsigned short)words; *(unsigned short *)(r + 4) = (unsigned short)n;
        memcpy(r + 8, atom_names[i], (size_t)n);
        x_send(r, words * 4); x_wait(R_ATOM, (unsigned)i);
    }
    memset(r, 0, sizeof(r));                            /* QueryExtension "Composite" */
    r[0] = 98; *(unsigned short *)(r + 2) = 2 + 3; *(unsigned short *)(r + 4) = 9;
    memcpy(r + 8, "Composite", 9);
    x_send(r, 20); x_wait(R_EXTENSION, 0);
    w[0] = 2 | 4 << 16; w[1] = root; w[2] = 0x800;     /* ChangeWindowAttributes(root): we manage its children */
    w[3] = 0x100000 | 0x80000 | 0x400000;               /* SubstructureRedirect | SubstructureNotify | PropertyChange */
    x_send(w, 16);
}

static void composite_go(void) {
    unsigned w[3];
    w[0] = (unsigned)composite | 0 << 8 | 3 << 16; w[1] = 0; w[2] = 4;   /* Composite QueryVersion 0.4 */
    x_send(w, 12); x_wait(R_COMPOSITE, 0);
    w[0] = (unsigned)composite | 2 << 8 | 3 << 16; w[1] = root; w[2] = 1;   /* RedirectSubwindows(root, Manual) */
    x_send(w, 12);
    ready = 1;
    wl_say("X11: window manager ready");
}

static void event(const unsigned char *e) {
    int code = e[0] & 0x7F;
    unsigned w[8];
    if (code == 20) {                                   /* MapRequest: let it appear */
        unsigned win = *(const unsigned *)(e + 8);
        w[0] = 8 | 2 << 16; w[1] = win;
        x_send(w, 8);
        if (slot(win, 1) >= 0) ask_title(win);
        w[0] = 2 | 4 << 16; w[1] = win; w[2] = 0x800; w[3] = 0x400000;   /* PropertyChange: titles that change */
        x_send(w, 16);
    } else if (code == 23) {                            /* ConfigureRequest: the size it asks for */
        unsigned win = *(const unsigned *)(e + 8), mask = *(const unsigned short *)(e + 26) & 0x1F, n = 0;
        w[0] = 12; w[1] = win; w[2] = mask;
        if (mask & 1) w[3 + n++] = (unsigned)*(const short *)(e + 16);
        if (mask & 2) w[3 + n++] = (unsigned)*(const short *)(e + 18);
        if (mask & 4) w[3 + n++] = *(const unsigned short *)(e + 20);
        if (mask & 8) w[3 + n++] = *(const unsigned short *)(e + 22);
        if (mask & 16) w[3 + n++] = *(const unsigned short *)(e + 24);
        w[0] |= (3 + n) << 16;
        x_send(w, (int)(3 + n) * 4);
    } else if (code == 33) {                            /* ClientMessage: WL_SURFACE_ID pairs window and picture */
        unsigned win = *(const unsigned *)(e + 4), type = *(const unsigned *)(e + 8), sid = *(const unsigned *)(e + 12);
        int k;
        if (type == atoms[A_WL_SURFACE_ID] && (k = slot(win, 1)) >= 0) {
            wins[k].surface = sid;
            wl_xwindow_paired(sid, win, wins[k].title);
        }
    } else if (code == 28) {                            /* PropertyNotify: a new title */
        unsigned win = *(const unsigned *)(e + 4), atom = *(const unsigned *)(e + 8);
        if ((atom == XA_WM_NAME || atom == atoms[A_NET_WM_NAME]) && slot(win, 0) >= 0) {
            wins[slot(win, 0)].title[0] = 0;
            ask_title(win);
        }
    } else if (code == 17) {                            /* DestroyNotify */
        int k = slot(*(const unsigned *)(e + 8), 0);
        if (k >= 0) wins[k].win = 0;
    }
}

static void reply(const unsigned char *r, int len) {
    unsigned short s = *(const unsigned short *)(r + 2);
    for (int i = 0; i < nwaiting; i++)
        if (waiting[i].seq == s) {
            int kind = waiting[i].kind;
            unsigned win = waiting[i].win;
            waiting[i] = waiting[--nwaiting];
            if (kind == R_ATOM) atoms[win] = *(const unsigned *)(r + 8);
            else if (kind == R_EXTENSION) { if (r[8]) { composite = r[9]; composite_go(); } else wl_say("X11: no Composite in Xwayland"); }
            else if (kind == R_TITLE || kind == R_TITLE_NET) title_got(win, kind == R_TITLE_NET, r, len);
            return;
        }
}

/* Xwayland connected to the compositor: connect to it as its window manager */
int xwm_start(void) {
    struct { unsigned short family; char path[108]; } a;
    unsigned char hello[12] = {'l', 0, 11, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    if (fd >= 0) return fd;
    fd = (int)c_syscall(NR_SOCKET, 1, 1 | 0x80000, 0, 0, 0);
    if (fd < 0) return -1;
    memset(&a, 0, sizeof(a));
    a.family = 1;
    snprintf(a.path, sizeof(a.path), "%s", X_SOCKET);
    if (c_syscall(NR_CONNECT, fd, (long)&a, 2 + (long)strlen(X_SOCKET) + 1, 0, 0) < 0) { close(fd); fd = -1; return -1; }
    in_n = out_n = nwaiting = ready = 0;
    seq = 0;
    if (write(fd, hello, 12) != 12) { close(fd); fd = -1; return -1; }
    return fd;
}
int xwm_fd(void) { return fd; }
int xwm_wants_out(void) { return out_n > 0; }

/* The connection to Xwayland has something: the welcome, replies, events */
void xwm_read(void) {
    long n = read(fd, in + in_n, sizeof(in) - (size_t)in_n);
    int at = 0;
    if (n <= 0) { close(fd); fd = -1; memset(wins, 0, sizeof(wins)); return; }      /* Xwayland has ended */
    in_n += (int)n;
    if (!root) {                                        /* the welcome: where the root window is */
        unsigned short vendor, extra;
        unsigned char formats;
        if (in_n < 8) return;
        extra = *(unsigned short *)(in + 6);
        if (in_n < 8 + extra * 4) return;
        if (in[0] != 1) { wl_say("X11: Xwayland did not let the window manager in"); close(fd); fd = -1; return; }
        vendor = *(unsigned short *)(in + 24);
        formats = in[29];
        root = *(unsigned *)(in + 40 + ((vendor + 3) & ~3) + 8 * formats);
        at = 8 + extra * 4;
        setup();
    }
    while (in_n - at >= 32) {
        int len = 32;
        if (in[at] == 1) len += 4 * (int)*(unsigned *)(in + at + 4);
        if (in_n - at < len) break;
        if (in[at] == 1) reply(in + at, len);
        else if (in[at] != 0) event(in + at);           /* (0: an error: a window gone meanwhile) */
        at += len;
    }
    memmove(in, in + at, (size_t)(in_n - at));
    in_n -= at;
    x_flush();
}
void xwm_write(void) { x_flush(); }

/* The ✕ of an X11 window: ask it to close (WM_DELETE_WINDOW); asked twice within 3 s: end the program */
void xwm_close(unsigned win) {
    int k = slot(win, 0);
    unsigned w[11];
    if (k < 0 || fd < 0) return;
    if (wins[k].closed_at && c_millis() - wins[k].closed_at < 3000) {
        w[0] = 113 | 2 << 16; w[1] = win;               /* KillClient */
        x_send(w, 8);
    } else {
        memset(w, 0, sizeof(w));
        w[0] = 25 | 11 << 16; w[1] = win; w[2] = 0;     /* SendEvent(win, no mask) */
        w[3] = 33 | 32 << 8;                            /* ClientMessage, format 32 */
        w[4] = win; w[5] = atoms[A_WM_PROTOCOLS]; w[6] = atoms[A_WM_DELETE_WINDOW]; w[7] = 0;
        x_send(w, 44);
    }
    wins[k].closed_at = c_millis();
    x_flush();
}

/* The window has the keyboard in Colibri: in X11 too, and on top */
void xwm_focus(unsigned win) {
    unsigned w[4];
    if (fd < 0 || !ready || slot(win, 0) < 0) return;
    w[0] = 42 | 1 << 8 | 3 << 16; w[1] = win; w[2] = 0;     /* SetInputFocus(win, revert to PointerRoot) */
    x_send(w, 12);
    w[0] = 12 | 4 << 16; w[1] = win; w[2] = 0x40; w[3] = 0;  /* ConfigureWindow: stack mode Above */
    x_send(w, 16);
    x_flush();
}

/* Which X11 window is this picture, and its title (0: not known yet) */
unsigned xwm_window_of(unsigned surface, char *title, int max) {
    for (int i = 0; i < MAX_XWIN; i++)
        if (wins[i].win && wins[i].surface == surface) {
            snprintf(title, (size_t)max, "%s", wins[i].title);
            return wins[i].win;
        }
    return 0;
}
