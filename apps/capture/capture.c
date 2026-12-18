/* Capture -- the bar for pictures and films of the screen. Win+I opens it where the dock
   stands (the dock makes room), Win+I again or Esc takes it away.
     The bar      whole screen or a part of it; photo or video; take it
     The part     drawn with the mouse over the darkened screen, its edges can be moved
     A question   when another program wants to see the screen (c_capture_ask): a small window
                  in the middle says who and what for; the dock stays. After a yes the program
                  sees the screen and decides itself what it takes (c_capture_area). Only this
                  program can answer the kernel (kernel/capture.c), and only after a click here
     "show"       started so by the menu bar: frames what each program sees, for a few seconds
   Photos (.png) and films (.mp4) go to the desktop. While a film is made the bar is gone;
   the red sign in the menu bar shows it and ends it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <colibri.h>

#define BAR_H 72
#define SEG 92                              /* one choice */
#define EDGE 12                             /* so near to an edge it can be grabbed */
#define SMALLEST 32
#define CARD C_RGBA(28, 30, 38, 244)
#define CARD2 C_RGBA(255, 255, 255, 26)
#define LINE C_RGBA(255, 255, 255, 34)
#define TEXT C_RGB(242, 243, 247)
#define DIM C_RGB(170, 174, 188)

static CWindow win;
static CUi ui;
static int sw, sh, small;
static int video, part;                     /* what is chosen: film / photo, a part / everything */
static CRect sel;
static CCaptureUse asks[C_CAPTURES], question;      /* question.handle > 0: another program asks */
static uint64_t asked_at;                   /* when its question appeared: a click that was meant for something else is no yes */

/* --- The part of the screen ---------------------------------------------------------------- */
static int grab, gx, gy;                    /* held edges: 1 left 2 right 4 top 8 bottom, 16 the whole part, 32 a new one */
static CRect was;

static CRect bar_rect(void) {
    int w = 4 * SEG + 40 + 130 + 44;
    return (CRect){(sw - w) / 2, sh - BAR_H - 14, w, BAR_H};
}
static int in(CRect r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }

static int edges_at(int x, int y) {
    int e = 0;
    CRect r = {sel.x - EDGE, sel.y - EDGE, sel.w + 2 * EDGE, sel.h + 2 * EDGE};
    if (!in(r, x, y)) return 32;
    if (x < sel.x + EDGE) e |= 1; else if (x >= sel.x + sel.w - EDGE) e |= 2;
    if (y < sel.y + EDGE) e |= 4; else if (y >= sel.y + sel.h - EDGE) e |= 8;
    return e ? e : 16;
}
static int limit(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static void drag(int x, int y) {
    int x0 = was.x, y0 = was.y, x1 = was.x + was.w, y1 = was.y + was.h, dx = x - gx, dy = y - gy;
    if (grab == 32) { x0 = x < gx ? x : gx; x1 = x < gx ? gx : x; y0 = y < gy ? y : gy; y1 = y < gy ? gy : y; }
    else if (grab == 16) {
        dx = limit(dx, -x0, sw - x1);
        dy = limit(dy, -y0, sh - y1);
        x0 += dx; x1 += dx; y0 += dy; y1 += dy;
    } else {
        if (grab & 1) x0 = limit(x0 + dx, 0, x1 - SMALLEST);
        if (grab & 2) x1 = limit(x1 + dx, x0 + SMALLEST, sw);
        if (grab & 4) y0 = limit(y0 + dy, 0, y1 - SMALLEST);
        if (grab & 8) y1 = limit(y1 + dy, y0 + SMALLEST, sh);
    }
    sel = (CRect){limit(x0, 0, sw), limit(y0, 0, sh), 0, 0};
    sel.w = limit(x1, 0, sw) - sel.x;
    sel.h = limit(y1, 0, sh) - sel.y;
}
static void drag_done(void) {
    if (sel.w < SMALLEST || sel.h < SMALLEST) sel = was;        /* only a click */
    sel.w &= ~1; sel.h &= ~1;
    grab = 0;
}

static void load_choice(void) {
    video = (int)c_pref_int("video", 0);
    part = (int)c_pref_int("part", 0);
    sel = (CRect){(int)c_pref_int("x", sw / 4), (int)c_pref_int("y", sh / 4), (int)c_pref_int("w", sw / 2), (int)c_pref_int("h", sh / 2)};
    if (sel.x < 0 || sel.y < 0 || sel.w < SMALLEST || sel.h < SMALLEST || sel.x + sel.w > sw || sel.y + sel.h > sh) sel = (CRect){sw / 4, sh / 4, sw / 2 & ~1, sh / 2 & ~1};
}
static void save_choice(void) {
    if (!question.handle) {                 /* (a program's question chose nothing of these) */
        c_pref_set_int("video", C_PREF_BOOL, video);
        c_pref_set_int("part", C_PREF_BOOL, part);
    }
    c_pref_set_int("x", C_PREF_INT, sel.x); c_pref_set_int("y", C_PREF_INT, sel.y);
    c_pref_set_int("w", C_PREF_INT, sel.w); c_pref_set_int("h", C_PREF_INT, sel.h);
}

/* a program's question that still waits */
static void look_for_question(void) {
    int n = c_captures(asks);
    int before = question.handle;
    uint64_t then = asked_at;
    memset(&question, 0, sizeof(question));
    for (int i = 0; i < n; i++) if (asks[i].state == C_CAPTURE_ASKING) { question = asks[i]; break; }
    asked_at = question.handle == before ? then : c_millis();
}
static void answer(int yes, CRect area) {          /* (w = 0: no) */
    CCapture c;
    memset(&c, 0, sizeof(c));
    if (yes) c.area = area;
    c_syscall(SYS_CAPTURE, C_CAP_ANSWER, question.handle, (long)&c, 0, 0);
}
static CRect whole(void) { return (CRect){0, 0, sw, sh}; }

/* --- Drawing ----------------------------------------------------------------------------------- */
enum { SIGN_WHOLE, SIGN_PART, SIGN_PHOTO, SIGN_VIDEO };
static void sign(int which, int x, int y, CColor c) {           /* 28 x 20 */
    switch (which) {
    case SIGN_WHOLE: c_round_outline(&win, x, y, 28, 18, 3, c); c_fill(&win, x + 9, y + 20, 10, 1, c); break;
    case SIGN_PART:
        for (int i = 0; i < 28; i += 6) { c_fill(&win, x + i, y, 3, 1, c); c_fill(&win, x + i, y + 18, 3, 1, c); }
        for (int i = 0; i < 18; i += 6) { c_fill(&win, x, y + i, 1, 3, c); c_fill(&win, x + 27, y + i, 1, 3, c); }
        break;
    case SIGN_PHOTO:
        c_round_rect(&win, x + 9, y, 10, 5, 2, c);
        c_round_rect(&win, x + 1, y + 3, 26, 16, 4, c);
        c_circle(&win, x + 14, y + 11, 6, C_RGB(28, 30, 38)); c_circle(&win, x + 14, y + 11, 4, c);
        break;
    case SIGN_VIDEO:
        c_round_rect(&win, x, y + 3, 18, 14, 4, c);
        for (int i = 0; i < 7; i++) c_fill(&win, x + 20 + i, y + 9 - i, 1, 2 + 2 * i, c);
        break;
    }
}
static int segment(int x, int y, int which, const char *label, int on) {
    int hover = c_ui_hover(&ui, x, y + 8, SEG - 4, BAR_H - 16);
    CColor c = on ? TEXT : DIM;
    if (on) c_round_rect(&win, x, y + 8, SEG - 4, BAR_H - 16, 10, (c_theme.accent & 0xFFFFFF) | 0x70000000u);
    else if (hover) c_round_rect(&win, x, y + 8, SEG - 4, BAR_H - 16, 10, CARD2);
    sign(which, x + (SEG - 4 - 28) / 2, y + 15, c);
    c_text(&win, x + (SEG - 4 - c_text_width(label, small)) / 2, y + 42, label, small, c);
    return hover && ui.clicked;
}

static void draw_part(void) {
    CColor shade = C_RGBA(0, 0, 0, 120);
    char t[40];
    int scale = win.scale, tw, ty;
    c_fill(&win, 0, 0, sw, sel.y, shade);
    c_fill(&win, 0, sel.y + sel.h, sw, sh - sel.y - sel.h, shade);
    c_fill(&win, 0, sel.y, sel.x, sel.h, shade);
    c_fill(&win, sel.x + sel.w, sel.y, sw - sel.x - sel.w, sel.h, shade);
    c_fill(&win, sel.x - 2, sel.y - 2, sel.w + 4, 2, TEXT); c_fill(&win, sel.x - 2, sel.y + sel.h, sel.w + 4, 2, TEXT);
    c_fill(&win, sel.x - 2, sel.y, 2, sel.h, TEXT); c_fill(&win, sel.x + sel.w, sel.y, 2, sel.h, TEXT);
    for (int i = 0; i < 9; i++) {
        if (i == 4) continue;
        int x = sel.x + sel.w * (i % 3) / 2, y = sel.y + sel.h * (i / 3) / 2;
        c_circle(&win, x, y, 6, C_RGB(28, 30, 38)); c_circle(&win, x, y, 5, TEXT);
    }
    snprintf(t, sizeof(t), "%d \xC3\x97 %d", sel.w * scale, sel.h * scale);
    tw = c_text_width(t, C_FONT_BOLD) + 20;
    ty = sel.y >= 44 ? sel.y - 38 : sel.y + 12;
    c_round_rect(&win, sel.x + (sel.w - tw) / 2, ty, tw, 26, 8, CARD);
    c_text(&win, sel.x + (sel.w - tw) / 2 + 10, ty + 4, t, C_FONT_BOLD, TEXT);
}

enum { NOTHING, TAKE, AWAY };

/* the whole window in one colour (c_fill blends: a see-through colour would grow darker every picture) */
static void veil(uint32_t argb) {
    for (long i = 0, n = (long)win.pw * win.ph; i < n; i++) win.pixels[i] = argb;
}

/* --- A program's question: a small window in the middle, the dock stays where it is ----------------- */
#define Q_W 460
static int draw_question(void) {
    char t[160];
    CRect card;
    int fh = c_font_height(C_FONT_NORMAL), bh = c_font_height(C_FONT_BOLD), x, y, h, inner = Q_W - 48, r = NOTHING;
    int early = c_millis() - asked_at < 800;            /* (a click meant for something else is no yes) */
    veil(C_RGBA(0, 0, 0, 90));
    h = 24 + bh + 8 + 2 * (fh + 4) + 12 + 3 * (fh + 4) + 20 + 32 + 24;
    card = (CRect){(sw - Q_W) / 2, (sh - h) / 2, Q_W, h};
    c_round_rect(&win, card.x - 1, card.y + 10, card.w + 2, card.h + 2, 17, C_RGBA(0, 0, 0, 70));     /* shadow */
    c_round_rect(&win, card.x, card.y, card.w, card.h, 16, CARD);
    c_round_outline(&win, card.x, card.y, card.w, card.h, 16, LINE);
    x = card.x + 24;
    y = card.y + 24;
    snprintf(t, sizeof(t), "\xE2\x80\x9C%s\xE2\x80\x9D wants to see your screen", question.program);
    c_text(&win, x, y, t, C_FONT_BOLD, TEXT);
    y += bh + 8;
    c_text_wrap(&win, x, y, inner, question.what, C_FONT_NORMAL, TEXT);
    y += 2 * (fh + 4) + 12;
    c_text_wrap(&win, x, y, inner, "It sees everything on the screen and decides itself what it keeps. The red sign in the menu "
                "bar shows it as long as it runs: a click there shows what it sees, or ends it.", C_FONT_NORMAL, DIM);
    y += 3 * (fh + 4) + 20;
    if (c_button(&win, &ui, card.x + card.w - 24 - 120 - 10 - 120, y, 120, 32, "Don't Allow", 0)) r = AWAY;
    if (c_button(&win, &ui, card.x + card.w - 24 - 120, y, 120, 32, "Allow", !early) && !early) r = TAKE;    /* (no key: nobody types it by accident) */
    return r;
}

/* --- "show": what each program sees, framed, for a few seconds (from the menu bar) ------------------- */
static int show_seen(void) {
    CEvent e;
    uint64_t end = c_millis() + 5000;
    int n = c_captures(asks);
    if (c_window_open(&win, sw, sh, "Capture", WINDOW_PANEL | WINDOW_TRANSPARENT) < 0) return 1;
    veil(0);
    for (int i = 0; i < n; i++) {
        CRect a = asks[i].area;
        char t[80];
        int tw;
        if (asks[i].state != C_CAPTURE_ON) continue;
        for (int k = 0; k < 3; k++) c_round_outline(&win, a.x + k, a.y + k, a.w - 2 * k, a.h - 2 * k, 6, C_COLOR_BAD);
        snprintf(t, sizeof(t), "\xE2\x80\x9C%s\xE2\x80\x9D sees this", strcmp(asks[i].program, "capture") ? asks[i].program : "Recording");
        tw = c_text_width(t, C_FONT_BOLD) + 24;
        c_round_rect(&win, a.x + (a.w - tw) / 2, a.y + 40, tw, 30, 10, C_COLOR_BAD);
        c_text(&win, a.x + (a.w - tw) / 2 + 12, a.y + 40 + (30 - c_font_height(C_FONT_BOLD)) / 2, t, C_FONT_BOLD, TEXT);
    }
    c_present(&win);
    while (c_millis() < end)                                    /* a click or a key ends it sooner */
        if (c_event(&e, 100) && (e.type == EV_MOUSE_DOWN || e.type == EV_KEY || e.type == EV_CLOSE)) break;
    return 0;
}

static int draw(void) {
    CRect b = bar_rect();
    int x = b.x + 12, r = NOTHING;
    veil(0);
    if (question.handle) return draw_question();
    if (part) draw_part();
    c_round_rect(&win, b.x, b.y, b.w, b.h, 18, CARD);
    c_round_outline(&win, b.x, b.y, b.w, b.h, 18, LINE);
    if (segment(x, b.y, SIGN_WHOLE, "Whole Screen", !part)) part = 0;
    if (segment(x + SEG, b.y, SIGN_PART, "Part", part)) part = 1;
    x += 2 * SEG + 4;
    c_fill(&win, x, b.y + 16, 1, BAR_H - 32, LINE);
    x += 10;
    if (segment(x, b.y, SIGN_PHOTO, "Photo", !video)) video = 0;
    if (segment(x + SEG, b.y, SIGN_VIDEO, "Video", video)) video = 1;
    x += 2 * SEG + 4;
    c_fill(&win, x, b.y + 16, 1, BAR_H - 32, LINE);
    x += 12;
    if (c_button(&win, &ui, x, b.y + 20, 118, 32, video ? "Record" : "Take Photo", 1) || ui.key == K_ENTER) r = TAKE;
    if (c_ui_hover(&ui, b.x + b.w - 34, b.y + 20, 28, 32) && ui.clicked) r = AWAY;
    c_text(&win, b.x + b.w - 26, b.y + 26, "\xC3\x97", C_FONT_BOLD, DIM);
    return r;
}

/* --- Taking it ------------------------------------------------------------------------------------- */
static void file_name(char *out, int max, const char *kind, const char *end) {
    time_t t = time(0);
    struct tm *m = localtime(&t);
    snprintf(out, (size_t)max, "/desktop/%s %04d-%02d-%02d %02d.%02d.%02d.%s", kind, m->tm_year + 1900, m->tm_mon + 1, m->tm_mday, m->tm_hour, m->tm_min, m->tm_sec, end);
}
static void wait_ms(int ms) {
    CEvent e;
    uint64_t end = c_millis() + (uint64_t)ms;
    while (c_millis() < end) c_event(&e, 20);
}

/* our own picture: asked for and answered here, the click on the bar was the yes */
static int begin(CCapture *c, const char *what) {
    int h = c_capture_ask(what);
    if (h < 0) return h;
    question.handle = h;
    answer(1, part ? sel : whole());
    question.handle = 0;
    return c_capture_state(h, c) == C_CAPTURE_ON ? h : -1;
}

static int photo(void) {
    CCapture c;
    char path[128];
    uint32_t *px;
    int h, r;
    if ((h = begin(&c, "Takes a photo")) < 0) return -1;
    px = malloc((size_t)c.w * (size_t)c.h * 4);
    r = px ? c_capture_frame(h, &c, px, 1) : -1;
    c_capture_end(h);
    if (r > 0) {
        file_name(path, sizeof(path), "Photo", "png");
        r = c_image_save(path, px, c.w, c.h) == 0;
        c_notify(r ? "The photo is on the desktop." : "The photo could not be saved.");
    } else c_notify("The photo did not work.");
    free(px);
    return r > 0 ? 0 : 1;
}

/* what is new in the film's picture: what changed on the screen, and where the pointer was and is */
static int film(void) {
    CCapture c;
    CSysInfo si;
    char path[128], t[120];
    uint32_t *screen, *px;
    CVideo *v;
    CMovie *m;
    CRect mouse = {0, 0, 0, 0}, parts[C_CAPTURE_RECTS + 2];
    uint64_t next, key_at = 0, start;
    long long bytes = 0;
    int h, n, bad = 0, first = 1, mx = -2, my = -2;
    if ((h = begin(&c, "Records a video")) < 0) return -1;
    file_name(path, sizeof(path), "Video", "mp4");
    screen = malloc((size_t)c.w * (size_t)c.h * 4);
    px = malloc((size_t)c.w * (size_t)c.h * 4);
    v = c_video_new(c.w, c.h, 78);
    m = c_movie_new(path, c.w, c.h);
    if (!screen || !px || !v || !m) { c_capture_end(h); c_notify("Not enough memory for a video."); return 1; }
    start = next = c_millis();
    for (;;) {
        CEvent e;
        uint64_t now = c_millis();
        const uint8_t *data;
        int bits;
        if (now < next) { c_event(&e, (int)(next - now)); continue; }      /* (30 pictures a second at most) */
        next = now + 33;
        n = c_capture_frame(h, &c, screen, first);
        if (n < 0) break;                                   /* ended in the menu bar */
        if (!n && c.mouse_x == mx && c.mouse_y == my) continue;
        for (int i = 0; i <= n; i++) {                      /* (the last one: where the pointer was) */
            CRect r = i < n ? c.changed[i] : mouse;
            for (int y = r.y; y < r.y + r.h; y++) memcpy(px + (size_t)y * (size_t)c.w + r.x, screen + (size_t)y * (size_t)c.w + r.x, (size_t)r.w * 4);
            parts[i] = r;
        }
        mouse = c_capture_mouse(&c, px);
        parts[n + 1] = mouse;
        mx = c.mouse_x; my = c.mouse_y;
        bits = c_video_frame(v, px, parts, n + 2, first || now - key_at > 10000, &data);
        if (bits > 0) {
            if (first || now - key_at > 10000) key_at = now;
            bad = c_movie_add(m, data, bits, key_at == now, now);
            bytes += bits;
        }
        first = 0;
        if (bad) break;
        if (c_sysinfo(&si) == 0 && (long long)si.mem_free < bytes + (200ll << 20)) { bad = -C_ENOMEM; break; }    /* the file needs it, too */
    }
    c_capture_end(h);
    c_video_free(v);
    free(screen);
    free(px);
    n = c_movie_end(m, c_millis());
    if (n) c_notify("The video could not be saved.");
    else {
        int s = (int)((c_millis() - start) / 1000);
        snprintf(t, sizeof(t), bad ? "The memory is full: the video ended after %d:%02d. It is on the desktop." : "The video (%d:%02d) is on the desktop.", s / 60, s % 60);
        c_notify(t);
    }
    return n != 0;
}

int main(int argc, char **argv) {
    CSysInfo si;
    CEvent e;
    int r = NOTHING, dirty = 1;
    if (c_sysinfo(&si) < 0) return 1;
    sw = si.screen_w;
    sh = si.screen_h;
    small = c_font("Inter-Regular", 12);
    if (small < 0) small = C_FONT_NORMAL;
    if (argc > 1 && argv[1] && !strcmp(argv[1], "show")) return show_seen();
    look_for_question();
    load_choice();
    if (c_window_open(&win, sw, sh, "Capture", WINDOW_PANEL | WINDOW_TRANSPARENT) < 0) return 1;
    for (;;) {
        if (dirty) {
            r = draw();
            c_ui_end(&ui);
            if (r == NOTHING && ui.down == 0) { draw(); }        /* (a click changed something: show it at once) */
            c_present_changes(&win);
            dirty = 0;
        }
        if ((r == AWAY || r == TAKE) && question.handle) {
            answer(r == TAKE, whole());
            look_for_question();
            r = NOTHING;
            if (!question.handle) return 0;
            dirty = 1;
            continue;
        }
        if (r == AWAY) return 0;
        if (r == TAKE) break;
        if (!c_event(&e, 1000)) {
            if (question.handle) { int was_ = question.handle; look_for_question(); if (question.handle != was_) { if (!question.handle) return 0; dirty = 1; } }
            continue;
        }
        dirty = 1;
        if (e.type == EV_CLOSE) return 0;
        if (e.type == EV_KEY && e.key == K_CAPTURE_BAR && (e.mods & MOD_CTRL)) { look_for_question(); continue; }
        if (e.type == EV_KEY && e.key == K_CAPTURE_BAR && question.handle) continue;      /* (Win+I is no answer) */
        if (e.type == EV_KEY && (e.key == K_CAPTURE_BAR || e.key == K_ESC)) { if (!question.handle) return 0; r = AWAY; continue; }
        if (e.type == EV_MOUSE_DOWN && !question.handle && part && !in(bar_rect(), e.x, e.y)) { was = sel; gx = e.x; gy = e.y; grab = edges_at(e.x, e.y); }
        if (grab && e.type == EV_MOUSE_MOVE) drag(e.x, e.y);
        if (grab && e.type == EV_MOUSE_UP) { drag(e.x, e.y); drag_done(); }
        c_ui_event(&ui, &e);
    }
    save_choice();
    c_window_close(&win);
    c_syscall(SYS_CAPTURE, C_CAP_ANSWER, 0, 0, 0, 0);            /* the bar is gone: Win+I may open another one */
    wait_ms(450);                                               /* it fades, the dock comes back: not in the picture */
    return video ? film() : photo();
}
