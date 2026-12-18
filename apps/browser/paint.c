/* Browser -- painting: display list -> pixels.

   Only the items that touch the visible strip are drawn. Pictures are scaled
   once to the size they are shown at and kept (scaling every frame would be
   far too slow on the CPU). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "browser.h"

/* --- Pictures ----------------------------------------------------------------------- */
static void scale_image(Image *im, int dw, int dh) {
    free(im->scaled);
    im->scaled = 0;
    im->sw = im->sh = 0;
    if (dw <= 0 || dh <= 0 || !im->px) return;
    if ((long)dw * dh > 40L * 1000 * 1000) return;
    uint32_t *out = malloc((size_t)dw * dh * 4);
    if (!out) return;
    int sw = im->w, sh = im->h;
    if (dw == sw && dh == sh) {
        memcpy(out, im->px, (size_t)dw * dh * 4);
    } else if (dw <= sw && dh <= sh) {
        /* smaller: average all source pixels that fall into each target pixel */
        for (int y = 0; y < dh; y++) {
            int y0 = (int)((long)y * sh / dh), y1 = (int)((long)(y + 1) * sh / dh);
            if (y1 <= y0) y1 = y0 + 1;
            for (int x = 0; x < dw; x++) {
                int x0 = (int)((long)x * sw / dw), x1 = (int)((long)(x + 1) * sw / dw);
                if (x1 <= x0) x1 = x0 + 1;
                /* at most 4 x 4 samples: good enough, and fast */
                int stx = (x1 - x0 + 3) / 4, sty = (y1 - y0 + 3) / 4;
                unsigned a = 0, r = 0, g = 0, b = 0, n = 0;
                for (int yy = y0; yy < y1; yy += sty)
                    for (int xx = x0; xx < x1; xx += stx) {
                        uint32_t p = im->px[(long)yy * sw + xx];
                        unsigned pa = p >> 24;
                        a += pa;
                        r += ((p >> 16) & 255) * pa;
                        g += ((p >> 8) & 255) * pa;
                        b += (p & 255) * pa;
                        n++;
                    }
                uint32_t o = 0;
                if (a) o = ((a / n) << 24) | ((r / a) << 16) | ((g / a) << 8) | (b / a);
                out[(long)y * dw + x] = o;
            }
        }
    } else {
        /* bigger: bilinear */
        for (int y = 0; y < dh; y++) {
            int fy = (int)(((long)y * 2 + 1) * sh * 128 / dh) - 128;
            if (fy < 0) fy = 0;
            int y0 = fy >> 8, wy = fy & 255;
            int y1 = y0 + 1 < sh ? y0 + 1 : y0;
            for (int x = 0; x < dw; x++) {
                int fx = (int)(((long)x * 2 + 1) * sw * 128 / dw) - 128;
                if (fx < 0) fx = 0;
                int x0 = fx >> 8, wx = fx & 255;
                int x1 = x0 + 1 < sw ? x0 + 1 : x0;
                uint32_t p00 = im->px[(long)y0 * sw + x0], p01 = im->px[(long)y0 * sw + x1];
                uint32_t p10 = im->px[(long)y1 * sw + x0], p11 = im->px[(long)y1 * sw + x1];
                uint32_t o = 0;
                for (int k = 0; k < 32; k += 8) {
                    int a = (p00 >> k) & 255, b2 = (p01 >> k) & 255, c2 = (p10 >> k) & 255, d = (p11 >> k) & 255;
                    int top = a * (256 - wx) + b2 * wx, bot = c2 * (256 - wx) + d * wx;
                    int v = (top * (256 - wy) + bot * wy) >> 16;
                    o |= (uint32_t)(v & 255) << k;
                }
                out[(long)y * dw + x] = o;
            }
        }
    }
    im->scaled = out;
    im->sw = dw;
    im->sh = dh;
}

