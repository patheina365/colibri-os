/* Settings -- sorted into sections, like every Colibri app:
   sidebar on the left (sections), toolbar with the section name, content
   in groups of rows. All building blocks come from the SDK (c_sidebar,
   c_toolbar, c_group, c_group_row), so every app looks the same.

   Every program is built like this:
     1. Open a window (c_window_open)
     2. Loop: get an event -> give it to the controls -> draw everything
        again -> present
     3. On EV_CLOSE: return 0 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include <strings.h>
#include <time.h>
#include "show.h"
#include <colibri.h>

#define W 780
#define H 640

static CWindow win;
static CUi ui;
/* "Reset This PC" and "Update Colibri": a window of its own in the middle of the
   screen, the rest darkened (a full-screen panel above everything), until it is
   confirmed or cancelled. */
static CWindow rw;                      /* the full-screen panel */
static CUi rui;
static void (*panel_draw)(void);        /* what is open in it, 0 = nothing */
static char panel_pw[64];
static const char *panel_msg;
static int section;
static int scroll, page_h;              /* the page scrolls (the wheel) when it is taller than the window */
static void panel_open(void (*draw)(void));
static void reset_draw(void);
static void update_draw(void);
static CUpdate update;

enum { S_GENERAL, S_USERS, S_NETWORK, S_REMOTE, S_PRIVACY, S_SECURITY, S_DEVICES, S_APPEARANCE, S_POWER, S_REGION, S_KEYBOARD,
       S_FONTS, S_APPS, S_DEFAULTS, S_SOUND, SECTIONS };
/* The sidebar in groups (a heading: no symbol, no colour); side_section says which section each row is */
static const CSidebarItem side[] = {           /* each its own colour, like on a Mac: easy to find again */
    {"Users", C_SYM_USERS, C_RGB(255, 149, 0)},
    {"NETWORK", 0, 0},
    {"Network", C_SYM_NETWORK, C_RGB(10, 132, 255)},
    {"Remote Login", C_SYM_REMOTE, C_RGB(48, 176, 199)},
    {"PRIVACY & SECURITY", 0, 0},
    {"Privacy", C_SYM_LOCK, C_RGB(88, 86, 214)},
    {"Security", C_SYM_SHIELD, C_RGB(255, 69, 58)},
    {"PERSONAL", 0, 0},
    {"Appearance", C_SYM_APPEARANCE, C_RGB(72, 72, 90)},
    {"Language & Region", C_SYM_GLOBE, C_RGB(90, 200, 250)},
    {"Keyboard", C_SYM_KEYBOARD, C_RGB(162, 132, 94)},
    {"Fonts", C_SYM_FONTS, C_RGB(175, 82, 222)},
    {"SYSTEM", 0, 0},
    {"General", C_SYM_GEAR, C_RGB(142, 146, 160)},
    {"Sound", C_SYM_SOUND, C_RGB(255, 55, 95)},
    {"Battery & Power", C_SYM_BATTERY, C_RGB(52, 199, 89)},
    {"Devices", C_SYM_SYSTEM, C_RGB(0, 190, 180)},
    {"APPS", 0, 0},
    {"Apps", C_SYM_APPS, C_RGB(255, 190, 0)},
    {"Default Apps", C_SYM_DOCUMENTS, C_RGB(230, 70, 110)},
};
static const int side_section[] = {S_USERS, -1, S_NETWORK, S_REMOTE, -1, S_PRIVACY, S_SECURITY, -1, S_APPEARANCE, S_REGION, S_KEYBOARD,
                                   S_FONTS, -1, S_GENERAL, S_SOUND, S_POWER, S_DEVICES, -1, S_APPS, S_DEFAULTS};
#define SIDE ((int)(sizeof(side) / sizeof(side[0])))
static const char *section_name(int sec) { for (int i = 0; i < SIDE; i++) if (side_section[i] == sec) return side[i].label; return ""; }

/* A page and its own pages: sub 0 is the overview, its rows with "›" open the others (nav_row) */
static int sub;
static const char *sub_title;
static int nav_row(int y, int i, const char *label, const char *value, int to, const char *title);
static int nav_row_sym(int y, int i, int symbol, CColor colour, const char *label, const char *value, int to, const char *title);

/* content area right of the sidebar */
#define CX (C_SIDEBAR_W + 24)
#define CW (win.w - C_SIDEBAR_W - 48)        /* (the window may be resized: the page goes with it) */

/* a row that opens a page of its own: (a symbol on a tile of its colour,) the label, its value, then "›".
   Like on the Mac: with a symbol, the line between the rows starts where the text does.
   to < 0: a row that only tells (no "›", no click). */
#define NAV_TILE 26
static int nav_row_sym(int y, int i, int symbol, CColor colour, const char *label, const char *value, int to, const char *title) {
    int hover = to >= 0 && !panel_draw && c_group_row_lit(&win, &ui, CX, y, CW, C_ROW_H, 0), fh = c_font_height(C_FONT_NORMAL);
    int tx = symbol ? CX + 16 + NAV_TILE + 12 : CX + 16;
    if (i > 0) c_fill(&win, tx, y, CX + CW - 16 - tx, 1, c_theme.line);
    if (symbol) c_draw_symbol(&win, CX + 16, y + (C_ROW_H - NAV_TILE) / 2, NAV_TILE, symbol, colour);
    c_text(&win, tx, y + (C_ROW_H - fh) / 2, c_tr(label), C_FONT_NORMAL, c_theme.text);
    if (value) c_text_right(&win, CX + CW - (to >= 0 ? 36 : 16), y + (C_ROW_H - fh) / 2, value, C_FONT_NORMAL, c_theme.text_dim);
    if (to >= 0) c_text_right(&win, CX + CW - 16, y + (C_ROW_H - fh) / 2, "\xE2\x80\xBA", C_FONT_BOLD, c_theme.text_dim);
    if (hover && ui.clicked && to > 0) { sub = to; sub_title = title; }
    return y + C_ROW_H;
}
static int nav_row(int y, int i, const char *label, const char *value, int to, const char *title) {
    return nav_row_sym(y, i, 0, 0, label, value, to, title);
}

/* --- General ---------------------------------------------------------------- */
static int general_about(int y) {
    CSysInfo i;
    char t[96];
    unsigned long long s;
    c_sysinfo(&i);
    y = c_group(&win, CX, y, CW, "THIS PC", 4);
    snprintf(t, sizeof(t), "Colibri OS %s", i.version);
    c_group_row(&win, CX, y, CW, 0, "System", t);
    c_group_row(&win, CX, y + C_ROW_H, CW, 1, "Processor", i.cpu);
    if (c_scale() == 2) snprintf(t, sizeof(t), "Retina · %d × %d pixels", i.screen_w * 2, i.screen_h * 2);
    else snprintf(t, sizeof(t), "%d × %d", i.screen_w, i.screen_h);
    c_group_row(&win, CX, y + 2 * C_ROW_H, CW, 2, "Screen", t);
    s = i.uptime_ms / 1000;
    snprintf(t, sizeof(t), "%llu h %llu min %llu s", s / 3600, s / 60 % 60, s % 60);
    c_group_row(&win, CX, y + 3 * C_ROW_H, CW, 3, "Running for", t);

    y += 4 * C_ROW_H + 24;
    y = c_group(&win, CX, y, CW, "MEMORY", 2);
    {
        double used = (i.mem_total - i.mem_free) / 1073741824.0, total = i.mem_total / 1073741824.0;
        int bw = CW - 32, fill = total > 0 ? (int)(bw * used / total) : 0;
        if (used < 1) snprintf(t, sizeof(t), "%.0f MB of %.1f GB used", used * 1024, total);
        else snprintf(t, sizeof(t), "%.1f GB of %.1f GB used", used, total);
        c_group_row(&win, CX, y, CW, 0, "Working memory", t);
        c_round_rect(&win, CX + 16, y + C_ROW_H + 16, bw, 12, 6, c_theme.surface2);
        c_round_rect(&win, CX + 16, y + C_ROW_H + 16, fill < 12 ? 12 : fill, 12, 6, c_theme.accent);
    }
    return y + 2 * C_ROW_H + 24;
}
static int general_storage(int y) {
    char t[96];
    {   /* where the files are kept: how full it is */
        CDiskInfo d;
        if (c_disk_info(&d) == 0 && d.found && d.total) {
            char a[24], b[24];
            int bw = CW - 32, known = d.free != ~0ull;
            unsigned long long used = known ? d.total - d.free : 0;
            y = c_group(&win, CX, y, CW, "STORAGE", known ? 2 : 1);
            c_size_text(b, sizeof(b), d.total);
            if (known) { c_size_text(a, sizeof(a), d.free); snprintf(t, sizeof(t), c_tr("%s free of %s"), a, b); }
            else snprintf(t, sizeof(t), "%s", b);
            c_group_row(&win, CX, y, CW, 0, d.saving ? "USB stick" : "Disk", t);
            if (known) {
                int fill = (int)((double)bw * used / d.total);
                c_round_rect(&win, CX + 16, y + C_ROW_H + 16, bw, 12, 6, c_theme.surface2);
                c_round_rect(&win, CX + 16, y + C_ROW_H + 16, fill < 12 ? 12 : fill, 12, 6, used * 10 > d.total * 9 ? C_COLOR_BAD : c_theme.accent);
            }
            y += (known ? 2 : 1) * C_ROW_H + 24;
        }
    }
    {
        static int looked;
        if (!looked) { looked = 1; c_update_look(&update); }        /* (says where Colibri runs from) */
    }
    y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr(update.from_stick ? "Your files and settings are saved on the USB stick."
                                                                     : "Your files and settings are saved on this PC."),
                     C_FONT_NORMAL, c_theme.text_dim);
    return y + 16;
}
/* Update and Reset: what it does, then the button that asks in a window of its own */
static int general_action(int y, const char *text, const char *button, void (*draw)(void)) {
    y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr(text), C_FONT_NORMAL, c_theme.text_dim) + 16;
    if (c_button(&win, &ui, CX, y, 200, 32, button, 0)) panel_open(draw);
    return y + 48;
}
static int general_services(int y);                     /* (below: it uses the panel) */

static int general(int y) {
    CSysInfo i;
    CDiskInfo d;
    char t[96], a[24];
    switch (sub) {
    case 1: return general_about(y);
    case 2: return general_storage(y);
    case 3: return general_action(y, "Colibri looks for a USB stick with a newer version. Your files and settings stay as they are.",
                                  "Update Colibri...", update_draw);
    case 4: return general_action(y, "Erases everything of yours on this PC: users, files and settings. Colibri starts like new.",
                                  "Reset This PC...", reset_draw);
    case 5: return general_services(y);
    }
    c_sysinfo(&i);
    y = c_group(&win, CX, y, CW, 0, 5);
    snprintf(t, sizeof(t), "Colibri OS %s", i.version);
    y = nav_row_sym(y, 0, C_SYM_INFO, C_RGB(142, 146, 160), "About This PC", t, 1, "About This PC");
    t[0] = 0;
    if (c_disk_info(&d) == 0 && d.found && d.total && d.free != ~0ull) { c_size_text(a, sizeof(a), d.free); snprintf(t, sizeof(t), c_tr("%s free"), a); }
    y = nav_row_sym(y, 1, C_SYM_FOLDER, C_RGB(10, 132, 255), "Storage", t, 2, "Storage");
    y = nav_row_sym(y, 2, C_SYM_DOWNLOADS, C_RGB(52, 199, 89), "Software Update", 0, 3, "Software Update");
    y = nav_row_sym(y, 3, C_SYM_APPS, C_RGB(255, 149, 0), "Autostart & Services", 0, 5, "Autostart & Services");
    y = nav_row_sym(y, 4, C_SYM_COMPUTER, C_RGB(255, 69, 58), "Reset This PC", 0, 4, "Reset This PC");
    return y + 16;
}

/* --- The panel: one question in the middle of the screen --------------------------- */
#define RD_W 460

static void panel_open(void (*draw)(void)) {
    CSysInfo i;
    c_sysinfo(&i);
    if (c_window_open(&rw, i.screen_w, i.screen_h, "Settings", WINDOW_PANEL | WINDOW_TRANSPARENT) < 0) return;
    c_window_move(&rw, 0, 0);
    memset(&rui, 0, sizeof(rui));
    memset(panel_pw, 0, sizeof(panel_pw));
    panel_msg = 0;
    rui.focus = 50;
    panel_draw = draw;
}

static void panel_close(void) {
    memset(panel_pw, 0, sizeof(panel_pw));
    c_window_close(&rw);
    panel_draw = 0;
}

/* the whole panel in one see-through colour (c_fill would blend it on top of
   the last picture, so the darkening would grow with every frame) */
static void r_veil(uint32_t argb) {
    for (long i = 0, n = (long)rw.pw * rw.ph; i < n; i++) rw.pixels[i] = argb;
}

/* the darkened screen and the window, h high, with the hummingbird and a title; x / y = where
   the text below begins */
#define PANEL_HEAD (28 + 56 + 14 + c_font_height(C_FONT_LARGE) + 14)
static void panel_card(int h, const char *title, int *x, int *y) {
    int big = c_font("Colibri", 46);
    *x = (rw.w - RD_W) / 2;
    *y = (rw.h - h) / 2;
    r_veil(120u << 24);                                                 /* everything else darkened */
    c_round_rect(&rw, *x - 1, *y + 10, RD_W + 2, h + 2, 17, C_RGBA(0, 0, 0, 70));   /* shadow */
    c_round_rect(&rw, *x, *y, RD_W, h, 16, c_theme.dark ? C_RGB(40, 42, 50) : C_RGB(248, 248, 250));
    if (big >= 0) c_text(&rw, (rw.w - c_text_width(C_CHAR_BIRD, big)) / 2, *y + 28, C_CHAR_BIRD, big, c_theme.accent);
    c_text(&rw, (rw.w - c_text_width(title, C_FONT_LARGE)) / 2, *y + 28 + 56 + 14, title, C_FONT_LARGE, c_theme.text);
    *x += 28;
    *y += PANEL_HEAD;
}

/* The lower end of the window: the password (when there is one), what went wrong, Cancel and
   the one button. 1 = pressed, and the password was right (the program may use sudo now) */
static int panel_has_password(void) { return c_sudo(0, 0) != 1; }       /* 1 = no password set */
static int panel_end_height(void) {
    return (panel_has_password() ? 44 : 0) + (panel_msg ? c_font_height(C_FONT_NORMAL) + 10 : 0) + 32 + 26;
}
static int panel_end(int x, int y, const char *button) {
    int has_pw = panel_has_password(), inner = RD_W - 56, r = 0, esc = rui.key == K_ESC;   /* (the password field takes the key) */
    if (has_pw) {
        if (c_password_field(&rw, &rui, 50, x, y, inner, panel_pw, sizeof(panel_pw), "Your password")) rui.key = K_ENTER;
        y += 44;
    }
    if (panel_msg) { c_text(&rw, x, y, panel_msg, C_FONT_NORMAL, C_COLOR_BAD); y += c_font_height(C_FONT_NORMAL) + 10; }
    if (c_button(&rw, &rui, x + inner - 170 - 12 - 110, y, 110, 32, "Cancel", 0) || esc) { panel_close(); return 0; }
    if (!c_button(&rw, &rui, x + inner - 170, y, 170, 32, button, 1) && rui.key != K_ENTER) return 0;
    rui.key = 0;
    if (has_pw) {
        if (!panel_pw[0]) { panel_msg = "Type your password first."; return 0; }
        r = c_sudo(panel_pw, 0);
        memset(panel_pw, 0, sizeof(panel_pw));
    }
    panel_msg = r < 0 ? c_sudo_text(r) : 0;
    return r >= 0;
}

/* Autostart & Services: what runs for others (kernel/services.c: each package's service.txt), and the programs
   that start with the system (/system/autostart.txt). A service of the system itself cannot be switched off. */
