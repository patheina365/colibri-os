/* The system's symbols, in five kinds (c_draw_icon): white on a coloured tile with round corners (the
   sidebars of Settings, Files ...: c_draw_symbol), white on a coloured circle, in the colour on a tile
   tinted with it, in two shades of the colour (lines strong, surfaces lighter), or the drawing alone in
   one colour (c_draw_glyph; c_theme.text for one that follows light and dark). Drawn as shapes with smooth edges (sdk/lib/paint.c),
   in a grid of 24 x 24 that is scaled to the size asked for, so they are sharp at every size and on
   Retina screens. The tile goes a little lighter towards the top. */
#include <math.h>
#include <colibri.h>

#define K 0.5523f                       /* how far the handles of a quarter circle reach */

static void rrect(CPath *p, float x, float y, float w, float h, float r) {
    float k = r * (1 - K);
    c_path_move(p, x + r, y);
    c_path_line(p, x + w - r, y);
    c_path_curve(p, x + w - k, y, x + w, y + k, x + w, y + r);
    c_path_line(p, x + w, y + h - r);
    c_path_curve(p, x + w, y + h - k, x + w - k, y + h, x + w - r, y + h);
    c_path_line(p, x + r, y + h);
    c_path_curve(p, x + k, y + h, x, y + h - k, x, y + h - r);
    c_path_line(p, x, y + r);
    c_path_curve(p, x, y + k, x + k, y, x + r, y);
    c_path_close(p);
}
/* a piece of a circle; angles in degrees, 0 = right, 90 = down (the screen's y goes down) */
static void arc(CPath *p, float cx, float cy, float r, float a0, float a1, int start) {
    int n = (int)(fabsf(a1 - a0) / 10) + 2;
    for (int i = 0; i <= n; i++) {
        float a = (a0 + (a1 - a0) * i / n) * 3.14159265f / 180;
        if (i == 0 && start) c_path_move(p, cx + r * cosf(a), cy + r * sinf(a));
        else c_path_line(p, cx + r * cosf(a), cy + r * sinf(a));
    }
}
static void seg(CPath *p, float x0, float y0, float x1, float y1) { c_path_move(p, x0, y0); c_path_line(p, x1, y1); }

typedef struct { CColor top, bottom; int y0, h; } Fade;
static void fade(void *who, int x, int y, int n, uint32_t *out) {
    const Fade *f = who;
    int t = f->h > 0 ? (y - f->y0) * 255 / f->h : 0;
    uint32_t c = c_mix(f->top, f->bottom, (uint32_t)(t < 0 ? 0 : t > 255 ? 255 : t));
    (void)x;
    for (int i = 0; i < n; i++) out[i] = c;
}
static CColor lighter(CColor c, int amount) {           /* amount of 255 towards white */
    return c_mix(c, C_RGB(255, 255, 255), (uint32_t)amount);
}

/* The drawings, in the grid of 24 x 24: fill (surfaces), line (strong lines), thin (fine lines); st: how strong */
typedef struct { CPath fill, line, thin; CStroke st; } Parts;

