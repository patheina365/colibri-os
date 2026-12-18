/* Viewer for pictures: fits them into the window, zooms to the mouse, turns them. The file reader
   (c_read_picture) reads them. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <colibri.h>

static CPicture pic;
static uint32_t *pixels;                /* the picture itself (= pic.px[0]) */
static int W, H;                        /* the view, in points */
static float zoom;                      /* points per pixel of the picture; 0 = fit into the view */
static float cx, cy;                    /* this place of the picture is in the middle of the view */
static int drag, drag_x, drag_y;

static float fit(void) {                /* small pictures are not blown up */
    float a = (W - 24.0f) / pic.w, b = (H - 24.0f) / pic.h, real = 1.0f / c_scale();
    if (b < a) a = b;
    return a > real ? real : a > 0.001f ? a : 0.001f;
}
static float now(void) { return zoom > 0 ? zoom : fit(); }

static void inside(void) {              /* never further than to the edge; what fits is in the middle */
    float z = now(), hw = W / 2.0f / z, hh = H / 2.0f / z;
    if (pic.w <= 2 * hw) cx = pic.w / 2.0f; else if (cx < hw) cx = hw; else if (cx > pic.w - hw) cx = pic.w - hw;
    if (pic.h <= 2 * hh) cy = pic.h / 2.0f; else if (cy < hh) cy = hh; else if (cy > pic.h - hh) cy = pic.h - hh;
}

static void zoom_to(float z, int mx, int my) {      /* the place under the mouse stays there */
    float old = now(), px = cx + (mx - W / 2.0f) / old, py = cy + (my - H / 2.0f) / old, most = 32.0f / c_scale();
    float least = fit() < 0.05f ? fit() : 0.05f;
    if (z > most) z = most;
    if (z < least) z = least;
    zoom = z;
    cx = px - (mx - W / 2.0f) / z;
    cy = py - (my - H / 2.0f) / z;
    inside();
}

static int open_(const char *path, int w, int h, CViewInfo *info) {
    CRead *r = c_read_open(path, 0);
    const CFileType *t = c_file_type(path);
    int alpha = 0, pw, ph;
    char size[32], why[200] = "";
    struct stat st;
    W = w; H = h;
    pixels = c_read_picture(r, 0, 0, &pw, &ph, &alpha, why, sizeof(why));        /* (the file reader reads it: /system/bin/open) */
    c_read_close(r);
    if (!pixels || c_picture_make(&pic, pixels, pw, ph) < 0) {
        snprintf(info->why, sizeof(info->why), "%s", why[0] ? why : "There is not enough memory for this picture.");
        return -1;
    }
    c_size_text(size, sizeof(size), stat(path, &st) == 0 ? (unsigned long long)st.st_size : 0);
    snprintf(info->kind, sizeof(info->kind), "%s, %d x %d", t ? t->name : "Picture", pw, ph);
    snprintf(info->facts, sizeof(info->facts), "Size\t%d x %d pixels\nMegapixels\t%.1f\nFile size\t%s\nSee-through\t%s\n", pw, ph, pw * (double)ph / 1e6, size, alpha ? "yes" : "no");
    inside();
    return 0;
}

static void draw(CWindow *c, CUi *ui) {
    float z;
    int x, y, w, h;
    (void)ui;
    W = c->w; H = c->h;
    inside();
    z = now();
    w = (int)(pic.w * z + 0.5f);
    h = (int)(pic.h * z + 0.5f);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    x = (int)(W / 2.0f - cx * z + 0.5f);
    y = (int)(H / 2.0f - cy * z + 0.5f);
    c_fill(c, 0, 0, W, H, c_theme.dark ? C_RGB(24, 26, 33) : C_RGB(232, 234, 240));
    c_clip(c, x, y, w, h);
    for (int j = y < 0 ? y % 16 : y; j < H && j < y + h; j += 8)          /* chess squares under see-through parts */
        for (int i = x < 0 ? x % 16 : x; i < W && i < x + w; i += 8)
            c_fill(c, i, j, 8, 8, ((i - x) / 8 + (j - y) / 8) & 1 ? C_RGB(214, 216, 222) : C_RGB(250, 250, 252));
    c_picture_draw(c, &pic, x, y, w, h);
    c_clip(c, 0, 0, 0, 0);
}

static int event(const CEvent *e, CUi *ui) {
    static uint64_t last;
    (void)ui;
    switch (e->type) {
    case EV_WHEEL: zoom_to(now() * (e->wheel > 0 ? 1.15f : 1 / 1.15f), e->x, e->y); return 1;
    case EV_MOUSE_DOWN:
        if (c_millis() - last < C_DOUBLE_CLICK) { if (zoom > 0) zoom = 0; else zoom_to(1.0f / c_scale() > fit() ? 1.0f / c_scale() : fit() * 3, e->x, e->y); last = 0; return 1; }
        last = c_millis();
        drag = 1; drag_x = e->x; drag_y = e->y;
        return 0;
    case EV_MOUSE_MOVE:
        if (!drag || zoom <= 0) return 0;
        cx -= (e->x - drag_x) / zoom;
        cy -= (e->y - drag_y) / zoom;
        drag_x = e->x; drag_y = e->y;
        inside();
        return 1;
    case EV_MOUSE_UP: drag = 0; return 0;
    case EV_KEY: {
        float step = 60 / now();
        if (e->key == K_LEFT) cx -= step; else if (e->key == K_RIGHT) cx += step; else if (e->key == K_UP) cy -= step; else if (e->key == K_DOWN) cy += step; else return 0;
        inside();
        return 1;
    }
    }
    return 0;
}

static int command(int what, int number, const char *text) {
    (void)number; (void)text;
    switch (what) {
    case C_VIEW_ZOOM_IN: zoom_to(now() * 1.25f, W / 2, H / 2); return 1;
    case C_VIEW_ZOOM_OUT: zoom_to(now() / 1.25f, W / 2, H / 2); return 1;
    case C_VIEW_ZOOM_FIT: zoom = 0; return 1;
    case C_VIEW_ZOOM_REAL: zoom_to(1.0f / c_scale(), W / 2, H / 2); return 1;
    case C_VIEW_TURN: {
        int w = pic.w, h = pic.h;
        for (int i = 1; i < pic.levels; i++) free(pic.px[i]);
        pixels = c_image_turned(pixels, &w, &h, 1);
        if (!pixels) exit(1);
        c_picture_make(&pic, pixels, w, h);
        zoom = 0;
        return 1;
    }
    }
    return 0;
}

static void info(CViewInfo *i) {
    i->zoom = (int)(now() * c_scale() * 100 + 0.5f);
    i->can = C_VIEW_CAN_ZOOM | C_VIEW_CAN_TURN | (zoom > 0 && zoom > fit() ? C_VIEW_CAN_ARROWS : 0);   /* zoomed in: the arrow keys move the picture */
}

int main(int argc, char **argv) {
    static const CViewer v = {C_VIEW_CAN_ZOOM | C_VIEW_CAN_TURN, open_, draw, event, command, info, 0};
    return c_viewer_main(&v, argc, argv);
}
