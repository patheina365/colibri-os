/* ==========================================================================
   DOOM on Colibri OS -- the platform layer

   doomgeneric (the free DOOM source) only needs a few things from the system:
   show a picture, report keys, read the clock, sleep briefly. That lives here,
   using the ordinary Colibri building blocks: a window (c_window), events
   (c_event), the clock (c_millis).

   Picture  DOOM renders 640x400 points in true colour. We copy that into the
            window row by row (scaled up to the real window size) and show it
            with c_present.
   Keys     Colibri reports both press (EV_KEY) and release (EV_KEY_UP), plus
            Shift/Ctrl/Alt on their own (EV_MODS). So a key counts as held
            exactly between EV_KEY and EV_KEY_UP -- no guessing. Auto-repeat
            sends extra EV_KEY for a key already held; we ignore those. On
            losing focus (EV_FOCUS x=0) we release everything.
   Mouse    Left = fire, moving left/right = turn.
   ========================================================================== */

#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/stat.h>

#include "doomgeneric.h"
#include "doomkeys.h"
#include "d_event.h"
#include "i_system.h"
#include "doomstat.h"

#include "colibri.h"

/* from DOOM */
extern int usemouse;
extern int show_endoom;
extern int joybspeed;
extern int mousebforward, mousebstrafe;
extern int saveStringEnter;

/* --- Window ---------------------------------------------------------------- */

static CWindow win;
static int win_ok;

/* --- Time ------------------------------------------------------------------ */

uint32_t DG_GetTicksMs(void) { return (uint32_t)c_millis(); }

void DG_SleepMs(uint32_t ms) { usleep(ms * 1000); }

void DG_SetWindowTitle(const char *title) {
    if (win_ok && title) c_window_title(&win, title);
}

/* --- Picture --------------------------------------------------------------- */
/* DG_ScreenBuffer: 640x400, each pixel 0x00RRGGBB.
   Window: pw x ph real pixels (double on Retina), 0xAARRGGBB. We scale up with
   nearest-neighbour to the real window size. */

void DG_DrawFrame(void) {
    if (!win_ok) return;
    {
        int pw = win.pw, ph = win.ph;
        int sx, sy;
        uint32_t *dst = win.pixels;
        const uint32_t *src = DG_ScreenBuffer;
        for (sy = 0; sy < ph; sy++) {
            int ry = (sy * DOOMGENERIC_RESY) / ph;
            const uint32_t *srow = src + ry * DOOMGENERIC_RESX;
            uint32_t *drow = dst + sy * pw;
            for (sx = 0; sx < pw; sx++) {
                int rx = (sx * DOOMGENERIC_RESX) / pw;
                drow[sx] = 0xFF000000u | srow[rx];
            }
        }
    }
    c_present(&win);
}

/* --- Keys (queue + real held tracking) ------------------------------------- */

#define QN 128
static uint16_t queue[QN];
static int q_head, q_tail;

static void queue_key(int pressed, int key) {
    int n = (q_tail + 1) % QN;
    if (n == q_head) return;
    queue[q_tail] = (uint16_t)((pressed << 8) | (key & 0xFF));
    q_tail = n;
}

/* which DOOM key is currently held (for EV_KEY_UP + focus loss) */
static uint8_t held[256];
static int last_mods;       /* last reported state of Shift/Ctrl/Alt */

/* Colibri key -> DOOM key */
static int doom_key(int k) {
    switch (k) {
    case K_UP:    return KEY_UPARROW;
    case K_DOWN:  return KEY_DOWNARROW;
    case K_LEFT:  return KEY_LEFTARROW;
    case K_RIGHT: return KEY_RIGHTARROW;
    case K_HOME:  return KEY_HOME;
    case K_END:   return KEY_END;
    case K_PAGE_UP:   return KEY_PGUP;
    case K_PAGE_DOWN: return KEY_PGDN;
    case K_DELETE: return KEY_DEL;
    case K_ESC:   return KEY_ESCAPE;
    case K_ENTER: return KEY_ENTER;
    case K_BACKSPACE: return KEY_BACKSPACE;
    case K_TAB:   return KEY_TAB;
    }
    if (k >= K_F1 && k <= K_F10) return KEY_F1 + (k - K_F1);
    if (k == K_F11) return KEY_F11;
    if (k == K_F12) return KEY_F12;
    /* While typing a savegame name every letter counts as a letter (otherwise
       W would be "forward" and space would be "open door"). */
    if (saveStringEnter && k >= 32 && k < 127)
        return (k >= 'A' && k <= 'Z') ? k + 32 : k;
    switch (k) {
    case ' ': return KEY_USE;                 /* doors, switches */
    case 'w': case 'W': return KEY_UPARROW;
    case 's': case 'S': return KEY_DOWNARROW;
    case 'a': case 'A': return KEY_STRAFE_L;
    case 'd': case 'D': return KEY_STRAFE_R;
    case 'f': case 'F': return KEY_FIRE;      /* convenience: F also fires */
    case 'e': case 'E': return KEY_USE;
    }
    if (k >= 'A' && k <= 'Z') k += 32;
    if (k >= 1 && k <= 26) return 0;          /* Ctrl+letter */
    if (k > 255) return 0;
    return k;
}

/* modifier (Shift/Ctrl/Alt) -> DOOM key. Ctrl = fire, Shift = run,
   Alt = strafe -- the classic DOOM scheme, now that Colibri reports them. */