static void gear(CPath *fill) {                         /* eight teeth and a hole */
    for (int i = 0; i < 8; i++) {
        float a = i * 45.0f;
        arc(fill, 12, 12, 6.6f, a - 22.5f, a - 10, i == 0);
        arc(fill, 12, 12, 8.9f, a - 7, a + 7, 0);
        arc(fill, 12, 12, 6.6f, a + 10, a + 22.5f, 0);
    }
    c_path_close(fill);
    c_path_circle(fill, 12, 12, 2.7f, 2.7f);
}
static void screen(Parts *q, int sym) {                 /* a screen on a stand */
    rrect(&q->line, 4.3f, 5.3f, 15.4f, 10.6f, 1.8f);
    seg(&q->line, 12, 16.2f, 12, 18.6f);
    seg(&q->line, 8.6f, 18.9f, 15.4f, 18.9f);
    if (sym == C_SYM_DESKTOP) rrect(&q->fill, 6.9f, 7.9f, 5.2f, 3.6f, 0.8f);
    if (sym == C_SYM_REMOTE) {                          /* a prompt on it: signing in from elsewhere */
        c_path_move(&q->thin, 7.6f, 8.6f); c_path_line(&q->thin, 9.8f, 10.6f); c_path_line(&q->thin, 7.6f, 12.6f);
        seg(&q->thin, 11.2f, 12.7f, 15.6f, 12.7f);
    }
}
static void globe(Parts *q) {                           /* a ball with lines */
    c_path_circle(&q->line, 12, 12, 8, 8);
    c_path_circle(&q->thin, 12, 12, 3.7f, 8);
    seg(&q->thin, 4, 12, 20, 12);
    seg(&q->thin, 5.4f, 8.1f, 18.6f, 8.1f);
    seg(&q->thin, 5.4f, 15.9f, 18.6f, 15.9f);
}
static void keyboard(Parts *q) {                        /* keys and a space bar */
    q->st.width = 1.6f;
    rrect(&q->line, 3.4f, 6.8f, 17.2f, 10.4f, 2.2f);
    for (int r = 0; r < 2; r++)
        for (int i = 0; i < 5; i++) rrect(&q->fill, 5.75f + i * 2.75f, 9 + r * 2.6f, 1.75f, 1.6f, 0.45f);
    seg(&q->thin, 8.6f, 14.7f, 15.4f, 14.7f);
}
static void documents(Parts *q) {                       /* a page with a folded corner and lines */
    q->st.width = 1.6f;
    c_path_move(&q->line, 7, 4.6f); c_path_line(&q->line, 13.6f, 4.6f); c_path_line(&q->line, 17.6f, 8.6f);
    c_path_line(&q->line, 17.6f, 19.4f); c_path_line(&q->line, 7, 19.4f); c_path_close(&q->line);
    c_path_move(&q->thin, 13.6f, 4.8f); c_path_line(&q->thin, 13.6f, 8.6f); c_path_line(&q->thin, 17.4f, 8.6f);
    seg(&q->thin, 9.6f, 12.2f, 15, 12.2f);
    seg(&q->thin, 9.6f, 15.3f, 15, 15.3f);
}
static void downloads(CPath *line) {                    /* an arrow down into a tray */
    seg(line, 12, 4.6f, 12, 14);
    c_path_move(line, 8.2f, 10.4f); c_path_line(line, 12, 14.2f); c_path_line(line, 15.8f, 10.4f);
    c_path_move(line, 5, 14.6f); c_path_line(line, 5, 18.8f); c_path_line(line, 19, 18.8f); c_path_line(line, 19, 14.6f);
}
static void chip(Parts *q) {                            /* a chip with its pins */
    q->st.width = 1.5f;
    rrect(&q->line, 7.2f, 7.2f, 9.6f, 9.6f, 1.6f);
    rrect(&q->fill, 10.1f, 10.1f, 3.8f, 3.8f, 0.7f);
    for (int i = 0; i < 3; i++) {
        float o = 9.6f + i * 2.4f;
        seg(&q->thin, o, 4.4f, o, 7); seg(&q->thin, o, 17, o, 19.6f);
        seg(&q->thin, 4.4f, o, 7, o); seg(&q->thin, 17, o, 19.6f, o);
    }
}

