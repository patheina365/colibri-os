/* Colibri SDK -- the office layout: the same look for PowerBird, PageBird and CountBird.

   Tabs row with the File button, ribbon with groups, popups, the pages on
   the left, the status bar and the start screen. Immediate mode like the
   other controls: the app calls these every frame and gets 1 back when
   something was clicked. PowerBird's look is the model (see colibri.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include "colibri.h"

#define TABS_H C_OFFICE_TABS_H
#define RIBBON_H C_OFFICE_RIBBON_H
#define TOP C_OFFICE_TOP
#define STATUS_H C_OFFICE_STATUS_H
#define PANEL_W C_OFFICE_PANEL_W

/* --- Drawing helpers for every app ------------------------------------------------- */
CColor c_shade(CColor c, int p) {
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    if (p > 0) { r += (255 - r) * p / 100; g += (255 - g) * p / 100; b += (255 - b) * p / 100; }
    else { r = r * (100 + p) / 100; g = g * (100 + p) / 100; b = b * (100 + p) / 100; }
    return (c & 0xFF000000u) | (r << 16) | (g << 8) | b;
}

/* Shrink a picture: every target pixel is the average of its source area */
void c_downscale(const uint32_t *src, int sw, int sh, int stride, uint32_t *dst, int dw, int dh) {
    for (int y = 0; y < dh; y++) {
        int ya = y * sh / dh, yb = (y + 1) * sh / dh;
        if (yb <= ya) yb = ya + 1;
        for (int x = 0; x < dw; x++) {
            int xa = x * sw / dw, xb = (x + 1) * sw / dw, n = 0;
            uint32_t r = 0, g = 0, b = 0;
            if (xb <= xa) xb = xa + 1;
            for (int j = ya; j < yb; j++)
                for (int i = xa; i < xb; i++) {
                    uint32_t c = src[(long)j * stride + i];
                    r += (c >> 16) & 255; g += (c >> 8) & 255; b += c & 255; n++;
                }
            dst[(long)y * dw + x] = 0xFF000000u | ((r / n) << 16) | ((g / n) << 8) | (b / n);
        }
    }
}

/* A picture into the rectangle (points), smooth (bilinear), with transparency.
   cover = 1: it fills the whole rectangle with its shape kept; what sticks out
   on two sides is cut off (like a photo in a frame). */
void c_image_scaled(CWindow *w, int x, int y, int dw, int dh, const uint32_t *px, int pw, int ph, int cover) {
    int S = w->scale, X0, Y0, X1, Y1, X, Y, DW, DH;
    long sx0 = 0, sy0 = 0, sw, sh;              /* the part of the picture that is used (pixels) */
    if (!px || pw <= 0 || ph <= 0 || dw <= 0 || dh <= 0) return;
    x *= S; y *= S; DW = dw * S; DH = dh * S;
    sw = pw; sh = ph;
    if (cover) {
        if ((long)pw * DH > (long)ph * DW) { sw = (long)ph * DW / DH; sx0 = (pw - sw) / 2; }
        else { sh = (long)pw * DH / DW; sy0 = (ph - sh) / 2; }
        if (sw < 1) sw = 1;
        if (sh < 1) sh = 1;
    }
    X0 = x < w->cx0 ? w->cx0 : x; Y0 = y < w->cy0 ? w->cy0 : y;
    X1 = x + DW > w->cx1 ? w->cx1 : x + DW; Y1 = y + DH > w->cy1 ? w->cy1 : y + DH;
    for (Y = Y0; Y < Y1; Y++) {
        uint32_t *row = w->pixels + (long)Y * w->pw;
        long fy = sy0 * 256 + ((long)(Y - y) * 2 + 1) * sh * 128 / DH - 128;     /* 8.8 fixed point */
        int sy, ty;
        if (fy < 0) fy = 0;
        sy = (int)(fy >> 8); ty = (int)(fy & 255);
        if (sy >= ph - 1) { sy = ph - 1; ty = 0; }
        for (X = X0; X < X1; X++) {
            long fx = sx0 * 256 + ((long)(X - x) * 2 + 1) * sw * 128 / DW - 128;
            int sx, tx, k;
            uint32_t c = 0, a00, a01, a10, a11;
            if (fx < 0) fx = 0;
            sx = (int)(fx >> 8); tx = (int)(fx & 255);
            if (sx >= pw - 1) { sx = pw - 1; tx = 0; }
            a00 = px[(long)sy * pw + sx];
            a01 = px[(long)sy * pw + (tx ? sx + 1 : sx)];
            a10 = px[(long)(ty ? sy + 1 : sy) * pw + sx];
            a11 = px[(long)(ty ? sy + 1 : sy) * pw + (tx ? sx + 1 : sx)];
            for (k = 0; k < 32; k += 8) {
                int v0 = ((a00 >> k) & 255) * (256 - tx) + ((a01 >> k) & 255) * tx;
                int v1 = ((a10 >> k) & 255) * (256 - tx) + ((a11 >> k) & 255) * tx;
                c |= (uint32_t)(((v0 >> 8) * (256 - ty) + (v1 >> 8) * ty) >> 8) << k;
            }
            row[X] = c_mix(row[X], c, 255);
        }
    }
}

/* --- Basics ------------------------------------------------------------------------ */
void c_office_init(COffice *of, CWindow *win, CUi *ui, CColor app_color) {
    memset(of, 0, sizeof(*of));
    of->win = win;
    of->ui = ui;
    of->app_color = app_color;
    of->font_small = c_font("Inter-Regular", 13);
    of->font_small_bold = c_font("Inter-SemiBold", 13);
    of->font_tiny = c_font("Inter-Regular", 11);
    if (of->font_small < 0) of->font_small = C_FONT_NORMAL;
    if (of->font_small_bold < 0) of->font_small_bold = C_FONT_BOLD;
    if (of->font_tiny < 0) of->font_tiny = of->font_small;
    of->right = win->w - 12;
    c_window_title_color(win, app_color);            /* the title bar in the app's colour, like Office */
}

void c_office_input(COffice *of, CUi *ui) { of->ui = ui; }

