/* Viewer for fonts (TrueType, OpenType): its name, a sentence in several sizes, its letters. The file
   reader draws them with the font itself ("sample W K"), not with the system's fonts. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <colibri.h>

static CRead *reader;
static char name[160], style[64], why_now[200];
static int W, H, top, height;
static float zoom = 1;
static struct { int w; float k; int h; uint32_t *px; } sheet;      /* the letters, as drawn last (real pixels) */

static int open_(const char *path, int w, int h, CViewInfo *info) {
    char *facts, v[160], version[160], letters[32], size[32], why[200] = "";
    size_t n;
    W = w; H = h;
    reader = c_read_open(path, 0);
    if (!(facts = c_read_ask(reader, "info", &n, why, sizeof(why)))) { snprintf(info->why, sizeof(info->why), "%s", why); return -1; }
    if (!c_read_fact(facts, "letters", letters, sizeof(letters))) {
        if (!c_read_fact(facts, "note", info->why, sizeof(info->why))) snprintf(info->why, sizeof(info->why), "This font cannot be read.");
        free(facts);
        return -1;
    }
    if (!c_read_fact(facts, "fullname", name, sizeof(name)) && !c_read_fact(facts, "family", name, sizeof(name))) snprintf(name, sizeof(name), "%s", c_path_name(path));
    c_read_fact(facts, "style", style, sizeof(style));
    c_read_fact(facts, "version", version, sizeof(version));
    c_read_fact(facts, "size", v, sizeof(v));
    c_size_text(size, sizeof(size), strtoull(v, 0, 10));
    snprintf(info->kind, sizeof(info->kind), "Font, %s letters", letters);
    snprintf(info->facts, sizeof(info->facts), "Name\t%s\nStyle\t%s\nLetters\t%s\n%s%s%sFile size\t%s\n", name, style[0] ? style : "-", letters,
             version[0] ? "Version\t" : "", version, version[0] ? "\n" : "", size);
    free(facts);
    return 0;
}

static void draw(CWindow *c, CUi *ui) {
    int S = c->scale, y, w;
    float k = zoom * (float)S;
    (void)ui;
    W = c->w; H = c->h;
    c_fill(c, 0, 0, W, H, c_theme.dark ? C_RGB(24, 26, 33) : C_RGB(255, 255, 255));
    y = 24 - top;
    c_text(c, 24, y, name, C_FONT_LARGE, c_theme.text);
    y += c_font_height(C_FONT_LARGE) + 4;
    c_text(c, 24, y, style, C_FONT_NORMAL, c_theme.text_dim);
    y += 40;
    w = (W - 48) * S;
    if (w < 16) return;
    if (!sheet.px || sheet.w != w || sheet.k != k) {        /* the reader draws the letters for this width and zoom */
        char q[64];
        int pw, ph;
        free(sheet.px);
        snprintf(q, sizeof(q), "sample %d %.4f", w, (double)k);
        sheet.px = c_read_pixels(reader, q, &pw, &ph, why_now, sizeof(why_now));
        if (sheet.px && pw != w) { free(sheet.px); sheet.px = 0; }
        sheet.w = w; sheet.k = k; sheet.h = sheet.px ? ph : 0;
    }
    for (int j = 0; j < sheet.h; j++) {                     /* (see-through: over the page) */
        int yy = y * S + j;
        uint32_t *d;
        const uint32_t *p = sheet.px + (size_t)j * w;
        if (yy < 0) continue;
        if (yy >= c->ph) break;
        d = c->pixels + (size_t)yy * c->pw + 24 * S;
        for (int i = 0; i < w && 24 * S + i < c->pw; i++) d[i] = c_mix(d[i], p[i], 255);
    }
    height = y + top + (sheet.h + S - 1) / S + 30;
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

static void info(CViewInfo *i) { i->zoom = (int)(zoom * 100 + 0.5f); if (!sheet.px) snprintf(i->why, sizeof(i->why), "%s", why_now); }

int main(int argc, char **argv) {
    static const CViewer v = {C_VIEW_CAN_ZOOM, open_, draw, event, command, info, 0};
    return c_viewer_main(&v, argc, argv);
}