void paint_image(CWindow *win, Image *im, int x, int y, int w, int h) {
    if (!im || im->state != IMG_OK || w <= 0 || h <= 0) return;
    int S = win->scale;
    int dw = w * S, dh = h * S;
    if (im->sw != dw || im->sh != dh || !im->scaled) scale_image(im, dw, dh);
    if (!im->scaled) return;
    int px = x * S, py = y * S;
    int x0 = px < win->cx0 ? win->cx0 : px, x1 = px + dw > win->cx1 ? win->cx1 : px + dw;
    int y0 = py < win->cy0 ? win->cy0 : py, y1 = py + dh > win->cy1 ? win->cy1 : py + dh;
    if (x0 >= x1 || y0 >= y1) return;
    for (int yy = y0; yy < y1; yy++) {
        const uint32_t *src = im->scaled + (long)(yy - py) * dw + (x0 - px);
        uint32_t *dst = win->pixels + (long)yy * win->pw + x0;
        int n = x1 - x0;
        if (!im->has_alpha) { memcpy(dst, src, (size_t)n * 4); continue; }
        for (int i = 0; i < n; i++) {
            uint32_t s = src[i], a = s >> 24;
            if (a == 255) dst[i] = s | 0xFF000000u;
            else if (a) {
                uint32_t d = dst[i];
                uint32_t rb = (s & 0xFF00FF) * a + (d & 0xFF00FF) * (255 - a);
                uint32_t g = (s & 0xFF00) * a + (d & 0xFF00) * (255 - a);
                dst[i] = 0xFF000000u | ((rb >> 8) & 0xFF00FF) | ((g >> 8) & 0xFF00);
            }
        }
    }
}

/* --- Items ---------------------------------------------------------------------------------- */
static void draw_box(CWindow *win, const Item *it, int x, int y) {
    int w = it->w, h = it->h;
    if (w <= 0 || h <= 0) return;
    int r = it->radius;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    int uniform = it->bw[0] == it->bw[1] && it->bw[1] == it->bw[2] && it->bw[2] == it->bw[3] &&
                  it->bc[0] == it->bc[1] && it->bc[1] == it->bc[2] && it->bc[2] == it->bc[3];
    if (r > 0) {
        if (uniform && it->bw[0] > 0 && (it->bc[0] >> 24)) {
            int b = it->bw[0];
            if (b == 1) {
                if (it->bg >> 24) c_round_rect(win, x, y, w, h, r, it->bg);
                c_round_outline(win, x, y, w, h, r, it->bc[0]);
            } else {
                c_round_rect(win, x, y, w, h, r, it->bc[0]);
                c_round_rect(win, x + b, y + b, w - 2 * b, h - 2 * b, r > b ? r - b : 0,
                             (it->bg >> 24) ? it->bg : C_RGB(255, 255, 255));
            }
            return;
        }
        if (it->bg >> 24) c_round_rect(win, x, y, w, h, r, it->bg);
    } else if (it->bg >> 24) c_fill(win, x, y, w, h, it->bg);
    if (it->bw[0] && (it->bc[0] >> 24)) c_fill(win, x, y, w, it->bw[0], it->bc[0]);
    if (it->bw[2] && (it->bc[2] >> 24)) c_fill(win, x, y + h - it->bw[2], w, it->bw[2], it->bc[2]);
    if (it->bw[3] && (it->bc[3] >> 24)) c_fill(win, x, y, it->bw[3], h, it->bc[3]);
    if (it->bw[1] && (it->bc[1] >> 24)) c_fill(win, x + w - it->bw[1], y, it->bw[1], h, it->bc[1]);
}