static char sv_name[32];
static int sv_off;
static void service_draw(void) {
    int x, y, inner = RD_W - 56, bh = c_font_height(C_FONT_NORMAL);
    char line[160];
    snprintf(line, sizeof(line), c_tr(sv_off ? "Switch off %s?" : "Switch on %s again?"), sv_name);
    panel_card(PANEL_HEAD + c_font_height(C_FONT_BOLD) + 10 + 3 * (bh + 4) + 16 + panel_end_height(), c_tr("Autostart & Services"), &x, &y);
    c_text(&rw, x, y, line, C_FONT_BOLD, c_theme.text);
    y += c_font_height(C_FONT_BOLD) + 10;
    c_text_wrap(&rw, x, y, inner, c_tr(sv_off ? "It ends now and does not start again, also not after a restart, until you switch it on."
                                              : "It starts again when it is due: at once, when needed, or when a program connects."), C_FONT_NORMAL, c_theme.text_dim);
    y += 3 * (bh + 4) + 16;
    if (panel_end(x, y, sv_off ? "Switch Off" : "Switch On")) {
        if (c_service_set(sv_off ? C_SERVICES_OFF : C_SERVICES_ON, sv_name) < 0) { panel_msg = c_tr("The service could not be changed."); return; }
        panel_close();
    }
}
static int general_services(int y) {
    CService s;
    int n = c_service_get(0, &s), fh = c_font_height(C_FONT_NORMAL), sy, rows = 0;
    char line[512];
    FILE *f;
    y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr("Services are programs that run for others: the desktop, the windows of Linux programs, X11. Each app or runtime brings its own and says when it starts."),
                     C_FONT_NORMAL, c_theme.text_dim) + 14;
    sy = c_group(&win, CX, y, CW, "SERVICES", n > 0 ? n : 1);
    if (n <= 0) c_group_row(&win, CX, sy, CW, 0, "None", 0);
    for (int i = 0; i < n && c_service_get(i, &s) >= 0; i++) {
        int ry = sy + i * C_ROW_H, on = s.state != C_SERVICE_OFF, was = on;
        const char *state = s.state == C_SERVICE_RUNNING ? "Running" : s.state == C_SERVICE_OFF ? "Off" : s.state == C_SERVICE_FAILED ? "Failed" : "Waiting";
        const char *when = s.start == C_SERVICE_ALWAYS ? "Always" : s.start == C_SERVICE_NEEDED ? "When needed" : "When a program connects";
        if (i > 0) c_fill(&win, CX + 16, ry, CW - 32, 1, c_theme.line);
        c_text(&win, CX + 16, ry + 6, s.name, C_FONT_NORMAL, c_theme.text);
        snprintf(line, sizeof(line), "%s · %s", c_tr(state), c_tr(when));
        c_text(&win, CX + 16, ry + 6 + fh, line, C_FONT_NORMAL, s.state == C_SERVICE_FAILED ? C_COLOR_WARN : s.state == C_SERVICE_RUNNING ? C_COLOR_GOOD : c_theme.text_dim);
        if (s.system) c_text_right(&win, CX + CW - 16, ry + (C_ROW_H - fh) / 2, c_tr("System"), C_FONT_NORMAL, c_theme.text_dim);
        else if (c_switch(&win, &ui, CX + CW - 64, ry + (C_ROW_H - 28) / 2, &on) && on != was) {
            snprintf(sv_name, sizeof(sv_name), "%s", s.name);
            sv_off = !on;
            panel_open(service_draw);
        }
    }
    y = sy + (n > 0 ? n : 1) * C_ROW_H + 24;
    if ((f = fopen("/system/autostart.txt", "r"))) {    /* the programs that start with the system */
        char list[8][120];
        while (rows < 8 && fgets(line, sizeof(line), f)) {
            int l = (int)strlen(line);
            while (l && (line[l - 1] == '\n' || line[l - 1] == '\r' || line[l - 1] == ' ')) line[--l] = 0;
            if (line[0] == '/') snprintf(list[rows++], sizeof(list[0]), "%s", line);
        }
        fclose(f);
        sy = c_group(&win, CX, y, CW, "PROGRAMS AT START", rows ? rows : 1);
        if (!rows) c_group_row(&win, CX, sy, CW, 0, "None", 0);
        for (int i = 0; i < rows; i++) c_group_row(&win, CX, sy + i * C_ROW_H, CW, i, list[i], 0);
        y = sy + (rows ? rows : 1) * C_ROW_H + 10;
    }
    y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr("In the Terminal: services"), C_FONT_NORMAL, c_theme.text_dim);
    return y + 16;
}

/* --- Update Colibri ---------------------------------------------------------------
   General -> "Update Colibri...": looks for a USB stick with a newer Colibri, again
   and again while the window is open. The kernel does the work (kernel/update.c):
   it takes over the screen, shows a bar and restarts the PC. */
static void update_draw(void) {
    static uint64_t last;
    char line[160], small[200];
    int x, y, inner = RD_W - 56, ready, bh = c_font_height(C_FONT_NORMAL);
    if (update.state != C_UPDATE_READY || c_millis() - last > 4000) { c_update_look(&update); last = c_millis(); }
    ready = update.state == C_UPDATE_READY;
    if (ready) {
        snprintf(line, sizeof(line), "Colibri %s is on the stick.", update.new_version);
        snprintf(small, sizeof(small), "%s has %s now. Your account, files, apps and settings stay. "
                 "It takes about a minute, then the PC restarts -- save your work first.",
                 update.drive, update.old_version[0] ? update.old_version : "an older version");
    } else if (update.state == C_UPDATE_NOT_NEWER) {
        snprintf(line, sizeof(line), "Colibri %s is up to date.", update.old_version);
        snprintf(small, sizeof(small), "The stick has version %s.", update.new_version);
    } else {
        snprintf(line, sizeof(line), "This is Colibri %s.", update.old_version);
        snprintf(small, sizeof(small), "%s%sPlug in a USB stick with a newer Colibri. It shows up here by itself.",
                 panel_msg ? panel_msg : "", panel_msg ? " " : "");      /* (pulled out in the middle: why it stopped) */
    }
    panel_card(PANEL_HEAD + c_font_height(C_FONT_BOLD) + 10 + 3 * (bh + 4) + 16 + (ready ? panel_end_height() : 32 + 26), "Update Colibri", &x, &y);
    c_text(&rw, x, y, line, C_FONT_BOLD, c_theme.text);
    y += c_font_height(C_FONT_BOLD) + 10;
    c_text_wrap(&rw, x, y, inner, small, C_FONT_NORMAL, c_theme.text_dim);
    y += 3 * (bh + 4) + 16;
    if (!ready) {
        if (c_button(&rw, &rui, x + inner - 110, y, 110, 32, "Close", 1) || rui.key == K_ESC || rui.key == K_ENTER) panel_close();
        return;
    }
    if (panel_end(x, y, "Update and Restart")) {
        static char why[120];
        c_update_run(&update);                      /* does not come back when it worked */
        snprintf(why, sizeof(why), "%s.", update.error[0] ? update.error : "The update did not start");
        panel_msg = why;
    }
}

/* --- Reset This PC ---------------------------------------------------------------
   General -> "Reset This PC...": the panel explains what happens. With the
   password the screen goes black and the little show plays: the hummingbird
   flies in, a cat jumps at it, both fall out of the screen. Then the kernel
   takes over the screen, erases everything with a bar that shows how far it
   is, and restarts. */
static CColor r_alpha(CColor c, float a) { return (c & 0xFFFFFF) | (uint32_t)(255 * (a < 0 ? 0 : a > 1 ? 1 : a)) << 24; }

/* The little show on a black screen (show.c draws it); returns when the cat
   and the hummingbird have fallen out */
static void reset_show(void) {
    uint64_t start = c_millis();
    int pts = show_bird_points(rw.h), font = c_font("Colibri", pts), cw = RD_W, ch = 420;
    ShowMask bird = {0, 0, 0};
    uint8_t *mask = 0;
    if (font >= 0) {        /* the bird glyph as a grey picture: white on black in a corner, then read back */
        int bw = c_text_width(C_CHAR_BIRD, font) + 4, bh = c_font_height(font) + 4;
        int pw = bw * rw.scale, ph = bh * rw.scale, x0 = pw, y0 = ph, x1 = -1, y1 = -1;
        if (pw < rw.pw && ph < rw.ph) {
            c_fill(&rw, 0, 0, bw, bh, C_RGB(0, 0, 0));
            c_text(&rw, 2, 2, C_CHAR_BIRD, font, C_RGB(255, 255, 255));
            for (int y = 0; y < ph; y++)
                for (int x = 0; x < pw; x++)
                    if ((rw.pixels[(long)y * rw.pw + x] >> 8 & 255) > 8) {
                        if (x < x0) x0 = x;
                        if (x > x1) x1 = x;
                        if (y < y0) y0 = y;
                        if (y > y1) y1 = y;
                    }
            if (x1 >= x0 && (mask = malloc((size_t)(x1 - x0 + 1) * (y1 - y0 + 1)))) {
                bird.a = mask;
                bird.w = x1 - x0 + 1;
                bird.h = y1 - y0 + 1;
                for (int y = 0; y < bird.h; y++)
                    for (int x = 0; x < bird.w; x++)
                        mask[y * bird.w + x] = (uint8_t)(rw.pixels[(long)(y0 + y) * rw.pw + x0 + x] >> 8 & 255);
            }
        }
    }
    c_cursor_show(0);                                       /* (back by itself if this window goes away) */
    for (;;) {
        float t = (c_millis() - start) / 1000.0f, a = c_ease(t / 0.5f);
        CEvent e;
        if (t > show_length()) break;
        show_frame(&rw, mask ? &bird : 0, t);
        if (a < 1) {                                        /* the window shrinks away */
            int w = (int)(cw * (1 - 0.3f * a)), h = (int)(ch * (1 - 0.3f * a));
            c_round_rect(&rw, (rw.w - w) / 2, (rw.h - h) / 2, w, h, 16, r_alpha(c_theme.dark ? C_RGB(40, 42, 50) : C_RGB(248, 248, 250), 1 - a));
        }
        c_present(&rw);
        while (c_event(&e, 0)) ;                            /* keep answering */
        c_event(&e, 12);
    }
    free(mask);
    c_fill(&rw, 0, 0, rw.w, rw.h, C_RGB(0, 0, 0));
    c_present(&rw);
}

static void reset_draw(void) {
    int x, y, h, bh = c_font_height(C_FONT_NORMAL), inner = RD_W - 56;
    static const char *what[] = {"your files (documents, downloads, desktop)", "apps you installed",
                                 "your settings, the password and saved WiFi networks"};
    h = c_font_height(C_FONT_BOLD) + 10 + 3 * (bh + 8) + 6 + 3 * (bh + 4) + 16;
    panel_card(PANEL_HEAD + h + panel_end_height(), "Reset This PC?", &x, &y);
    h += y;                                         /* where the password and the buttons begin */
    c_text(&rw, x, y, "Everything of yours will be erased:", C_FONT_BOLD, c_theme.text);
    y += c_font_height(C_FONT_BOLD) + 10;
    for (int i = 0; i < 3; i++) {
        c_circle(&rw, x + 8, y + bh / 2, 3, C_COLOR_BAD);
        c_text(&rw, x + 20, y, what[i], C_FONT_NORMAL, c_theme.text);
        y += bh + 8;
    }
    c_text_wrap(&rw, x, y + 6, inner, "Colibri itself stays. The PC restarts and the setup begins, like on the first day. "
                "This cannot be undone.", C_FONT_NORMAL, c_theme.text_dim);
    if (panel_end(x, h, "Erase Everything")) {
        reset_show();
        c_reset_pc();                               /* does not come back */
        c_cursor_show(1);
        panel_msg = "The reset did not start.";
    }
}

/* --- Users ---------------------------------------------------------------------
   Everyone with an account on this PC: a list, and a page of their own for each (sub 1).
   Changing anything needs sudo: the password of someone who may use sudo, once, then
   the Settings may for 5 minutes. Rights: "may use sudo" (an administrator) and "may
   sign in" (off = the account is switched off, the files stay).
   Adding someone, a new password and deleting happen in a window of their own
   (user_dialog) that waits until it is done, like Open and Save. */
static char u_name[40];                 /* the user of the page of their own */
static char u_sudo_pw[130];
static const char *u_msg;
static int u_msg_bad;

static void u_say(const char *m, int bad) { u_msg = m; u_msg_bad = bad; }
static const char *u_why(int r) {
    return r == -C_EEXIST ? "There is already someone with that name."
         : r == -C_EINVAL ? "Name: letters, digits, - and _ (at most 24). Password: at least 4 characters."
         : r == -C_EBUSY ? "Not you yourself while you are signed in."
         : r == -C_EPERM ? "The last one who may sign in and use sudo must keep both."
         : r == -C_ENOSPC ? "8 users at most." : "That did not work.";
}
static int u_locked(void) { int r = c_sudo(0, 0); return r != 0 && r != 1; }   /* 0 = allowed now, 1 = no password at all */

/* Each person's colour (their round picture). Kept by Settings: "settings.ucolor_<name>";
   none chosen yet: one from the name, so that not everyone looks the same. */
static const CColor u_palette[] = {
    C_RGB(255, 149, 0), C_RGB(255, 69, 58), C_RGB(255, 55, 95), C_RGB(175, 82, 222),
    C_RGB(88, 86, 214), C_RGB(10, 132, 255), C_RGB(48, 176, 199), C_RGB(52, 199, 89),
};
#define U_COLOURS ((int)(sizeof(u_palette) / sizeof(u_palette[0])))
static void u_colour_key(const char *name, char *key, int max) {
    int n = snprintf(key, (size_t)max, "ucolor_");
    for (const char *p = name; *p && n < max - 1; p++) key[n++] = (char)tolower((unsigned char)*p);
    key[n] = 0;
}
static int u_colour(const char *name) {             /* -> index in u_palette */
    char k[48];
    unsigned h = 0;
    long long v;
    u_colour_key(name, k, sizeof(k));
    v = c_pref_int(k, -1);
    if (v >= 0 && v < U_COLOURS) return (int)v;
    for (const char *p = name; *p; p++) h = h * 31 + (unsigned)tolower((unsigned char)*p);
    return (int)(h % U_COLOURS);
}
static void u_colour_set(const char *name, int i) {
    char k[48];
    u_colour_key(name, k, sizeof(k));
    if (i < 0) c_pref_delete(k);
    else c_pref_set_int(k, C_PREF_INT, i);
}

/* the round picture: the first letter on a soft gradient (no name yet: the person symbol) */
static void u_avatar(CWindow *w, int x, int y, int size, const char *name, CColor color) {
    c_smooth_rect(w, x, y, size, size, size / 2.0f, c_shade(color, 22), color, 0);
    if (name && name[0]) {
        char init[2] = {(char)toupper((unsigned char)name[0]), 0};
        int f = size >= 60 ? c_font("Inter-SemiBold", size * 2 / 5) : size > 40 ? C_FONT_LARGE : C_FONT_BOLD;
        if (f < 0) f = C_FONT_LARGE;
        c_text(w, x + (size - c_text_width(init, f)) / 2, y + (size - c_font_height(f)) / 2, init, f, C_RGB(255, 255, 255));
    } else c_draw_glyph(w, x + size / 4, y + size / 4, size / 2, C_SYM_USERS, C_RGB(255, 255, 255));
}

/* a row of colour dots, centred at cx: u_colour_click first (so the picture drawn before the dots has the
   new colour already), then u_colour_dots draws them with a ring around *at */
#define U_DOT_STEP 26
static int u_colour_click(CUi *u, int cx, int cy, int *at) {      /* 1 = another was clicked */
    int x0 = cx - (U_COLOURS - 1) * U_DOT_STEP / 2;
    for (int i = 0; i < U_COLOURS; i++)
        if (u->clicked && c_ui_hover(u, x0 + i * U_DOT_STEP - 12, cy - 12, 24, 24) && i != *at) { *at = i; return 1; }
    return 0;
}
static void u_colour_dots(CWindow *w, int cx, int cy, int at, CColor ground) {
    int x0 = cx - (U_COLOURS - 1) * U_DOT_STEP / 2;
    for (int i = 0; i < U_COLOURS; i++) {
        int x = x0 + i * U_DOT_STEP;
        if (i == at) { c_circle(w, x, cy, 12, u_palette[i]); c_circle(w, x, cy, 10, ground); }
        c_circle(w, x, cy, 8, u_palette[i]);
    }
}

/* --- The window of its own: New User, a new password, Delete ----------------------- */
enum { UD_ADD, UD_PASSWORD, UD_DELETE };
#define UD_W 500
#define UD_BAR 64                           /* the bar at the bottom: what went wrong, the buttons */
#define UD_LABEL 150                        /* where the fields begin in a row */
static struct {
    CWindow w;
    CUi ui;
    int mode, result, colour, admin, keep_files, enter, locked, own;   /* own: one's own password, without sudo: the old one */
    char name[40], pw[130], pw2[130], sudo_pw[130];
    const char *msg;
} ud;

/* a row on a card with a label and a field in it */
static int ud_field_row(int x, int y, int w, int i, const char *label, int id, char *text, int max, const char *hint, int secret) {
    c_group_row(&ud.w, x, y, w, i, label, 0);
    if (secret) c_password_field(&ud.w, &ud.ui, id, x + UD_LABEL, y + 4, w - UD_LABEL - 6, text, max, hint);
    else c_textfield(&ud.w, &ud.ui, id, x + UD_LABEL, y + 4, w - UD_LABEL - 6, text, max, hint);
    return y + C_ROW_H;
}
static int ud_caption(int x, int y, int w, const char *t, CColor c) {
    return y + 6 + c_text_wrap(&ud.w, x + 4, y + 6, w - 8, c_tr(t), C_FONT_NORMAL, c) + 14;
}
/* the password of someone who may use sudo, when Settings may not yet */
static int ud_sudo_group(int x, int y, int w) {
    if (!ud.locked) return y;
    if (ud.own) {                                       /* one's own password: the old one, no administrator */
        y = c_group(&ud.w, x, y, w, "CURRENT PASSWORD", 1);
        y = ud_field_row(x, y, w, 0, "Password", 4, ud.sudo_pw, sizeof(ud.sudo_pw), "The one you sign in with now", 1);
        return y + 20;
    }
    y = c_group(&ud.w, x, y, w, "ADMINISTRATOR", 1);
    y = ud_field_row(x, y, w, 0, "Password", 4, ud.sudo_pw, sizeof(ud.sudo_pw), "Of someone who may use sudo", 1);
    return y + 20;
}
/* sudo first, when it is asked: 1 = may go on */
static int ud_sudo_ok(void) {
    int r;
    if (!ud.locked) return 1;
    if (!ud.sudo_pw[0]) { ud.msg = "Type the password of an administrator first."; ud.ui.focus = 4; return 0; }
    r = c_sudo(ud.sudo_pw, 0);
    memset(ud.sudo_pw, 0, sizeof(ud.sudo_pw));
    if (r < 0) { ud.msg = c_sudo_text(r); ud.ui.focus = 4; return 0; }
    ud.locked = 0;
    return 1;
}
/* how tall the window is (it fits a screen 800 high, with the bars): the person on top, the mode's groups,
   the password of an administrator when it is asked, the bar */
