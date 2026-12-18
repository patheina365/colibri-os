/* Colibri's file reader -- SVG drawings: paths and shapes, colours, colour runs (linear and round), see-through,
   thick and dashed lines, transforms, <use>, CSS classes in <style>, text (with Colibri's own fonts).
   Read once into a list of shapes; c_svg_draw paints them with c_paint (smooth edges).
   Not (yet): filters, masks, clipping paths, patterns, markers, pictures inside, animations. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <math.h>
#include "colibri.h"
#include "reader.h"
#include "ttf.h"

#define MOST_SHAPES 200000
#define MOST_DEPTH 48

typedef struct { float at; uint32_t color; } Stop;
typedef struct { char id[64]; int radial, user, nstops, href_done; float x1, y1, x2, y2, cx, cy, r; CMatrix m; Stop stops[16]; char href[64]; } Grad;
typedef struct { CPath path; CMatrix m; uint32_t fill, stroke; int fill_grad, stroke_grad, even_odd; CStroke st; } Shape;
typedef struct { char sel[64]; char decl[400]; } Rule;
typedef struct { char id[64]; size_t at; } Id;

struct CSvg {
    float w, h;                         /* its size (points) */
    Shape *s;
    int ns, cap;
    Grad *g;
    int ng, gcap;
    char note[120];
};

typedef struct {                        /* what is inherited */
    uint32_t fill, stroke, color;
    int fill_grad, stroke_grad, fill_none, stroke_none, even_odd, hidden;
    float opacity, fill_op, stroke_op, sw, miter, font_size;
    int cap, join, dashes, bold, mono, serif, anchor;
    float dash[C_DASHES];
    CMatrix m;
} Style;

typedef struct {
    CSvg *svg;
    const char *src;
    size_t n;
    Rule *rules;
    int nrules;
    Id *ids;
    int nids;
    float vw, vh;                       /* the viewport, for % */
    int budget;
    COutline *font[4];                  /* normal, bold, mono, serif (for text) */
    unsigned char *font_data[4];
} P;

/* --- Numbers, lengths, colours ---------------------------------------------------------------------- */
static const char *skip_sep(const char *s) { while (*s && (isspace((unsigned char)*s) || *s == ',')) s++; return s; }
static int num(const char **s, float *v) {
    const char *after, *p = skip_sep(*s);
    double d = c_number_read(p, p + strlen(p), &after);
    if (after == p) return 0;
    *v = (float)d;
    if (!isfinite(*v)) *v = 0;
    *s = after;
    return 1;
}
static float length(const char *s, float whole) {      /* "12", "12px", "3mm", "50%" */
    const char *after;
    double v = c_number_read(s, s + strlen(s), &after);
    if (!strncmp(after, "pt", 2)) v *= 4.0 / 3;
    else if (!strncmp(after, "mm", 2)) v *= 96 / 25.4;
    else if (!strncmp(after, "cm", 2)) v *= 96 / 2.54;
    else if (!strncmp(after, "in", 2)) v *= 96;
    else if (!strncmp(after, "pc", 2)) v *= 16;
    else if (!strncmp(after, "em", 2) || !strncmp(after, "rem", 3)) v *= 16;
    else if (*after == '%') v = v * whole / 100;
    return isfinite(v) ? (float)v : 0;
}
/* -> 1 colour (*c), 2 a colour run (*grad), 0 none ("none"), -1 not understood */
static int paint_of(P *p, const char *v, uint32_t current, uint32_t *c, int *grad) {
    while (isspace((unsigned char)*v)) v++;
    if (!strncmp(v, "none", 4) || !strncmp(v, "transparent", 11)) return 0;
    if (!strncmp(v, "url(", 4)) {
        const char *h = strchr(v, '#'), *e = h ? strchr(h, ')') : 0;
        if (h && e) for (int i = 0; i < p->svg->ng; i++) if ((size_t)(e - h - 1) == strlen(p->svg->g[i].id) && !strncmp(h + 1, p->svg->g[i].id, (size_t)(e - h - 1))) { *grad = i; return 2; }
        v = e ? e + 1 : v + strlen(v);                  /* (a run that is not there: what comes after it) */
        while (isspace((unsigned char)*v)) v++;
        if (!*v) { *c = 0xFF000000u; return 1; }
    }
    if (!strncmp(v, "currentColor", 12)) { *c = current; return 1; }
    if (c_color_css(v, c)) return 1;                       /* (#hex, rgb(), hsl(), names: the SDK's) */
    return -1;
}

static CMatrix transform_of(const char *s, CMatrix m) {    /* "translate(10 20) rotate(45)": in that order, inside m */
    while (*s) {
        char name[16];
        int k = 0;
        float v[6] = {0};
        int nv = 0;
        CMatrix t = c_matrix_none;
        while (*s && !isalpha((unsigned char)*s)) s++;
        while (isalpha((unsigned char)*s) && k < 15) name[k++] = *s++;
        name[k] = 0;
        while (*s && *s != '(') s++;
        if (!*s) break;
        s++;
        while (nv < 6 && num(&s, &v[nv])) nv++;
        while (*s && *s != ')') s++;
        if (*s) s++;
        if (!strcmp(name, "matrix") && nv == 6) t = (CMatrix){v[0], v[1], v[2], v[3], v[4], v[5]};
        else if (!strcmp(name, "translate")) t = (CMatrix){1, 0, 0, 1, v[0], nv > 1 ? v[1] : 0};
        else if (!strcmp(name, "scale")) t = (CMatrix){v[0], 0, 0, nv > 1 ? v[1] : v[0], 0, 0};
        else if (!strcmp(name, "rotate")) {
            float a = v[0] * 3.14159265f / 180, c = cosf(a), sn = sinf(a);
            t = (CMatrix){c, sn, -sn, c, 0, 0};
            if (nv >= 3) t = c_matrix_mul(c_matrix_mul((CMatrix){1, 0, 0, 1, -v[1], -v[2]}, t), (CMatrix){1, 0, 0, 1, v[1], v[2]});
        } else if (!strcmp(name, "skewX")) t = (CMatrix){1, 0, (float)tan(v[0] * 3.14159265f / 180), 1, 0, 0};
        else if (!strcmp(name, "skewY")) t = (CMatrix){1, (float)tan(v[0] * 3.14159265f / 180), 0, 1, 0, 0};
        m = c_matrix_mul(t, m);                             /* (the first one is the outer one) */
    }
    return m;
}