static void draw_field(CWindow *win, const Item *it, int x, int y) {
    Node *n = it->node;
    int w = it->w, h = it->h;
    int font = it->font;
    int fh = c_font_height(font);
    CColor text = (it->color >> 24) ? it->color : C_RGB(0, 0, 0);
    switch (it->sub) {
    case 2: case 3: {                                 /* checkbox / radio */
        int on = n && (n->flags & NF_CHECKED);
        if (it->sub == 2) {
            c_round_rect(win, x, y, w, h, 2, on ? C_RGB(0, 117, 255) : C_RGB(255, 255, 255));
            if (!on) c_round_outline(win, x, y, w, h, 2, C_RGB(118, 118, 118));
            else {
                c_line(win, x + 3, y + h / 2, x + w / 2 - 1, y + h - 4, C_RGB(255, 255, 255));
                c_line(win, x + w / 2 - 1, y + h - 4, x + w - 3, y + 3, C_RGB(255, 255, 255));
            }
        } else {
            c_circle(win, x + w / 2, y + h / 2, w / 2, on ? C_RGB(0, 117, 255) : C_RGB(118, 118, 118));
            c_circle(win, x + w / 2, y + h / 2, w / 2 - 1, C_RGB(255, 255, 255));
            if (on) c_circle(win, x + w / 2, y + h / 2, w / 2 - 3, C_RGB(0, 117, 255));
        }
        return;
    }
    case 1: {                                         /* button */
        const char *v = node_attr(n, "value");
        if (!v) { const char *t = node_attr(n, "type"); v = t && str_ieq(t, "reset") ? c_tr("Reset") : c_tr("Submit"); }   /* (the browser's own words) */
        int tw = c_text_width(v, font);
        c_text(win, x + (w - tw) / 2, y + (h - fh) / 2, v, font, text);
        return;
    }
    }
    if (n && n->tag == T_INPUT && node_attr(n, "type") && str_ieq(node_attr(n, "type"), "file")) {
        /* <input type=file>: a button and the chosen file's name (the system Open window picks it) */
        int bw = c_text_width(c_tr("Choose File"), font) + 16;
        if (bw > w) bw = w;
        c_round_rect(win, x, y, bw, h, 3, C_RGB(239, 239, 239));
        c_round_outline(win, x, y, bw, h, 3, C_RGB(118, 118, 118));
        c_text(win, x + 8, y + (h - fh) / 2, c_tr("Choose File"), font, text);
        const char *name = c_tr("No file chosen");
        if (n->form_value && n->form_value[0]) { const char *sl = strrchr(n->form_value, '/'); name = sl ? sl + 1 : n->form_value; }
        int cx0 = win->cx0, cx1 = win->cx1, S = win->scale;
        if (win->cx0 < (x + bw) * S) win->cx0 = (x + bw) * S;
        if (win->cx1 > (x + w) * S) win->cx1 = (x + w) * S;
        c_text(win, x + bw + 6, y + (h - fh) / 2, name, font, text);
        win->cx0 = cx0; win->cx1 = cx1;
        return;
    }
    char buf[256] = "";
    int placeholder = 0;
    if (it->sub == 4) {                               /* select: the chosen option */
        Node *pick = 0;
        for (Node *o = n->first; o; o = o->next) {
            if (o->type != N_ELEMENT) continue;
            if (o->tag == T_OPTGROUP) { for (Node *q = o->first; q; q = q->next) if (q->type == N_ELEMENT && q->tag == T_OPTION) { if (!pick) pick = q; if (q->flags & NF_CHECKED) pick = q; } }
            if (o->tag != T_OPTION) continue;
            if (!pick) pick = o;
            if (o->flags & NF_CHECKED) pick = o;     /* "selected" (the browser sets the flag) */
        }
        if (pick) node_text(pick, buf, sizeof(buf));
        int ax = x + w - 11, ay = y + h / 2 - 2;
        c_line(win, ax, ay, ax + 4, ay + 4, text);
        c_line(win, ax + 4, ay + 4, ax + 8, ay, text);
    } else if (n->form_value) {
        snprintf(buf, sizeof(buf), "%s", n->form_value);
        const char *t = node_attr(n, "type");
        if (t && str_ieq(t, "password")) { int L = (int)strlen(buf); for (int i = 0; i < L; i++) buf[i] = '*'; }
    }
    else if (it->sub == 5) node_text(n, buf, sizeof(buf));
    else {
        const char *v = node_attr(n, "value");
        const char *t = node_attr(n, "type");
        if (v && v[0]) snprintf(buf, sizeof(buf), "%s", v);
        else if ((v = node_attr(n, "placeholder"))) { snprintf(buf, sizeof(buf), "%s", v); placeholder = 1; }
        if (t && str_ieq(t, "password") && !placeholder) { int L = (int)strlen(buf); for (int i = 0; i < L; i++) buf[i] = '*'; }
    }
    int cx0 = win->cx0, cy0 = win->cy0, cx1 = win->cx1, cy1 = win->cy1;
    int S = win->scale;
    if (win->cx0 < (x - 1) * S) win->cx0 = (x - 1) * S;
    if (win->cy0 < y * S) win->cy0 = y * S;
    if (win->cx1 > (x + w - (it->sub == 4 ? 16 : -1)) * S) win->cx1 = (x + w - (it->sub == 4 ? 16 : -1)) * S;
    if (win->cy1 > (y + h) * S) win->cy1 = (y + h) * S;
    int ty = it->sub == 5 ? y : y + (h - fh) / 2;
    c_text(win, x, ty, buf, font, placeholder ? C_RGB(117, 117, 117) : text);
    win->cx0 = cx0; win->cy0 = cy0; win->cx1 = cx1; win->cy1 = cy1;
}