static int ud_height(int mode, int locked) {
    int h = mode == UD_ADD ? 450 : mode == UD_PASSWORD ? 380 : 320;
    return h + (locked ? 90 : 0) + UD_BAR;
}

static void ud_add(int x, int y, int w) {
    int r;
    y = c_group(&ud.w, x, y, w, "ACCOUNT", 3);
    y = ud_field_row(x, y, w, 0, "Name", 1, ud.name, 25, "Letters and digits", 0);
    y = ud_field_row(x, y, w, 1, "Password", 2, ud.pw, sizeof(ud.pw), "Optional", 1);
    y = ud_field_row(x, y, w, 2, "Verify", 3, ud.pw2, sizeof(ud.pw2), "The password again", 1);
    y += 20;
    y = c_group(&ud.w, x, y, w, "PERMISSIONS", 1);
    c_group_row(&ud.w, x, y, w, 0, "Administrator", 0);
    c_switch(&ud.w, &ud.ui, x + w - 64, y + (C_ROW_H - 28) / 2, &ud.admin);
    y = ud_caption(x, y + C_ROW_H, w, ud.admin ? "May use sudo: install apps, change the system and the other users."
                                               : "Gets their own Desktop, Documents and Downloads. Cannot change the system.", c_theme.text_dim);
    ud_sudo_group(x, y, w);
    if (ud.result != 1) return;                                     /* (the button: below, in the bar) */
    ud.result = -1;
    if (!ud.name[0]) { ud.msg = "Type a name."; ud.ui.focus = 1; return; }
    if (strcmp(ud.pw, ud.pw2)) { ud.msg = "The two passwords are not the same."; ud.ui.focus = 3; return; }
    if (ud.pw[0] && strlen(ud.pw) < 4) { ud.msg = "The password needs at least 4 characters."; ud.ui.focus = 2; return; }
    if (!ud_sudo_ok()) return;
    r = c_user_add(ud.name, ud.pw[0] ? ud.pw : 0, C_RIGHT_LOGIN | (ud.admin ? C_RIGHT_SUDO : 0));
    if (r < 0) { ud.msg = u_why(r); return; }
    u_colour_set(ud.name, ud.colour);
    ud.result = 1;
}

static void ud_password(int x, int y, int w) {
    int r;
    y = c_group(&ud.w, x, y, w, "NEW PASSWORD", 2);
    y = ud_field_row(x, y, w, 0, "Password", 2, ud.pw, sizeof(ud.pw), "At least 4 characters", 1);
    y = ud_field_row(x, y, w, 1, "Verify", 3, ud.pw2, sizeof(ud.pw2), "The password again", 1);
    y = ud_caption(x, y, w, "Leave both empty for no password: then the account signs in without one.", c_theme.text_dim);
    ud_sudo_group(x, y, w);
    if (ud.result != 1) return;
    ud.result = -1;
    if (strcmp(ud.pw, ud.pw2)) { ud.msg = "The two passwords are not the same."; ud.ui.focus = 3; return; }
    if (ud.pw[0] && strlen(ud.pw) < 4) { ud.msg = "The password needs at least 4 characters."; ud.ui.focus = 2; return; }
    if (ud.own) {                                       /* (the kernel checks the old one: kernel/sudo.c) */
        if (!ud.pw[0]) { ud.msg = "Type a new password: without sudo it cannot be taken away."; ud.ui.focus = 2; return; }
        r = c_sudo(ud.sudo_pw[0] ? ud.sudo_pw : 0, ud.pw);
        memset(ud.sudo_pw, 0, sizeof(ud.sudo_pw));
        if (r < 0) { ud.msg = r == -C_EINVAL ? "The password needs at least 4 characters." : c_sudo_text(r); ud.ui.focus = 4; return; }
        ud.result = 1;
        return;
    }
    if (!ud_sudo_ok()) return;
    r = c_user_password(ud.name, ud.pw[0] ? ud.pw : 0);
    if (r < 0) { ud.msg = u_why(r); return; }
    ud.result = 1;
}

static void ud_delete(int x, int y, int w) {
    char t[200];
    int r;
    y = c_group(&ud.w, x, y, w, 0, 1);
    c_group_row(&ud.w, x, y, w, 0, "Keep their files", 0);
    c_switch(&ud.w, &ud.ui, x + w - 64, y + (C_ROW_H - 28) / 2, &ud.keep_files);
    snprintf(t, sizeof(t), c_tr(ud.keep_files ? "The account goes. The files in /users/%s stay."
                                              : "The account goes, and all files in /users/%s with it -- for good."), ud.name);
    y += C_ROW_H + 6;
    y += c_text_wrap(&ud.w, x + 4, y, w - 8, t, C_FONT_NORMAL, ud.keep_files ? c_theme.text_dim : C_COLOR_BAD) + 20;
    ud_sudo_group(x, y, w);
    if (ud.result != 1) return;
    ud.result = -1;
    if (!ud_sudo_ok()) return;
    r = c_user_delete(ud.name, !ud.keep_files);
    if (r < 0) { ud.msg = u_why(r); return; }
    u_colour_set(ud.name, -1);
    ud.result = 1;
}

/* one picture of the window: the person on top, the mode's groups, the bar */
static void ud_frame(void) {
    static const char *const buttons[] = {"Create User", "Save", "Delete User"};
    int ww = ud.w.w, wh = ud.w.h, x = 32, w = ww - 64, y = 22, by = wh - UD_BAR + (UD_BAR - 32) / 2, bw, clicked;
    const char *ok = buttons[ud.mode];
    char t[120];
    c_fill(&ud.w, 0, 0, ww, wh, c_theme.background);
    if (ud.mode == UD_ADD) u_colour_click(&ud.ui, ww / 2, y + 68 + 14 + 12, &ud.colour);
    u_avatar(&ud.w, (ww - 68) / 2, y, 68, ud.name, u_palette[ud.colour]);
    y += 68 + 14;
    if (ud.mode == UD_ADD) {                            /* their colour */
        u_colour_dots(&ud.w, ww / 2, y + 12, ud.colour, c_theme.background);
        y += 24 + 22;
    } else {
        snprintf(t, sizeof(t), c_tr(ud.mode == UD_DELETE ? "Delete %s?" : "A new password for %s"), ud.name);
        c_text(&ud.w, (ww - c_text_width(t, C_FONT_LARGE)) / 2, y, t, C_FONT_LARGE, c_theme.text);
        y += c_font_height(C_FONT_LARGE) + 24;
    }
    /* the bar first: its button says "go" to the mode's part, which checks and does it */
    c_fill(&ud.w, 0, wh - UD_BAR, ww, 1, c_theme.line);
    bw = c_text_width(c_tr(ok), C_FONT_BOLD) + 44;
    if (bw < 130) bw = 130;
    {
        CColor accent = c_theme.accent, accent_text = c_theme.accent_text;
        if (ud.mode == UD_DELETE) { c_theme.accent = C_COLOR_BAD; c_theme.accent_text = C_RGB(255, 255, 255); }   /* (a red button) */
        clicked = c_button(&ud.w, &ud.ui, ww - 24 - bw, by, bw, 32, ok, 1);
        c_theme.accent = accent;
        c_theme.accent_text = accent_text;
    }
    if (c_button(&ud.w, &ud.ui, ww - 24 - bw - 12 - 100, by, 100, 32, "Cancel", 0)) { ud.result = 0; return; }
    if (ud.msg) {
        c_clip(&ud.w, 24, wh - UD_BAR, ww - 24 - bw - 12 - 100 - 12 - 24, UD_BAR);
        c_text_wrap(&ud.w, 24, wh - UD_BAR + 12, ww - 24 - bw - 12 - 100 - 12 - 24, c_tr(ud.msg), C_FONT_NORMAL, C_COLOR_BAD);
        c_clip(&ud.w, 0, 0, 0, 0);
    }
    if (clicked || ud.enter) { ud.result = 1; ud.msg = 0; }
    ud.enter = 0;
    switch (ud.mode) {
    case UD_ADD: ud_add(x, y, w); break;
    case UD_PASSWORD: ud_password(x, y, w); break;
    case UD_DELETE: ud_delete(x, y, w); break;
    }
}

/* Open it and wait until it is done: 1 = done (added, changed, deleted), 0 = cancelled */
static int user_dialog(int mode, const char *name) {
    static const char *const titles[] = {"New User", "Change Password", "Delete User"};
    static const int order[3][4] = {{1, 2, 3, 4}, {2, 3, 4, 0}, {4, 0, 0, 0}};     /* Tab goes through the fields */
    CEvent e;
    memset(&ud, 0, sizeof(ud));
    ud.mode = mode;
    ud.locked = u_locked();
    if (name) snprintf(ud.name, sizeof(ud.name), "%s", name);
    if (mode == UD_PASSWORD && ud.locked) {             /* one's own password needs no administrator, only the old one */
        char me[40];
        ud.own = c_whoami(me, sizeof(me)) == 0 && !strcasecmp(me, ud.name);
    }
    ud.colour = mode == UD_ADD ? 0 : u_colour(ud.name);
    if (c_window_open(&ud.w, UD_W, ud_height(mode, ud.locked), titles[mode], WINDOW_TRANSPARENT) < 0) return 0;
    ud.ui.focus = mode == UD_DELETE ? (ud.locked ? 4 : 0) : order[mode][0];
    ud.result = -1;
    c_dialog_begin();
    for (;;) {
        ud_frame();
        c_ui_end(&ud.ui);
        if (ud.result >= 0) break;
        c_present(&ud.w);
        if (!c_dialog_event(&ud.w, &e, ud.ui.focus ? 530 : -1)) continue;      /* (the cursor blinks) */
        if (e.type == EV_CLOSE) break;
        if (e.type == EV_KEY && e.key == K_ESC) break;
        if (e.type == EV_KEY && e.key == K_ENTER) { ud.enter = 1; continue; }
        if (e.type == EV_KEY && e.key == K_TAB) {
            int n = 0, at = 0;
            while (n < 4 && order[mode][n] && (order[mode][n] != 4 || ud.locked)) n++;
            for (int i = 0; i < n; i++) if (order[mode][i] == ud.ui.focus) at = i;
            if (n) ud.ui.focus = order[mode][(at + ((e.mods & MOD_SHIFT) ? n - 1 : 1)) % n];
            continue;
        }
        c_ui_event(&ud.ui, &e);
    }
    memset(ud.pw, 0, sizeof(ud.pw));
    memset(ud.pw2, 0, sizeof(ud.pw2));
    memset(ud.sudo_pw, 0, sizeof(ud.sudo_pw));
    c_window_close(&ud.w);
    c_dialog_end();
    c_theme_load();
    return ud.result == 1;
}

/* --- The pages in the Settings window ---------------------------------------------- */
#define U_ROW 58
static int users_list_page(int y) {
    CUser u[16];
    int n = c_users(u, 16), sy, fh = c_font_height(C_FONT_NORMAL), bw;
    if (n <= 0) {
        c_text_wrap(&win, CX, y, CW, c_tr("There is only you, without an account yet. Set a password (General, or sudo passwd in the "
                                          "Terminal) -- then you can add more people here."), C_FONT_NORMAL, c_theme.text_dim);
        return 0;
    }
    if (n > 16) n = 16;
    sy = c_group(&win, CX, y, CW, "PEOPLE ON THIS PC", 0);
    c_round_rect(&win, CX, sy, CW, n * U_ROW, 12, c_theme.surface);
    for (int i = 0; i < n; i++) {
        int ry = sy + i * U_ROW, on = (u[i].rights & C_RIGHT_LOGIN) != 0, hover = !panel_draw && c_group_row_lit(&win, &ui, CX, ry, CW, U_ROW, 0);
        const char *role = (u[i].rights & C_RIGHT_SUDO) ? "Administrator" : "Standard";
        char v[80];
        if (i > 0) c_fill(&win, CX + 66, ry, CW - 66 - 16, 1, c_theme.line);
        u_avatar(&win, CX + 14, ry + (U_ROW - 38) / 2, 38, u[i].name, on ? u_palette[u_colour(u[i].name)] : C_RGB(142, 146, 160));
        c_text(&win, CX + 66, ry + U_ROW / 2 - fh - 1, u[i].name, C_FONT_BOLD, c_theme.text);
        snprintf(v, sizeof(v), "%s%s", c_tr(role), on ? "" : c_tr(", switched off"));
        c_text(&win, CX + 66, ry + U_ROW / 2 + 1, v, C_FONT_NORMAL, c_theme.text_dim);
        if (u[i].current) {                                 /* "You": a small tag */
            const char *you = c_tr("You");
            int tw = c_text_width(you, C_FONT_NORMAL) + 18;
            c_round_rect(&win, CX + CW - 36 - tw, ry + (U_ROW - 24) / 2, tw, 24, 12, c_theme.dark ? C_RGBA(255, 255, 255, 26) : C_RGBA(0, 0, 0, 14));
            c_text(&win, CX + CW - 36 - tw + 9, ry + (U_ROW - fh) / 2, you, C_FONT_NORMAL, c_theme.text_dim);
        }
        c_text_right(&win, CX + CW - 16, ry + (U_ROW - fh) / 2, "\xE2\x80\xBA", C_FONT_BOLD, c_theme.text_dim);
        if (hover && ui.clicked) {
            snprintf(u_name, sizeof(u_name), "%s", u[i].name);
            sub = 1; sub_title = u_name; u_say(0, 0);
            memset(u_sudo_pw, 0, sizeof(u_sudo_pw));
            ui.focus = u_locked() ? 60 : 0;
        }
    }
    y = sy + n * U_ROW + 14;
    bw = c_text_width(c_tr("Add User..."), C_FONT_BOLD) + 40;
    if (c_button(&win, &ui, CX + CW - bw, y, bw, C_BUTTON_H, "Add User...", 0) && user_dialog(UD_ADD, 0)) u_say(0, 0);
    y += C_BUTTON_H + 18;
    y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr("Every user has their own Documents, Desktop and Downloads (in /users). On the lock screen "
                     "everyone picks their name. An administrator may use sudo: install apps, change the system and the users."),
                     C_FONT_NORMAL, c_theme.text_dim);
    return y + 16;
}

static int u_find(CUser *me) {
    CUser u[16];
    int n = c_users(u, 16);
    for (int i = 0; i < n && i < 16; i++) if (!strcasecmp(u[i].name, u_name)) { *me = u[i]; return 1; }
    return 0;
}

/* locked: a card that asks for the password of someone who may use sudo. 1 = may change things */
static int u_unlock_card(int *y) {
    int r, enter, fw = CW - 32 - 110 - 12, fh = c_font_height(C_FONT_NORMAL);
    if (!u_locked()) return 1;
    c_round_rect(&win, CX, *y, CW, 104, 12, c_theme.surface);
    c_draw_glyph(&win, CX + 16, *y + 13, 18, C_SYM_LOCK, c_theme.text_dim);
    c_text(&win, CX + 42, *y + 12 + (18 - fh) / 2 + 1, c_tr("Changes need the password of someone who may use sudo."), C_FONT_NORMAL, c_theme.text_dim);
    enter = c_password_field(&win, &ui, 60, CX + 16, *y + 52, fw, u_sudo_pw, sizeof(u_sudo_pw), "Password");
    if (c_button(&win, &ui, CX + CW - 16 - 110, *y + 54, 110, 32, "Unlock", 1) || enter) {
        r = c_sudo(u_sudo_pw, 0);
        memset(u_sudo_pw, 0, sizeof(u_sudo_pw));
        u_say(r < 0 ? c_sudo_text(r) : 0, r < 0);
        if (r == 0) ui.focus = 0;
    }
    *y += 104 + 20;
    return 0;
}