int c_office_hover(COffice *of, int x, int y, int w, int h) { return c_ui_hover(of->ui, x, y, w, h); }

static int pressed_in(COffice *of, int x, int y, int w, int h) {
    return of->ui->press_x >= x && of->ui->press_x < x + w && of->ui->press_y >= y && of->ui->press_y < y + h;
}

int c_office_clicked(COffice *of, int x, int y, int w, int h) {
    return of->ui->clicked && c_office_hover(of, x, y, w, h) && pressed_in(of, x, y, w, h);
}

CColor c_office_hover_color(void) { return c_theme.dark ? C_RGBA(255, 255, 255, 26) : C_RGBA(0, 0, 0, 16); }
CColor c_office_tint(int alpha) { return (c_theme.accent & 0xFFFFFF) | ((uint32_t)alpha << 24); }

/* --- Filled shapes with smooth edges (real pixels) ---------------------------------
   Every pixel row is looked at 4 times (sub rows); on each the inside parts are
   added up exactly, also partly covered pixels at the ends. */
#define SUB 4
static int *cov;
static int cov_cap;

static void add_span(float xa, float xb, int x0, int x1) {
    int ia, ib, k;
    if (xa < x0) xa = (float)x0;
    if (xb > x1) xb = (float)x1;
    if (xb <= xa) return;
    ia = (int)xa;
    ib = (int)xb;
    if (ia == ib) { cov[ia - x0] += (int)((xb - xa) * 256); return; }
    cov[ia - x0] += (int)((ia + 1 - xa) * 256);
    for (k = ia + 1; k < ib; k++) cov[k - x0] += 256;
    if (ib < x1) cov[ib - x0] += (int)((xb - ib) * 256);
}

void c_office_polygon(CWindow *w, const float *p, const int *counts, int contours, CColor c, int even_odd) {
    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
    static float xs[1024];
    static int ws[1024];
    int total = 0, x0, x1, y0, y1, y, s, i, k, cn;
    if (!(c >> 24)) return;
    for (cn = 0; cn < contours; cn++) total += counts[cn];
    for (i = 0; i < total; i++) {
        float px = p[2 * i], py = p[2 * i + 1];
        if (px < minx) minx = px;
        if (px > maxx) maxx = px;
        if (py < miny) miny = py;
        if (py > maxy) maxy = py;
    }
    x0 = (int)floorf(minx); x1 = (int)ceilf(maxx) + 1;
    y0 = (int)floorf(miny); y1 = (int)ceilf(maxy) + 1;
    if (x0 < w->cx0) x0 = w->cx0;
    if (y0 < w->cy0) y0 = w->cy0;
    if (x1 > w->cx1) x1 = w->cx1;
    if (y1 > w->cy1) y1 = w->cy1;
    if (x1 <= x0 || y1 <= y0) return;
    if (x1 - x0 + 1 > cov_cap) {
        int *n = realloc(cov, (size_t)(x1 - x0 + 64) * sizeof(int));
        if (!n) return;
        cov = n;
        cov_cap = x1 - x0 + 64;
    }
    for (y = y0; y < y1; y++) {
        int any = 0, lo = x1, hi = x0;
        memset(cov, 0, (size_t)(x1 - x0 + 1) * sizeof(int));
        for (s = 0; s < SUB; s++) {
            float sy = y + (s + 0.5f) / SUB, start = 0;
            int n = 0, base = 0, wind = 0;
            for (cn = 0; cn < contours; cn++) {
                int m = counts[cn];
                for (i = 0; i < m; i++) {
                    const float *a = &p[2 * (base + i)], *b = &p[2 * (base + (i + 1) % m)];
                    if ((a[1] <= sy && b[1] > sy) || (b[1] <= sy && a[1] > sy)) {
                        if (n < 1024) {
                            xs[n] = a[0] + (sy - a[1]) * (b[0] - a[0]) / (b[1] - a[1]);
                            ws[n] = a[1] < b[1] ? 1 : -1;
                            n++;
                        }
                    }
                }
                base += m;
            }
            for (i = 1; i < n; i++) {                   /* sort by x */
                float tx = xs[i];
                int tw = ws[i];
                for (k = i - 1; k >= 0 && xs[k] > tx; k--) { xs[k + 1] = xs[k]; ws[k + 1] = ws[k]; }
                xs[k + 1] = tx; ws[k + 1] = tw;
            }
            for (i = 0; i < n; i++) {
                int was = even_odd ? (wind & 1) : wind != 0, now;
                wind += even_odd ? 1 : ws[i];
                now = even_odd ? (wind & 1) : wind != 0;
                if (!was && now) start = xs[i];
                else if (was && !now) {
                    add_span(start, xs[i], x0, x1);
                    any = 1;
                    if ((int)start < lo) lo = (int)start;
                    if ((int)xs[i] + 1 > hi) hi = (int)xs[i] + 1;
                }
            }
        }
        if (!any) continue;
        if (lo < x0) lo = x0;
        if (hi > x1) hi = x1;
        {
            uint32_t *row = w->pixels + (long)y * w->pw;
            for (i = lo; i < hi; i++) {
                int v = cov[i - x0];
                if (v <= 0) continue;
                if (v >= SUB * 256) row[i] = c_mix(row[i], c, 255);
                else row[i] = c_mix(row[i], c, (uint32_t)(v * 255 / (SUB * 256)));
            }
        }
    }
}

/* a few shapes for the symbols (points) */
static void tri(CWindow *w, float ax, float ay, float bx, float by, float cx, float cy, CColor c) {
    int S = w->scale, n = 3;
    float p[6] = {ax * S, ay * S, bx * S, by * S, cx * S, cy * S};
    c_office_polygon(w, p, &n, 1, c, 0);
}

static void star(CWindow *w, float x, float y, float s, CColor c) {
    float p[20];
    int S = w->scale, n = 10;
    for (int i = 0; i < 10; i++) {
        float a = (-90 + i * 36) * 3.14159265f / 180, r = (i & 1) ? 0.19f : 0.5f;
        p[2 * i] = (x + (0.5f + r * cosf(a)) * s) * S;
        p[2 * i + 1] = (y + (0.53f + r * 1.06f * sinf(a)) * s) * S;
    }
    c_office_polygon(w, p, &n, 1, c, 0);
}

