/* Viewer for SVG drawings: fitted into the window, zoom to the mouse, move by dragging. The file reader
   draws the part that is seen ("drawing K X Y W H"). "Edit" in Preview shows its text (an SVG is XML). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <colibri.h>

static CRead *reader;
static float sw, sh;                    /* the drawing's size (points) */
static struct { float k; int x, y, w, h; uint32_t *px; } part;     /* the part drawn last (real pixels) */
static char note[200];
static int W, H, drag, drag_x, drag_y;
static float zoom, cx, cy;              /* points of the screen per point of the drawing (0: fit); its middle */

static float fit(void) { float a = (W - 32) / sw, b = (H - 32) / sh; return a < b ? a : b; }
static float now(void) { return zoom > 0 ? zoom : fit(); }

static int open_(const char *path, int w, int h, CViewInfo *info) {
    char *facts, v[64], size[32], why[200] = "";
    size_t n;
    W = w; H = h;
    reader = c_read_open(path, 0);
    if (!(facts = c_read_ask(reader, "info", &n, why, sizeof(why)))) { snprintf(info->why, sizeof(info->why), "%s", why); return -1; }
    if (!c_read_fact(facts, "width", v, sizeof(v))) {       /* it could not be read: the reason is the note */
        c_read_fact(facts, "note", info->why, sizeof(info->why));
        if (!info->why[0]) snprintf(info->why, sizeof(info->why), "This drawing cannot be read.");
        free(facts);
        return -1;
    }
    sw = (float)atof(v);
    c_read_fact(facts, "height", v, sizeof(v));
    sh = (float)atof(v);
    if (!(sw > 0) || !(sh > 0) || sw > 1e6f || sh > 1e6f) { sw = 300; sh = 150; }
    cx = sw / 2; cy = sh / 2;
    c_read_fact(facts, "size", v, sizeof(v));
    c_size_text(size, sizeof(size), strtoull(v, 0, 10));
    snprintf(info->kind, sizeof(info->kind), "SVG drawing, %.0f x %.0f", sw, sh);
    c_read_fact(facts, "shapes", v, sizeof(v));
    snprintf(info->facts, sizeof(info->facts), "Size\t%.0f x %.0f points\nShapes\t%s\nFile size\t%s\n", sw, sh, v, size);
    c_read_fact(facts, "note", note, sizeof(note));
    snprintf(info->why, sizeof(info->why), "%s", note);
    free(facts);
    return 0;
}

static void draw(CWindow *c, CUi *ui) {
    float z = now(), k = z * (float)c->scale;
    int S = c->scale, x0, y0, x, y, w, h;
    (void)ui;
    W = c->w; H = c->h;
    c_fill(c, 0, 0, W, H, c_theme.dark ? C_RGB(24, 26, 33) : C_RGB(232, 234, 240));
    x0 = (int)((W / 2.0f - cx * z) * S);                    /* the drawing's top left corner, real pixels */
    y0 = (int)((H / 2.0f - cy * z) * S);
    {   /* the page under it: white, as SVGs are made for */
        int px = (int)(W / 2.0f - cx * z), py = (int)(H / 2.0f - cy * z);
        c_fill(c, px, py, (int)(sw * z + 0.5f), (int)(sh * z + 0.5f), C_RGB(255, 255, 255));
    }
    x = x0 < 0 ? 0 : x0;                                    /* what is seen of it, in the window's real pixels */
    y = y0 < 0 ? 0 : y0;
    w = (int)(x0 + sw * k + 0.5f); if (w > c->pw) w = c->pw; w -= x;
    h = (int)(y0 + sh * k + 0.5f); if (h > c->ph) h = c->ph; h -= y;
    if (w <= 0 || h <= 0) return;
    if (!part.px || part.k != k || part.x != x - x0 || part.y != y - y0 || part.w != w || part.h != h) {
        char q[96];
        int pw, ph;
        free(part.px);
        snprintf(q, sizeof(q), "drawing %.6f %d %d %d %d", (double)k, x - x0, y - y0, w, h);
        part.px = c_read_pixels(reader, q, &pw, &ph, note, sizeof(note));
        if (part.px && (pw != w || ph != h)) { free(part.px); part.px = 0; }
        part.k = k; part.x = x - x0; part.y = y - y0; part.w = w; part.h = h;
    }
    if (!part.px) return;
    for (int j = 0; j < h; j++) {
        uint32_t *d = c->pixels + (size_t)(y + j) * c->pw + x;
        const uint32_t *p = part.px + (size_t)j * w;
        for (int i = 0; i < w; i++) d[i] = c_mix(d[i], p[i], 255);
    }
}

static void zoom_to(float z, int mx, int my) {
    float old = now(), px = cx + (mx - W / 2.0f) / old, py = cy + (my - H / 2.0f) / old;
    if (z > 64 * fit()) z = 64 * fit();
    if (z < fit() / 8) z = fit() / 8;
    zoom = z;
    cx = px - (mx - W / 2.0f) / z;
    cy = py - (my - H / 2.0f) / z;
}

static int event(const CEvent *e, CUi *ui) {
    static uint64_t last;
    (void)ui;
    switch (e->type) {
    case EV_WHEEL: zoom_to(now() * (e->wheel > 0 ? 1.15f : 1 / 1.15f), e->x, e->y); return 1;
    case EV_MOUSE_DOWN:
        if (c_millis() - last < C_DOUBLE_CLICK) { zoom = 0; cx = sw / 2; cy = sh / 2; last = 0; return 1; }
        last = c_millis(); drag = 1; drag_x = e->x; drag_y = e->y;
        return 0;
    case EV_MOUSE_MOVE:
        if (!drag) return 0;
        if (zoom <= 0) zoom = fit();
        cx -= (e->x - drag_x) / zoom; cy -= (e->y - drag_y) / zoom;
        drag_x = e->x; drag_y = e->y;
        return 1;
    case EV_MOUSE_UP: drag = 0; return 0;
    }
    return 0;
}

static int command(int what, int number, const char *text) {
    (void)number; (void)text;
    switch (what) {
    case C_VIEW_ZOOM_IN: zoom_to(now() * 1.25f, W / 2, H / 2); return 1;
    case C_VIEW_ZOOM_OUT: zoom_to(now() / 1.25f, W / 2, H / 2); return 1;
    case C_VIEW_ZOOM_FIT: zoom = 0; cx = sw / 2; cy = sh / 2; return 1;
    case C_VIEW_ZOOM_REAL: zoom_to(1, W / 2, H / 2); return 1;
    }
    return 0;
}

static void info(CViewInfo *i) { i->zoom = (int)(now() * 100 + 0.5f); snprintf(i->why, sizeof(i->why), "%s", note); }

int main(int argc, char **argv) {
    static const CViewer v = {C_VIEW_CAN_ZOOM, open_, draw, event, command, info, 0};
    return c_viewer_main(&v, argc, argv);
}