static int users_one_page(int y) {
    CUser me;
    int sudo_on, login_on, sy, colour, fh = c_font_height(C_FONT_NORMAL);
    if (!u_find(&me)) { sub = 0; return 0; }
    colour = u_colour(me.name);
    /* the person: picture, name, what they are; their colour on the right */
    if (CW >= 520 && u_colour_click(&ui, CX + CW - 20 - (U_COLOURS - 1) * U_DOT_STEP / 2 - 12, y + 48, &colour)) u_colour_set(me.name, colour);
    c_round_rect(&win, CX, y, CW, 96, 12, c_theme.surface);
    u_avatar(&win, CX + 18, y + 16, 64, me.name, (me.rights & C_RIGHT_LOGIN) ? u_palette[colour] : C_RGB(142, 146, 160));
    {   /* a long name stops before the colours (and under the toolbar when scrolled) */
        int top = y > C_TOOLBAR_H ? y : C_TOOLBAR_H;
        c_clip(&win, CX + 100, top, CW - 100 - (CW >= 520 ? 230 : 16), y + 96 - top);
        c_text(&win, CX + 100, y + 22, me.name, C_FONT_LARGE, c_theme.text);
        c_clip(&win, C_SIDEBAR_W, C_TOOLBAR_H, win.w - C_SIDEBAR_W, win.h - C_TOOLBAR_H);    /* (the page's own clip again) */
    }
    c_text(&win, CX + 100, y + 26 + c_font_height(C_FONT_LARGE),
           c_tr(me.current ? "Signed in now" : me.has_password ? "Has a password" : "No password"), C_FONT_NORMAL, c_theme.text_dim);
    if (CW >= 520) u_colour_dots(&win, CX + CW - 20 - (U_COLOURS - 1) * U_DOT_STEP / 2 - 12, y + 48, colour, c_theme.surface);
    y += 96 + 24;
    if (u_unlock_card(&y)) {
        sudo_on = (me.rights & C_RIGHT_SUDO) != 0;
        login_on = (me.rights & C_RIGHT_LOGIN) != 0;
        sy = c_group(&win, CX, y, CW, "PERMISSIONS", 2);
        c_group_row(&win, CX, sy, CW, 0, "Administrator (may use sudo)", 0);
        if (c_switch(&win, &ui, CX + CW - 64, sy + (C_ROW_H - 28) / 2, &sudo_on)) {
            int r = c_user_rights(me.name, (sudo_on ? C_RIGHT_SUDO : 0) | (login_on ? C_RIGHT_LOGIN : 0));
            u_say(r < 0 ? u_why(r) : 0, r < 0);
        }
        c_group_row(&win, CX, sy + C_ROW_H, CW, 1, "May sign in", 0);
        if (c_switch(&win, &ui, CX + CW - 64, sy + C_ROW_H + (C_ROW_H - 28) / 2, &login_on)) {
            int r = c_user_rights(me.name, (sudo_on ? C_RIGHT_SUDO : 0) | (login_on ? C_RIGHT_LOGIN : 0));
            u_say(r < 0 ? u_why(r) : 0, r < 0);
        }
        y = sy + 2 * C_ROW_H + 20;
    }
    if (u_msg) { y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr(u_msg), C_FONT_NORMAL, u_msg_bad ? C_COLOR_BAD : C_COLOR_GOOD) + 14; }
    /* what can be done with the account: rows that open the window of its own */
    sy = c_group(&win, CX, y, CW, "ACCOUNT", me.current ? 1 : 2);
    for (int i = 0; i < (me.current ? 1 : 2); i++) {
        int ry = sy + i * C_ROW_H, hover = !panel_draw && c_group_row_lit(&win, &ui, CX, ry, CW, C_ROW_H, 0);
        if (i) c_fill(&win, CX + 16, ry, CW - 32, 1, c_theme.line);
        c_text(&win, CX + 16, ry + (C_ROW_H - fh) / 2, c_tr(i ? "Delete User..." : "Change Password..."), C_FONT_NORMAL, i ? C_COLOR_BAD : c_theme.text);
        if (hover && ui.clicked) {
            ui.clicked = 0;
            if (user_dialog(i ? UD_DELETE : UD_PASSWORD, me.name)) {
                if (i) { sub = 0; u_say(0, 0); return 0; }
                u_say("The password is changed.", 0);
            }
        }
    }
    return sy + (me.current ? 1 : 2) * C_ROW_H + 16;
}

static int users_section(int y) {
    return sub ? users_one_page(y) : users_list_page(y);
}

/* --- Appearance ------------------------------------------------------------- */
/* Wallpapers: the SDK's row of previews (also in the first setup); a click sets SET_WALLPAPER */
static int wallpaper_group(int y) {
    int h = c_wallpaper_picker(0, &ui, 0, 0, CW - 32, 4, 0), cy;      /* (how tall: the card goes behind) */
    if (!h) return y;
    cy = c_group(&win, CX, y, CW, "WALLPAPER", 0);
    c_round_rect(&win, CX, cy, CW, h + 32, 12, c_theme.surface);
    c_wallpaper_picker(&win, &ui, CX + 16, cy + 16, CW - 32, 4, 1);
    return cy + h + 32 + 16;
}

static int appearance_colours(int y) {
    int glass = c_theme.glass, dark = c_theme.dark, sy, saving = c_setting(SET_POWER_SAVE);
    int locked = c_setting(SET_GLASS_LOCKED) || saving, rows = locked ? 1 : 2;   /* (power saving: no glass) */
    sy = c_group(&win, CX, y, CW, "WINDOWS", rows);
    if (!locked) {          /* too slow for glass (speed test at the start): the switch is not offered */
        c_group_row(&win, CX, sy, CW, 0, "Glass look", 0);
        if (c_switch(&win, &ui, CX + CW - 64, sy + (C_ROW_H - 28) / 2, &glass)) c_setting_set(SET_GLASS, glass);
    }
    c_group_row(&win, CX, sy + (rows - 1) * C_ROW_H, CW, rows - 1, "Dark mode", 0);
    if (c_switch(&win, &ui, CX + CW - 64, sy + (rows - 1) * C_ROW_H + (C_ROW_H - 28) / 2, &dark)) c_setting_set(SET_DARK, dark);

    y = sy + rows * C_ROW_H + 16;
    if (!locked)
        y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr("The glass look blurs what lies behind windows, the dock and the bars. "
                         "Without it everything is drawn solid, which is faster on old PCs."), C_FONT_NORMAL, c_theme.text_dim) + 8;
    if (saving)
        y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr("The glass look is off while power saving is on (Battery & Power)."),
                         C_FONT_NORMAL, c_theme.text_dim) + 8;
    {   /* the accent colour: buttons, marks, what is chosen (also: accent in the Terminal) */
        unsigned now = (unsigned)c_setting(SET_ACCENT) & 0xFFFFFF;
        int n = c_accent_count(), step = (CW - 32) / n, r = step / 2 - 6 > 14 ? 14 : step / 2 - 6;
        y += 16;
        sy = c_group(&win, CX, y, CW, "ACCENT COLOUR", 1);
        for (int i = 0; i < n; i++) {
            const CAccent *a = c_accent(i);
            int cx = CX + 16 + step * i + step / 2, cy = sy + C_ROW_H / 2;
            CColor col = C_RGB((a->rgb >> 16) & 255, (a->rgb >> 8) & 255, a->rgb & 255);
            if (a->rgb == now) { c_circle(&win, cx, cy, r + 4, col); c_circle(&win, cx, cy, r + 2, c_theme.surface); }
            c_circle(&win, cx, cy, r, col);
            if (c_ui_hover(&ui, cx - r - 4, cy - r - 4, 2 * r + 8, 2 * r + 8) && ui.clicked && a->rgb != now) c_setting_set(SET_ACCENT, (int)a->rgb);
        }
        y = sy + C_ROW_H;
    }
    {   /* the dock: small to big, taken over when the mouse lets go (every window draws again then) */
        static int size = -1, held;
        int now = c_setting(SET_DOCK_SIZE), fh = c_font_height(C_FONT_NORMAL);
        if (size < 0 || (!ui.down && !held)) size = now;
        y += 16;
        sy = c_group(&win, CX, y, CW, "DOCK", 1);
        c_text(&win, CX + 16, sy + (C_ROW_H - fh) / 2, c_tr("Small"), C_FONT_NORMAL, c_theme.text_dim);
        c_text_right(&win, CX + CW - 16, sy + (C_ROW_H - fh) / 2, c_tr("Large"), C_FONT_NORMAL, c_theme.text_dim);
        c_slider(&win, &ui, CX + 70, sy + (C_ROW_H - 28) / 2, CW - 140, &size, 36, 72);
        if (ui.down) held = 1;                          /* (the click alone came before the slider moved: */
        else if (held) {                                /*  the size is taken when the mouse lets go) */
            held = 0;
            if (size != now) c_setting_set(SET_DOCK_SIZE, size);
        }
        y = sy + C_ROW_H;
    }
    return y + 16;
}
static int appearance(int y) {
    if (sub == 1) return appearance_colours(y);
    if (sub == 2) return wallpaper_group(y);
    y = c_group(&win, CX, y, CW, 0, 2);
    y = nav_row_sym(y, 0, C_SYM_APPEARANCE, C_RGB(72, 72, 90), "Colours", c_tr(c_theme.dark ? "Dark" : "Light"), 1, "Colours");
    y = nav_row_sym(y, 1, C_SYM_DESKTOP, C_RGB(90, 200, 250), "Wallpaper", 0, 2, "Wallpaper");
    return y + 16;
}

/* --- Sound ------------------------------------------------------------------------ */
static int sound_section(int y) {
    CSoundInfo i;
    int vol, muted, sy, fh = c_font_height(C_FONT_NORMAL), works;
    char t[32];
    if (c_audio_info(&i) < 0) { memset(&i, 0, sizeof(i)); i.volume = 50; }
    works = i.state == C_SOUND_WORKS;
    vol = i.volume;
    muted = i.muted;
    sy = c_group(&win, CX, y, CW, "OUTPUT", 2);
    c_group_row(&win, CX, sy, CW, 0, "Sound chip", works ? i.card : c_tr(i.state == C_SOUND_WAIT ? "Starting ..." : "None"));
    c_group_row(&win, CX, sy + C_ROW_H, CW, 1, "Plays on", works ? c_tr(i.output) : "-");
    y = sy + 2 * C_ROW_H + 16;
    if (!works && i.state != C_SOUND_WAIT && i.why[0])
        y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr(i.why), C_FONT_NORMAL, C_COLOR_BAD) + 16;
    {   /* every speaker, jack and HDMI of every sound chip: one is picked, or "Automatic" */
        static char list[1024], picked[64];
        char *names[16];
        int n = 0, playing = -1;
        if (c_audio_outputs(list, sizeof(list)) < 0) list[0] = 0;
        if (c_audio_picked(picked, sizeof(picked)) < 0) picked[0] = 0;
        for (char *p = list; *p && n < 16; ) {
            char *e = strchr(p, '\n');
            if (e) *e = 0;
            if (p[0] == '*') playing = n;
            names[n++] = p + 1;
            if (!e) break;
            p = e + 1;
        }
        if (n > 1) {
            sy = c_group(&win, CX, y, CW, "PLAY ON", n + 1);
            for (int k = 0; k <= n; k++) {
                const char *name = k ? names[k - 1] : c_tr("Automatic");
                int ry = sy + k * C_ROW_H, chosen = k ? !strcmp(picked, names[k - 1]) : !picked[0];
                c_group_row(&win, CX, ry, CW, k, name, k && k - 1 == playing ? c_tr("plays now") : 0);
                if (chosen) {                           /* the picked one: a dot left of the name's place on the right */
                    int dx = CX + CW - 16 - 8 - (k && k - 1 == playing ? c_text_width(c_tr("plays now"), C_FONT_NORMAL) + 14 : 0);
                    c_circle(&win, dx, ry + C_ROW_H / 2, 7, c_theme.accent);
                    c_circle(&win, dx, ry + C_ROW_H / 2, 3, C_RGB(255, 255, 255));
                }
                if (!chosen && ui.clicked && c_ui_hover(&ui, CX, ry, CW, C_ROW_H)) c_audio_pick(k ? names[k - 1] : "");
            }
            y = sy + (n + 1) * C_ROW_H + 16;
        }
    }
    sy = c_group(&win, CX, y, CW, "VOLUME", 2);
    c_group_row(&win, CX, sy, CW, 0, "Volume", 0);
    c_draw_glyph(&win, CX + 118, sy + (C_ROW_H - 22) / 2, 22, c_sound_symbol(vol, muted), c_theme.text_dim);
    if (c_slider(&win, &ui, CX + 150, sy + (C_ROW_H - 28) / 2, CW - 150 - 80, &vol, 0, 100)) {
        c_audio_set_volume(vol);
        if (muted) c_audio_mute(0);
    }
    snprintf(t, sizeof(t), "%d %%", vol);
    c_text_right(&win, CX + CW - 16, sy + (C_ROW_H - fh) / 2, t, C_FONT_NORMAL, c_theme.text_dim);
    c_group_row(&win, CX, sy + C_ROW_H, CW, 1, "Mute", 0);
    if (c_switch(&win, &ui, CX + CW - 64, sy + C_ROW_H + (C_ROW_H - 28) / 2, &muted)) c_audio_mute(muted);
    y = sy + 2 * C_ROW_H + 16;
    if (works && c_button(&win, &ui, CX, y, 190, 32, "Play Test Sound", 0)) c_audio_test();
    if (works) y += 48;
    y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr("One volume for everything: Colibri apps and Linux programs (Firefox ...) "
                     "all play at it. The volume keys of a keyboard and the speaker at the top of the screen change it too."),
                     C_FONT_NORMAL, c_theme.text_dim) + 8;
    return y + 16;
}

/* --- Battery & Power ------------------------------------------------------------ */
static int power(int y) {
    int on = c_setting(SET_POWER_SAVE), light = c_setting(SET_BRIGHTNESS), sy, fh = c_font_height(C_FONT_NORMAL);
    CBattery b;
    char t[120];
    if (c_battery(&b) == 0 && b.state != C_BATTERY_NONE) {
        sy = c_group(&win, CX, y, CW, "BATTERY", 2);
        c_draw_battery(&win, CX + 18, sy + 22, 84, 44, &b, c_theme.text);
        if (b.percent >= 0) snprintf(t, sizeof(t), "%d %%", b.percent); else snprintf(t, sizeof(t), "Battery");
        c_text(&win, CX + 120, sy + 14, t, C_FONT_LARGE, b.state == C_BATTERY_DISCHARGING && b.percent <= C_BATTERY_LOW ? C_COLOR_BAD : c_theme.text);
        c_battery_text(&b, t, sizeof(t));
        if (b.state == C_BATTERY_FAILED) {
            c_text_wrap(&win, CX + 120, sy + 18 + c_font_height(C_FONT_LARGE), CW - 260, t, C_FONT_NORMAL, c_theme.text_dim);
            if (c_button(&win, &ui, CX + CW - 126, sy + 28, 110, 32, "Try Again", 0)) {
                c_battery_retry();
                c_notify("Colibri tries again at the next start");
            }
        } else {
            c_text(&win, CX + 120, sy + 18 + c_font_height(C_FONT_LARGE), t, C_FONT_NORMAL, c_theme.text_dim);
            /* on the right: what flows, and how much it holds compared with a new one */
            if (b.milliwatts > 0) {
                snprintf(t, sizeof(t), "%d.%d W", b.milliwatts / 1000, b.milliwatts / 100 % 10);
                c_text_right(&win, CX + CW - 16, sy + 20, t, C_FONT_NORMAL, c_theme.text);
            }
            if (b.health >= 0) {
                snprintf(t, sizeof(t), "Health %d %%", b.health);
                c_text_right(&win, CX + CW - 16, sy + 22 + fh, t, C_FONT_NORMAL, c_theme.text_dim);
            }
        }
        y = sy + 2 * C_ROW_H + 22;
    }
    sy = c_group(&win, CX, y, CW, "SCREEN", 1);
    c_group_row(&win, CX, sy, CW, 0, "Brightness", 0);
    if (c_slider(&win, &ui, CX + 150, sy + (C_ROW_H - 28) / 2, CW - 150 - 80, &light, C_BRIGHTNESS_MIN, 100)) c_setting_set(SET_BRIGHTNESS, light);
    snprintf(t, sizeof(t), "%d %%", light);
    c_text_right(&win, CX + CW - 16, sy + (C_ROW_H - fh) / 2, t, C_FONT_NORMAL, c_theme.text_dim);
    y = sy + C_ROW_H + 16;
    if (!c_setting(SET_BRIGHTNESS_REAL))
        y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr("Colibri cannot turn down this screen's light, so it darkens the picture instead. That saves no power."),
                         C_FONT_NORMAL, c_theme.text_dim) + 8;
    y += 16;
    sy = c_group(&win, CX, y, CW, "POWER", 1);
    c_group_row(&win, CX, sy, CW, 0, "Power saving", 0);
    if (c_switch(&win, &ui, CX + CW - 64, sy + (C_ROW_H - 28) / 2, &on)) c_setting_set(SET_POWER_SAVE, on);
    y = sy + C_ROW_H + 16;
    y += c_text_wrap(&win, CX + 4, y, CW - 8,
                c_tr("For laptops on battery, like the Surface. Colibri draws fewer pictures a second (animations "
                "are a bit less smooth), switches the glass look off and lets the processor rest whenever "
                "nothing happens. Your windows and files stay as they are."), C_FONT_NORMAL, c_theme.text_dim);
    return y + 16;
}

/* --- Fonts --------------------------------------------------------------------- */
#define MAX_FONT_FILES 32
static char font_names[MAX_FONT_FILES][48];
static int font_count = -1;

static int font_scroll;