/* A thick line with smooth edges (points), optionally with an arrow head at the end */
void c_thick_line(CWindow *w, float x0, float y0, float x1, float y1, float lw, CColor c, int arrow) {
    int S = w->scale, n = 4;
    float dx, dy, l, nx, ny, hl = 0, p[8];
    x0 *= S; y0 *= S; x1 *= S; y1 *= S; lw *= S;
    if (lw < 1) lw = 1;
    dx = x1 - x0; dy = y1 - y0;
    l = sqrtf(dx * dx + dy * dy);
    if (l < 0.5f) return;
    dx /= l; dy /= l;
    nx = -dy * lw / 2; ny = dx * lw / 2;
    if (arrow) {                                    /* the head takes the end of the line */
        hl = lw * 3.2f + 6 * S;
        if (hl > l * 0.6f) hl = l * 0.6f;
    }
    p[0] = x0 + nx; p[1] = y0 + ny;
    p[2] = x1 - dx * hl * 0.9f + nx; p[3] = y1 - dy * hl * 0.9f + ny;
    p[4] = x1 - dx * hl * 0.9f - nx; p[5] = y1 - dy * hl * 0.9f - ny;
    p[6] = x0 - nx; p[7] = y0 - ny;
    c_office_polygon(w, p, &n, 1, c, 0);
    if (arrow) {
        float hw = hl * 0.62f;
        n = 3;
        p[0] = x1; p[1] = y1;
        p[2] = x1 - dx * hl - dy * hw; p[3] = y1 - dy * hl + dx * hw;
        p[4] = x1 - dx * hl + dy * hw; p[5] = y1 - dy * hl - dx * hw;
        c_office_polygon(w, p, &n, 1, c, 0);
    }
}