static float fraction(const char *v) {                     /* "0.5" or "50%" -> 0 ... 1 */
    const char *s = v;
    float f = 1;
    if (num(&s, &f) && *s == '%') f /= 100;
    return f < 0 ? 0 : f > 1 ? 1 : f;
}

/* --- Path data --------------------------------------------------------------------------------------- */
static void arc(CPath *p, float x0, float y0, float rx, float ry, float angle, int large, int sweep, float x, float y) {
    float a = angle * 3.14159265f / 180, ca = cosf(a), sa = sinf(a);
    float dx = (x0 - x) / 2, dy = (y0 - y) / 2, x1 = ca * dx + sa * dy, y1 = -sa * dx + ca * dy, l, f, cx1, cy1, cx, cy, t1, dt;
    int segs;
    rx = fabsf(rx); ry = fabsf(ry);
    if (rx < 1e-6f || ry < 1e-6f) { c_path_line(p, x, y); return; }
    l = x1 * x1 / (rx * rx) + y1 * y1 / (ry * ry);
    if (l > 1) { rx *= sqrtf(l); ry *= sqrtf(l); }
    f = (rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1) / (rx * rx * y1 * y1 + ry * ry * x1 * x1);
    f = f > 0 ? sqrtf(f) : 0;
    if (large == sweep) f = -f;
    cx1 = f * rx * y1 / ry; cy1 = -f * ry * x1 / rx;
    cx = ca * cx1 - sa * cy1 + (x0 + x) / 2; cy = sa * cx1 + ca * cy1 + (y0 + y) / 2;
    t1 = atan2f((y1 - cy1) / ry, (x1 - cx1) / rx);
    dt = atan2f((-y1 - cy1) / ry, (-x1 - cx1) / rx) - t1;
    if (sweep && dt < 0) dt += 2 * 3.14159265f;
    if (!sweep && dt > 0) dt -= 2 * 3.14159265f;
    segs = (int)ceilf(fabsf(dt) / (3.14159265f / 2));
    if (segs < 1) segs = 1;
    if (segs > 8 || !isfinite(dt)) { c_path_line(p, x, y); return; }
    for (int i = 0; i < segs; i++) {                       /* each quarter (or less): one curve */
        float s0 = t1 + dt * i / segs, s1 = t1 + dt * (i + 1) / segs, k = 4.0f / 3 * (float)tan((s1 - s0) / 4);
        float e0x = cosf(s0), e0y = sinf(s0), e1x = cosf(s1), e1y = sinf(s1);
        float px[3] = {e0x - k * e0y, e1x + k * e1y, e1x}, py[3] = {e0y + k * e0x, e1y - k * e1x, e1y}, o[6];
        for (int j = 0; j < 3; j++) { float ux = px[j] * rx, uy = py[j] * ry; o[2 * j] = ca * ux - sa * uy + cx; o[2 * j + 1] = sa * ux + ca * uy + cy; }
        c_path_curve(p, o[0], o[1], o[2], o[3], o[4], o[5]);
    }
}

