/* Viewer for SVG drawings: fitted into the window, zoom to the mouse, move by dragging (c_svg).
   "Edit" in Preview shows its text (an SVG is XML). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <colibri.h>

static CSvg *svg;
static float sw, sh;                    /* the drawing's size (points) */
static int W, H, drag, drag_x, drag_y;
static float zoom, cx, cy;              /* points of the screen per point of the drawing (0: fit); its middle */

static float fit(void) { float a = (W - 32) / sw, b = (H - 32) / sh; return a < b ? a : b; }
static float now(void) { return zoom > 0 ? zoom : fit(); }

static int open_(const char *path, int w, int h, CViewInfo *info) {
    size_t n, un;
    char *d = c_file_load(path, 64u << 20, &n, 0), *u, why[200], size[32];
    W = w; H = h;
    if (!d) { snprintf(info->why, sizeof(info->why), "The file cannot be read, or it is too big."); return -1; }
    if (n >= 2 && (unsigned char)d[0] == 0x1F && (unsigned char)d[1] == 0x8B) {       /* .svgz: packed */
        size_t m;
        unsigned char *x = c_inflate_gzip((unsigned char *)d, n, &m);
        free(d);
        if (!x) { snprintf(info->why, sizeof(info->why), "The packed drawing is damaged."); return -1; }
        d = (char *)x; n = m;
    }
    u = c_text_to_utf8(d, n, &un);
    free(d);
    if (!u || !(svg = c_svg_load(u, un, why, sizeof(why)))) { free(u); snprintf(info->why, sizeof(info->why), "%s", u ? why : "There is not enough memory for it."); return -1; }
    free(u);
    c_svg_size(svg, &sw, &sh);
    cx = sw / 2; cy = sh / 2;
    c_size_text(size, sizeof(size), n);
    snprintf(info->kind, sizeof(info->kind), "SVG drawing, %.0f x %.0f", sw, sh);
    snprintf(info->facts, sizeof(info->facts), "Size\t%.0f x %.0f points\nShapes\t%d\nFile size\t%s\n", sw, sh, c_svg_count(svg), size);
    snprintf(info->why, sizeof(info->why), "%s", c_svg_note(svg));
    return 0;
}

static void draw(CWindow *c, CUi *ui) {
    float z = now(), k = (float)c->scale;
    (void)ui;
    W = c->w; H = c->h;
    c_fill(c, 0, 0, W, H, c_theme.dark ? C_RGB(24, 26, 33) : C_RGB(232, 234, 240));
    {   /* the page under it: white, as SVGs are made for */
        int x = (int)(W / 2.0f - cx * z), y = (int)(H / 2.0f - cy * z);
        c_fill(c, x, y, (int)(sw * z + 0.5f), (int)(sh * z + 0.5f), C_RGB(255, 255, 255));
    }
    c_svg_draw(svg, c, (CMatrix){z * k, 0, 0, z * k, (W / 2.0f - cx * z) * k, (H / 2.0f - cy * z) * k});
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

static void info(CViewInfo *i) { i->zoom = (int)(now() * 100 + 0.5f); }

int main(int argc, char **argv) {
    static const CViewer v = {C_VIEW_CAN_ZOOM, open_, draw, event, command, info, 0};
    return c_viewer_main(&v, argc, argv);
}
