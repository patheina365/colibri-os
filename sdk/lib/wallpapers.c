/* Colibri SDK -- choosing the wallpaper: the same row of small pictures in
   Settings (Appearance) and in the first setup.

   /system/wallpapers/<nr>-<name>.png are the small previews (build.py makes
   them next to the packed pictures). A click sets SET_WALLPAPER: the system
   unpacks that picture, the desktop and the lock screen show it at once, and
   it is kept for the next start (system.wallpaper). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include "colibri.h"

#define MAX_WALLS 8
#define GAP 12
static struct { int nr; char name[32]; uint32_t *px; } walls[MAX_WALLS];
static int count = -1, made_w, made_h, made_scale;

/* the preview, w x h points: scaled down (each real pixel = the average of
   the pixels it covers) and with round corners */
static uint32_t *preview(const uint32_t *src, int sw, int sh, int w, int h, int S) {
    int pw = w * S, ph = h * S, r = 8 * S;
    uint32_t *out = malloc((size_t)pw * ph * 4);
    if (!out) return 0;
    for (int y = 0; y < ph; y++)
        for (int x = 0; x < pw; x++) {
            int x0 = x * sw / pw, x1 = (x + 1) * sw / pw, y0 = y * sh / ph, y1 = (y + 1) * sh / ph;
            unsigned sr = 0, sg = 0, sb = 0, n = 0, a = 255;
            if (x1 <= x0) x1 = x0 + 1;
            if (y1 <= y0) y1 = y0 + 1;
            for (int yy = y0; yy < y1; yy++)
                for (int xx = x0; xx < x1; xx++) {
                    uint32_t c = src[yy * sw + xx];
                    sr += (c >> 16) & 255; sg += (c >> 8) & 255; sb += c & 255; n++;
                }
            {   /* round corners, soft edge */
                int cx = x < r ? r - x : x >= pw - r ? x - (pw - r - 1) : 0;
                int cy = y < r ? r - y : y >= ph - r ? y - (ph - r - 1) : 0;
                if (cx && cy) {
                    int d2 = cx * cx + cy * cy, in = (r - 1) * (r - 1), outr = r * r;
                    a = d2 <= in ? 255 : d2 >= outr ? 0 : (unsigned)(255 * (outr - d2) / (outr - in));
                }
            }
            out[y * pw + x] = a << 24 | (sr / n) << 16 | (sg / n) << 8 | (sb / n);
        }
    return out;
}

static int by_number(const void *a, const void *b) {
    return ((const int *)a)[0] - ((const int *)b)[0];      /* (nr is the first field) */
}

static void load(int w, int h, int S) {
    DIR *d;
    struct dirent *e;
    for (int i = 0; i < count; i++) free(walls[i].px);
    count = 0;
    made_w = w; made_h = h; made_scale = S;
    if (!(d = opendir("/system/wallpapers"))) return;
    while ((e = readdir(d)) && count < MAX_WALLS) {
        int nr = 0, i = 0, len = (int)strlen(e->d_name), sw, sh;
        char p[300];
        uint32_t *img;
        while (e->d_name[i] >= '0' && e->d_name[i] <= '9') nr = nr * 10 + e->d_name[i++] - '0';
        if (!i || e->d_name[i] != '-' || len < 5 || strcasecmp(e->d_name + len - 4, ".png")) continue;
        snprintf(p, sizeof(p), "/system/wallpapers/%s", e->d_name);
        if (!(img = c_image_load(p, &sw, &sh))) continue;
        walls[count].nr = nr;
        snprintf(walls[count].name, sizeof(walls[0].name), "%.*s", len - 5 - i, e->d_name + i + 1);
        if (walls[count].name[0] >= 'a' && walls[count].name[0] <= 'z') walls[count].name[0] -= 32;
        walls[count].px = preview(img, sw, sh, w, h, S);
        free(img);
        if (walls[count].px) count++;
    }
    closedir(d);
    qsort(walls, count, sizeof(walls[0]), by_number);
}

int c_wallpaper_picker(CWindow *win, CUi *ui, int x, int y, int w, int per_row, int keys) {
    int pw, ph, now = c_setting(SET_WALLPAPER), fh = c_font_height(C_FONT_NORMAL), rows, at = -1;
    if (per_row < 1) per_row = 1;
    pw = (w - (per_row - 1) * GAP) / per_row;
    ph = pw * 10 / 16;
    if (count < 0 || pw != made_w || ph != made_h || (win ? win->scale : c_scale()) != made_scale) load(pw, ph, win ? win->scale : c_scale());
    if (count == 0) return 0;
    rows = (count + per_row - 1) / per_row;
    if (!win) return rows * (ph + 10 + fh + 14) - 14;           /* only: how tall */
    for (int i = 0; i < count; i++) if (walls[i].nr == now) at = i;
    if (keys && (ui->key == K_LEFT || ui->key == K_RIGHT)) {        /* the arrows choose the one beside it */
        int to = at < 0 ? 0 : at + (ui->key == K_RIGHT ? 1 : -1);
        ui->key = 0;
        if (to >= 0 && to < count && to != at) c_setting_set(SET_WALLPAPER, walls[to].nr);
    }
    for (int i = 0; i < count; i++) {
        int px = x + i % per_row * (pw + GAP), py = y + i / per_row * (ph + 10 + fh + 14), sel = walls[i].nr == now;
        int hover = c_ui_hover(ui, px, py, pw, ph);
        const char *label = c_tr(walls[i].name);
        int tw = c_text_width(label, sel ? C_FONT_BOLD : C_FONT_NORMAL);
        c_round_rect(win, px, py + 2, pw, ph, 8, C_RGBA(0, 0, 0, c_theme.dark ? 90 : 40));     /* soft shadow */
        c_image(win, px, py, pw, ph, walls[i].px);
        if (sel) {
            c_round_outline(win, px - 4, py - 4, pw + 8, ph + 8, 11, c_theme.accent);
            c_round_outline(win, px - 3, py - 3, pw + 6, ph + 6, 10, c_theme.accent);
        } else if (hover)
            c_round_outline(win, px - 3, py - 3, pw + 6, ph + 6, 10, c_theme.dark ? C_RGBA(255, 255, 255, 70) : C_RGBA(0, 0, 0, 50));
        c_text(win, px + (pw - tw) / 2, py + ph + 10, label, sel ? C_FONT_BOLD : C_FONT_NORMAL, sel ? c_theme.text : c_theme.text_dim);
        if (hover && ui->clicked && ui->press_x >= px && ui->press_x < px + pw && ui->press_y >= py && ui->press_y < py + ph && !sel)
            c_setting_set(SET_WALLPAPER, walls[i].nr);
    }
    return rows * (ph + 10 + fh + 14) - 14;
}
