/* Crash Test for Colibri OS
   ------------------------------------------------------------------
   A test program that crashes Colibri on purpose -- to check the
   crash screen (panic) and program isolation.

   Colibri's protection (good to know):
     * Every program runs on its own. A fault INSIDE a program (e.g.
       writing to memory it does not own) ends ONLY that program.
       The kernel and everything else keep running.
     * Crashing the WHOLE kernel on purpose needs the sudo password
       (syscall SYS_CRASH, c_crash_system()). That is how the kernel
       is built -- a program without sudo cannot do it.

   Everything here is only for Colibri and runs in RAM: after a
   restart everything is clean again. */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "colibri.h"

#define W 560
#define H 580

static CWindow win;
static CUi ui;

static char pw[64];
static char msg[160];
static int  msg_bad;            /* 1 = red message, 0 = normal */

/* ---- the three "only this program" crashes (kernel survives) -------- */

static void crash_nullptr(void) {
    /* Write to memory the program does not own. The kernel catches
       this and ends ONLY this program. */
    volatile unsigned long *p = (volatile unsigned long *)0;
    *p = 0xC0FFEE;
}

static void crash_div0(void) {
    volatile int zero = 0;
    volatile int x = 42 / zero;     /* division by zero */
    (void)x;
}

static void crash_badinstr(void) {
    __asm__ volatile("ud2");        /* an instruction that does not exist */
}

/* ---- the real kernel crash (needs sudo) ---------------------------- */

static void crash_whole_system(void) {
    int r = c_sudo(0, 0);           /* 0 = already allowed, 1 = no password yet */
    if (r == 1) {
        snprintf(msg, sizeof(msg),
                 "No sudo password is set yet. Set one first (while "
                 "installing a program, or in the Terminal).");
        msg_bad = 1;
        return;
    }
    if (r != 0) {                   /* password needed */
        if (!pw[0]) {
            snprintf(msg, sizeof(msg), "Please enter the sudo password.");
            msg_bad = 1;
            return;
        }
        r = c_sudo(pw, 0);
        if (r != 0) {
            snprintf(msg, sizeof(msg), "%s", c_sudo_text(r));
            msg_bad = 1;
            memset(pw, 0, sizeof(pw));
            return;
        }
    }
    /* From here sudo is allowed: crash the whole kernel. c_crash_system()
       never returns -- the crash screen appears. */
    c_crash_system();
    /* only reached if it did not work (no sudo): */
    snprintf(msg, sizeof(msg), "Did not work -- no sudo?");
    msg_bad = 1;
}

/* ---- drawing -------------------------------------------------------- */

static void draw(void) {
    int pad = 24;
    int x = pad;
    int w = W - 2 * pad;
    int y;

    c_fill(&win, 0, 0, W, H, c_theme.background);

    /* red warning bar at the top */
    c_round_rect(&win, pad, 16, w, 48, 12, C_RGB(200, 40, 40));
    c_text(&win, pad + 16, 30, "Crash Test  -  crashes Colibri on purpose",
           C_FONT_BOLD, C_RGB(255, 255, 255));

    y = 84;
    y += c_text_wrap(&win, x, y, w,
        "Your Colibri protects itself: a fault INSIDE a program ends only "
        "that program, the rest keeps running. Crashing the whole kernel "
        "needs the sudo password.",
        C_FONT_NORMAL, c_theme.text_dim);

    /* section 1: only this program (kernel survives) */
    y += 16;
    c_text(&win, x, y, "Crash only this program (the kernel survives):",
           C_FONT_BOLD, c_theme.text);
    y += c_font_height(C_FONT_BOLD) + 10;

    {
        int bw = (w - 2 * 10) / 3;
        if (c_button(&win, &ui, x,                 y, bw, 38, "Null pointer", 0))   crash_nullptr();
        if (c_button(&win, &ui, x + bw + 10,       y, bw, 38, "Divide by 0", 0))    crash_div0();
        if (c_button(&win, &ui, x + 2 * (bw + 10), y, bw, 38, "Bad instruction", 0)) crash_badinstr();
    }
    y += 38;
    y += 8;
    y += c_text_wrap(&win, x, y, w,
        "Afterwards only this window closes. Just start the program "
        "again -- Colibri keeps running the whole time.",
        C_FONT_NORMAL, c_theme.text_dim);

    /* divider */
    y += 16;
    c_fill(&win, x, y, w, 1, c_theme.line);
    y += 16;

    /* section 2: all of Colibri (kernel panic, needs sudo) */
    c_text(&win, x, y, "Crash all of Colibri (crash screen):",
           C_FONT_BOLD, c_theme.text);
    y += c_font_height(C_FONT_BOLD) + 10;

    c_password_field(&win, &ui, 1, x, y, w, pw, sizeof(pw), "Sudo password");
    y += 40;
    y += 6;

    if (c_button(&win, &ui, x, y, w, 44, "Crash Colibri NOW", 1)
        || (ui.key == K_ENTER && ui.focus == 1)) {
        ui.key = 0;
        crash_whole_system();
    }
    y += 44 + 12;

    if (msg[0])
        c_text_wrap(&win, x, y, w, msg, C_FONT_NORMAL,
                    msg_bad ? C_RGB(210, 60, 60) : c_theme.text_dim);
}

int main(int argc, char **argv) {
    CEvent e;
    (void)argc; (void)argv;

    if (c_window_open(&win, W, H, "Crash Test", WINDOW_TRANSPARENT) < 0)
        return 1;

    for (;;) {
        if (c_event(&e, -1)) {
            if (e.type == EV_CLOSE) return 0;
            c_ui_event(&ui, &e);
            if (e.type == EV_KEY && e.key == K_ESC) return 0;
        }
        draw();
        c_ui_end(&ui);
        c_present(&win);
    }
}