/* --- Symbols ----------------------------------------------------------------------- */
void c_office_icon(COffice *of, int id, int x, int y, int s, CColor c) {
    CWindow *win = of->win;
    int m = s / 2;
    CColor paper = c_theme.dark ? C_RGB(60, 64, 76) : C_RGB(255, 255, 255);
    if (id >= C_OFFICE_ICON_APP) { if (of->app_icon) of->app_icon(win, id, x, y, s, c); return; }
    switch (id) {
    case C_OFFICE_ICON_DELETE:
        c_round_outline(win, x + 4, y + 5, s - 8, s - 7, 2, c);
        c_fill(win, x + 2, y + 3, s - 4, 2, c);
        c_fill(win, x + m - 1, y + 8, 2, s - 12, c);
        break;
    case C_OFFICE_ICON_DUPLICATE: case C_OFFICE_ICON_COPY:
        c_round_outline(win, x + 2, y + 2, s - 8, s - 8, 2, c);
        c_round_rect(win, x + 6, y + 6, s - 8, s - 8, 2, paper);
        c_round_outline(win, x + 6, y + 6, s - 8, s - 8, 2, c);
        break;
    case C_OFFICE_ICON_PASTE: {                 /* a clipboard with a metal clip, a sheet with text lying on it */
        int bw = s * 70 / 100, bh = s - 3, bx = x + 1, by = y + 2, r = s / 8 + 1;
        int cw = bw / 2, ch = s / 5 + 1, cx = bx + (bw - cw) / 2;
        int px = x + s * 40 / 100, py = y + s * 36 / 100, pw = x + s - 1 - px, ph = y + s - 1 - py;
        c_round_rect(win, bx, by, bw, bh, r, C_RGB(214, 158, 96));            /* the board */
        c_round_outline(win, bx, by, bw, bh, r, C_RGB(168, 112, 58));
        c_round_rect(win, cx, by - 1, cw, ch, 2, C_RGB(122, 128, 142));        /* the clip */
        c_round_rect(win, cx + cw / 2 - 2, by - 2, 4, 3, 1, C_RGB(160, 166, 180));
        c_round_rect(win, px, py, pw, ph, 2, C_RGB(255, 255, 255));            /* the sheet */
        c_round_outline(win, px, py, pw, ph, 2, C_RGB(150, 156, 170));
        for (int i = 0, step = s >= 28 ? 4 : 3; i < 3 && (i + 1) * step + 2 <= ph - 3; i++)    /* its text */
            c_fill(win, px + 3, py + 3 + i * step, i == 2 ? (pw - 6) * 2 / 3 : pw - 6, 2, C_RGB(150, 156, 172));
        break;
    }
    case C_OFFICE_ICON_CUT: c_text(win, x + 2, y, "\xE2\x9C\x82", of->font_small_bold, c); break;      /* scissors */
    case C_OFFICE_ICON_BOLD: c_text(win, x + m - 5, y + 2, "B", C_FONT_BOLD, c); break;
    case C_OFFICE_ICON_ITALIC: {                /* a slanted I */
        int S = win->scale, n = 4;
        float p[8] = {(x + m - 1.f) * S, (y + 4.f) * S, (x + m + 3.f) * S, (y + 4.f) * S,
                      (x + m - 1.f) * S, (y + s - 4.f) * S, (x + m - 5.f) * S, (y + s - 4.f) * S};
        c_office_polygon(win, p, &n, 1, c, 0);
        break;
    }
    case C_OFFICE_ICON_UNDERLINE:
        c_text(win, x + m - 5, y + 1, "U", C_FONT_NORMAL, c);
        c_fill(win, x + m - 6, y + s - 4, 12, 2, c);
        break;
    case C_OFFICE_ICON_STRIKE:
        c_text(win, x + m - 5, y + 1, "S", C_FONT_NORMAL, c);
        c_fill(win, x + m - 7, y + m, 14, 2, c);
        break;
    case C_OFFICE_ICON_LEFT: case C_OFFICE_ICON_CENTER: case C_OFFICE_ICON_RIGHT: case C_OFFICE_ICON_JUSTIFY:
        for (int i = 0; i < 4; i++) {
            int w = id == C_OFFICE_ICON_JUSTIFY ? s - 4 : (i & 1) ? s - 10 : s - 4;
            int lx = id == C_OFFICE_ICON_RIGHT ? x + s - 2 - w : id == C_OFFICE_ICON_CENTER ? x + (s - w) / 2 : x + 2;
            c_fill(win, lx, y + 4 + i * 4, w, 2, c);
        }
        break;
    case C_OFFICE_ICON_BULLETS:
        for (int i = 0; i < 3; i++) {
            c_circle(win, x + 4, y + 5 + i * 5, 2, c);
            c_fill(win, x + 8, y + 4 + i * 5, s - 10, 2, c);
        }
        break;
    case C_OFFICE_ICON_VTOP: case C_OFFICE_ICON_VMID: case C_OFFICE_ICON_VBOT: {
        int ly = id == C_OFFICE_ICON_VTOP ? y + 4 : id == C_OFFICE_ICON_VMID ? y + m - 3 : y + s - 10;
        c_round_outline(win, x + 1, y + 1, s - 2, s - 2, 2, (c & 0xFFFFFF) | 0x60000000u);
        c_fill(win, x + 4, ly, s - 8, 2, c);
        c_fill(win, x + 6, ly + 4, s - 12, 2, c);
        break;
    }
    case C_OFFICE_ICON_FILL: c_round_rect(win, x + 3, y + 3, s - 6, s - 6, 3, c); break;
    case C_OFFICE_ICON_OUTLINE:
        c_round_outline(win, x + 3, y + 3, s - 6, s - 6, 3, c);
        c_round_outline(win, x + 4, y + 4, s - 8, s - 8, 2, c);
        break;
    case C_OFFICE_ICON_FRONT: case C_OFFICE_ICON_BACK: {
        int front = id == C_OFFICE_ICON_FRONT;
        c_round_rect(win, x + 2, y + 2, s - 8, s - 8, 2, front ? (c & 0xFFFFFF) | 0x50000000u : c_theme.accent);
        c_round_rect(win, x + 6, y + 6, s - 8, s - 8, 2, front ? c_theme.accent : (c & 0xFFFFFF) | 0x50000000u);
        break;
    }
    case C_OFFICE_ICON_TEXTBOX:
        c_round_outline(win, x + 2, y + 3, s - 4, s - 6, 2, c);
        c_text(win, x + m - 5, y + m - 9, "A", C_FONT_BOLD, c_theme.accent);
        break;
    case C_OFFICE_ICON_PICTURE:
        c_round_rect(win, x + 2, y + 4, s - 4, s - 8, 3, C_RGB(120, 190, 255));
        tri(win, x + 4 + s / 4.f, y + m - 1.f, x + 4 + s / 2.f, y + m - 1.f + s / 2 - 3, x + 4.f, y + m - 1.f + s / 2 - 3, C_RGB(60, 140, 70));
        tri(win, x + m - 2 + s / 4.f, y + m - 4.f, x + m - 2 + s / 2.f, y + m - 4.f + s / 2, x + m - 2.f, y + m - 4.f + s / 2, C_RGB(40, 110, 60));
        c_circle(win, x + s - 9, y + 10, 3, C_RGB(255, 220, 80));
        break;
    case C_OFFICE_ICON_PLAY: case C_OFFICE_ICON_PLAY_HERE: case C_OFFICE_ICON_PREVIEW:
        tri(win, x + 6.f, y + 3.f, x + s - 3.f, (float)(y + m), x + 6.f, y + s - 3.f, id == C_OFFICE_ICON_PREVIEW ? c : C_RGB(52, 199, 89));
        if (id == C_OFFICE_ICON_PLAY_HERE) c_round_outline(win, x, y, s, s, 3, c);
        break;
    case C_OFFICE_ICON_UNDO: c_text(win, x, y - 3, "\xE2\x86\xB6", C_FONT_LARGE, c); break;
    case C_OFFICE_ICON_REDO: c_text(win, x, y - 3, "\xE2\x86\xB7", C_FONT_LARGE, c); break;
    case C_OFFICE_ICON_SAVE: {
        CColor hole = c_theme.dark ? C_RGB(40, 44, 54) : C_RGB(255, 255, 255);
        c_round_rect(win, x + 2, y + 2, s - 4, s - 4, 3, c);
        c_fill(win, x + 5, y + 4, s - 10, 5, hole);
        c_fill(win, x + 6, y + s - 9, s - 12, 5, hole);
        break;
    }
    case C_OFFICE_ICON_GROW: case C_OFFICE_ICON_SHRINK: {
        int grow = id == C_OFFICE_ICON_GROW;
        c_text(win, x + 2, y + 2, "A", grow ? C_FONT_BOLD : of->font_small_bold, c);
        c_text(win, x + s - 8, y - 2, grow ? "+" : "-", of->font_small_bold, c);
        break;
    }
    case C_OFFICE_ICON_TEXTCOLOR: c_text(win, x + m - 5, y, "A", C_FONT_BOLD, c); break;
    case C_OFFICE_ICON_ALIGN:
        c_fill(win, x + 3, y + 2, 2, s - 4, c);
        c_round_rect(win, x + 6, y + 4, s - 8, 5, 2, c_theme.accent);
        c_round_rect(win, x + 6, y + 12, s / 2, 5, 2, c);
        break;
    case C_OFFICE_ICON_STAR: star(win, (float)x, (float)y, (float)s, c); break;
    }
}

/* --- Tabs row --------------------------------------------------------------------------- */
int c_office_tabs(COffice *of, const char *const *names, int count, int *tab) {
    CWindow *win = of->win;
    int x = 12, w = 54, file;
    {   /* File: coloured like the app */
        int hov = c_office_hover(of, x, 7, w, 26);
        c_round_rect(win, x, 7, w, 26, 7, hov ? c_shade(of->app_color, 12) : of->app_color);
        c_text(win, x + (w - c_text_width("File", C_FONT_BOLD)) / 2, 7 + (26 - c_font_height(C_FONT_BOLD)) / 2, "File", C_FONT_BOLD, C_RGB(255, 255, 255));
        file = c_office_clicked(of, x, 7, w, 26);
        x += w + 10;
    }
    for (int t = 0; t < count; t++) {
        int on = t == *tab, tw = c_text_width(names[t], on ? C_FONT_BOLD : C_FONT_NORMAL) + 24, hov = c_office_hover(of, x, 4, tw, 32);
        if (hov && !on) c_round_rect(win, x, 7, tw, 26, 7, c_office_hover_color());
        c_text(win, x + 12, 7 + (26 - c_font_height(C_FONT_NORMAL)) / 2, names[t], on ? C_FONT_BOLD : C_FONT_NORMAL, on ? c_theme.accent : c_theme.text);
        if (on) c_round_rect(win, x + 10, TABS_H - 4, tw - 20, 3, 1, c_theme.accent);
        if (c_office_clicked(of, x, 4, tw, 32)) *tab = t;
        x += tw + 2;
    }
    c_fill(win, 0, TABS_H, win->w, 1, c_theme.line);
    of->right = win->w - 12;
    return file;
}

