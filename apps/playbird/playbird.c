/* PlayBird -- the game menu. Win+G lays it over the game, Win+G, Esc or a click
   next to the widgets takes it away again (and ends it: the kernel starts it anew).
     The bar      at the top in the middle: the time, a button per widget, close
     Widgets      dark cards that float over the game, moved by their title strip:
                  Game mode    on/off for the game the menu was opened over (every core
                               but one for the game, no glass, notifications wait)
                  Performance  processor (each core), memory, pictures a second,
                               temperature -- the last minute as a graph
                  Overlays     which little boxes stay over the game: off, small, big
     The pin      on a widget: it stays over the game as an overlay when PlayBird
                  closes (Performance: the value its tab shows, at the same place).
   /system/core/overlays draws the pinned boxes; PlayBird starts it when needed. */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <colibri.h>

#define BAR_W 470
#define BAR_H 54
#define TITLE 34                        /* a widget's title strip (move it here) */
#define HIST 60
#define CARD C_RGBA(22, 24, 30, 236)
#define CARD2 C_RGBA(255, 255, 255, 22)
#define LINE C_RGBA(255, 255, 255, 30)
#define TEXT C_RGB(242, 243, 247)
#define DIM C_RGB(160, 164, 178)

static CWindow win;
static CUi ui;
static CStats st;
static int sw, sh;                      /* the screen */
static char game_name[32];
static int game_front;

/* --- Widgets ---------------------------------------------------------------------- */
enum { WG_GAME, WG_PERF, WG_OVERLAYS, WIDGETS };
typedef struct { const char *name, *key; int w, h, x, y, show; } Widget;
static Widget wg[WIDGETS] = {
    {"Game mode", "game", 320, 184, 0, 0, 1},
    {"Performance", "perf", 340, 236, 0, 0, 1},
    {"Overlays", "overlays", 420, 276, 0, 0, 1},
};
static int dragging = -1, drag_dx, drag_dy;

enum { TAB_CPU, TAB_MEMORY, TAB_FPS, TAB_TEMP, TABS };
static const char *const tab_names[TABS] = {"CPU", "RAM", "FPS", "TEMP"};
static const int tab_overlay[TABS] = {C_OV_CPU, C_OV_MEMORY, C_OV_FPS, C_OV_TEMP};
static int tab, hist[TABS][HIST], nhist;

static void load_widgets(void) {
    char k[48];
    int defx[WIDGETS] = {40, 40, sw - 420 - 40}, defy[WIDGETS] = {96, sh - 236 - 110, 96};
    for (int i = 0; i < WIDGETS; i++) {
        snprintf(k, sizeof(k), "playbird.%s.x", wg[i].key); wg[i].x = (int)c_pref_int(k, defx[i]);
        snprintf(k, sizeof(k), "playbird.%s.y", wg[i].key); wg[i].y = (int)c_pref_int(k, defy[i]);
        snprintf(k, sizeof(k), "playbird.%s.show", wg[i].key); wg[i].show = (int)c_pref_int(k, 1);
        if (wg[i].x < 0 || wg[i].x > sw - 60) wg[i].x = defx[i];          /* another screen size */
        if (wg[i].y < BAR_H || wg[i].y > sh - 60) wg[i].y = defy[i];
    }
}

static void save_widget(int i) {
    char k[48];
    snprintf(k, sizeof(k), "playbird.%s.x", wg[i].key); c_pref_set_int(k, C_PREF_INT, wg[i].x);
    snprintf(k, sizeof(k), "playbird.%s.y", wg[i].key); c_pref_set_int(k, C_PREF_INT, wg[i].y);
    snprintf(k, sizeof(k), "playbird.%s.show", wg[i].key); c_pref_set_int(k, C_PREF_BOOL, wg[i].show);
}

static int inside(int i, int x, int y) {
    return wg[i].show && x >= wg[i].x && x < wg[i].x + wg[i].w && y >= wg[i].y && y < wg[i].y + wg[i].h;
}

/* A pin: a round head and a needle, filled when pinned */
static void pin_icon(int x, int y, int pinned) {
    CColor c = pinned ? c_theme.accent : DIM;
    c_circle(&win, x + 7, y + 6, 5, c);
    if (!pinned) c_circle(&win, x + 7, y + 6, 3, CARD);
    c_line(&win, x + 7, y + 11, x + 7, y + 18, c);
}