static void path_data(CPath *p, const char *s) {
    float x = 0, y = 0, sx = 0, sy = 0, cx = 0, cy = 0, qx = 0, qy = 0;
    char cmd = 0, last = 0;
    int guard = 0;
    while (*(s = skip_sep(s)) && guard++ < 5000000) {
        float v[7];
        int rel, need, flags = 0;
        if (isalpha((unsigned char)*s)) cmd = *s++;
        else if (!cmd) return;
        rel = islower((unsigned char)cmd);
        switch (cmd | 32) {
        case 'z': c_path_close(p); x = sx; y = sy; last = 'z'; cmd = 0; continue;   /* (a number after z: broken) */
        case 'm': case 'l': case 't': need = 2; break;
        case 'h': case 'v': need = 1; break;
        case 'c': need = 6; break;
        case 's': case 'q': need = 4; break;
        case 'a': need = 7; flags = 1; break;
        default: return;
        }
        for (int i = 0; i < need; i++) {
            s = skip_sep(s);
            if (flags && (i == 3 || i == 4) && (*s == '0' || *s == '1')) { v[i] = (float)(*s++ - '0'); continue; }   /* arc flags: one digit each */
            if (!num(&s, &v[i])) return;
        }
        switch (cmd | 32) {
        case 'm':
            if (rel) { v[0] += x; v[1] += y; }
            x = sx = v[0]; y = sy = v[1];
            c_path_move(p, x, y);
            cmd = rel ? 'l' : 'L';                          /* (more numbers after m: lines) */
            break;
        case 'l': if (rel) { v[0] += x; v[1] += y; } x = v[0]; y = v[1]; c_path_line(p, x, y); break;
        case 'h': x = rel ? x + v[0] : v[0]; c_path_line(p, x, y); break;
        case 'v': y = rel ? y + v[0] : v[0]; c_path_line(p, x, y); break;
        case 'c':
            if (rel) for (int i = 0; i < 6; i += 2) { v[i] += x; v[i + 1] += y; }
            c_path_curve(p, v[0], v[1], v[2], v[3], v[4], v[5]);
            cx = v[2]; cy = v[3]; x = v[4]; y = v[5];
            break;
        case 's': {
            float x1 = (last | 32) == 'c' || (last | 32) == 's' ? 2 * x - cx : x, y1 = (last | 32) == 'c' || (last | 32) == 's' ? 2 * y - cy : y;
            if (rel) for (int i = 0; i < 4; i += 2) { v[i] += x; v[i + 1] += y; }
            c_path_curve(p, x1, y1, v[0], v[1], v[2], v[3]);
            cx = v[0]; cy = v[1]; x = v[2]; y = v[3];
            break;
        }
        case 'q':
            if (rel) for (int i = 0; i < 4; i += 2) { v[i] += x; v[i + 1] += y; }
            c_path_quad(p, v[0], v[1], v[2], v[3]);
            qx = v[0]; qy = v[1]; x = v[2]; y = v[3];
            break;
        case 't': {
            float x1 = (last | 32) == 'q' || (last | 32) == 't' ? 2 * x - qx : x, y1 = (last | 32) == 'q' || (last | 32) == 't' ? 2 * y - qy : y;
            if (rel) { v[0] += x; v[1] += y; }
            c_path_quad(p, x1, y1, v[0], v[1]);
            qx = x1; qy = y1; x = v[0]; y = v[1];
            break;
        }
        case 'a':
            if (rel) { v[5] += x; v[6] += y; }
            arc(p, x, y, v[0], v[1], v[2], v[3] != 0, v[4] != 0, v[5], v[6]);
            x = v[5]; y = v[6];
            break;
        }
        last = cmd;
    }
}