int c_office_primary(COffice *of, int w, const char *label, int icon) {
    char t[64];
    int r;
    of->right -= w;
    snprintf(t, sizeof(t), "%s%s", icon ? "     " : "", label ? label : "");
    r = c_button(of->win, of->ui, of->right, 6, w, 28, t, 1);
    if (icon) c_office_icon(of, icon, of->right + 12, 10, 20, C_RGB(255, 255, 255));
    of->right -= 8;
    return r;
}

int c_office_quick(COffice *of, int icon, int state) {
    of->right -= 32;
    return c_office_button(of, of->right, 6, 30, 28, 0, icon, state);
}

/* --- Ribbon ----------------------------------------------------------------------------- */
int c_office_button(COffice *of, int x, int y, int w, int h, const char *label, int icon, int state) {
    CWindow *win = of->win;
    int hov = state >= 0 && c_office_hover(of, x, y, w, h);
    CColor fg = state < 0 ? c_theme.text_dim : c_theme.text;
    if (state == 1) c_round_rect(win, x, y, w, h, 6, c_office_tint(60));
    else if (hov) c_round_rect(win, x, y, w, h, 6, c_office_hover_color());
    if (hov && of->ui->down && pressed_in(of, x, y, w, h)) c_round_rect(win, x, y, w, h, 6, c_office_hover_color());
    if (h >= 44) {
        int is = h >= 60 ? 28 : 24;
        if (icon) c_office_icon(of, icon, x + (w - is) / 2, y + 4, is, fg);
        if (label) c_text(win, x + (w - c_text_width(label, of->font_small)) / 2, y + h - 20, label, of->font_small, fg);
    } else {
        int lx = x + 6;
        if (icon) { c_office_icon(of, icon, x + 4, y + (h - 20) / 2, 20, fg); lx = x + 28; }
        if (label) c_text(win, lx, y + (h - c_font_height(of->font_small)) / 2, label, of->font_small, fg);
    }
    return state >= 0 && c_office_clicked(of, x, y, w, h);
}

int c_office_dropdown(COffice *of, int x, int y, int w, int h, const char *text) {
    CWindow *win = of->win;
    int hov = c_office_hover(of, x, y, w, h);
    c_round_rect(win, x, y, w, h, 6, c_theme.dark ? C_RGBA(255, 255, 255, hov ? 36 : 22) : C_RGBA(255, 255, 255, hov ? 255 : 200));
    c_round_outline(win, x, y, w, h, 6, c_theme.line);
    c_clip(win, x + 6, y, w - 26, h);
    c_text(win, x + 8, y + (h - c_font_height(of->font_small)) / 2, text, of->font_small, c_theme.text);
    c_clip(win, 0, 0, 0, 0);
    c_text(win, x + w - 16, y + (h - c_font_height(of->font_tiny)) / 2, "\xE2\x96\xBE", of->font_tiny, c_theme.text_dim);
    return c_office_clicked(of, x, y, w, h);
}

int c_office_color_button(COffice *of, int x, int y, int w, const char *label, int icon, CColor shown) {
    int h = C_OFFICE_SMALL_H, r = c_office_button(of, x, y, w, h, label, icon, 0);
    if (shown != C_OFFICE_COLOR_AUTO && shown != C_OFFICE_COLOR_NONE) c_fill(of->win, x + 6, y + h - 6, 16, 3, shown | 0xFF000000u);
    else if (shown == C_OFFICE_COLOR_NONE) c_fill(of->win, x + 6, y + h - 6, 16, 1, c_theme.text_dim);
    c_text(of->win, x + w - 14, y + (h - c_font_height(of->font_tiny)) / 2, "\xE2\x96\xBE", of->font_tiny, c_theme.text_dim);
    return r;
}

/* Only a thin line between groups: no name row, so the ribbon stays flat and the document big.
   The name is kept for the API (and could become a tooltip). */
int c_office_group(COffice *of, int x0, int x1, const char *label) {
    (void)x0; (void)label;
    c_fill(of->win, x1 + 6, TABS_H + 12, 1, RIBBON_H - 24, c_theme.line);
    return x1 + 14;
}

/* --- Popups ------------------------------------------------------------------------------ */
void c_office_popup_open(COffice *of, int id, int x, int y) {
    of->popup = id;
    of->popup_x = x;
    of->popup_y = y;
    of->popup_fresh = 1;
}

void c_office_popup_close(COffice *of) { of->popup = 0; }

int c_office_popup(COffice *of, CUi *ui) {
    of->ui = ui;
    if (of->popup_fresh == 1) {         /* the click that opened it must not count */
        ui->clicked = 0;
        of->popup_fresh = 2;
    }
    return of->popup;
}

void c_office_popup_frame(COffice *of, int w, int h) {
    CWindow *win = of->win;
    if (of->popup_x + w > win->w - 8) of->popup_x = win->w - 8 - w;
    if (of->popup_y + h > win->h - 8) of->popup_y = win->h - 8 - h;
    if (of->popup_x < 8) of->popup_x = 8;
    if (of->popup_y < 8) of->popup_y = 8;
    of->popup_w = w; of->popup_h = h;
    c_round_rect(win, of->popup_x - 1, of->popup_y + 3, w + 2, h + 2, 12, C_RGBA(0, 0, 0, 40));
    c_round_rect(win, of->popup_x, of->popup_y, w, h, 11, c_theme.dark ? C_RGB(44, 47, 56) : C_RGB(252, 252, 254));
    c_round_outline(win, of->popup_x, of->popup_y, w, h, 11, c_theme.line);
}

