/* Viewer for fonts (TrueType, OpenType): its name, a sentence in several sizes, its letters.
   The letters are drawn from the file itself (c_outline, c_paint), not with the system's fonts. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <colibri.h>

static COutline *font;
static unsigned char *data;
static char name[128], style[64];
static int W, H, top, height;
static float zoom = 1;

static const struct { int size; const char *text; } lines[] = {
    {14, "The quick brown fox jumps over the lazy dog. 0123456789"}, {20, "The quick brown fox jumps over the lazy dog."},
    {28, "The quick brown fox jumps over the lazy dog."}, {40, "Quick brown fox, lazy dog."}, {64, "Aa Bb Gg Qq 123"},
    {0, 0},
    {30, "ABCDEFGHIJKLMNOPQRSTUVWXYZ"}, {30, "abcdefghijklmnopqrstuvwxyz"}, {30, "0123456789 .,:;!?&@#%*()[]{}"},
    {30, "\xC3\x84\xC3\x96\xC3\x9C \xC3\xA4\xC3\xB6\xC3\xBC\xC3\x9F \xC3\xA9\xC3\xA8\xC3\xAA \xC3\xB1 \xC3\xA7 \xE2\x82\xAC \xC2\xA3 \xE2\x80\x9C\xE2\x80\x9D \xE2\x80\x93"}};

static int open_(const char *path, int w, int h, CViewInfo *info) {
    size_t n;
    char size[32], version[64];
    W = w; H = h;
    if (!(data = c_file_load(path, 64u << 20, &n, 0))) { snprintf(info->why, sizeof(info->why), "The file cannot be read, or it is too big."); return -1; }
    if (n >= 4 && !memcmp(data, "wOF", 3)) { snprintf(info->why, sizeof(info->why), "Web fonts (WOFF) are packed in a way Colibri cannot read yet."); return -1; }
    if (!(font = c_outline_open(data, n))) { snprintf(info->why, sizeof(info->why), "This font is damaged, or of a kind Colibri does not know."); return -1; }
    if (!c_outline_name(font, 4, name, sizeof(name)) && !c_outline_name(font, 1, name, sizeof(name))) snprintf(name, sizeof(name), "%s", c_path_name(path));
    c_outline_name(font, 2, style, sizeof(style));
    c_outline_name(font, 5, version, sizeof(version));
    c_size_text(size, sizeof(size), n);
    snprintf(info->kind, sizeof(info->kind), "Font, %d letters", c_outline_count(font));
    snprintf(info->facts, sizeof(info->facts), "Name\t%s\nStyle\t%s\nLetters\t%d\n%s%s%sFile size\t%s\n", name, style[0] ? style : "-", c_outline_count(font),
             version[0] ? "Version\t" : "", version, version[0] ? "\n" : "", size);
    return 0;
}

/* a line of the font's own letters; y: the baseline (points) */
static void say(CWindow *c, CPaint *g, const char *s, float x, float y, float size, CColor color) {
    CPath p = {0};
    float k = (float)c->scale, pen = x * k;
    while (*s) {
        int ch = c_utf8_decode(&s), gl = c_outline_char(font, ch);
        CMatrix m = {size * k, 0, 0, -size * k, pen, y * k};
        if (pen > c->cx1) break;
        c_outline_glyph(font, gl, &p, m);
        pen += c_outline_advance(font, gl) * size * k;
    }
    c_paint_fill(g, &p, c_matrix_none, 0, color);
    c_path_free(&p);
}

static void draw(CWindow *c, CUi *ui) {
    CPaint g;
    float y;
    char t[32];
    (void)ui;
    W = c->w; H = c->h;
    c_fill(c, 0, 0, W, H, c_theme.dark ? C_RGB(24, 26, 33) : C_RGB(255, 255, 255));
    y = 24 - (float)top;
    c_text(c, 24, (int)y, name, C_FONT_LARGE, c_theme.text);
    y += c_font_height(C_FONT_LARGE) + 4;
    c_text(c, 24, (int)y, style, C_FONT_NORMAL, c_theme.text_dim);
    y += 40;
    c_paint_start(&g, c);
    for (unsigned i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        float size = lines[i].size * zoom;
        if (!lines[i].text) { c_fill(c, 24, (int)y, W - 48, 1, c_theme.line); y += 24; continue; }
        if (lines[i].size < 30) { snprintf(t, sizeof(t), "%d", lines[i].size); c_text(c, 24, (int)(y + size * 0.8f - c_font_height(C_FONT_NORMAL)), t, C_FONT_NORMAL, c_theme.text_dim); }
        if (y + size * 1.3f > 0 && y < H) say(c, &g, lines[i].text, lines[i].size < 30 ? 56 : 24, y + size * 0.85f, size, c_theme.text);
        y += size * 1.35f + 10;
    }
    c_paint_end(&g);
    height = (int)(y + (float)top + 30);
}

static int event(const CEvent *e, CUi *ui) {
    (void)ui;
    if (e->type == EV_WHEEL) { top -= e->wheel * 60; }
    else if (e->type == EV_KEY && (e->key == K_DOWN || e->key == K_UP)) top += e->key == K_DOWN ? 40 : -40;
    else return 0;
    if (top > height - H) top = height - H;
    if (top < 0) top = 0;
    return 1;
}

static int command(int what, int number, const char *text) {
    (void)number; (void)text;
    if (what == C_VIEW_ZOOM_IN && zoom < 4) zoom *= 1.2f;
    else if (what == C_VIEW_ZOOM_OUT && zoom > 0.4f) zoom /= 1.2f;
    else if (what == C_VIEW_ZOOM_FIT || what == C_VIEW_ZOOM_REAL) zoom = 1;
    else return 0;
    return 1;
}

static void info(CViewInfo *i) { i->zoom = (int)(zoom * 100 + 0.5f); }

int main(int argc, char **argv) {
    static const CViewer v = {C_VIEW_CAN_ZOOM, open_, draw, event, command, info, 0};
    return c_viewer_main(&v, argc, argv);
}