/* --- Styles: attributes, style="...", CSS classes ------------------------------------------------------ */
static void prop(P *p, Style *st, const char *name, const char *v) {
    uint32_t c;
    int g;
    while (isspace((unsigned char)*v)) v++;
    if (!strcmp(name, "fill") || !strcmp(name, "stroke")) {
        int fill = name[0] == 'f', r = paint_of(p, v, st->color, &c, &g);
        if (r < 0) return;
        if (fill) { st->fill_none = !r; st->fill_grad = r == 2 ? g : -1; if (r == 1) st->fill = c; }
        else { st->stroke_none = !r; st->stroke_grad = r == 2 ? g : -1; if (r == 1) st->stroke = c; }
    } else if (!strcmp(name, "color")) { if (paint_of(p, v, st->color, &c, &g) == 1) st->color = c; }
    else if (!strcmp(name, "opacity")) st->opacity *= fraction(v);
    else if (!strcmp(name, "fill-opacity")) st->fill_op = fraction(v);
    else if (!strcmp(name, "stroke-opacity")) st->stroke_op = fraction(v);
    else if (!strcmp(name, "stroke-width")) st->sw = length(v, p->vw);
    else if (!strcmp(name, "stroke-miterlimit")) st->miter = (float)atof(v);
    else if (!strcmp(name, "stroke-linecap")) st->cap = !strncmp(v, "round", 5) ? 1 : !strncmp(v, "square", 6) ? 2 : 0;
    else if (!strcmp(name, "stroke-linejoin")) st->join = !strncmp(v, "round", 5) ? 1 : !strncmp(v, "bevel", 5) ? 2 : 0;
    else if (!strcmp(name, "fill-rule")) st->even_odd = !strncmp(v, "evenodd", 7);
    else if (!strcmp(name, "stroke-dasharray")) {
        const char *s = v;
        st->dashes = 0;
        if (strncmp(v, "none", 4)) while (st->dashes < C_DASHES && num(&s, &st->dash[st->dashes])) st->dashes++;
        if (st->dashes & 1 && st->dashes * 2 <= C_DASHES) { for (int i = 0; i < st->dashes; i++) st->dash[st->dashes + i] = st->dash[i]; st->dashes *= 2; }
    } else if (!strcmp(name, "display") && !strncmp(v, "none", 4)) st->hidden = 1;
    else if (!strcmp(name, "visibility") && (!strncmp(v, "hidden", 6) || !strncmp(v, "collapse", 8))) st->hidden = 1;
    else if (!strcmp(name, "font-size")) { float f = length(v, 16); if (f > 0 && f < 10000) st->font_size = f; }
    else if (!strcmp(name, "font-weight")) st->bold = !strncmp(v, "bold", 4) || atoi(v) >= 600;
    else if (!strcmp(name, "font-family")) { st->mono = strstr(v, "mono") || strstr(v, "Courier") || strstr(v, "Consolas"); st->serif = !st->mono && (strstr(v, "serif") && !strstr(v, "sans")); }
    else if (!strcmp(name, "text-anchor")) st->anchor = !strncmp(v, "middle", 6) ? 1 : !strncmp(v, "end", 3) ? 2 : 0;
}
static void decls(P *p, Style *st, const char *s) {        /* "fill:red; stroke-width:2" */
    while (*s) {
        char name[40], v[300];
        int k = 0;
        while (*s == ';' || isspace((unsigned char)*s)) s++;
        while (*s && *s != ':' && *s != ';' && k < 39) name[k++] = *s++;
        while (k && isspace((unsigned char)name[k - 1])) k--;
        name[k] = 0;
        if (*s != ':') { while (*s && *s != ';') s++; continue; }
        s++;
        k = 0;
        while (*s && *s != ';' && k < 299) v[k++] = *s++;
        while (k && isspace((unsigned char)v[k - 1])) k--;
        v[k] = 0;
        if (strstr(v, "!important")) *strstr(v, "!important") = 0;
        prop(p, st, name, v);
    }
}
static void style_of(P *p, CXml *x, Style *st) {
    static const char *const attrs[] = {"fill", "stroke", "color", "opacity", "fill-opacity", "stroke-opacity", "stroke-width", "stroke-miterlimit",
                                         "stroke-linecap", "stroke-linejoin", "fill-rule", "stroke-dasharray", "display", "visibility", "font-size",
                                         "font-weight", "font-family", "text-anchor", 0};
    char v[1000], cls[200];
    st->hidden = 0;
    for (int i = 0; attrs[i]; i++) if (c_xml_attr(x, attrs[i], v, sizeof(v))) prop(p, st, attrs[i], v);
    for (int i = 0; i < p->nrules; i++) {                  /* CSS: by its tag, its classes, its id */
        const char *sel = p->rules[i].sel;
        int match = 0;
        if (sel[0] == '.' && c_xml_attr(x, "class", cls, sizeof(cls))) {
            for (char *w = strtok(cls, " \t"); w && !match; w = strtok(0, " \t")) match = !strcmp(w, sel + 1);
        } else if (sel[0] == '#') match = c_xml_attr(x, "id", cls, sizeof(cls)) && !strcmp(cls, sel + 1);
        else match = !strcmp(sel, x->local);
        if (match) decls(p, st, p->rules[i].decl);
    }
    if (c_xml_attr(x, "style", v, sizeof(v))) decls(p, st, v);
}
static void css(P *p, const char *s, size_t n) {           /* ".a, .b { fill: red }" ... */
    const char *e = s + n;
    while (s < e) {
        const char *open = memchr(s, '{', (size_t)(e - s)), *close;
        if (!open || !(close = memchr(open, '}', (size_t)(e - open)))) break;
        {
            char sels[400], decl[400];
            size_t sl = (size_t)(open - s) < sizeof(sels) - 1 ? (size_t)(open - s) : sizeof(sels) - 1, dl = (size_t)(close - open - 1) < sizeof(decl) - 1 ? (size_t)(close - open - 1) : sizeof(decl) - 1;
            memcpy(sels, s, sl); sels[sl] = 0;
            memcpy(decl, open + 1, dl); decl[dl] = 0;
            for (char *one = strtok(sels, ","); one && p->nrules < 2000; one = strtok(0, ",")) {
                Rule *r;
                while (isspace((unsigned char)*one)) one++;
                { size_t l = strlen(one); while (l && isspace((unsigned char)one[l - 1])) one[--l] = 0; }
                if (!*one || strchr(one, ' ') || strchr(one, ':') || strchr(one, '@')) continue;      /* (only plain ones: .a, #b, rect) */
                if (!(p->nrules & 63)) { Rule *q = realloc(p->rules, (size_t)(p->nrules + 64) * sizeof(Rule)); if (!q) return; p->rules = q; }
                r = &p->rules[p->nrules++];
                snprintf(r->sel, sizeof(r->sel), "%s", one);
                { size_t l = strlen(r->sel); while (l && isspace((unsigned char)r->sel[l - 1])) r->sel[--l] = 0; }
                snprintf(r->decl, sizeof(r->decl), "%s", decl);
            }
        }
        s = close + 1;
    }
}

/* --- Shapes ------------------------------------------------------------------------------------------ */
static uint32_t with_alpha(uint32_t c, float a) { return (c & 0xFFFFFFu) | (uint32_t)((float)(c >> 24) * (a < 0 ? 0 : a > 1 ? 1 : a)) << 24; }
static void shape(P *p, CPath *path, const Style *st) {
    CSvg *s = p->svg;
    Shape *sh;
    if (st->hidden || (st->fill_none && (st->stroke_none || st->sw <= 0)) || !path->ops || s->ns >= MOST_SHAPES) { c_path_free(path); return; }
    if (s->ns == s->cap) { Shape *q = realloc(s->s, (size_t)(s->cap = s->cap * 2 + 64) * sizeof(Shape)); if (!q) { c_path_free(path); return; } s->s = q; }
    sh = &s->s[s->ns++];
    memset(sh, 0, sizeof(*sh));
    sh->path = *path;
    sh->m = st->m;
    sh->fill = st->fill_none ? 0 : with_alpha(st->fill, st->fill_op * st->opacity);
    sh->stroke = st->stroke_none || st->sw <= 0 ? 0 : with_alpha(st->stroke, st->stroke_op * st->opacity);
    sh->fill_grad = st->fill_none ? -1 : st->fill_grad;
    sh->stroke_grad = st->stroke_none ? -1 : st->stroke_grad;
    if (sh->fill_grad >= 0) sh->fill = with_alpha(0xFFFFFFFFu, st->fill_op * st->opacity);
    if (sh->stroke_grad >= 0) sh->stroke = with_alpha(0xFFFFFFFFu, st->stroke_op * st->opacity);
    sh->even_odd = st->even_odd;
    sh->st = (CStroke){st->sw, st->cap, st->join, st->miter > 1 ? st->miter : 4, {0}, st->dashes, 0};
    memcpy(sh->st.dash, st->dash, sizeof(st->dash));
}