int c_office_menu_item(COffice *of, int i, int h, const char *label, const char *hint, int on) {
    CWindow *win = of->win;
    int x = of->popup_x + 6, y = of->popup_y + 6 + i * h, w = of->popup_w - 12, hov = c_office_hover(of, x, y, w, h);
    if (hov) c_round_rect(win, x, y, w, h, 6, c_theme.accent);
    c_text(win, x + 24, y + (h - c_font_height(C_FONT_NORMAL)) / 2, label, C_FONT_NORMAL, hov ? C_RGB(255, 255, 255) : c_theme.text);
    if (on) c_text(win, x + 6, y + (h - c_font_height(C_FONT_NORMAL)) / 2, "\xE2\x9C\x93", C_FONT_NORMAL, hov ? C_RGB(255, 255, 255) : c_theme.accent);
    if (hint) c_text_right(win, x + w - 10, y + (h - c_font_height(of->font_small)) / 2, hint, of->font_small, hov ? C_RGB(255, 255, 255) : c_theme.text_dim);
    return c_office_clicked(of, x, y, w, h);
}

void c_office_menu_line(COffice *of, int i, int h) {
    c_fill(of->win, of->popup_x + 30, of->popup_y + 6 + i * h, of->popup_w - 42, 1, c_theme.line);
}

void c_office_popup_end(COffice *of, CUi *ui) {
    if (of->popup_fresh) { of->popup_fresh = 0; return; }       /* opened during this frame */
    if (of->popup && ui->clicked &&
        !(ui->press_x >= of->popup_x && ui->press_x < of->popup_x + of->popup_w && ui->press_y >= of->popup_y && ui->press_y < of->popup_y + of->popup_h))
        of->popup = 0;
}

int c_office_palette(COffice *of, int x, int y, const char *row_label, const CColor *row, const CColor *row_shown,
                     int count, int *chosen, CColor *out) {
    static const CColor base[10] = {C_RGB(255, 255, 255), C_RGB(30, 30, 30), C_RGB(255, 59, 48), C_RGB(255, 149, 0), C_RGB(255, 204, 0),
                                    C_RGB(52, 199, 89), C_RGB(48, 176, 199), C_RGB(10, 132, 255), C_RGB(88, 86, 214), C_RGB(175, 82, 222)};
    static const int tints[5] = {0, 60, 30, -25, -50};
    CWindow *win = of->win;
    int cs = 20, gap = 4;
    if (row && count > 0) {
        c_text(win, x, y, row_label ? row_label : "", of->font_tiny, c_theme.text_dim);
        y += 16;
        for (int i = 0; i < count && i < 10; i++) {
            int cx = x + i * (cs + gap);
            c_round_rect(win, cx, y, cs, cs, 4, row_shown ? row_shown[i] : row[i]);
            c_round_outline(win, cx, y, cs, cs, 4, c_office_hover(of, cx, y, cs, cs) ? c_theme.accent : c_theme.line);
            if (c_office_clicked(of, cx, y, cs, cs)) { *out = row[i]; *chosen = 1; }
        }
        y += cs + 10;
    }
    c_text(win, x, y, "Standard colours", of->font_tiny, c_theme.text_dim);
    y += 16;
    for (int r = 0; r < 5; r++)
        for (int i = 0; i < 10; i++) {
            int cx = x + i * (cs + gap), cy = y + r * (cs + (r == 0 ? 8 : 2));
            CColor c = tints[r] ? c_shade(base[i], tints[r]) : base[i];
            c_round_rect(win, cx, cy, cs, cs, 4, c);
            c_round_outline(win, cx, cy, cs, cs, 4, c_office_hover(of, cx, cy, cs, cs) ? c_theme.accent : C_RGBA(0, 0, 0, 30));
            if (c_office_clicked(of, cx, cy, cs, cs)) { *out = c; *chosen = 1; }
        }
    return y + 5 * (cs + 2) + 6;
}

/* --- A question in the middle ----------------------------------------------------------- */
int c_office_ask(COffice *of, const char *title, const char *text, const char *yes, const char *no) {
    return c_ask(of->win, of->ui, title, text, yes, no);                /* (the SDK's question card) */
}

/* --- Status bar --------------------------------------------------------------------------- */
void c_office_status(COffice *of, const char *left, const char *middle, const char *message, const char *right) {
    CWindow *win = of->win;
    int y = win->h - STATUS_H, ty = y + (STATUS_H - c_font_height(of->font_small)) / 2;
    c_fill(win, 0, y, win->w, 1, c_theme.line);
    if (left) c_text(win, 14, ty, left, of->font_small, c_theme.text_dim);
    if (middle) c_text(win, 120, ty, middle, of->font_small, c_theme.text_dim);
    if (message && message[0]) c_text(win, 420, ty, message, of->font_small_bold, c_theme.accent);
    if (right) c_text_right(win, win->w - 16, ty, right, of->font_small, c_theme.text_dim);
}

/* --- Pages on the left -------------------------------------------------------------------- */
static void page_size(const COfficePages *p, int *tw, int *th) {
    *tw = p->thumb_w > 0 ? p->thumb_w : 148;
    *th = p->thumb_h > 0 ? p->thumb_h : 83;
}

int c_office_page_at(const COfficePages *p, int y, int scroll) {
    int tw, th, i;
    page_size(p, &tw, &th);
    i = (y - TOP - 12 + scroll) / (th + 18);
    return y < TOP ? -1 : i < 0 ? 0 : i >= p->count ? p->count : i;
}