/* The card and its title strip; returns 1 when its pin was clicked */
static int card(int i, int pinned, int can_pin) {
    Widget *g = &wg[i];
    int clicked = 0;
    c_round_rect(&win, g->x, g->y, g->w, g->h, 12, CARD);
    c_round_outline(&win, g->x, g->y, g->w, g->h, 12, LINE);
    c_text(&win, g->x + 14, g->y + 9, c_tr(g->name), C_FONT_BOLD, TEXT);
    c_fill(&win, g->x + 1, g->y + TITLE, g->w - 2, 1, LINE);
    if (c_ui_hover(&ui, g->x + g->w - 32, g->y + 4, 26, 26) && ui.clicked) { g->show = 0; save_widget(i); }
    c_text(&win, g->x + g->w - 24, g->y + 8, "\xC3\x97", C_FONT_BOLD, DIM);     /* x: hide the widget */
    if (can_pin) {
        pin_icon(g->x + g->w - 60, g->y + 8, pinned);
        if (c_ui_hover(&ui, g->x + g->w - 62, g->y + 4, 26, 26) && ui.clicked) clicked = 1;
    }
    return clicked;
}

static void bar(int x, int y, int w, int h, int pct, CColor color) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    c_round_rect(&win, x, y, w, h, h / 2, CARD2);
    if (pct) c_round_rect(&win, x, y, w * pct / 100 < h ? h : w * pct / 100, h, h / 2, color);
}

/* --- Game mode ------------------------------------------------------------------- */
static void draw_game(void) {
    Widget *g = &wg[WG_GAME];
    char line[96];
    int on = st.game_pid != 0, want = on, x = g->x + 14, y = g->y + TITLE + 14;
    card(WG_GAME, 0, 0);
    if (c_switch(&win, &ui, g->x + g->w - 64, y, &want)) {
        c_game_mode(want ? C_GAME_FRONT : C_GAME_OFF);
        c_stats(&st);
        on = st.game_pid != 0;
    }
    if (on) {
        static CProcess list[64];
        int n = c_processes(list, 64);
        const char *name = c_tr("the game");
        for (int i = 0; i < n; i++) if (list[i].pid == st.game_pid) name = list[i].name;
        snprintf(line, sizeof(line), c_tr("On for %s"), name);
        c_text(&win, x, y + 4, line, C_FONT_BOLD, C_COLOR_GOOD);
    } else {
        if (*game_name) snprintf(line, sizeof(line), c_tr("For %s"), game_name);
        else snprintf(line, sizeof(line), "%s", c_tr("Open your game first"));
        c_text(&win, x, y + 4, line, C_FONT_BOLD, TEXT);
    }
    c_text_wrap(&win, x, y + 38, g->w - 28,
                c_tr("Every core but one for the game. Glass and power saving off, "
                "notifications wait until you stop playing."), C_FONT_NORMAL, DIM);
}

/* --- Performance ------------------------------------------------------------------ */
static int tab_value(int t) {
    return t == TAB_CPU ? st.cpu : t == TAB_MEMORY ? (st.mem_total ? (int)(st.mem_used * 100 / st.mem_total) : 0)
         : t == TAB_FPS ? st.fps : st.temp / 10;
}