static void fonts_section(int y) {
    int big = c_font("Colibri", 40), row = 40, sy, visible, total;
    if (font_count < 0) font_count = c_font_list(font_names, MAX_FONT_FILES);
    /* the Colibri font: every letter is a hummingbird */
    c_round_rect(&win, CX, y, CW, 84, 12, c_theme.surface);
    c_text(&win, CX + 18, y + 14, "Colibri", big, c_theme.text);
    c_text(&win, CX + CW - 18 - c_text_width(C_CHAR_BIRD " " C_CHAR_FLOWER " " C_CHAR_DEAD_BIRD, big), y + 14,
           C_CHAR_BIRD " " C_CHAR_FLOWER " " C_CHAR_DEAD_BIRD, big, c_theme.text);
    y += 84 + 20;
    sy = c_group(&win, CX, y, CW, "INSTALLED FONTS", 0);
    /* the list scrolls with the mouse wheel */
    visible = win.h - sy - 16;
    total = font_count * row;
    if (c_ui_hover(&ui, CX, sy, CW, visible)) font_scroll += ui.wheel * 3 * row / 2;
    if (font_scroll > total - visible) font_scroll = total - visible;
    if (font_scroll < 0) font_scroll = 0;
    c_round_rect(&win, CX, sy, CW, total < visible ? total : visible, 12, c_theme.surface);
    c_clip(&win, CX, sy, CW, visible);
    for (int i = 0; i < font_count; i++) {
        int ry = sy + i * row - font_scroll, f;
        char name[64];
        if (ry + row < sy || ry > sy + visible) continue;
        f = c_font(font_names[i], 18);
        if (f < 0 || !c_font_name(f, name, sizeof(name))) snprintf(name, sizeof(name), "%s", font_names[i]);
        if (i > 0) c_fill(&win, CX + 16, ry, CW - 32, 1, c_theme.line);
        c_text(&win, CX + 16, ry + (row - c_font_height(C_FONT_NORMAL)) / 2, name, C_FONT_NORMAL, c_theme.text_dim);
        if (f >= 0) c_text(&win, CX + 230, ry + (row - c_font_height(f)) / 2, "Hello, World! 0123", f, c_theme.text);
    }
    c_clip(&win, 0, 0, 0, 0);
    if (total > visible) {                                  /* scroll bar */
        int bh = visible * visible / total, by = sy + font_scroll * (visible - bh) / (total - visible);
        c_round_rect(&win, CX + CW - 8, by + 4, 4, bh - 8, 2, c_theme.dark ? C_RGBA(255, 255, 255, 70) : C_RGBA(0, 0, 0, 60));
    }
}

/* --- Network ---------------------------------------------------------------------
   Wi-Fi on/off, the networks nearby (a click joins; with a password, a small window asks for it),
   the connection, and the connection test (the SDK's, like the command "nettest"). */
static CWifiNet nets[12];
static int net_count;
static char join_pw[64], net_msg[160];
static CWifiJoin joining;               /* the network being joined (joining.name[0] = none; also the one a password is asked for) */
static uint64_t nets_looked;            /* when the list of networks was read last */
static CNetTest test;

static void wifi_join_start(const char *name, const char *pw) {
    c_wifi_join_start(&joining, name, pw);
    snprintf(net_msg, sizeof(net_msg), "%s", joining.message);
}
static void wifi_password_draw(void) {
    int x, y, inner = RD_W - 56, go = 0;
    char line[120];
    panel_card(PANEL_HEAD + c_font_height(C_FONT_BOLD) + 14 + 44 + 32 + 26, c_tr("Wi-Fi"), &x, &y);
    snprintf(line, sizeof(line), c_tr("Password for \"%s\""), joining.name);
    c_text(&rw, x, y, line, C_FONT_BOLD, c_theme.text);
    y += c_font_height(C_FONT_BOLD) + 14;
    if (c_password_field(&rw, &rui, 70, x, y, inner, join_pw, sizeof(join_pw), "Password")) go = 1;
    y += 44;
    if (c_button(&rw, &rui, x + inner - 140 - 12 - 110, y, 110, 32, "Cancel", 0) || rui.key == K_ESC) {
        memset(join_pw, 0, sizeof(join_pw)); joining.name[0] = 0; panel_close(); return;
    }
    if (c_button(&rw, &rui, x + inner - 140, y, 140, 32, "Join", 1) || go) {
        char name[33];
        snprintf(name, sizeof(name), "%s", joining.name);
        wifi_join_start(name, join_pw);
        memset(join_pw, 0, sizeof(join_pw));
        panel_close();
    }
}

/* Network: the Wi-Fi networks nearby (a click joins); gives the y below them */
static int nearby_networks(const CWifiStatus *w, int y) {
    char t[160];
    int sy, shown = net_count ? net_count : 1, bx;
    y += 10;
    bx = CX + CW - 140;
    if (c_button(&win, &ui, bx, y - 6, 140, 28, "Search Again", 0)) { c_wifi(1, t, sizeof(t)); nets_looked = 0; }
    sy = c_group(&win, CX, y, CW, "NETWORKS NEARBY", shown);
    if (!net_count) c_group_row(&win, CX, sy, CW, 0, w->state == 2 ? "Looking for networks ..." : "No networks found", 0);
    for (int i = 0; i < net_count; i++) {
        int ry = sy + i * C_ROW_H, ty = ry + (C_ROW_H - c_font_height(C_FONT_NORMAL)) / 2, here = w->state >= 3 && !strcmp(w->ssid, nets[i].ssid);
        int hover = c_ui_hover(&ui, CX, ry, CW, C_ROW_H) && !panel_draw;
        const char *right = here ? (w->state == 4 ? "Connected" : "Joining ...") : nets[i].secure == 2 ? "Cannot be joined" :
                            joining.name[0] && !strcmp(joining.name, nets[i].ssid) ? "Joining ..." : nets[i].secure ? "Password" : "Open";
        if (i > 0) c_fill(&win, CX + 52, ry, CW - 68, 1, c_theme.line);
        if (hover && !here && nets[i].secure != 2) c_round_rect(&win, CX + 4, ry + 4, CW - 8, C_ROW_H - 8, 8, c_theme.surface2);
        c_draw_wifi(&win, CX + 16, ry + (C_ROW_H - 22) / 2, 22, nets[i].signal >= 66 ? 3 : nets[i].signal >= 40 ? 2 : 1, c_theme.text, c_theme.line);
        c_text(&win, CX + 52, ty, nets[i].ssid[0] ? nets[i].ssid : c_tr("(hidden network)"), here ? C_FONT_BOLD : C_FONT_NORMAL, c_theme.text);
        c_text_right(&win, CX + CW - 16, ty, c_tr(right), C_FONT_NORMAL, here && w->state == 4 ? C_COLOR_GOOD : c_theme.text_dim);
        if (hover && ui.clicked && !here && nets[i].secure != 2 && nets[i].ssid[0]) {
            if (nets[i].secure) {                       /* a password first */
                snprintf(joining.name, sizeof(joining.name), "%s", nets[i].ssid);   /* (not checked while it is asked) */
                panel_open(wifi_password_draw);
            } else wifi_join_start(nets[i].ssid, "");
        }
    }
    return sy + shown * C_ROW_H + 24;
}

/* Network: the connection test with its button; gives the y below it */
static int connection_test(int y) {
    char t[160];
    int sy;
    if (c_button(&win, &ui, CX + CW - 170, y - 6, 170, 28, test.state == C_NETTEST_RUNNING ? "Testing ..." : "Test Connection", 0)
        && test.state != C_NETTEST_RUNNING) c_net_test_start(&test, 5);
    sy = c_group(&win, CX, y, CW, "CONNECTION TEST", 3);
    for (int i = 0; i < 3; i++) {
        static const char *labels[3] = { "Router", "Internet", "Finding names (DNS)" };
        CColor col = c_theme.text_dim;
        if (!test.state || test.state == C_NETTEST_NO_NETWORK) snprintf(t, sizeof(t), "-");
        else if (i < 2 && test.sent[i] == 0) snprintf(t, sizeof(t), "%s", c_tr("waiting ..."));
        else if (i < 2) {
            int avg = c_net_test_average(&test, i), lost = c_net_test_lost(&test, i);
            if (avg < 0) { snprintf(t, sizeof(t), "%s", c_tr("no answer")); col = C_COLOR_BAD; }
            else {
                snprintf(t, sizeof(t), c_tr("%d ms  ·  %d %% lost"), avg, lost);
                col = lost >= 10 || avg >= (i ? 150 : 50) ? C_COLOR_WARN : C_COLOR_GOOD;
            }
        } else if (!test.dns_ms) snprintf(t, sizeof(t), "%s", test.state == C_NETTEST_RUNNING ? c_tr("waiting ...") : "-");
        else if (test.dns_ms < 0) { snprintf(t, sizeof(t), "%s", c_tr("not found")); col = C_COLOR_BAD; }
        else { snprintf(t, sizeof(t), c_tr("found in %d ms"), test.dns_ms); col = C_COLOR_GOOD; }
        c_group_row(&win, CX, sy + i * C_ROW_H, CW, i, labels[i], 0);
        c_text_right(&win, CX + CW - 16, sy + i * C_ROW_H + (C_ROW_H - c_font_height(C_FONT_NORMAL)) / 2, t, C_FONT_NORMAL, col);
    }
    y = sy + 3 * C_ROW_H + 12;
    y += c_text_wrap(&win, CX + 4, y, CW - 8, test.state ? c_tr(c_net_test_verdict(&test)) :
                     c_tr("Measures how fast the router and the internet answer and how many answers get lost. In the Terminal: nettest"),
                     C_FONT_NORMAL, c_theme.text_dim);
    return y + 16;
}

static const char *const net_states[] = { "No network card", "Not connected", "Getting an address ...", "Connected" };

/* Wi-Fi: the switch, where it is, what it joins by itself; then the networks nearby */
static int wifi_page(const CWifiStatus *w, int y) {
    char t[160];
    int on = w->card == 2 && !w->off, value = on, rows = !w->card ? 1 : 3, sy;
    sy = c_group(&win, CX, y, CW, "WI-FI", rows);
    if (!w->card) c_group_row(&win, CX, sy, CW, 0, "Wi-Fi", c_tr("No Wi-Fi card in this PC"));
    else {
        c_group_row(&win, CX, sy, CW, 0, "Wi-Fi", w->card == 3 ? c_tr("The card did not start") : 0);
        if (w->card != 3 && c_switch(&win, &ui, CX + CW - 16 - 52, sy + (C_ROW_H - 30) / 2, &value)) c_wifi_power(value);
        c_wifi_power_due();                         /* (after the knob has slid: switching on waits for the card) */
        if (on && w->state == 4) snprintf(t, sizeof(t), c_tr("%s  ·  signal %d %%"), w->ssid, w->signal);
        else snprintf(t, sizeof(t), "%s", c_tr(!on ? "Off" : w->state == 3 ? "Joining ..." : w->state == 2 ? "Looking for networks ..." : "Not connected"));
        c_group_row(&win, CX, sy + C_ROW_H, CW, 1, "Network", t);
        c_group_row(&win, CX, sy + 2 * C_ROW_H, CW, 2, "Joins by itself", w->saved[0] ? w->saved : c_tr("Nothing saved yet"));
        if (w->saved[0] && c_button(&win, &ui, CX + CW - 16 - 90 - c_text_width(w->saved, C_FONT_NORMAL) - 16, sy + 2 * C_ROW_H + 7, 90, 30, "Forget", 0))
            c_wifi_forget();
    }
    y = sy + rows * C_ROW_H + 10;
    if (net_msg[0]) { c_text(&win, CX + 4, y, net_msg, C_FONT_NORMAL, C_COLOR_BAD); y += c_font_height(C_FONT_NORMAL) + 10; }
    return on ? nearby_networks(w, y) : y + 14;
}

/* the connection: how this PC is in the network */
static int connection_page(const CNetInfo *n, int y) {
    char t[160];
    int rows = n->state == 3 ? 6 : 2, sy = c_group(&win, CX, y, CW, "CONNECTION", rows);
    snprintf(t, sizeof(t), "%s%s", c_tr(net_states[n->state & 3]), n->state ? c_tr(n->wifi ? " (Wi-Fi)" : " (cable)") : "");
    c_group_row(&win, CX, sy, CW, 0, "Internet", t);
    c_group_row(&win, CX, sy + C_ROW_H, CW, 1, "Card", n->card[0] ? n->card : "-");
    if (n->state == 3) {
        c_group_row(&win, CX, sy + 2 * C_ROW_H, CW, 2, "Address", c_ip_text(n->ip));
        c_group_row(&win, CX, sy + 3 * C_ROW_H, CW, 3, "Router", c_ip_text(n->gateway));
        c_group_row(&win, CX, sy + 4 * C_ROW_H, CW, 4, "DNS", c_ip_text(n->dns));
        snprintf(t, sizeof(t), "%02x:%02x:%02x:%02x:%02x:%02x", n->mac[0], n->mac[1], n->mac[2], n->mac[3], n->mac[4], n->mac[5]);
        c_group_row(&win, CX, sy + 5 * C_ROW_H, CW, 5, "MAC address", t);
    }
    return sy + rows * C_ROW_H + 24;
}

static int network(int y) {
    CWifiStatus w;
    CNetInfo n;
    char t[160];
    int on;
    if (c_wifi_status(&w) < 0) memset(&w, 0, sizeof(w));
    c_net_info(&n);
    on = w.card == 2 && !w.off;
    if (on && c_millis() - nets_looked > 3000) { nets_looked = c_millis(); net_count = c_wifi_networks(nets, 12); if (net_count < 0) net_count = 0; }
    if (joining.name[0] && !panel_draw && !c_wifi_join_check(&joining, &w) && joining.message[0])   /* joining: did it work? */
        snprintf(net_msg, sizeof(net_msg), "%s", joining.message);
    if (sub == 1) return wifi_page(&w, y);
    if (sub == 2) return connection_page(&n, y);
    if (sub == 3) return connection_test(y);
    y = c_group(&win, CX, y, CW, 0, 3);
    if (!w.card) snprintf(t, sizeof(t), "%s", c_tr("No Wi-Fi card"));
    else if (on && w.state == 4) snprintf(t, sizeof(t), "%s", w.ssid);
    else snprintf(t, sizeof(t), "%s", c_tr(!on ? "Off" : "Not connected"));
    y = nav_row_sym(y, 0, C_SYM_NETWORK, C_RGB(10, 132, 255), "Wi-Fi", t, 1, "Wi-Fi");
    snprintf(t, sizeof(t), "%s%s", c_tr(net_states[n.state & 3]), n.state ? c_tr(n.wifi ? " (Wi-Fi)" : " (cable)") : "");
    y = nav_row_sym(y, 1, C_SYM_COMPUTER, C_RGB(142, 146, 160), "Connection", t, 2, "Connection");
    y = nav_row_sym(y, 2, C_SYM_GLOBE, C_RGB(48, 176, 199), "Connection Test", test.state != C_NETTEST_DONE ? 0 : c_tr(strcmp(c_net_test_verdict(&test), "Everything is fine.") ? "Problem found" : "Everything is fine"),
                3, "Connection Test");
    return y + 16;
}

/* --- Remote Login (SSH) -------------------------------------------------------------
   Signing in to this PC from another computer, off from the start (kernel/ssh.c,
   bin/sshd.c). Only with a key; a new computer shows its key together with the code
   from here. */