/* the drawing of a symbol (all but the gear and "Aa": draw() paints those itself) */
static void parts(Parts *q, int sym) {
    switch (sym) {
    case C_SYM_INFO:                                    /* an i in a ring */
        c_path_circle(&q->line, 12, 12, 7.8f, 7.8f);
        c_path_circle(&q->fill, 12, 8.2f, 1.25f, 1.25f);
        seg(&q->line, 12, 11.2f, 12, 16.4f);
        break;
    case C_SYM_USERS:                                   /* head and shoulders */
        c_path_circle(&q->fill, 12, 8.6f, 3.5f, 3.5f);
        c_path_move(&q->fill, 5.6f, 19);
        c_path_curve(&q->fill, 5.6f, 15, 8.4f, 13.4f, 12, 13.4f);
        c_path_curve(&q->fill, 15.6f, 13.4f, 18.4f, 15, 18.4f, 19);
        c_path_close(&q->fill);
        break;
    case C_SYM_NETWORK:                                 /* three arcs and a dot */
        q->st.width = 1.9f;
        arc(&q->line, 12, 17.6f, 3.9f, -135, -45, 1);
        arc(&q->line, 12, 17.6f, 7.7f, -135, -45, 1);
        arc(&q->line, 12, 17.6f, 11.4f, -135, -45, 1);
        c_path_circle(&q->fill, 12, 17.6f, 1.45f, 1.45f);
        break;
    case C_SYM_COMPUTER: case C_SYM_DESKTOP: case C_SYM_REMOTE: screen(q, sym); break;
    case C_SYM_APPEARANCE:                              /* a circle, half of it filled */
        c_path_circle(&q->line, 12, 12, 7.6f, 7.6f);
        arc(&q->fill, 12, 12, 7.6f, -90, 90, 1);
        c_path_close(&q->fill);
        break;
    case C_SYM_GLOBE: globe(q); break;
    case C_SYM_KEYBOARD: keyboard(q); break;
    case C_SYM_APPS:                                    /* 2 x 2 tiles */
        for (int i = 0; i < 4; i++) rrect(&q->fill, 5.2f + (i & 1) * 7.6f, 5.2f + (i >> 1) * 7.6f, 6, 6, 1.7f);
        break;
    case C_SYM_DOCUMENTS: documents(q); break;
    case C_SYM_FOLDER:                                  /* the tab, then the folder */
        rrect(&q->fill, 4, 6, 7.6f, 4, 1.3f);
        rrect(&q->fill, 4, 8, 16, 10.8f, 1.9f);
        break;
    case C_SYM_DOWNLOADS: downloads(&q->line); break;
    case C_SYM_SYSTEM: chip(q); break;
    case C_SYM_LOCK:                                    /* a padlock: the bow, the body, the keyhole */
        c_path_move(&q->line, 8.4f, 11); c_path_line(&q->line, 8.4f, 8.4f);
        arc(&q->line, 12, 8.4f, 3.6f, 180, 360, 0);
        c_path_line(&q->line, 15.6f, 11);
        rrect(&q->fill, 6, 10.6f, 12, 9, 2);
        break;
    case C_SYM_SHIELD:                                  /* a shield with a tick */
        c_path_move(&q->fill, 12, 4); c_path_line(&q->fill, 18.6f, 6.4f); c_path_line(&q->fill, 18.6f, 11.4f);
        c_path_curve(&q->fill, 18.6f, 15.6f, 15.6f, 18.4f, 12, 20);
        c_path_curve(&q->fill, 8.4f, 18.4f, 5.4f, 15.6f, 5.4f, 11.4f);
        c_path_line(&q->fill, 5.4f, 6.4f); c_path_close(&q->fill);
        break;
    case C_SYM_SOUND: case C_SYM_SOUND_0: case C_SYM_SOUND_1: case C_SYM_SOUND_2: case C_SYM_SOUND_OFF: {
        int waves = sym == C_SYM_SOUND ? 3 : sym == C_SYM_SOUND_OFF ? 0 : sym - C_SYM_SOUND_0;
        float dx = sym == C_SYM_SOUND_OFF || waves < 2 ? 1.5f : 0;     /* (fewer waves: the speaker a little to the right) */
        c_path_move(&q->fill, 3.2f + dx, 9.4f); c_path_line(&q->fill, 6.8f + dx, 9.4f); c_path_line(&q->fill, 11.4f + dx, 5.2f);   /* a speaker */
        c_path_line(&q->fill, 11.4f + dx, 18.8f); c_path_line(&q->fill, 6.8f + dx, 14.6f); c_path_line(&q->fill, 3.2f + dx, 14.6f);
        c_path_close(&q->fill);
        q->st.width = 1.6f;
        for (int i = 0; i < waves; i++) arc(&q->line, 11.6f + dx, 12, 3.4f + 3.4f * i, -42, 42, 1);
        if (sym == C_SYM_SOUND_OFF) { seg(&q->line, 15.6f, 9.6f, 20.4f, 14.4f); seg(&q->line, 20.4f, 9.6f, 15.6f, 14.4f); }
        break;
    }
    case C_SYM_BATTERY:                                 /* a battery, mostly full */
        q->st.width = 1.6f;
        rrect(&q->line, 2.9f, 7.6f, 15.4f, 8.8f, 2.3f);
        rrect(&q->fill, 19.1f, 10.4f, 1.8f, 3.2f, 0.8f);
        rrect(&q->fill, 5.1f, 9.8f, 11, 4.4f, 1.1f);
        break;
    }
}