static void draw_perf(void) {
    Widget *g = &wg[WG_PERF];
    char big[32], small[64];
    int x = g->x + 14, y = g->y + TITLE + 10, gx = x, gy, gw = g->w - 28, gh, top = 100, px = -1, py = 0;
    int ov = tab_overlay[tab], ox, oy, pinned = c_overlay_get(ov, &ox, &oy) == 2 && ox >= 0;   /* big, and at a place */
    if (card(WG_PERF, pinned, 1)) {                     /* pin: this tab's value stays here, big */
        if (pinned) c_overlay_set(ov, 0, -1, -1);
        else {
            c_overlay_set(ov, 2, g->x, g->y + g->h - C_OV_BIG_H);
            if (!c_program_pid("overlays")) c_spawn_app("overlays", 0);
        }
    }
    for (int t = 0; t < TABS; t++) {                    /* the tabs */
        int tx = x + t * 62;
        if (t == tab) c_round_rect(&win, tx, y, 56, 24, 12, CARD2);
        c_text(&win, tx + (56 - c_text_width(tab_names[t], C_FONT_BOLD)) / 2, y + 4, tab_names[t], C_FONT_BOLD, t == tab ? TEXT : DIM);
        if (c_ui_hover(&ui, tx, y, 56, 24) && ui.clicked) tab = t;
    }
    y += 34;
    switch (tab) {
    case TAB_CPU: snprintf(big, sizeof(big), "%d %%", st.cpu); snprintf(small, sizeof(small), c_tr("%d of %d cores working"), st.active, st.cores); break;
    case TAB_MEMORY: {
        char u[24], t[24];
        c_size_text(u, sizeof(u), st.mem_used);
        c_size_text(t, sizeof(t), st.mem_total);
        snprintf(big, sizeof(big), "%d %%", tab_value(TAB_MEMORY));
        snprintf(small, sizeof(small), c_tr("%s of %s"), u, t);
        break;
    }
    case TAB_FPS:
        snprintf(big, sizeof(big), "%d", st.fps);
        snprintf(small, sizeof(small), "%s", c_tr(st.game_pid ? "pictures a second" : "game mode is off"));
        break;
    default:
        if (st.temp) snprintf(big, sizeof(big), "%d \xC2\xB0""C", (st.temp + 5) / 10);
        else snprintf(big, sizeof(big), "--");
        snprintf(small, sizeof(small), "%s", c_tr(st.temp ? "processor" : "not measured on this PC"));
    }
    c_text(&win, x, y, big, C_FONT_LARGE, TEXT);
    c_text(&win, x, y + 32, small, C_FONT_NORMAL, DIM);
    if (tab == TAB_CPU && st.cores > 1) {               /* one small bar per core, at the right */
        int n = st.cores > 16 ? 16 : st.cores, cw = 12;
        for (int i = 0; i < n; i++) {
            int bx = g->x + g->w - 14 - (n - i) * (cw + 3), bh = 40, fh = bh * st.core_load[i] / 100;
            c_round_rect(&win, bx, y + 4, cw, bh, 3, CARD2);
            if (fh) c_round_rect(&win, bx, y + 4 + bh - fh, cw, fh, 3, i < st.active ? C_COLOR_LEVEL(st.core_load[i]) : DIM);
        }
    }
    gy = y + 62;
    gh = g->y + g->h - 12 - gy;
    if (tab == TAB_FPS) for (int i = 0; i < nhist; i++) if (hist[tab][HIST - 1 - i] > top) top = hist[tab][HIST - 1 - i];
    c_round_rect(&win, gx, gy, gw, gh, 8, CARD2);
    for (int i = HIST - nhist; i < HIST; i++) {         /* the last minute, newest at the right */
        int v = hist[tab][i] > top ? top : hist[tab][i];
        int lx = gx + 4 + (gw - 8) * i / (HIST - 1), ly = gy + gh - 4 - (gh - 8) * v / top;
        if (px >= 0) { c_line(&win, px, py, lx, ly, c_theme.accent); c_line(&win, px, py + 1, lx, ly + 1, c_theme.accent); }
        px = lx; py = ly;
    }
}

/* --- Overlays --------------------------------------------------------------------- */
static void draw_overlays(void) {
    static const char *const sizes[3] = {"Off", "Small", "Big"};
    Widget *g = &wg[WG_OVERLAYS];
    int changed = 0;
    card(WG_OVERLAYS, 0, 0);
    for (int n = 0; n < C_OV_COUNT; n++) {
        int ox, oy, size = c_overlay_get(n, &ox, &oy), ry = g->y + TITLE + 12 + n * 38, bx = g->x + g->w - 14 - 3 * 70;
        c_text(&win, g->x + 14, ry + 5, c_tr(c_overlay_names[n]), C_FONT_NORMAL, TEXT);
        for (int s = 0; s < 3; s++) {
            int sx = bx + s * 70;
            c_round_rect(&win, sx, ry, 64, 28, 8, s == size ? c_theme.accent : CARD2);
            c_text(&win, sx + (64 - c_text_width(c_tr(sizes[s]), C_FONT_BOLD)) / 2, ry + 5, c_tr(sizes[s]), C_FONT_BOLD, s == size ? C_RGB(255, 255, 255) : DIM);
            if (c_ui_hover(&ui, sx, ry, 64, 28) && ui.clicked && s != size) { c_overlay_set(n, s, ox, oy); changed = 1; }
        }
    }
    c_text(&win, g->x + 14, g->y + g->h - 30, c_tr("Pin the Performance widget to keep it where it is."), C_FONT_NORMAL, DIM);
    if (changed && !c_program_pid("overlays")) c_spawn_app("overlays", 0);   /* it ends by itself when all are off */
}