static void remote_panel(const char *title, const char *line, const char *text, const char *button, int what) {
    int x, y, inner = RD_W - 56, bh = c_font_height(C_FONT_NORMAL);
    panel_card(PANEL_HEAD + c_font_height(C_FONT_BOLD) + 10 + 4 * (bh + 4) + 16 + panel_end_height(), title, &x, &y);
    c_text(&rw, x, y, line, C_FONT_BOLD, c_theme.text);
    y += c_font_height(C_FONT_BOLD) + 10;
    c_text_wrap(&rw, x, y, inner, text, C_FONT_NORMAL, c_theme.text_dim);
    y += 4 * (bh + 4) + 16;
    if (panel_end(x, y, button)) {
        if (c_ssh(what, 0) < 0) { panel_msg = "That did not work."; return; }
        panel_close();
    }
}
static void remote_on_draw(void) {
    remote_panel("Remote Login", "Let other computers sign in to this PC?",
                 "Only computers you add here can do it, and only as the person signed in at this PC. They can read and change "
                 "your files and start commands. Switch it on only in networks you trust.", "Switch On", C_SSH_ON);
}
static void remote_code_draw(void) {
    remote_panel("Add a Computer", "Show a code for a new computer?",
                 "The code works once and for 5 minutes. Whoever types it may sign in to this PC from then on, so do not show "
                 "it to anyone you do not trust.", "Show Code", C_SSH_NEW_CODE);
}
/* the computers that may sign in as the one who is signed in here, the newest first */
static void remote_list(int y) {
    static char lines[32][200];
    char me[40], text[96];
    size_t ml;
    FILE *f = fopen(C_SSH_LIST_FILE, "r");
    int n = 0, show, sy;
    if (!f) return;
    if (c_whoami(me, sizeof(me)) != 0) me[0] = 0;
    ml = strlen(me);
    while (n < 32 && fgets(lines[n], sizeof(lines[0]), f)) {        /* (a line: see C_SSH_LIST_FILE) */
        char *key = lines[n] + ml + 1 + C_SSH_TYPE_LEN;
        if (strncmp(lines[n], me, ml) || lines[n][ml] != '\t' || strncmp(lines[n] + ml + 1, C_SSH_KEY_TYPE, C_SSH_TYPE_LEN)) continue;
        memmove(lines[n], key, strlen(key) + 1);
        lines[n][strcspn(lines[n], "\r\n")] = 0;
        n++;
    }
    fclose(f);
    if (!n) return;
    show = (win.h - 16 - y - 30) / C_ROW_H;
    if (show > n) show = n;
    if (show < 1) return;
    sy = c_group(&win, CX, y, CW, n > show ? "COMPUTERS THAT MAY SIGN IN (THE NEWEST)" : "COMPUTERS THAT MAY SIGN IN", show);
    for (int i = 0; i < show; i++) {
        char *key = lines[n - 1 - i], *note = strchr(key, ' ');
        if (note) *note++ = 0;
        snprintf(text, sizeof(text), "%s   ·   ...%s", note ? note : "", strlen(key) > 8 ? key + strlen(key) - 8 : key);
        text[0] = text[0] == 'a' ? 'A' : text[0];
        c_group_row(&win, CX, sy + i * C_ROW_H, CW, i, text, "");
        if (c_button(&win, &ui, CX + CW - 16 - 90, sy + i * C_ROW_H + 7, 90, 30, "Remove", 0)) c_ssh_forget(key);
    }
}
static void remote(int y) {
    if (sub == 1) { remote_list(y); return; }           /* (its own page) */
    CSsh s;
    char t[128], who[80];
    int sy;
    memset(&s, 0, sizeof(s));
    c_ssh(C_SSH_INFO, &s);
    sy = c_group(&win, CX, y, CW, "REMOTE LOGIN (SSH)", s.on ? 4 : 1);
    c_group_row(&win, CX, sy, CW, 0, "Other computers may sign in", s.on ? "" : "Off");
    if (c_button(&win, &ui, CX + CW - 16 - 120 - (s.on ? 0 : 40), sy + 7, 120, 30, s.on ? "Switch Off" : "Switch On...", 0)) {
        if (s.on) c_ssh(C_SSH_OFF, 0);
        else panel_open(remote_on_draw);
    }
    if (s.on) {
        char print[80] = "";
        FILE *f = fopen(C_SSH_PRINT_FILE, "r");
        if (f) { if (fgets(print, sizeof(print), f)) print[strcspn(print, "\r\n")] = 0; fclose(f); }
        if (c_ssh_me(who, sizeof(who))) snprintf(t, sizeof(t), "ssh %s", who);
        else snprintf(t, sizeof(t), "No network right now");
        c_group_row(&win, CX, sy + C_ROW_H, CW, 1, "On the other computer, type", t);
        if (s.code_seconds > 0) {
            snprintf(t, sizeof(t), "%.3s %s   ·   %d:%02d left", s.code, s.code + 3, s.code_seconds / 60, s.code_seconds % 60);
            c_group_row(&win, CX, sy + 2 * C_ROW_H, CW, 2, "Code, as the password", t);
        } else {
            c_group_row(&win, CX, sy + 2 * C_ROW_H, CW, 2, "Add a computer", "");
            if (c_button(&win, &ui, CX + CW - 16 - 120, sy + 2 * C_ROW_H + 7, 120, 30, "Show Code...", 0)) panel_open(remote_code_draw);
        }
        c_group_row(&win, CX, sy + 3 * C_ROW_H, CW, 3, "", "");
        c_text(&win, CX + 16, sy + 3 * C_ROW_H + (C_ROW_H - c_font_height(C_FONT_NORMAL)) / 2,
               print[0] ? print : "This PC's key is being made ...", C_FONT_NORMAL, c_theme.text);
    }
    y = sy + (s.on ? 4 : 1) * C_ROW_H + 10;
    c_text_wrap(&win, CX + 4, y, CW - 8, s.on ?
                "The other computer needs a key (ssh-keygen -t ed25519). The first time, compare what ssh shows there with "
                "\"SHA256:...\" above, this PC's key." :
                "With this, someone with an SSH program on another computer can sign in here: look at files, copy them, start "
                "commands. Nobody can sign in with your password, only with a key you allowed.", C_FONT_NORMAL, c_theme.text_dim);
    y += (s.on ? 2 : 3) * (c_font_height(C_FONT_NORMAL) + 4) + 16;
    y = c_group(&win, CX, y, CW, 0, 1);
    nav_row_sym(y, 0, C_SYM_REMOTE, C_RGB(48, 176, 199), "Computers That May Sign In", 0, 1, "Computers That May Sign In");
}

/* --- Apps --------------------------------------------------------------------- */
typedef struct { char name[48], dir[32], version[16], size[24], sub[96]; uint32_t *icon; } AppInfo;
static AppInfo apps[32];
static int app_count = -1;

static void load_apps(void) {
    DIR *d = opendir("/apps");
    struct dirent *e;
    app_count = 0;
    if (!d) return;
    while ((e = readdir(d)) && app_count < 32) {
        char p[300];
        FILE *f;
        AppInfo *a = &apps[app_count];
        if (e->d_name[0] == '.') continue;
        snprintf(p, sizeof(p), "/apps/%s", e->d_name);
        if (!c_is_app_dir(p)) continue;
        snprintf(p, sizeof(p), "/apps/%s/hidden", e->d_name);
        if ((f = fopen(p, "r"))) { fclose(f); continue; }          /* desktop, taskbar */
        snprintf(a->dir, sizeof(a->dir), "%s", e->d_name);
        c_app_title(e->d_name, a->name, sizeof(a->name));
        c_app_subtitle(e->d_name, a->sub, sizeof(a->sub));
        snprintf(p, sizeof(p), "/apps/%s", e->d_name);
        a->icon = c_load_app_icon(p, 28);
        if (!c_app_version(e->d_name, a->version, sizeof(a->version))) a->version[0] = 0;
        c_size_text(a->size, sizeof(a->size), (unsigned long long)c_folder_size(p));
        app_count++;
    }
    closedir(d);
}

static int privacy_row(int y, int i, const char *path, const char *name, uint32_t *icon);
/* one app's own page: what it is, how big, where; whether it may use the network */
static int app_page(int y, const AppInfo *a) {
    char t[160], path[64];
    int sy, big = c_font_height(C_FONT_LARGE);
    snprintf(path, sizeof(path), "/apps/%s", a->dir);
    if (a->icon) c_image(&win, CX, y, 28, 28, a->icon); else c_draw_app_letter_icon(&win, CX, y, 28, a->name);
    c_text(&win, CX + 40, y + (28 - big) / 2, a->name, C_FONT_LARGE, c_theme.text);
    if (a->sub[0]) { y += 34; c_text(&win, CX + 40, y, a->sub, C_FONT_NORMAL, c_theme.text_dim); y += 4; }   /* what it is */
    y += 48;
    sy = c_group(&win, CX, y, CW, "ABOUT", 3);
    if (a->version[0]) snprintf(t, sizeof(t), "%s", a->version); else snprintf(t, sizeof(t), "%s", c_tr("Part of Colibri"));
    c_group_row(&win, CX, sy, CW, 0, "Version", t);
    c_group_row(&win, CX, sy + C_ROW_H, CW, 1, "Size", a->size);
    c_group_row(&win, CX, sy + 2 * C_ROW_H, CW, 2, "Folder", path);
    y = sy + 3 * C_ROW_H + 24;
    sy = c_group(&win, CX, y, CW, "MAY USE THE NETWORK", 1);
    y = privacy_row(sy, 0, path, a->name, a->icon);
    return y + 16;
}

static int apps_section(int y) {
    int fh = c_font_height(C_FONT_NORMAL);
    if (app_count < 0) load_apps();
    if (sub >= 100 && sub - 100 < app_count) return app_page(y, &apps[sub - 100]);
    y = c_group(&win, CX, y, CW, "INSTALLED", app_count ? app_count : 1);
    for (int i = 0; i < app_count; i++) {
        int ry = y + i * C_ROW_H, hover = !panel_draw && c_group_row_lit(&win, &ui, CX, ry, CW, C_ROW_H, 0);
        if (i > 0) c_fill(&win, CX + 56, ry, CW - 72, 1, c_theme.line);
        if (apps[i].icon) c_image(&win, CX + 16, ry + 8, 28, 28, apps[i].icon);
        else c_draw_app_letter_icon(&win, CX + 16, ry + 8, 28, apps[i].name);
        c_text(&win, CX + 56, ry + (C_ROW_H - fh) / 2, apps[i].name, C_FONT_NORMAL, c_theme.text);
        if (apps[i].sub[0]) {                                   /* what it is, after the name (as far as there is room) */
            int sx = CX + 56 + c_text_width(apps[i].name, C_FONT_NORMAL) + 10;
            c_clip(&win, sx, ry > C_TOOLBAR_H ? ry : C_TOOLBAR_H, CX + CW - 120 - sx, C_ROW_H);
            c_text(&win, sx, ry + (C_ROW_H - fh) / 2, apps[i].sub, C_FONT_NORMAL, c_theme.text_dim);
            c_clip(&win, C_SIDEBAR_W, C_TOOLBAR_H, win.w - C_SIDEBAR_W, win.h - C_TOOLBAR_H);    /* (the page's own clip again) */
        }
        c_text_right(&win, CX + CW - 36, ry + (C_ROW_H - fh) / 2, apps[i].size, C_FONT_NORMAL, c_theme.text_dim);
        c_text_right(&win, CX + CW - 16, ry + (C_ROW_H - fh) / 2, "\xE2\x80\xBA", C_FONT_BOLD, c_theme.text_dim);
        if (hover && ui.clicked) { sub = 100 + i; sub_title = apps[i].name; }
    }
    if (!app_count) c_group_row(&win, CX, y, CW, 0, "No apps found", 0);
    y += (app_count ? app_count : 1) * C_ROW_H + 10;
    y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr("In the Terminal: apps"), C_FONT_NORMAL, c_theme.text_dim);
    return y + 16;
}

/* --- Privacy: which programs may use the network (the kernel keeps to the list: kernel/sock.c) ----------------
   The apps and the runtimes, each with a switch. Changing needs the password (a small window asks). */
static char pv_path[128], pv_name[64];
static int pv_block;
static void privacy_draw(void) {
    int x, y, inner = RD_W - 56, bh = c_font_height(C_FONT_NORMAL);
    char line[160];
    snprintf(line, sizeof(line), c_tr(pv_block ? "No network for %s?" : "Network for %s again?"), pv_name);
    panel_card(PANEL_HEAD + c_font_height(C_FONT_BOLD) + 10 + 3 * (bh + 4) + 16 + panel_end_height(), c_tr("Privacy"), &x, &y);
    c_text(&rw, x, y, line, C_FONT_BOLD, c_theme.text);
    y += c_font_height(C_FONT_BOLD) + 10;
    c_text_wrap(&rw, x, y, inner, c_tr(pv_block ? "It gets no connection at all from its next one on: no web, no names, no ping. Its other work goes on."
                                                : "It may connect to the internet again."), C_FONT_NORMAL, c_theme.text_dim);
    y += 3 * (bh + 4) + 16;
    if (panel_end(x, y, pv_block ? "Block" : "Allow")) {
        if (c_net_block(pv_path, pv_block) < 0) { panel_msg = c_tr("The list could not be changed."); return; }
        panel_close();
    }
}
static int privacy_row(int y, int i, const char *path, const char *name, uint32_t *icon) {
    int on = !c_net_blocked(path), was = on, fh = c_font_height(C_FONT_NORMAL);
    if (i > 0) c_fill(&win, CX + 56, y, CW - 72, 1, c_theme.line);
    if (icon) c_image(&win, CX + 16, y + 8, 28, 28, icon); else c_draw_app_letter_icon(&win, CX + 16, y + 8, 28, name);
    c_text(&win, CX + 56, y + (C_ROW_H - fh) / 2, name, C_FONT_NORMAL, c_theme.text);
    if (!on) c_text_right(&win, CX + CW - 16 - 64, y + (C_ROW_H - fh) / 2, c_tr("no network"), C_FONT_NORMAL, C_COLOR_WARN);
    if (c_switch(&win, &ui, CX + CW - 64, y + (C_ROW_H - 28) / 2, &on) && on != was) {
        snprintf(pv_path, sizeof(pv_path), "%s", path);
        snprintf(pv_name, sizeof(pv_name), "%s", name);
        pv_block = !on;
        panel_open(privacy_draw);
    }
    return y + C_ROW_H;
}
/* Screen recording: who sees the screen now (apps must ask first; the red sign in the top bar shows it too) */
static int privacy_screen(int y) {
    CCaptureUse u[C_CAPTURES];
    int n = c_captures(u), sy, shown = 0;
    char t[160];
    y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr("An app must ask before it sees the screen. While one does, a red sign shows in the top bar: a click on it shows what it sees, or ends it."),
                     C_FONT_NORMAL, c_theme.text_dim) + 14;
    for (int i = 0; i < n; i++) shown += u[i].state != 0;
    sy = c_group(&win, CX, y, CW, "SEES THE SCREEN NOW", shown ? shown : 1);
    if (!shown) c_group_row(&win, CX, sy, CW, 0, "Nobody", 0);
    for (int i = 0, r = 0; i < n; i++) {
        if (!u[i].state) continue;
        snprintf(t, sizeof(t), "%s", u[i].what);
        c_group_row(&win, CX, sy + r * C_ROW_H, CW, r, u[i].program, t);
        r++;
    }
    return sy + (shown ? shown : 1) * C_ROW_H + 16;
}

static int privacy(int y) {
    static char runtimes[8][40];
    static int nr = -1;
    int sy, rows;
    char path[160];
    if (app_count < 0) load_apps();
    if (nr < 0) {                                       /* the runtimes: Python, Java ... (their programs use the network too) */
        DIR *d = opendir("/system/runtimes");
        struct dirent *e;
        nr = 0;
        while (d && (e = readdir(d)) && nr < 8) if (e->d_name[0] != '.') snprintf(runtimes[nr++], sizeof(runtimes[0]), "%s", e->d_name);
        if (d) closedir(d);
    }
    if (sub == 2) return privacy_screen(y);
    if (sub != 1) {                                     /* the overview */
        char list[64][128], t[64];
        CCaptureUse u[C_CAPTURES];
        int blocked = c_net_blocked_list(list, 64), seeing = 0, n = c_captures(u);
        for (int i = 0; i < n; i++) seeing += u[i].state != 0;
        y = c_group(&win, CX, y, CW, 0, 2);
        if (blocked) snprintf(t, sizeof(t), c_tr("%d without network"), blocked); else snprintf(t, sizeof(t), "%s", c_tr("All may"));
        y = nav_row_sym(y, 0, C_SYM_NETWORK, C_RGB(10, 132, 255), "Network", t, 1, "Network");
        if (seeing) snprintf(t, sizeof(t), c_tr("%d now"), seeing); else snprintf(t, sizeof(t), "%s", c_tr("Nobody now"));
        y = nav_row_sym(y, 1, C_SYM_DESKTOP, C_RGB(175, 82, 222), "Screen Recording", t, 2, "Screen Recording");
        return y + 16;
    }
    y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr("Programs whose switch is off get no network at all. In the Terminal: privacy"),
                     C_FONT_NORMAL, c_theme.text_dim) + 14;
    rows = app_count + nr;
    sy = c_group(&win, CX, y, CW, "MAY USE THE NETWORK", rows ? rows : 1);
    y = sy;
    for (int i = 0; i < app_count; i++) {
        snprintf(path, sizeof(path), "/apps/%s", apps[i].dir);
        y = privacy_row(y, i, path, apps[i].name, apps[i].icon);
    }
    for (int i = 0; i < nr; i++) {
        char name[64];
        snprintf(path, sizeof(path), "/system/runtimes/%s", runtimes[i]);
        snprintf(name, sizeof(name), "%s (%s)", runtimes[i], c_tr("runtime"));
        if (name[0] >= 'a' && name[0] <= 'z') name[0] = (char)(name[0] - 32);
        y = privacy_row(y, app_count + i, path, name, 0);
    }
    return y + 16;
}

/* --- Security: what Colibri guards, in plain words ------------------------------------------------ */
static int security(int y) {
    char key[40];
    int sy, hover;
    snprintf(key, sizeof(key), "%.16s ...", c_package_key());
    sy = c_group(&win, CX, y, CW, "PACKAGES", 4);
    c_group_row(&win, CX, sy, CW, 0, "Signed by Colibri", c_tr("installed with a check mark"));
    c_group_row(&win, CX, sy + C_ROW_H, CW, 1, "Not signed", c_tr("a warning first"));
    c_group_row(&win, CX, sy + 2 * C_ROW_H, CW, 2, "Changed after signing", c_tr("refused"));
    c_group_row(&win, CX, sy + 3 * C_ROW_H, CW, 3, "Colibri's key", key);
    y = sy + 4 * C_ROW_H + 24;
    sy = c_group(&win, CX, y, CW, "SYSTEM AND FILES", 4);
    c_group_row(&win, CX, sy, CW, 0, "Changing the system", c_tr("needs your password (sudo)"));
    c_group_row(&win, CX, sy + C_ROW_H, CW, 1, "Other users' files", c_tr("closed to you"));
    c_group_row(&win, CX, sy + 2 * C_ROW_H, CW, 2, "Passwords and keys", c_tr("no program can open them"));
    hover = !panel_draw && c_group_row_lit(&win, &ui, CX, sy + 3 * C_ROW_H, CW, C_ROW_H, 0);   /* (to the page Users) */
    c_group_row(&win, CX, sy + 3 * C_ROW_H, CW, 3, "Users and passwords", "\xE2\x80\xBA");
    if (hover && ui.clicked) { section = S_USERS; sub = 0; scroll = 0; u_say(0, 0); }
    y = sy + 4 * C_ROW_H + 12;
    y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr("Which apps may use the network or see the screen: Privacy."), C_FONT_NORMAL, c_theme.text_dim);
    return y + 16;
}