static float attr_len(P *p, CXml *x, const char *name, float whole) { char v[64]; return c_xml_attr(x, name, v, sizeof(v)) ? length(v, whole) : 0; }

static void text_shape(P *p, const char *t, float x, float y, Style *st) {    /* letters of Colibri's fonts as paths */
    int f = st->mono ? 2 : st->serif ? 3 : st->bold ? 1 : 0;
    CPath path = {0};
    float pen = 0, size = st->font_size;
    COutline *o;
    static const char *const names[4] = {"Inter-Regular", "Inter-SemiBold", "JetBrainsMono-Regular", "SourceSerif4-Regular"};
    if (!p->font[f]) {
        size_t n;
        if (!(p->font_data[f] = ttf_file(names[f], 32u << 20, &n)) || !(p->font[f] = c_outline_open(p->font_data[f], n))) return;
    }
    o = p->font[f];
    for (const char *s = t; *s;) { int g = c_outline_char(o, c_utf8_decode(&s)); pen += c_outline_advance(o, g) * size; }
    x -= st->anchor == 1 ? pen / 2 : st->anchor == 2 ? pen : 0;
    pen = 0;
    for (const char *s = t; *s;) {
        int g = c_outline_char(o, c_utf8_decode(&s));
        c_outline_glyph(o, g, &path, (CMatrix){size, 0, 0, -size, x + pen, y});
        pen += c_outline_advance(o, g) * size;
    }
    shape(p, &path, st);
}

static void walk(P *p, size_t from, Style base, int depth, int one);

static void element(P *p, CXml *x, Style *st, int depth) {
    CPath path = {0};
    char v[256];
    const char *t = x->local;
    if (!strcmp(t, "path")) {
        char *d;
        const char *a = x->attrs, *e = x->attrs + x->attrs_n;
        /* the d of a path can be long: found here, not in a small buffer */
        for (const char *q = a; q + 3 < e; q++) {          /* (the file has no 0 at its end: searched within the tag) */
            if (q[0] != 'd' || q[1] != '=' || (q != x->attrs && !isspace((unsigned char)q[-1])) || (q[2] != '"' && q[2] != '\'')) continue;
            {
                const char *end = memchr(q + 3, q[2], (size_t)(e - q - 3));
                if (end && (d = malloc((size_t)(end - q) + 8))) { c_xml_decode(q + 3, (size_t)(end - q - 3), d, (int)(end - q) + 8); path_data(&path, d); free(d); }
            }
            break;
        }
    } else if (!strcmp(t, "rect")) {
        float x0 = attr_len(p, x, "x", p->vw), y0 = attr_len(p, x, "y", p->vh), w = attr_len(p, x, "width", p->vw), h = attr_len(p, x, "height", p->vh);
        float rx = attr_len(p, x, "rx", p->vw), ry = attr_len(p, x, "ry", p->vh);
        if (w <= 0 || h <= 0) return;
        if (!c_xml_attr(x, "ry", v, sizeof(v))) ry = rx;
        if (!c_xml_attr(x, "rx", v, sizeof(v))) rx = ry;
        rx = fminf(rx, w / 2); ry = fminf(ry, h / 2);
        if (rx > 0 && ry > 0) {                             /* round corners: four quarter arcs */
            const float k = 0.5523f;
            c_path_move(&path, x0 + rx, y0);
            c_path_line(&path, x0 + w - rx, y0); c_path_curve(&path, x0 + w - rx + rx * k, y0, x0 + w, y0 + ry - ry * k, x0 + w, y0 + ry);
            c_path_line(&path, x0 + w, y0 + h - ry); c_path_curve(&path, x0 + w, y0 + h - ry + ry * k, x0 + w - rx + rx * k, y0 + h, x0 + w - rx, y0 + h);
            c_path_line(&path, x0 + rx, y0 + h); c_path_curve(&path, x0 + rx - rx * k, y0 + h, x0, y0 + h - ry + ry * k, x0, y0 + h - ry);
            c_path_line(&path, x0, y0 + ry); c_path_curve(&path, x0, y0 + ry - ry * k, x0 + rx - rx * k, y0, x0 + rx, y0);
            c_path_close(&path);
        } else c_path_rect(&path, x0, y0, w, h);
    } else if (!strcmp(t, "circle") || !strcmp(t, "ellipse")) {
        float cx = attr_len(p, x, "cx", p->vw), cy = attr_len(p, x, "cy", p->vh), rx = attr_len(p, x, t[0] == 'c' ? "r" : "rx", p->vw), ry = t[0] == 'c' ? rx : attr_len(p, x, "ry", p->vh);
        if (rx <= 0 || ry <= 0) return;
        c_path_circle(&path, cx, cy, rx, ry);
    } else if (!strcmp(t, "line")) {
        c_path_move(&path, attr_len(p, x, "x1", p->vw), attr_len(p, x, "y1", p->vh));
        c_path_line(&path, attr_len(p, x, "x2", p->vw), attr_len(p, x, "y2", p->vh));
        st->fill_none = 1;
    } else if (!strcmp(t, "polyline") || !strcmp(t, "polygon")) {
        static char pts[1 << 16];
        const char *s = pts;
        float a, b;
        int first = 1;
        if (!c_xml_attr(x, "points", pts, sizeof(pts))) return;
        while (num(&s, &a) && num(&s, &b)) { if (first) c_path_move(&path, a, b); else c_path_line(&path, a, b); first = 0; }
        if (t[4] == 'g') c_path_close(&path);
    } else return;
    shape(p, &path, st);
}