void c_office_pages(COffice *of, const COfficePages *p, int *scroll) {
    CWindow *win = of->win;
    int tw, th, ih, h = win->h - TOP - STATUS_H, S = win->scale, max_scroll, x;
    page_size(p, &tw, &th);
    ih = th + 18;
    max_scroll = p->count * ih + 24 - h;
    if (*scroll > max_scroll) *scroll = max_scroll;
    if (*scroll < 0) *scroll = 0;
    x = 34 + (148 - tw) / 2;
    c_fill(win, 0, TOP, PANEL_W, h, c_sidebar_color());
    c_fill(win, PANEL_W - 1, TOP, 1, h, c_theme.line);
    c_clip(win, 0, TOP, PANEL_W - 1, h);
    for (int i = 0; i < p->count; i++) {
        int y = TOP + 12 + i * ih - *scroll;
        char n[8];
        if (y + ih < TOP || y > TOP + h) continue;
        if (i == p->current) {
            c_round_rect(win, x - 4, y - 4, tw + 8, th + 8, 7, c_theme.accent);
            if (!p->focused) c_round_rect(win, x - 2, y - 2, tw + 4, th + 4, 5, c_theme.dark ? C_RGB(40, 44, 54) : C_RGB(255, 255, 255));
        } else if (c_office_hover(of, x - 4, y - 4, tw + 8, th + 8)) c_round_rect(win, x - 4, y - 4, tw + 8, th + 8, 7, c_office_hover_color());
        c_fill(win, x + 1, y + 2, tw, th, C_RGBA(0, 0, 0, 40));                 /* shadow */
        if (p->pictures && p->pictures[i]) c_image(win, x, y, tw, th, p->pictures[i]);
        else c_fill(win, x, y, tw, th, C_RGB(200, 200, 200));
        c_round_outline(win, x, y, tw, th, 1, C_RGBA(0, 0, 0, 40));
        snprintf(n, sizeof(n), "%d", i + 1);
        c_text_right(win, 26, y + 2, n, of->font_small, i == p->current ? c_theme.accent : c_theme.text_dim);
        if (p->marks && p->marks[i]) c_office_icon(of, C_OFFICE_ICON_STAR, 12, y + 22, 12, c_theme.text_dim);
    }
    if (p->drop >= 0) {
        int y = TOP + 12 + p->drop * ih - *scroll - 9;
        c_round_rect(win, 20, y - 1, PANEL_W - 34, 3, 1, c_theme.accent);
    }
    c_clip(win, 0, 0, 0, 0);
    (void)S;
}

/* --- Recent documents and the window title (see colibri.h) ----------------------------------- */
void c_office_recent_remember(const char *path) {
    char list[C_OFFICE_RECENT][256], key[16];
    int n = 0;
    snprintf(list[n++], sizeof(list[0]), "%s", path);
    for (int i = 0; i < C_OFFICE_RECENT && n < C_OFFICE_RECENT; i++) {
        char t[256];
        snprintf(key, sizeof(key), "recent%d", i);
        if (c_pref_text(key, t, sizeof(t)) == 0 && t[0] && strcmp(t, path)) snprintf(list[n++], sizeof(list[0]), "%s", t);
    }
    for (int i = 0; i < C_OFFICE_RECENT; i++) {
        snprintf(key, sizeof(key), "recent%d", i);
        if (i < n) c_pref_set_text(key, list[i]);
        else c_pref_delete(key);
    }
}

int c_office_recent_load(char list[][256], int max, const char *skip) {
    int n = 0;
    for (int i = 0; i < C_OFFICE_RECENT && n < max; i++) {
        char key[16], t[256];
        FILE *f;
        snprintf(key, sizeof(key), "recent%d", i);
        if (c_pref_text(key, t, sizeof(t)) || !t[0] || (skip && !strcmp(t, skip))) continue;
        if (!(f = fopen(t, "r"))) continue;            /* deleted or moved since */
        fclose(f);
        snprintf(list[n++], 256, "%s", t);
    }
    return n;
}

void c_office_title(COffice *of, const char *path, int modified) {
    static char last[300];
    char t[300];
    snprintf(t, sizeof(t), "%s%s", path && path[0] ? c_path_name(path) : "Untitled", modified ? " \xE2\x80\xA2" : "");
    if (!strcmp(t, last)) return;
    strcpy(last, t);
    c_window_title(of->win, t);
}

/* --- Start screen --------------------------------------------------------------------------- */

/* a heading with a thin line after it */
static void heading(COffice *of, int x, int y, int w, const char *t) {
    int tw = c_text(of->win, x, y, t, C_FONT_BOLD, c_theme.text);
    c_fill(of->win, x + tw + 12, y + c_font_height(C_FONT_BOLD) / 2 + 1, w - tw - 12, 1, c_theme.line);
}

/* a button on the coloured band: white glass */
static int band_button(COffice *of, int x, int y, int w, int h, const char *label) {
    int hov = c_office_hover(of, x, y, w, h);
    c_round_rect(of->win, x, y, w, h, h / 2, C_RGBA(255, 255, 255, hov ? 70 : 44));
    c_round_outline(of->win, x, y, w, h, h / 2, C_RGBA(255, 255, 255, 120));
    c_text(of->win, x + (w - c_text_width(label, C_FONT_BOLD)) / 2, y + (h - c_font_height(C_FONT_BOLD)) / 2, label, C_FONT_BOLD, C_RGB(255, 255, 255));
    return c_office_clicked(of, x, y, w, h);
}