/* --- Default apps: which app opens which files (the rules: sdk/lib/opens.c) ----------------
   First the groups (pictures, code ...); a click on one shows its kinds of files, one by one. A choice
   for a kind counts before the one for its group. */
static int d_group = -1;
static CMenu d_menu;
static char d_what[4][24], d_name[40];      /* what the menu is for: endings, or "type:image"; a file name that stands for it */
static int d_whats;

static int d_endings(const char *list, char out[][24], int max) {     /* "jpg jpeg =Makefile" -> the endings */
    int n = 0;
    while (*list && n < max) {
        int l = (int)strcspn(list, " ");
        if (*list != '=' && l < 24) { memcpy(out[n], list, (size_t)l); out[n++][l] = 0; }
        list += l;
        while (*list == ' ') list++;
    }
    return n;
}

/* one row; 1 = its button was clicked, 2 = the row. group: "type:code" = the row of a whole group (a choice for one ending does not count there) */
static int d_row(int y, int i, const char *label, const char *file, const char *group) {
    char app[64], title[64], list[8][64];
    int more = group != 0, ok = 0;
    int hover = c_ui_hover(&ui, CX, y, CW, C_ROW_H) && !d_menu.open, bx = CX + CW - 190, hit;
    if (y + C_ROW_H < C_TOOLBAR_H || y > win.h) return 0;
    if (i) c_fill(&win, CX + 16, y, CW - 32, 1, c_theme.line);
    c_clip(&win, CX, C_TOOLBAR_H, bx - CX - 8, win.h - C_TOOLBAR_H);
    c_text(&win, CX + 16, y + (C_ROW_H - c_font_height(C_FONT_NORMAL)) / 2, label, C_FONT_NORMAL, more && hover ? c_theme.accent : c_theme.text);
    c_clip(&win, C_SIDEBAR_W, C_TOOLBAR_H, win.w - C_SIDEBAR_W, win.h - C_TOOLBAR_H);
    if (group) {
        int k = c_apps_for_file(file, list, 8);
        if (c_default_app(group, app, sizeof(app))) for (int j = 0; j < k; j++) ok |= !strcmp(list[j], app);
        if (!ok && k) { snprintf(app, sizeof(app), "%s", list[0]); ok = 1; }
    } else ok = c_app_folder_for_file(file, app, sizeof(app));
    if (ok) c_app_title(app, title, sizeof(title)); else snprintf(title, sizeof(title), "No app");
    hit = c_button(&win, &ui, bx, y + (C_ROW_H - C_BUTTON_H) / 2, 174, C_BUTTON_H, title, 0);
    if (hit) return 1;
    return more && ui.clicked && hover && ui.mx < bx ? 2 : 0;
}

static int defaults_section(int y) {
    const CFileType *t;
    const char *ends;
    char e[12][24], label[160], file[40], group[24];
    int n = 0, rows = 0, hit, clicked_group = -1, open_menu = 0;
    if (d_group < 0) {
        int shown[32] = {0}, first[32];
        for (int i = 0; c_file_type_list(i, &t, &ends); i++)
            if (t->group && t->group != C_TYPE_PROGRAM && t->group < 32 && !shown[t->group] && d_endings(ends, e, 12)) { shown[t->group] = 1; first[t->group] = i; rows++; }
        y = c_group(&win, CX, y, CW, "OPEN THESE FILES WITH", rows);
        for (int g = 1; g < 32; g++) {
            if (!shown[g]) continue;
            c_file_type_list(first[g], &t, &ends);
            d_endings(ends, e, 12);
            snprintf(file, sizeof(file), "x.%s", e[0]);
            snprintf(label, sizeof(label), "%s  \xE2\x80\xBA", c_type_group_name(g));
            snprintf(group, sizeof(group), "type:%s", c_type_group(g));
            hit = d_row(y + n * C_ROW_H, n, label, file, group);
            if (hit == 2) clicked_group = g;
            if (hit == 1) {
                open_menu = 1;
                d_whats = 1;
                snprintf(d_what[0], sizeof(d_what[0]), "%s", group);
                snprintf(d_name, sizeof(d_name), "%s", file);
            }
            n++;
        }
    } else {
        if (c_button(&win, &ui, CX, y - 8, 90, C_BUTTON_H, "\xE2\x80\xB9 Back", 0)) { d_group = -1; scroll = 0; return y; }
        y += 34;
        for (int i = 0; c_file_type_list(i, &t, &ends); i++) rows += t->group == d_group && d_endings(ends, e, 12);
        snprintf(label, sizeof(label), "%s", c_type_group_name(d_group));
        for (char *c = label; *c; c++) *c = (char)toupper((unsigned char)*c);
        y = c_group(&win, CX, y, CW, label, rows);
        for (int i = 0; c_file_type_list(i, &t, &ends); i++) {
            int k = t->group == d_group ? d_endings(ends, e, 12) : 0, l;
            if (!k) continue;
            l = snprintf(label, sizeof(label), "%s  ", t->name);
            for (int j = 0; j < k && j < 4; j++) l += snprintf(label + l, sizeof(label) - (size_t)l, " .%s", e[j]);
            snprintf(file, sizeof(file), "x.%s", e[0]);
            if (d_row(y + n * C_ROW_H, n, label, file, 0) == 1) {
                open_menu = 1;
                for (d_whats = 0; d_whats < k && d_whats < 4; d_whats++) snprintf(d_what[d_whats], sizeof(d_what[0]), "%s", e[d_whats]);
                snprintf(d_name, sizeof(d_name), "%s", file);
            }
            n++;
        }
    }
    y += n * C_ROW_H + 14;
    y += c_text_wrap(&win, CX, y, CW, c_tr(d_group < 0 ? "Click a name to choose for one kind of file at a time." : "A choice here counts before the one for the whole group."), C_FONT_NORMAL, c_theme.text_dim);
    if (clicked_group >= 0) { d_group = clicked_group; scroll = 0; }
    if (open_menu) c_menu_open(&d_menu, &ui);
    if (d_menu.open) {                                      /* the apps that open such files; the first line takes the choice back */
        char apps[8][64], title[9][80], now[64] = "";
        const char *items[10];
        int k = c_apps_for_file(d_name, apps, 8), c;
        c_default_app(d_what[0], now, sizeof(now));
        snprintf(title[0], sizeof(title[0]), "Colibri's Choice%s", now[0] ? "" : "  \xE2\x9C\x93");
        items[0] = title[0];
        items[1] = "-";
        for (int i = 0; i < k; i++) {
            char name[64];
            c_app_title(apps[i], name, sizeof(name));
            snprintf(title[i + 1], sizeof(title[0]), "%s%s", name, !strcmp(apps[i], now) ? "  \xE2\x9C\x93" : "");
            items[i + 2] = title[i + 1];
        }
        c = c_menu(&win, &ui, &d_menu, items, k + 2);
        if (c == 0 || c >= 2) {
            int bad = 0;
            for (int i = 0; i < d_whats; i++) bad |= c_default_app_set(d_what[i], c ? apps[c - 2] : 0) < 0;
            if (bad) c_notify("The choice could not be saved");
        }
    }
    return y + 20;
}

/* A file name that stands for what: "png" -> "x.png"; "type:image" -> "x.<an ending of that group>". 0 = none */
static int d_stand_in(const char *what, char *name, int max) {
    const CFileType *t;
    const char *ends;
    char e[12][24];
    if (strncmp(what, "type:", 5)) { snprintf(name, (size_t)max, "x.%s", what); return 1; }
    for (int i = 0; c_file_type_list(i, &t, &ends); i++)
        if (t->group && !strcmp(c_type_group(t->group), what + 5) && d_endings(ends, e, 12)) {
            snprintf(name, (size_t)max, "x.%s", e[0]);
            return 1;
        }
    return 0;
}

/* Another app would like to open files of a kind from now on (c_default_app_ask): "default|png|preview|/documents/a.png",
   or "default|type:image|preview|". Only a small window with the question; the person decides, by a click (no key:
   nobody says yes by typing on), and not in the first moment. Then the file is opened with that app, if one was named */
static int default_question(const char *order) {
    char what[24] = "", app[64] = "", title[64], t[200], name[40], list[8][64], folder[100], group[64];
    CEvent e;
    int n, ok = 0, a = 0, used = 0;
    uint64_t asked_at;
    if (sscanf(order, "default|%23[a-z0-9:_+-]|%63[^|/]|%n", what, app, &used) != 2 || !used) return 1;
    if (!d_stand_in(what, name, sizeof(name))) return 1;
    n = c_apps_for_file(name, list, 8);                     /* only an app that says it can */
    for (int i = 0; i < n; i++) ok |= !strcmp(list[i], app);
    if (!ok) return 1;
    c_app_title(app, title, sizeof(title));
    snprintf(folder, sizeof(folder), "/apps/%s", app);
    if (!strncmp(what, "type:", 5)) {
        int g = c_file_type_name(name)->group;
        snprintf(group, sizeof(group), "%s", c_type_group_name(g));
        for (char *c = group; *c; c++) *c = (char)tolower((unsigned char)*c);
        snprintf(t, sizeof(t), "Always open %s with %s?", group, title);
    } else snprintf(t, sizeof(t), "Always open .%s files with %s?", what, title);
    if (c_window_open(&win, 500, 190, "Default App", WINDOW_TRANSPARENT) < 0) return 1;
    asked_at = c_millis();
    {
        uint32_t *icon = c_load_app_icon(folder, 56);
        while (!a) {
            c_fill(&win, 0, 0, win.w, win.h, c_theme.background);
            if (icon) c_image(&win, 24, 26, 56, 56, icon); else c_draw_app_letter_icon(&win, 24, 26, 56, title);
            c_text_wrap(&win, 98, 30, win.w - 122, t, C_FONT_BOLD, c_theme.text);
            c_text_wrap(&win, 98, 74, win.w - 122, "You can change this in Settings, Default Apps.", C_FONT_NORMAL, c_theme.text_dim);
            if (c_button(&win, &ui, win.w - 24 - 120, win.h - 56, 120, 32, "Always", 1) && c_millis() - asked_at > 800) a = 1;
            if (c_button(&win, &ui, win.w - 24 - 120 - 130, win.h - 56, 120, 32, "Not Now", 0) || ui.key == K_ESC) a = 2;
            c_ui_end(&ui);
            c_present(&win);
            if (a) break;
            c_event(&e, 200);
            if (e.type == EV_CLOSE) a = 3;
            c_ui_event(&ui, &e);
        }
        free(icon);
    }
    if (a == 1 && c_default_app_set(what, app) < 0) c_notify("The choice could not be saved");
    if (a < 3 && order[used] == '/') c_spawn_app(app, order + used);
    return 0;
}

/* --- Devices (the device manager) ------------------------------------------------ */

static CColor dev_colour(int state) {
    switch (state) {
    case C_HW_WORKS: return C_COLOR_GOOD;
    case C_HW_PARTLY: case C_HW_READY: return C_RGB(255, 179, 64);
    case C_HW_PROBLEM: case C_HW_BLOCKED: return C_COLOR_BAD;
    }
    return C_RGB(142, 146, 160);
}

static int devices_section(int y) {
    static const struct { int kind; const char *title, *name; } groups[] = {
        {C_HW_DISPLAY, "GRAPHICS", "Graphics"}, {C_HW_NETWORK, "NETWORK (CABLE)", "Network (cable)"}, {C_HW_WIFI, "WIFI", "Wi-Fi"},
        {C_HW_INPUT, "KEYBOARDS AND MICE", "Keyboards and mice"}, {C_HW_STORAGE, "DISKS AND STICKS", "Disks and sticks"}, {C_HW_USB, "USB", "USB"},
        {C_HW_SOUND, "SOUND", "Sound"}, {C_HW_BLUETOOTH, "BLUETOOTH", "Bluetooth"}, {C_HW_CAMERA, "CAMERAS", "Cameras"}, {C_HW_OTHER, "OTHER", "Other"},
    };
    static CHwDevice list[64];
    int n = c_hardware(list, 64), works = 0, none = 0, system = 0;
    char t[96];
    if (n < 0) n = 0;
    for (int i = 0; i < n; i++) {
        if (list[i].kind == C_HW_SYSTEM) { system++; continue; }
        if (list[i].state == C_HW_WORKS) works++;
        if (list[i].state == C_HW_NO_DRIVER) none++;
    }
    if (!sub) {                                         /* the overview: one row per kind, how many */
        CHwSensor sens[8];
        int ns = c_sensors(sens, 8), rows = (ns > 0) + (system > 0), r = 0, sy;
        unsigned kinds = 0;
        for (unsigned g = 0; g < sizeof(groups) / sizeof(groups[0]); g++)
            for (int i = 0; i < n; i++) if (list[i].kind == groups[g].kind) { kinds |= 1u << g; break; }
        for (unsigned g = 0; g < 32; g++) rows += (kinds >> g) & 1;
        snprintf(t, sizeof(t), c_tr("%d devices: %d running, %d without a driver yet"), n - system, works, none);
        c_text(&win, CX, y, t, C_FONT_NORMAL, c_theme.text_dim);
        y += c_font_height(C_FONT_NORMAL) + 16;
        sy = y = c_group(&win, CX, y, CW, 0, rows ? rows : 1);
        if (ns > 0) { snprintf(t, sizeof(t), "%d", ns); y = nav_row(y, r++, "Sensors", t, 1, "Sensors"); }
        for (unsigned g = 0; g < sizeof(groups) / sizeof(groups[0]); g++) {
            int k = 0;
            if (!((kinds >> g) & 1)) continue;
            for (int i = 0; i < n; i++) k += list[i].kind == groups[g].kind;
            snprintf(t, sizeof(t), "%d", k);
            y = nav_row(y, r++, groups[g].name, t, 10 + (int)g, groups[g].name);
        }
        if (system) {
            snprintf(t, sizeof(t), c_tr("%d parts"), system);
            c_group_row(&win, CX, y, CW, r, "Mainboard (needs no driver)", t);
            y += C_ROW_H;
        }
        (void)sy;
        return y + 16;
    }
    if (sub == 1) {   /* the sensors, from the device manager too */
        CHwSensor sens[8];
        int ns = c_sensors(sens, 8), sy;
        if (ns > 0) {
            sy = c_group(&win, CX, y, CW, "SENSORS", ns);
            for (int i = 0; i < ns; i++) {
                int ry = sy + i * C_ROW_H, ty = ry + (C_ROW_H - c_font_height(C_FONT_NORMAL)) / 2, w;
                CColor col = c_theme.text;
                if (sens[i].kind == C_SENSOR_TEMP) {
                    snprintf(t, sizeof(t), "%d.%d \xC2\xB0" "C", sens[i].value / 10, sens[i].value % 10);
                    if (sens[i].hot && sens[i].value >= sens[i].hot) col = C_COLOR_BAD;
                    else if (sens[i].hot && sens[i].value >= sens[i].hot - 150) col = C_COLOR_WARN;
                } else if (sens[i].kind == C_SENSOR_BATTERY) snprintf(t, sizeof(t), "%d %%", sens[i].value);
                else snprintf(t, sizeof(t), "%d rpm", sens[i].value);
                if (i > 0) c_fill(&win, CX + 16, ry, CW - 32, 1, c_theme.line);
                c_text(&win, CX + 16, ty, sens[i].name, C_FONT_NORMAL, c_theme.text);
                w = c_text_width(sens[i].name, C_FONT_NORMAL);
                {
                    char cut[48];
                    snprintf(cut, sizeof(cut), "%s", sens[i].device);
                    while (cut[0] && c_text_width(cut, C_FONT_NORMAL) > CW - 32 - w - 24 - c_text_width(t, C_FONT_BOLD) - 24) {
                        int l = (int)strlen(cut);
                        if (l <= 4) { cut[0] = 0; break; }
                        cut[l - 4] = 0; strcat(cut, "...");
                    }
                    c_text(&win, CX + 16 + w + 12, ty, cut, C_FONT_NORMAL, c_theme.text_dim);
                }
                c_text(&win, CX + CW - 16 - c_text_width(t, C_FONT_BOLD), ty, t, C_FONT_BOLD, col);
            }
            y = sy + ns * C_ROW_H + 22;
        }
    }
    for (unsigned g = 0; g < sizeof(groups) / sizeof(groups[0]); g++) {
        int rows = 0, r = 0, sy;
        if (sub != 10 + (int)g) continue;               /* (this kind's own page) */
        for (int i = 0; i < n; i++) if (list[i].kind == groups[g].kind) rows++;
        if (!rows) continue;
        sy = c_group(&win, CX, y, CW, groups[g].title, rows);
        for (int i = 0; i < n; i++) {
            int ry, ty;
            if (list[i].kind != groups[g].kind) continue;
            ry = sy + r * C_ROW_H;
            ty = ry + (C_ROW_H - c_font_height(C_FONT_NORMAL)) / 2;
            if (r > 0) c_fill(&win, CX + 36, ry, CW - 52, 1, c_theme.line);
            c_circle(&win, CX + 20, ry + C_ROW_H / 2, 5, dev_colour(list[i].state));
            c_text(&win, CX + 36, ty, list[i].name, C_FONT_NORMAL, c_theme.text);
            {
                const char *d = list[i].driver;
                int room = CW - 52 - c_text_width(list[i].name, C_FONT_NORMAL) - 24;
                char cut[64];
                snprintf(cut, sizeof(cut), "%s", d);
                while (cut[0] && c_text_width(cut, C_FONT_NORMAL) > room) {   /* too long: shorten with "..." */
                    int l = (int)strlen(cut);
                    if (l <= 4) { cut[0] = 0; break; }
                    cut[l - 4] = 0; strcat(cut, "...");
                }
                c_text(&win, CX + CW - 16 - c_text_width(cut, C_FONT_NORMAL), ty, cut, C_FONT_NORMAL, c_theme.text_dim);
            }
            r++;
        }
        y = sy + rows * C_ROW_H + 22;
    }
    return y;
}