/* the elements from "from" on, up to the end of the one there (one) or of its parent (all) */
static void walk(P *p, size_t from, Style base, int depth, int one) {
    CXml x;
    Style stack[MOST_DEPTH + 1];
    int level = 0, k, skip = 0, in_text = 0;
    float tx = 0, ty = 0;
    char v[300];
    if (depth > 8) return;
    c_xml_start(&x, p->src, p->n);
    x.at = from;
    stack[0] = base;
    while ((k = c_xml_next(&x)) != C_XML_END && --p->budget > 0) {
        Style *st = &stack[level];
        if (k == C_XML_TEXT) {
            if (in_text && !skip) {
                char t[2000];
                int n = c_xml_decode(x.text, x.text_n, t, sizeof(t));
                int a = 0;
                while (a < n && isspace((unsigned char)t[a])) a++;
                while (n > a && isspace((unsigned char)t[n - 1])) n--;
                t[n] = 0;
                for (int i = a; i < n; i++) if (t[i] == '\n' || t[i] == '\t') t[i] = ' ';
                if (n > a) text_shape(p, t + a, tx, ty, st);
            }
            continue;
        }
        if (x.closing) {
            if (!strcmp(x.local, "text")) in_text = 0;
            if (skip) skip--;
            if (level > 0) level--;
            if (level == 0 && one) return;
            if (level < 0) return;
            continue;
        }
        if (skip) { if (!x.empty) { skip++; level += level < MOST_DEPTH; stack[level] = *st; } continue; }
        {
            Style now = *st;
            const char *t = x.local;
            if (c_xml_attr(&x, "transform", v, sizeof(v))) now.m = transform_of(v, now.m);
            style_of(p, &x, &now);
            if (!strcmp(t, "defs") || (!strcmp(t, "symbol") && !(one && level == 0)) || !strcmp(t, "clipPath") || !strcmp(t, "mask") || !strcmp(t, "pattern") || !strcmp(t, "marker") ||
                !strcmp(t, "linearGradient") || !strcmp(t, "radialGradient") || !strcmp(t, "style") || !strcmp(t, "title") || !strcmp(t, "desc") ||
                !strcmp(t, "metadata") || !strcmp(t, "filter") || !strcmp(t, "script") || !strcmp(t, "foreignObject")) {
                if (!x.empty) { skip = 1; level += level < MOST_DEPTH; stack[level] = now; }
                else if (one && level == 0) return;
                continue;
            }
            if (!strcmp(t, "use") && !now.hidden) {             /* another element again, moved */
                char h[100];
                if ((c_xml_attr(&x, "href", h, sizeof(h)) || c_xml_attr(&x, "xlink:href", h, sizeof(h))) && h[0] == '#') {
                    now.m = c_matrix_mul((CMatrix){1, 0, 0, 1, attr_len(p, &x, "x", p->vw), attr_len(p, &x, "y", p->vh)}, now.m);
                    for (int i = 0; i < p->nids; i++) if (!strcmp(p->ids[i].id, h + 1)) { walk(p, p->ids[i].at, now, depth + 1, 1); break; }
                }
            } else if (!strcmp(t, "text") || !strcmp(t, "tspan")) {
                if (c_xml_attr(&x, "x", v, sizeof(v))) tx = length(v, p->vw);
                if (c_xml_attr(&x, "y", v, sizeof(v))) ty = length(v, p->vh);
                tx += attr_len(p, &x, "dx", p->vw); ty += attr_len(p, &x, "dy", p->vh);
                in_text = 1;
            } else if (!now.hidden) element(p, &x, &now, depth);
            if (!x.empty) { level += level < MOST_DEPTH; stack[level] = now; if (now.hidden) skip = 1; }
            else if (one && level == 0) return;
        }
    }
}