/* The coloured band: greeting and date, title, subtitle, a hummingbird, sparkles, a button */
int c_office_banner(COffice *of, int x, int y, int w, int h, const char *title, const char *subtitle, const char *button) {
    static const char *days[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char *months[12] = {"January", "February", "March", "April", "May", "June", "July", "August",
                                     "September", "October", "November", "December"};
    static int bird_font = -2;
    CWindow *win = of->win;
    CColor app = of->app_color | 0xFF000000u;
    time_t now = time(0);
    struct tm *t = localtime(&now);
    char line[96];
    int hour = t ? t->tm_hour : 12, r = 0, bx = x + w - 230, by, ty = y + (h - 116) / 2;
    const char *hello = hour >= 5 && hour < 12 ? "Good morning" : hour >= 12 && hour < 18 ? "Good afternoon" : "Good evening";
    if (t && t->tm_wday >= 0 && t->tm_wday < 7 && t->tm_mon >= 0 && t->tm_mon < 12)
        snprintf(line, sizeof(line), "%s  \xC2\xB7  %s, %d %s", hello, days[t->tm_wday], t->tm_mday, months[t->tm_mon]);
    else snprintf(line, sizeof(line), "%s", hello);
    if (bird_font == -2) bird_font = c_font("Colibri", 104);
    c_gradient(win, x, y, w, h, c_shade(app, 14), c_shade(app, -30));
    c_clip(win, x, y, w, h);
    c_circle(win, x + w - 90, y + 10, 150, C_RGBA(255, 255, 255, 26));
    c_circle(win, x + w - 330, y + h + 20, 90, C_RGBA(255, 255, 255, 18));
    c_circle(win, x + w * 2 / 5, y - 40, 70, C_RGBA(255, 255, 255, 14));
    c_fill(win, x, y + h - 1, w, 1, C_RGBA(0, 0, 0, 40));
    if (bird_font >= 0) {
        by = y + (h - c_font_height(bird_font)) / 2 + 10;
        c_text(win, bx, by, C_CHAR_BIRD, bird_font, C_RGBA(255, 255, 255, 235));
        star(win, (float)bx - 26, (float)y + 22, 18, C_RGBA(255, 255, 255, 210));      /* sparkles around the bird */
        star(win, (float)bx - 4, (float)y + h - 34, 11, C_RGBA(255, 255, 255, 150));
        star(win, (float)bx + 150, (float)y + h - 40, 14, C_RGBA(255, 255, 255, 170));
    }
    c_clip(win, 0, 0, 0, 0);
    c_text(win, x + 40, ty, line, of->font_small_bold, C_RGBA(255, 255, 255, 205));
    c_text(win, x + 38, ty + 18, title ? title : "", C_FONT_TITLE, C_RGB(255, 255, 255));
    if (subtitle) c_text(win, x + 40, ty + 76, subtitle, C_FONT_NORMAL, C_RGBA(255, 255, 255, 215));
    if (button) {
        int bw = c_text_width(button, C_FONT_BOLD) + 48;
        if (bw < 120) bw = 120;
        r = band_button(of, x + w - 260 - bw, y + h / 2 - 16, bw, 32, button);
    }
    return r;
}

int c_office_start(COffice *of, const COfficeStart *st) {
    CWindow *win = of->win;
    int cols, x0, y, gap = 22, n = st->count, TW = C_OFFICE_TILE_W, TH = C_OFFICE_TILE_H, band = 136, aw, result = -1;
    CColor app = of->app_color | 0xFF000000u;
    c_fill(win, 0, 0, win->w, win->h, c_theme.background);

    /* the coloured band at the top */
    if (c_office_banner(of, 0, 0, win->w, band, st->app_name, st->subtitle, "Open...")) result = C_OFFICE_START_OPEN;

    /* new: the templates */
    cols = (win->w - 80 + gap) / (TW + gap);
    if (cols > n) cols = n > 0 ? n : 1;
    if (cols < 1) cols = 1;
    aw = cols * (TW + gap) - gap;
    x0 = (win->w - aw) / 2;
    y = band + 18;
    heading(of, x0, y, aw, "New");
    y += 30;
    for (int i = 0; i < n; i++) {
        int x = x0 + (i % cols) * (TW + gap), ty = y + (i / cols) * (TH + 40), hov = c_office_hover(of, x - 5, ty - 5, TW + 10, TH + 32);
        if (hov) {                                      /* it lifts a little under the mouse */
            ty -= 3;
            c_round_rect(win, x - 2, ty + 6, TW + 4, TH + 2, 8, C_RGBA(0, 0, 0, 45));
            c_round_rect(win, x - 5, ty - 5, TW + 10, TH + 10, 9, c_theme.accent);
        } else c_fill(win, x + 2, ty + 3, TW, TH, C_RGBA(0, 0, 0, 34));
        if (st->pictures && st->pictures[i]) c_image(win, x, ty, TW, TH, st->pictures[i]);
        else c_fill(win, x, ty, TW, TH, c_theme.dark ? C_RGB(60, 64, 76) : C_RGB(226, 228, 234));
        c_round_outline(win, x, ty, TW, TH, 1, C_RGBA(0, 0, 0, 40));
        c_text(win, x + 2, ty + TH + 9, st->names[i], hov ? of->font_small_bold : of->font_small, hov ? c_theme.accent : c_theme.text);
        if (c_office_clicked(of, x - 5, ty - 5, TW + 10, TH + 32)) result = i;
    }
    y += ((n + cols - 1) / cols) * (TH + 40) + 6;

    /* recent files: cards in two columns */
    if (y + 30 < win->h) {
        heading(of, x0, y, aw, "Recent");
        y += 30;
        if (st->recent_count <= 0)
            c_text(win, x0, y + 4, "The files you open or save show up here.", of->font_small, c_theme.text_dim);
        for (int r = 0; r < st->recent_count; r++) {
            int cw = (aw - gap) / 2, cx = x0 + (r % 2) * (cw + gap), cy = y + (r / 2) * 54, hov;
            const char *name = c_path_name(st->recent[r]);
            char folder[160];
            if (cy + 46 > win->h - 6) break;
            snprintf(folder, sizeof(folder), "%.*s", (int)(name - st->recent[r] > 1 ? name - st->recent[r] - 1 : 1), st->recent[r]);
            hov = c_office_hover(of, cx, cy, cw, 46);
            c_round_rect(win, cx, cy, cw, 46, 10, hov ? c_office_tint(40) : c_theme.surface);
            c_round_outline(win, cx, cy, cw, 46, 10, hov ? c_theme.accent : c_theme.line);
            c_round_rect(win, cx + 8, cy + 7, 32, 32, 8, (app & 0xFFFFFF) | 0x30000000u);
            c_draw_file_icon(win, cx + 13, cy + 12, 22, st->recent[r]);
            c_text(win, cx + 50, cy + 6, name, C_FONT_BOLD, c_theme.text);
            c_text(win, cx + 50, cy + 25, folder, of->font_small, c_theme.text_dim);
            if (c_office_clicked(of, cx, cy, cw, 46)) result = C_OFFICE_START_RECENT + r;
        }
    }
    return result;
}