static void draw(CWindow *win, int x, int y, int s, int sym, CColor color, int style) {
    int tiled = style == C_ICON_TILE || style == C_ICON_CIRCLE || style == C_ICON_TINT;
    CColor w = style == C_ICON_TILE || style == C_ICON_CIRCLE ? C_RGB(255, 255, 255) : color;
    CColor wf = style == C_ICON_DUO ? (color & 0xFFFFFF) | 0x70000000u : w;    /* two colours: the surfaces lighter */
    int S = win->scale ? win->scale : 1;
    float u = s * S / 24.0f;                            /* one unit of the grid in real pixels */
    CMatrix m = {u, 0, 0, u, (float)(x * S), (float)(y * S)};
    Parts q = {{0}, {0}, {0}, {1.7f, 1, 1, 4, {0}, 0, 0}};
    CStroke sf = {1.3f, 1, 1, 4, {0}, 0, 0};
    CPaint g;
    if (tiled) {                                        /* the tile: the same smooth shape as buttons and cards */
        CColor tint = (color & 0xFFFFFF) | (c_theme.dark ? 0x40000000u : 0x2E000000u);
        c_smooth_rect(win, x, y, s, s, style == C_ICON_CIRCLE ? s / 2.0f : s * 5.6f / 24, style == C_ICON_TINT ? tint : lighter(color, 46),
                      style == C_ICON_TINT ? tint : color, 0);
    } else {                                            /* without the tile: the drawing fills more of the room */
        m.a = m.d = u * 1.2f;                           /* (1.2 times, around the middle: it stays inside) */
        m.e -= 2.4f * u; m.f -= 2.4f * u;
    }
    c_paint_start(&g, win);
    if (sym == C_SYM_GEAR) {
        gear(&q.fill);
        c_paint_fill(&g, &q.fill, m, 1, wf);            /* (even-odd: the hole stays open) */
        if (style == C_ICON_DUO) c_paint_stroke(&g, &q.fill, m, &sf, w);
        c_path_clear(&q.fill);
    } else if (sym == C_SYM_FONTS) {                    /* "Aa": the font's own smooth letters */
        c_paint_end(&g);
        c_text(win, x + (s - c_text_width("Aa", C_FONT_BOLD)) / 2, y + (s - c_font_height(C_FONT_BOLD)) / 2 - 1, "Aa", C_FONT_BOLD, w);
        return;
    } else parts(&q, sym);
    if (q.fill.n) c_paint_fill(&g, &q.fill, m, 0, wf);
    if (q.fill.n && style == C_ICON_DUO) c_paint_stroke(&g, &q.fill, m, &sf, w);     /* a light surface, a strong edge */
    if (q.line.n) c_paint_stroke(&g, &q.line, m, &q.st, w);
    if (q.thin.n) c_paint_stroke(&g, &q.thin, m, &sf, w);
    c_paint_end(&g);
    c_path_free(&q.fill); c_path_free(&q.line); c_path_free(&q.thin);
}

void c_draw_icon(CWindow *win, int x, int y, int s, int sym, int style, CColor color) {
    draw(win, x, y, s, sym, color, style >= C_ICON_TILE && style <= C_ICON_PLAIN ? style : C_ICON_TILE);
}
void c_draw_symbol(CWindow *win, int x, int y, int s, int sym, CColor color) { draw(win, x, y, s, sym, color, C_ICON_TILE); }
void c_draw_glyph(CWindow *win, int x, int y, int s, int sym, CColor color) { draw(win, x, y, s, sym, color, C_ICON_PLAIN); }
int c_sound_symbol(int volume, int muted) {
    return muted ? C_SYM_SOUND_OFF : volume <= 0 ? C_SYM_SOUND_0 : volume < 34 ? C_SYM_SOUND_1 : volume < 67 ? C_SYM_SOUND_2 : C_SYM_SOUND;
}

/* A rectangle with round corners and smooth edges, lighter at the top (buttons, cards). Points, like
   c_round_rect; edge: a thin line around it (0 = none) */
void c_smooth_rect(CWindow *win, int x, int y, int w, int h, float r, CColor top, CColor bottom, CColor edge) {
    int S = win->scale ? win->scale : 1;
    CMatrix m = {(float)S, 0, 0, (float)S, (float)(x * S), (float)(y * S)};
    CPath p = {0};
    CPaint g;
    Fade f = {top, bottom, y * S, h * S};
    CStroke st = {1.0f / S, 0, 1, 4, {0}, 0, 0};
    if (r > h / 2.0f) r = h / 2.0f;
    c_paint_start(&g, win);
    rrect(&p, 0, 0, (float)w, (float)h, r);
    if (top == bottom) c_paint_fill(&g, &p, m, 0, top);
    else c_paint_fill_with(&g, &p, m, 0, bottom, fade, &f);
    if (edge) {
        CPath q = {0};
        rrect(&q, 0.5f / S, 0.5f / S, w - 1.0f / S, h - 1.0f / S, r - 0.5f / S);
        c_paint_stroke(&g, &q, m, &st, edge);
        c_path_free(&q);
    }
    c_paint_end(&g);
    c_path_free(&p);
}

/* A chevron (an arrow head), s points big: dir -1 = left ("back"), 1 = right */
void c_chevron(CWindow *win, int x, int y, int s, int dir, CColor color) {
    int S = win->scale ? win->scale : 1;
    float u = s * S / 24.0f;
    CMatrix m = {u, 0, 0, u, (float)(x * S), (float)(y * S)};
    CPath p = {0};
    CStroke st = {2.4f, 1, 1, 4, {0}, 0, 0};
    CPaint g;
    if (dir < 0) { c_path_move(&p, 15, 5); c_path_line(&p, 8, 12); c_path_line(&p, 15, 19); }
    else { c_path_move(&p, 9, 5); c_path_line(&p, 16, 12); c_path_line(&p, 9, 19); }
    c_paint_start(&g, win);
    c_paint_stroke(&g, &p, m, &st, color);
    c_paint_end(&g);
    c_path_free(&p);
}