/* draw the page part [top, top + h) at window point (x0, y0), w points wide */
void paint_layout(CWindow *win, const Layout *l, int x0, int y0, int w, int top, int h) {
    int S = win->scale;
    c_clip(win, x0, y0, w, h);
    int bx0 = win->cx0, by0 = win->cy0, bx1 = win->cx1, by1 = win->cy1;
    c_fill(win, x0, y0, w, h, l->page_bg);
    int dy = y0 - top;
    /* the list is in paint order: block backgrounds, the flow, positioned boxes (layout.c) */
    for (int i = 0; i < l->n; i++) {
        const Item *it = &l->items[i];
        if (it->y > top + h || it->y + it->h < top) {
            if (it->kind != IT_TEXT || it->y > top + h || it->y + it->h + 4 < top) continue;
        }
        int x = x0 + it->x, y = it->y + dy;
        if (it->clipped) {
            int cx0 = (x0 + it->clip[0]) * S, cy0 = (it->clip[1] + dy) * S;
            int cx1 = (x0 + it->clip[2]) * S, cy1 = (it->clip[3] + dy) * S;
            win->cx0 = cx0 > bx0 ? cx0 : bx0;
            win->cy0 = cy0 > by0 ? cy0 : by0;
            win->cx1 = cx1 < bx1 ? cx1 : bx1;
            win->cy1 = cy1 < by1 ? cy1 : by1;
            if (win->cx0 >= win->cx1 || win->cy0 >= win->cy1) { win->cx0 = bx0; win->cy0 = by0; win->cx1 = bx1; win->cy1 = by1; continue; }
        }
        switch (it->kind) {
        case IT_BOX: draw_box(win, it, x, y); break;
        case IT_TEXT:
            c_text(win, x, y, it->text, it->font, it->color);
            if (it->decoration & DEC_UNDERLINE) {
                int t = it->h >= 30 ? 2 : 1;
                c_fill(win, x, y + it->base + 2, it->w, t, it->color);
            }
            if (it->decoration & DEC_LINE_THROUGH) c_fill(win, x, y + it->base - it->h * 3 / 10, it->w, 1, it->color);
            if (it->decoration & DEC_OVERLINE) c_fill(win, x, y, it->w, 1, it->color);
            break;
        case IT_IMAGE: paint_image(win, it->img, x, y, it->w, it->h); break;
        case IT_BULLET:
            if (it->sub == LS_SQUARE) c_fill(win, x, y, it->w, it->h, it->color);
            else if (it->sub == LS_CIRCLE) c_round_outline(win, x, y, it->w, it->h, it->w / 2, it->color);
            else c_circle(win, x + it->w / 2, y + it->h / 2, it->w / 2, it->color);
            break;
        case IT_FIELD: draw_field(win, it, x, y); break;
        }
        if (it->clipped) { win->cx0 = bx0; win->cy0 = by0; win->cx1 = bx1; win->cy1 = by1; }
    }
    c_clip(win, 0, 0, 0, 0);
}