/* --- Language & Region: the system language, the time zone (by a city), the date and time --- */
static char city_find[32];

static int region_language(int y);
static int region_zone(int y);
static int region(int y) {
    int zone = c_time_zone();
    char t[120], d[64];
    time_t j = time(0);
    if (sub == 1) return region_language(y);
    if (sub == 2) return region_zone(y);
    y = c_group(&win, CX, y, CW, 0, 3);
    y = nav_row_sym(y, 0, C_SYM_FONTS, C_RGB(175, 82, 222), "Language", c_language_name(c_language()), 1, "Language");
    if (zone >= 0) snprintf(t, sizeof(t), "%s", c_tr(c_city(zone)->city)); else snprintf(t, sizeof(t), "%s", c_tr("Not chosen yet"));
    y = nav_row_sym(y, 1, C_SYM_GLOBE, C_RGB(90, 200, 250), "Time Zone", t, 2, "Time Zone");
    strftime(d, sizeof(d), "%d.%m.%Y   %H:%M", localtime(&j));
    y = nav_row_sym(y, 2, C_SYM_INFO, C_RGB(142, 146, 160), "Date and time", d, -1, 0);
    return y + 16;
}
static int region_language(int y) {
    int sy, now = c_language(), fh = c_font_height(C_FONT_NORMAL);
    sy = c_group(&win, CX, y, CW, "LANGUAGE", C_LANG_COUNT);
    for (int i = 0; i < C_LANG_COUNT; i++) {
        int ry = sy + i * C_ROW_H, hover = c_group_row_lit(&win, &ui, CX, ry, CW, C_ROW_H, 0);
        if (i > 0) c_fill(&win, CX + 16, ry, CW - 32, 1, c_theme.line);
        c_text(&win, CX + 16, ry + (C_ROW_H - fh) / 2, c_language_name(i), i == now ? C_FONT_BOLD : C_FONT_NORMAL, c_theme.text);
        if (i == now) c_text_right(&win, CX + CW - 16, ry + (C_ROW_H - fh) / 2, "\xE2\x9C\x93", C_FONT_BOLD, c_theme.accent);
        if (hover && ui.clicked && i != now) c_language_set(i);
    }
    y = sy + C_LANG_COUNT * C_ROW_H + 10;
    y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr("Every app follows at once. In the Terminal: language"), C_FONT_NORMAL, c_theme.text_dim);
    return y + 16;
}
static int region_zone(int y) {
    int sy, zone = c_time_zone(), shown = 0, fh = c_font_height(C_FONT_NORMAL);
    char t[120];
    time_t j = time(0);
    sy = c_group(&win, CX, y, CW, "TIME ZONE", 2);
    if (zone >= 0) snprintf(t, sizeof(t), "%s, %s", c_tr(c_city(zone)->city), c_tr(c_city(zone)->country));
    else snprintf(t, sizeof(t), "%s", c_tr("Not chosen yet"));
    c_group_row(&win, CX, sy, CW, 0, "The clock follows", t);
    {
        char d[64];
        strftime(d, sizeof(d), "%d.%m.%Y   %H:%M:%S", localtime(&j));
        c_group_row(&win, CX, sy + C_ROW_H, CW, 1, "Date and time", d);
    }
    y = sy + 2 * C_ROW_H + 20;
    c_textfield(&win, &ui, 80, CX, y, CW, city_find, sizeof(city_find), "Find a city ...");
    y += 44;
    if (city_find[0]) {                                     /* what fits the search, at most 6 */
        int hits[6];
        size_t n = strlen(city_find);
        for (int i = 0; i < c_city_count() && shown < 6; i++) {
            const CCity *k = c_city(i);
            if (!strncasecmp(k->city, city_find, n) || !strncasecmp(c_tr(k->city), city_find, n) ||
                !strncasecmp(k->country, city_find, n) || !strncasecmp(c_tr(k->country), city_find, n)) hits[shown++] = i;
        }
        sy = c_group(&win, CX, y, CW, 0, shown ? shown : 1);
        if (!shown) c_group_row(&win, CX, sy, CW, 0, "No city of that name", 0);
        for (int r = 0; r < shown; r++) {
            int ry = sy + r * C_ROW_H, i = hits[r], off = c_city_offset(i, (long long)j), hover = c_group_row_lit(&win, &ui, CX, ry, CW, C_ROW_H, 0);
            if (r > 0) c_fill(&win, CX + 16, ry, CW - 32, 1, c_theme.line);
            snprintf(t, sizeof(t), "%s, %s", c_tr(c_city(i)->city), c_tr(c_city(i)->country));
            c_text(&win, CX + 16, ry + (C_ROW_H - fh) / 2, t, i == zone ? C_FONT_BOLD : C_FONT_NORMAL, c_theme.text);
            snprintf(t, sizeof(t), "UTC%c%d:%02d", off < 0 ? '-' : '+', (off < 0 ? -off : off) / 60, (off < 0 ? -off : off) % 60);
            c_text_right(&win, CX + CW - 16, ry + (C_ROW_H - fh) / 2, t, C_FONT_NORMAL, c_theme.text_dim);
            if (hover && ui.clicked) {
                if (c_time_zone_set(i) < 0) c_notify(c_tr("The time zone could not be changed."));
                city_find[0] = 0;
            }
        }
        y = sy + (shown ? shown : 1) * C_ROW_H + 10;
    }
    y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr("Summer time follows by itself. In the Terminal: timezone"), C_FONT_NORMAL, c_theme.text_dim);
    return y + 16;
}

/* --- Keyboard: the layout and the shortcuts ---------------------------------------- */
static int keyboard_page(int y);
static int keyboard(int y) {
    if (sub) return keyboard_page(y);
    y = c_group(&win, CX, y, CW, 0, 2);
    y = nav_row_sym(y, 0, C_SYM_KEYBOARD, C_RGB(162, 132, 94), "Layout", c_tr(c_keyboard_name(c_setting(SET_KEYBOARD))), 1, "Layout");
    y = nav_row_sym(y, 1, C_SYM_KEYBOARD, C_RGB(142, 146, 160), "Shortcuts", 0, 2, "Shortcuts");
    return y + 16;
}
static int keyboard_page(int y) {
    static const char *keys[][2] = {
        {"Open the start menu", "Windows key"},
        {"Show the bars in full screen", "Windows key"},
        {"Close the window", "Alt + F4"},
        {"Full screen on / off", "F11"},
        {"Select all / copy / paste", "Ctrl + A / C / V"},
        {"Save", "Ctrl + S"},
        {"Repair Colibri", "Hold F8 for 5 seconds"},
        {"Restart the PC", "Ctrl + Alt + Del"},
    };
    int n = (int)(sizeof(keys) / sizeof(keys[0])), now = c_setting(SET_KEYBOARD), fh = c_font_height(C_FONT_NORMAL), sy;
    char k[64];
    if (sub == 2) {                                     /* the shortcuts */
        sy = c_group(&win, CX, y, CW, "SHORTCUTS", n);
        for (int i = 0; i < n; i++) c_group_row(&win, CX, sy + i * C_ROW_H, CW, i, keys[i][0], c_tr_keys(c_tr(keys[i][1]), k, sizeof(k)));
        return sy + n * C_ROW_H + 16;
    }
    sy = c_group(&win, CX, y, CW, "LAYOUT", C_KEYS_COUNT);
    for (int i = 0; i < C_KEYS_COUNT; i++) {
        int ry = sy + i * C_ROW_H, hover = c_group_row_lit(&win, &ui, CX, ry, CW, C_ROW_H, 0);
        if (i > 0) c_fill(&win, CX + 16, ry, CW - 32, 1, c_theme.line);
        c_text(&win, CX + 16, ry + (C_ROW_H - fh) / 2, c_tr(c_keyboard_name(i)), i == now ? C_FONT_BOLD : C_FONT_NORMAL, c_theme.text);
        if (i == now) c_text_right(&win, CX + CW - 16, ry + (C_ROW_H - fh) / 2, "\xE2\x9C\x93", C_FONT_BOLD, c_theme.accent);
        if (hover && ui.clicked && i != now) c_setting_set(SET_KEYBOARD, i);
    }
    y = sy + C_KEYS_COUNT * C_ROW_H + 10;
    y += c_text_wrap(&win, CX + 4, y, CW - 8, c_tr("For every keyboard, also on USB, at once. In the Terminal: keyboard"), C_FONT_NORMAL, c_theme.text_dim);
    return y + 16;
}

/* --- Window -------------------------------------------------------------------
   The sidebar, the toolbar with the section's name, and the section's page below it. Every page
   gives back where it ends; a page taller than the window scrolls (except Fonts: its list scrolls). */
static void draw(void) {
    int clicked, top, y, end = 0, saved = ui.clicked;
    c_menu_hide_input(&ui, &d_menu);
    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);
    {
        int at = 0;
        for (int i = 0; i < SIDE; i++) if (side_section[i] == section) at = i;
        clicked = c_sidebar(&win, &ui, 0, side, SIDE, at);
    }
    if (clicked >= 0 && side_section[clicked] >= 0) { section = side_section[clicked]; sub = 0; u_say(0, 0); d_group = -1; scroll = 0; }
    if (sub) {                                          /* a page of its own: the round arrow back, then "Network › Wi-Fi" */
        char title[120];
        if (sub_title) snprintf(title, sizeof(title), "%s \xE2\x80\xBA %s", c_tr(section_name(section)), c_tr(sub_title));
        else snprintf(title, sizeof(title), "%s", c_tr(section_name(section)));
        top = c_toolbar(&win, C_SIDEBAR_W, 0);
        c_clip(&win, C_SIDEBAR_W, 0, win.w - C_SIDEBAR_W, C_TOOLBAR_H);
        c_text(&win, C_SIDEBAR_W + 54, (C_TOOLBAR_H - c_font_height(C_FONT_LARGE)) / 2, title, C_FONT_LARGE, c_theme.text);
        c_clip(&win, 0, 0, 0, 0);
        if ((c_toolbar_back(&win, &ui, C_SIDEBAR_W + 16) || (ui.key == K_ESC && !panel_draw))) {
            sub = 0; scroll = 0;
            c_fill(&win, C_SIDEBAR_W, 0, win.w - C_SIDEBAR_W, C_TOOLBAR_H, c_theme.background);   /* (the overview's title instead) */
        }
    }
    if (!sub) top = c_toolbar(&win, C_SIDEBAR_W, section_name(section));
    if (section == S_FONTS || (section == S_REMOTE && !sub)) scroll = 0;
    y = top + 20 - scroll;
    c_clip(&win, C_SIDEBAR_W, top, win.w - C_SIDEBAR_W, win.h - top);
    if (ui.press_y < top) ui.clicked = 0;               /* (a row scrolled under the toolbar takes no click) */
    {
        int was = sub;
    switch (section) {
    case S_GENERAL: end = general(y); break;
    case S_USERS: end = users_section(y); break;
    case S_NETWORK: end = network(y); break;
    case S_REMOTE: remote(y); break;
    case S_PRIVACY: end = privacy(y); break;
    case S_DEVICES: end = devices_section(y); break;
    case S_APPEARANCE: end = appearance(y); break;
    case S_POWER: end = power(y); break;
    case S_SOUND: end = sound_section(y); break;
    case S_REGION: end = region(y); break;
    case S_KEYBOARD: end = keyboard(y); break;
    case S_FONTS: fonts_section(y); break;
    case S_APPS: end = apps_section(y); break;
    case S_DEFAULTS: end = defaults_section(y); break;
    case S_SECURITY: end = security(y); break;
    }
    if (sub != was) scroll = 0;                         /* (a new page starts at its top) */
    }
    ui.clicked = saved;
    c_clip(&win, 0, 0, 0, 0);
    page_h = end ? end + scroll - top : 0;
    if (page_h > win.h - top) {                         /* the scroll bar */
        int visible = win.h - top, bh = visible * visible / page_h, by = top + scroll * (visible - bh) / (page_h - visible);
        c_round_rect(&win, win.w - 8, by + 4, 4, bh - 8, 2, c_theme.dark ? C_RGBA(255, 255, 255, 70) : C_RGBA(0, 0, 0, 60));
    }
}

static void scroll_by(int wheel) {
    int most = page_h - (win.h - C_TOOLBAR_H);
    scroll -= wheel * 44;
    if (scroll > most) scroll = most;
    if (scroll < 0) scroll = 0;
}

int main(int argc, char **argv) {
    CEvent e;
    if (argc > 1 && argv[1] && !strncmp(argv[1], "default|", 8)) return default_question(argv[1]);
    if (argc > 1 && argv[1] && !strcmp(argv[1], "defaults")) section = S_DEFAULTS;
    if (argc > 1 && argv[1] && !strcmp(argv[1], "network")) section = S_NETWORK;     /* from the Wi-Fi menu */
    if (argc > 1 && argv[1] && !strcmp(argv[1], "devices")) section = S_DEVICES;
    if (argc > 1 && argv[1] && !strcmp(argv[1], "remote")) section = S_REMOTE;
    if (argc > 1 && argv[1] && !strcmp(argv[1], "power")) section = S_POWER;
    if (argc > 1 && argv[1] && !strcmp(argv[1], "sound")) section = S_SOUND;      /* from the speaker at the top */
    if (argc > 1 && argv[1] && !strcmp(argv[1], "users")) section = S_USERS;
    if (argc > 1 && argv[1] && !strcmp(argv[1], "region")) section = S_REGION;
    if (argc > 1 && argv[1] && !strcmp(argv[1], "privacy")) section = S_PRIVACY;
    if (argc > 1 && argv[1] && !strcmp(argv[1], "keyboard")) section = S_KEYBOARD;
    if (argc > 1 && argv[1] && !strcmp(argv[1], "services")) { section = S_GENERAL; sub = 5; sub_title = "Autostart & Services"; }
    if (argc > 1 && argv[1] && !strcmp(argv[1], "appearance")) section = S_APPEARANCE;   /* from the desktop's right click */
    if (c_window_open(&win, W, H, "Settings", WINDOW_TRANSPARENT | WINDOW_RESIZABLE) < 0) return 1;
    c_window_min_size(&win, W, 380);           /* a small screen: it starts lower (compositor), page and sidebar scroll */
    draw();
    c_present(&win);
    for (;;) {
        int got;
        if (test.state == C_NETTEST_RUNNING && !panel_draw) c_net_test_step(&test);   /* the connection test: one ping a round */
        got = c_event(&e, test.state == C_NETTEST_RUNNING ? 1 : panel_draw ? 530 : 1000);  /* redraw every second (uptime); the cursor blinks */
        int before;
        if (panel_draw) {                   /* the panel has all the input (the keys come to Settings) */
            if (got && e.type == EV_CLOSE && e.window == win.id) return 0;
            if (got && (e.window == rw.id || e.type == EV_KEY)) c_ui_event(&rui, &e);
            panel_draw();
            c_ui_end(&rui);
            if (panel_draw) { panel_draw(); c_ui_end(&rui); c_present(&rw); }
            continue;
        }
        if (got) {
            if (e.type == EV_CLOSE) return 0;
            if (e.type == EV_RESIZE) { c_window_resize(&win, e.x, e.y); scroll_by(0); }
            if (e.type == EV_WHEEL && section != S_FONTS && !d_menu.open && ui.mx >= C_SIDEBAR_W) scroll_by(e.wheel);   /* (over the sidebar: the sidebar scrolls) */
            c_ui_event(&ui, &e);
        }
        before = section * 100 + d_group + d_menu.open * 1000 + scroll * 10000 + sub * 7;
        draw();
        if (section * 100 + d_group + d_menu.open * 1000 + scroll * 10000 + sub * 7 != before) { c_ui_end(&ui); draw(); }   /* new section or page: draw it right away */
        c_ui_end(&ui);
        c_present(&win);
        if (panel_draw) { panel_draw(); c_ui_end(&rui); c_present(&rw); }   /* just opened: show it at once */
    }
}