static int mod_key(int bit) {
    if (bit == MOD_CTRL)  return KEY_RCTRL;    /* fire */
    if (bit == MOD_SHIFT) return KEY_RSHIFT;   /* run */
    if (bit == MOD_ALT)   return KEY_RALT;     /* strafe modifier */
    return 0;
}

/* press/release the modifier keys to match the new state */
static void set_mods(int mods) {
    static const int bits[3] = { MOD_SHIFT, MOD_CTRL, MOD_ALT };
    int i;
    for (i = 0; i < 3; i++) {
        int t = mod_key(bits[i]);
        int now = (mods & bits[i]) != 0, before = (last_mods & bits[i]) != 0;
        if (now && !before && t && !held[t]) { held[t] = 1; queue_key(1, t); }
        else if (!now && before && t && held[t]) { held[t] = 0; queue_key(0, t); }
    }
    last_mods = mods;
}

/* release every held key (on focus loss) */
static void release_all(void) {
    int t;
    for (t = 1; t < 256; t++) if (held[t]) { held[t] = 0; queue_key(0, t); }
    last_mods = 0;
}

/* --- Mouse ----------------------------------------------------------------- */
static int mouse_x_prev, mouse_x_first = 1;
static int mouse_btn;

static void mouse_move(int x) {
    int dx;
    if (mouse_x_first) { mouse_x_prev = x; mouse_x_first = 0; return; }
    dx = x - mouse_x_prev;
    mouse_x_prev = x;
    if (dx) {
        event_t e;
        e.type = ev_mouse;
        e.data1 = mouse_btn;
        e.data2 = dx * 8;     /* moving right = turn right */
        e.data3 = 0;
        D_PostEvent(&e);
    }
}

static void mouse_button(int buttons) {
    /* Colibri: bit0 left, bit1 right, bit2 middle -> DOOM expects the same
       order (left = fire). */
    mouse_btn = buttons & 7;
    event_t e;
    e.type = ev_mouse;
    e.data1 = mouse_btn;
    e.data2 = 0;
    e.data3 = 0;
    D_PostEvent(&e);
}

/* --- Pump events ----------------------------------------------------------- */

static void pump_events(void) {
    CEvent e;
    int t;

    while (c_event(&e, 0)) {
        if (e.type == EV_CLOSE) { if (win_ok) c_window_close(&win); exit(0); }
        if (e.type == EV_FOCUS && e.x == 0) { release_all(); continue; }
        if (e.type == EV_MODS) { set_mods(e.mods); continue; }
        if (e.type == EV_MOUSE_MOVE) { mouse_move(e.x); mouse_btn = e.buttons & 7; continue; }
        if (e.type == EV_MOUSE_DOWN || e.type == EV_MOUSE_UP) { mouse_button(e.buttons); continue; }

        if (e.type == EV_KEY) {
            t = doom_key(e.key);
            if (!t || held[t]) continue;     /* skip auto-repeat */
            held[t] = 1;
            queue_key(1, t);
        } else if (e.type == EV_KEY_UP) {
            t = doom_key(e.key);
            if (!t || !held[t]) continue;
            held[t] = 0;
            queue_key(0, t);
        }
    }
}

int DG_GetKey(int *pressed, unsigned char *key) {
    if (q_head == q_tail) pump_events();
    if (q_head == q_tail) return 0;
    *pressed = queue[q_head] >> 8;
    *key = (unsigned char)(queue[q_head] & 0xFF);
    q_head = (q_head + 1) % QN;
    return 1;
}

/* --- Start ----------------------------------------------------------------- */

static void cleanup_window(void) { if (win_ok) c_window_close(&win); }

void DG_Init(void) {
    if (c_window_open(&win, DOOMGENERIC_RESX, DOOMGENERIC_RESY, "DOOM", 0) >= 0)
        win_ok = 1;

    usemouse = 1;
    show_endoom = 0;
    joybspeed = 29;        /* always run (comfortable); Shift is run on top */
    mousebforward = 1;     /* right mouse button = forward */
    mousebstrafe = 2;      /* middle = strafe */

    I_AtExit(cleanup_window, false);
}

/* --- Entry point ----------------------------------------------------------- */

static const char *find_wad(void) {
    static const char *candidates[] = {
        "/apps/doom/DATA/DOOM1.WAD",
        "/apps/doom/data/doom1.wad",
        "/apps/doom/DOOM1.WAD",
        "/apps/doom/doom1.wad",
        "DOOM1.WAD",
        "doom1.wad",
        0
    };
    int i;
    for (i = 0; candidates[i]; i++) {
        FILE *f = fopen(candidates[i], "rb");
        if (f) { fclose(f); return candidates[i]; }
    }
    return candidates[0];
}

/* Put config and savegames in a fixed place the user can find: /documents/doom.
   DOOM builds all its paths relative to the working directory (its config dir
   defaults to "."), so we create that folder and change into it before start.
   The WAD is found by absolute path, so this does not affect loading it. */
#define SAVE_DIR "/documents/doom"

static void use_save_dir(void) {
    char cwd[128];
    mkdir("/documents", 0755);
    mkdir(SAVE_DIR, 0755);
    chdir(SAVE_DIR);            /* if this fails, saves stay in the launch dir */
    if (getcwd(cwd, sizeof cwd)) printf("DOOM: config and saves in %s\n", cwd);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    {
        static char *args[4];
        args[0] = "doom";
        args[1] = "-iwad";
        args[2] = (char *)find_wad();   /* absolute path -- resolve before chdir */
        args[3] = 0;
        use_save_dir();
        doomgeneric_Create(3, args);
    }
    for (;;) doomgeneric_Tick();
    return 0;
}