/* first: the colour runs and what has an id (so that <use> and url(#a) find what comes later), the CSS */
static void first_pass(P *p) {
    CXml x;
    int k, grad = -1;
    char v[200];
    c_xml_start(&x, p->src, p->n);
    while ((k = c_xml_next(&x)) != C_XML_END) {
        if (k != C_XML_TAG) { if (k == C_XML_TEXT && grad == -2) css(p, x.text, x.text_n); continue; }
        if (x.closing) { if (!strcmp(x.local, "linearGradient") || !strcmp(x.local, "radialGradient") || !strcmp(x.local, "style")) grad = -1; continue; }
        if (c_xml_attr(&x, "id", v, sizeof(v)) && p->nids < 100000) {
            if (!(p->nids & 255)) { Id *q = realloc(p->ids, (size_t)(p->nids + 256) * sizeof(Id)); if (!q) return; p->ids = q; }
            snprintf(p->ids[p->nids].id, sizeof(p->ids[0].id), "%s", v);
            p->ids[p->nids++].at = (size_t)(x.attrs - p->src) - strlen(x.name) - 1;      /* (where its "<" is) */
        }
        if (!strcmp(x.local, "style")) { grad = -2; continue; }
        if (!strcmp(x.local, "linearGradient") || !strcmp(x.local, "radialGradient")) {
            CSvg *s = p->svg;
            Grad *g;
            if (s->ng == s->gcap) { Grad *q = realloc(s->g, (size_t)(s->gcap = s->gcap * 2 + 16) * sizeof(Grad)); if (!q) return; s->g = q; }
            g = &s->g[s->ng];
            memset(g, 0, sizeof(*g));
            g->radial = x.local[0] == 'r';
            c_xml_attr(&x, "id", g->id, sizeof(g->id));
            g->user = c_xml_attr(&x, "gradientUnits", v, sizeof(v)) && !strcmp(v, "userSpaceOnUse");
            g->x1 = 0; g->y1 = 0; g->x2 = g->user ? p->vw : 1; g->y2 = 0;
            g->cx = g->cy = g->r = g->user ? 0 : 0.5f;
            if (g->user) { g->cx = p->vw / 2; g->cy = p->vh / 2; g->r = p->vw / 2; }
            if (c_xml_attr(&x, "x1", v, sizeof(v))) g->x1 = length(v, g->user ? p->vw : 1);
            if (c_xml_attr(&x, "y1", v, sizeof(v))) g->y1 = length(v, g->user ? p->vh : 1);
            if (c_xml_attr(&x, "x2", v, sizeof(v))) g->x2 = length(v, g->user ? p->vw : 1);
            if (c_xml_attr(&x, "y2", v, sizeof(v))) g->y2 = length(v, g->user ? p->vh : 1);
            if (c_xml_attr(&x, "cx", v, sizeof(v))) g->cx = length(v, g->user ? p->vw : 1);
            if (c_xml_attr(&x, "cy", v, sizeof(v))) g->cy = length(v, g->user ? p->vh : 1);
            if (c_xml_attr(&x, "r", v, sizeof(v))) g->r = length(v, g->user ? p->vw : 1);
            g->m = c_xml_attr(&x, "gradientTransform", v, sizeof(v)) ? transform_of(v, c_matrix_none) : c_matrix_none;
            if (c_xml_attr(&x, "href", v, sizeof(v)) || c_xml_attr(&x, "xlink:href", v, sizeof(v))) snprintf(g->href, sizeof(g->href), "%s", v[0] == '#' ? v + 1 : v);
            s->ng++;
            grad = x.empty ? -1 : s->ng - 1;
        } else if (!strcmp(x.local, "stop") && grad >= 0) {
            Grad *g = &p->svg->g[grad];
            Style st;
            float at = 0;
            memset(&st, 0, sizeof(st));
            st.fill = 0xFF000000u; st.opacity = 1;
            if (c_xml_attr(&x, "offset", v, sizeof(v))) at = length(v, 1);
            if (c_xml_attr(&x, "stop-color", v, sizeof(v))) { uint32_t c; int gg; if (paint_of(p, v, 0xFF000000u, &c, &gg) == 1) st.fill = c; }
            if (c_xml_attr(&x, "stop-opacity", v, sizeof(v))) st.opacity = fraction(v);
            if (c_xml_attr(&x, "style", v, sizeof(v))) {      /* stop-color in style="" */
                char *q = strstr(v, "stop-color:"), *o = strstr(v, "stop-opacity:");
                uint32_t c;
                int gg;
                if (q && paint_of(p, q + 11, 0xFF000000u, &c, &gg) == 1) st.fill = c;
                if (o) st.opacity = fraction(o + 13);
            }
            if (g->nstops < 16) { g->stops[g->nstops].at = at < 0 ? 0 : at > 1 ? 1 : at; g->stops[g->nstops++].color = with_alpha(st.fill, st.opacity); }
        }
    }
    for (int i = 0; i < p->svg->ng; i++) {               /* a run that only names another one: its stops */
        Grad *g = &p->svg->g[i];
        if (!g->nstops && g->href[0])
            for (int j = 0; j < p->svg->ng; j++) if (j != i && !strcmp(p->svg->g[j].id, g->href)) { memcpy(g->stops, p->svg->g[j].stops, sizeof(g->stops)); g->nstops = p->svg->g[j].nstops; break; }
    }
}

CSvg *c_svg_load(const char *text, size_t n, char *why, int max) {
    CSvg *s = calloc(1, sizeof(CSvg));
    P p;
    CXml x;
    int k;
    char v[200];
    Style st;
    if (!s) return 0;
    memset(&p, 0, sizeof(p));
    p.svg = s; p.src = text; p.n = n; p.budget = 4000000;
    c_xml_start(&x, text, n);
    while ((k = c_xml_next(&x)) != C_XML_END && !(k == C_XML_TAG && !x.closing && !strcmp(x.local, "svg"))) ;
    if (k == C_XML_END) { free(s); if (why) snprintf(why, (size_t)max, "There is no drawing in this file (no <svg>)."); return 0; }
    {   /* its size, and where its numbers go (viewBox) */
        float vb[4] = {0, 0, 0, 0};
        int has_vb = 0;
        if (c_xml_attr(&x, "viewBox", v, sizeof(v))) { const char *q = v; has_vb = num(&q, &vb[0]) && num(&q, &vb[1]) && num(&q, &vb[2]) && num(&q, &vb[3]) && vb[2] > 0 && vb[3] > 0; }
        s->w = c_xml_attr(&x, "width", v, sizeof(v)) && !strchr(v, '%') ? length(v, 0) : has_vb ? vb[2] : 300;
        s->h = c_xml_attr(&x, "height", v, sizeof(v)) && !strchr(v, '%') ? length(v, 0) : has_vb ? vb[3] : 150;
        if (has_vb && (!(s->w > 0) || !(s->h > 0))) { s->w = vb[2]; s->h = vb[3]; }
        if (!(s->w > 0 && s->w < 1e6) || !(s->h > 0 && s->h < 1e6)) { s->w = 300; s->h = 150; }
        p.vw = has_vb ? vb[2] : s->w; p.vh = has_vb ? vb[3] : s->h;
        memset(&st, 0, sizeof(st));
        st.fill = st.color = 0xFF000000u;
        st.stroke_none = 1;
        st.fill_grad = st.stroke_grad = -1;
        st.opacity = st.fill_op = st.stroke_op = 1;
        st.sw = 1; st.miter = 4; st.font_size = 16;
        st.m = c_matrix_none;
        if (has_vb) {
            float k2 = fminf(s->w / vb[2], s->h / vb[3]);  /* (xMidYMid meet) */
            st.m = (CMatrix){k2, 0, 0, k2, (s->w - vb[2] * k2) / 2 - vb[0] * k2, (s->h - vb[3] * k2) / 2 - vb[1] * k2};
        }
    }
    first_pass(&p);
    walk(&p, (size_t)(x.attrs - text) - strlen(x.name) - 1, st, 0, 1);
    for (int i = 0; i < 4; i++) { c_outline_free(p.font[i]); free(p.font_data[i]); }
    free(p.rules); free(p.ids);
    if (p.budget <= 0) snprintf(s->note, sizeof(s->note), "The drawing is too big: only a part is shown.");
    return s;
}