/* --- The bar ---------------------------------------------------------------------- */
static int draw_bar(void) {
    char t[16];
    time_t now = time(0);
    struct tm *tm = localtime(&now);
    int x = (sw - BAR_W) / 2, y = 14, bx;
    c_round_rect(&win, x, y, BAR_W, BAR_H, 14, CARD);
    c_round_outline(&win, x, y, BAR_W, BAR_H, 14, LINE);
    if (tm) snprintf(t, sizeof(t), "%02d:%02d", tm->tm_hour, tm->tm_min);
    else snprintf(t, sizeof(t), "--:--");
    c_text(&win, x + 18, y + 15, t, C_FONT_BOLD, TEXT);
    c_fill(&win, x + 80, y + 12, 1, BAR_H - 24, LINE);
    bx = x + 92;
    for (int i = 0; i < WIDGETS; i++) {                 /* a button per widget: show or hide it */
        int w = c_text_width(c_tr(wg[i].name), C_FONT_BOLD) + 24;
        if (wg[i].show) c_round_rect(&win, bx, y + 10, w, BAR_H - 20, 10, CARD2);
        c_text(&win, bx + 12, y + 15, c_tr(wg[i].name), C_FONT_BOLD, wg[i].show ? TEXT : DIM);

        if (c_ui_hover(&ui, bx, y + 10, w, BAR_H - 20) && ui.clicked) { wg[i].show = !wg[i].show; save_widget(i); }
        bx += w + 6;
    }
    if (st.game_pid) c_circle(&win, x + BAR_W - 58, y + BAR_H / 2 - 5, 5, C_COLOR_GOOD);   /* game mode is on */
    c_text(&win, x + BAR_W - 32, y + 15, "\xC3\x97", C_FONT_BOLD, DIM);
    return c_ui_hover(&ui, x + BAR_W - 42, y + 8, 34, BAR_H - 16) && ui.clicked;
}

static int draw(void) {
    int close;
    c_fill(&win, 0, 0, sw, sh, C_RGBA(0, 0, 0, 80));    /* the game stays visible underneath */
    for (int i = 0; i < WIDGETS; i++) {
        if (!wg[i].show) continue;
        if (i == WG_GAME) draw_game();
        else if (i == WG_PERF) draw_perf();
        else draw_overlays();
    }
    close = draw_bar();
    if (ui.clicked && dragging < 0) {                   /* a click on the game itself: back to playing */
        int on = ui.my < BAR_H + 14 + 4 && ui.mx >= (sw - BAR_W) / 2 && ui.mx < (sw + BAR_W) / 2;
        for (int i = 0; i < WIDGETS; i++) if (inside(i, ui.press_x, ui.press_y)) on = 1;
        if (!on) close = 1;
    }
    return close;
}

/* Moving a widget by its title strip */
static void drag(const CEvent *e) {
    if (e->type == EV_MOUSE_DOWN) {
        for (int i = WIDGETS - 1; i >= 0; i--)
            if (inside(i, e->x, e->y) && e->y < wg[i].y + TITLE && e->x < wg[i].x + wg[i].w - 66) {
                dragging = i; drag_dx = e->x - wg[i].x; drag_dy = e->y - wg[i].y;
                return;
            }
    } else if (e->type == EV_MOUSE_MOVE && dragging >= 0) {
        Widget *g = &wg[dragging];
        g->x = e->x - drag_dx;
        g->y = e->y - drag_dy;
        if (g->x < 0) g->x = 0;
        if (g->y < 0) g->y = 0;
        if (g->x > sw - g->w) g->x = sw - g->w;
        if (g->y > sh - g->h) g->y = sh - g->h;
    } else if (e->type == EV_MOUSE_UP && dragging >= 0) {
        save_widget(dragging);
        dragging = -1;
    }
}

static void measure(void) {
    c_stats(&st);
    for (int t = 0; t < TABS; t++) {
        memmove(hist[t], hist[t] + 1, (HIST - 1) * sizeof(int));
        hist[t][HIST - 1] = tab_value(t);
    }
    if (nhist < HIST) nhist++;
}

int main(void) {
    CEvent e;
    CSysInfo si;
    static CProcess list[64];
    uint64_t next = 0;
    int dirty = 1, n;
    if (c_sysinfo(&si) < 0) return 1;
    sw = si.screen_w;
    sh = si.screen_h;
    game_front = c_game_mode(C_GAME_FRONT_PID);
    n = c_processes(list, 64);
    for (int i = 0; i < n; i++) if (list[i].pid == game_front) snprintf(game_name, sizeof(game_name), "%s", list[i].name);
    load_widgets();
    if (c_window_open(&win, sw, sh, "PlayBird", WINDOW_PANEL | WINDOW_TRANSPARENT) < 0) return 1;
    for (;;) {
        int got = c_event(&e, 250);
        if (c_millis() >= next) { measure(); next = c_millis() + 1000; dirty = 1; }
        if (got) {
            if (e.type == EV_CLOSE) return 0;
            if (e.type == EV_KEY && (e.key == K_GAME_MENU || e.key == K_ESC)) return 0;   /* Win+G again: away */
            drag(&e);
            c_ui_event(&ui, &e);
            dirty = 1;
        }
        if (!dirty) continue;
        if (draw()) return 0;
        c_ui_end(&ui);
        c_present_changes(&win);
        dirty = 0;
    }
}