void c_svg_size(const CSvg *s, float *w, float *h) { *w = s->w; *h = s->h; }
const char *c_svg_note(const CSvg *s) { return s->note; }
int c_svg_count(const CSvg *s) { return s->ns; }

void c_svg_free(CSvg *s) {
    if (!s) return;
    for (int i = 0; i < s->ns; i++) c_path_free(&s->s[i].path);
    free(s->s); free(s->g); free(s);
}

/* a colour run: for each pixel, where it is in the run (the shape's own space, then the run's) */
typedef struct { const Grad *g; CMatrix back; float bx, by, bw, bh; uint32_t tint; } Run;
static uint32_t mix(uint32_t a, uint32_t b, float t) {
    uint32_t r = 0;
    for (int k = 0; k < 32; k += 8) { float x = (float)(a >> k & 255) * (1 - t) + (float)(b >> k & 255) * t; r |= (uint32_t)(x + 0.5f) << k; }
    return r;
}
static void shade(void *who, int x, int y, int n, uint32_t *out) {
    const Run *r = who;
    const Grad *g = r->g;
    for (int i = 0; i < n; i++) {
        float u, v, t;
        c_matrix_point(r->back, x + i + 0.5f, y + 0.5f, &u, &v);
        if (!g->user) { u = (u - r->bx) / (r->bw > 0 ? r->bw : 1); v = (v - r->by) / (r->bh > 0 ? r->bh : 1); }
        if (g->radial) { float dx = u - g->cx, dy = v - g->cy; t = g->r > 0 ? sqrtf(dx * dx + dy * dy) / g->r : 0; }
        else { float dx = g->x2 - g->x1, dy = g->y2 - g->y1, l = dx * dx + dy * dy; t = l > 0 ? ((u - g->x1) * dx + (v - g->y1) * dy) / l : 0; }
        if (!(t > 0)) t = 0;
        if (t > 1) t = 1;
        {
            uint32_t c = g->nstops ? g->stops[0].color : 0;
            for (int k = 0; k < g->nstops; k++) {
                if (t <= g->stops[k].at) { c = k == 0 ? g->stops[0].color : mix(g->stops[k - 1].color, g->stops[k].color, g->stops[k].at > g->stops[k - 1].at ? (t - g->stops[k - 1].at) / (g->stops[k].at - g->stops[k - 1].at) : 1); break; }
                c = g->stops[k].color;
            }
            out[i] = (c & 0xFFFFFFu) | (uint32_t)((c >> 24) * (r->tint >> 24) / 255) << 24;
        }
    }
}

void c_svg_draw(const CSvg *s, CWindow *c, CMatrix m) {
    CPaint pt;
    c_paint_start(&pt, c);
    for (int i = 0; i < s->ns; i++) {
        const Shape *sh = &s->s[i];
        CMatrix all = c_matrix_mul(sh->m, m);
        for (int stroke = 0; stroke < 2; stroke++) {
            int gi = stroke ? sh->stroke_grad : sh->fill_grad;
            uint32_t col = stroke ? sh->stroke : sh->fill;
            if (!(col >> 24)) continue;
            if (gi >= 0 && gi < s->ng) {
                const Grad *g = &s->g[gi];
                Run r = {g, c_matrix_none, 0, 0, 1, 1, col};
                CMatrix inv, run = c_matrix_mul(g->m, sh->m);
                float x0, y0, x1, y1;
                c_path_box(&sh->path, c_matrix_none, &x0, &y0, &x1, &y1);
                if (!g->user) run = c_matrix_mul(c_matrix_mul(g->m, (CMatrix){x1 - x0, 0, 0, y1 - y0, x0, y0}), sh->m), r.bw = r.bh = 1;
                if (!c_matrix_invert(c_matrix_mul(run, m), &inv)) continue;
                r.back = inv;
                if (!g->user) { r.bx = 0; r.by = 0; }
                if (stroke) c_paint_stroke_with(&pt, &sh->path, all, &sh->st, col, shade, &r);
                else c_paint_fill_with(&pt, &sh->path, all, sh->even_odd, col, shade, &r);
            } else if (stroke) c_paint_stroke(&pt, &sh->path, all, &sh->st, col);
            else c_paint_fill(&pt, &sh->path, all, sh->even_odd, col);
        }
    }
    c_paint_end(&pt);
}
