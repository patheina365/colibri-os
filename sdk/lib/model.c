/* Colibri SDK -- 3D models: reading STL, OBJ (with its MTL), PLY, glTF / GLB and 3MF, and drawing them
   with light, colours and pictures on them (in software: a depth buffer, perspective, smooth edges).

   Everything a file says about itself is checked before it is used: counts, places in the file,
   numbers of points. A model has at most MOST_POINTS points and MOST_TRIANGLES triangles; what is
   broken ends the reading with a reason, never more. Inside, up is +Y (files that use +Z for up,
   like STL and 3MF from 3D printers, are turned when they are read). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <ctype.h>
#include "colibri.h"

#define MOST_POINTS (8 << 20)
#define MOST_TRIANGLES (10 << 20)
#define MOST_MATERIALS 65536
#define MOST_TEXTURES 256
#define MOST_FILE ((size_t)512 << 20)
#define FLAT 0x80000000u                /* (in a triangle's material: no smooth normals, the face's own) */

typedef struct { float r, g, b, a; int tex; } Mat;
typedef struct { uint32_t *px; int w, h; } Tex;

struct CModel {
    int nv, nt, cap_v, cap_t, nm, ntex;
    float *pos, *nor, *uv;              /* 3, 3, 2 per point (nor, uv may be 0) */
    float *smooth;                      /* for the triangles without normals: the faces around each point, averaged (may be 0) */
    uint32_t *col;                      /* per point (may be 0) */
    uint32_t *tri, *mat;                /* 3 per triangle; material | FLAT */
    Mat *mats;
    Tex *tex;
    float lo[3], hi[3];
    char format[24], units[16], note[160];
    int parts;
    /* for drawing */
    float *scr;                         /* per point: x, y, z (camera) */
    float *depth;                       /* 1/z per sample */
    uint32_t *color;
    int bw, bh, cap_s;
};

/* --- Building -------------------------------------------------------------------------------------- */
typedef struct {
    CModel *m;
    const char *why;
    const char *folder;                 /* for the files it names (material, pictures, buffers); 0 = none */
} B;

static int fail(B *b, const char *why) { if (!b->why) b->why = why; return 0; }

static int grow(void **p, int *cap, int need, size_t each, int most) {
    void *q;
    int c;
    if (need <= *cap) return 1;
    if (need > most) return 0;
    c = *cap ? *cap : 1024;
    while (c < need) c = c > most / 2 ? most : c * 2;
    if (!(q = realloc(*p, (size_t)c * each))) return 0;
    *p = q;
    *cap = c;
    return 1;
}

static int point(B *b, float x, float y, float z) {
    CModel *m = b->m;
    int c = m->cap_v;
    if (!isfinite(x) || !isfinite(y) || !isfinite(z)) x = y = z = 0;
    if (m->nv >= MOST_POINTS) return fail(b, "The model has too many points for Colibri."), -1;
    if (m->nv >= c) {                                       /* all the point arrays grow together */
        int cc = c;
        void *q;
        if (!grow((void **)&m->pos, &cc, m->nv + 1, 12, MOST_POINTS)) return fail(b, "There is not enough memory for this model."), -1;
        if (m->nor) { if (!(q = realloc(m->nor, (size_t)cc * 12))) return fail(b, "There is not enough memory for this model."), -1; m->nor = q; }
        if (m->uv) { if (!(q = realloc(m->uv, (size_t)cc * 8))) return fail(b, "There is not enough memory for this model."), -1; m->uv = q; }
        if (m->col) { if (!(q = realloc(m->col, (size_t)cc * 4))) return fail(b, "There is not enough memory for this model."), -1; m->col = q; }
        m->cap_v = cc;
    }
    m->pos[3 * m->nv] = x; m->pos[3 * m->nv + 1] = y; m->pos[3 * m->nv + 2] = z;
    if (m->nor) m->nor[3 * m->nv] = m->nor[3 * m->nv + 1] = m->nor[3 * m->nv + 2] = 0;
    if (m->uv) m->uv[2 * m->nv] = m->uv[2 * m->nv + 1] = 0;
    if (m->col) m->col[m->nv] = 0xFFFFFFFFu;
    return m->nv++;
}

/* the optional parts of the points: made when first needed, the earlier points get the usual value */
static int with(B *b, int what) {           /* 0 normals, 1 picture places, 2 colours */
    CModel *m = b->m;
    size_t each = what == 0 ? 12 : what == 1 ? 8 : 4;
    void **p = what == 0 ? (void **)&m->nor : what == 1 ? (void **)&m->uv : (void **)&m->col;
    if (*p) return 1;
    if (!(*p = malloc((size_t)(m->cap_v ? m->cap_v : 1) * each))) return fail(b, "There is not enough memory for this model.");
    if (what == 2) for (int i = 0; i < m->nv; i++) m->col[i] = 0xFFFFFFFFu;
    else memset(*p, 0, (size_t)m->nv * each);
    return 1;
}
static void set_normal(CModel *m, int v, float x, float y, float z) { m->nor[3 * v] = x; m->nor[3 * v + 1] = y; m->nor[3 * v + 2] = z; }
static void set_uv(CModel *m, int v, float u, float w) { m->uv[2 * v] = isfinite(u) ? u : 0; m->uv[2 * v + 1] = isfinite(w) ? w : 0; }

static int triangle(B *b, int a, int c, int d, uint32_t mat) {
    CModel *m = b->m;
    if (a < 0 || c < 0 || d < 0 || a >= m->nv || c >= m->nv || d >= m->nv) return fail(b, "A triangle names a point that is not there.");
    if (m->nt >= MOST_TRIANGLES) return fail(b, "The model has too many triangles for Colibri.");
    if (m->nt == m->cap_t) {
        int cc = m->cap_t;
        if (!grow((void **)&m->tri, &cc, m->nt + 1, 12, MOST_TRIANGLES)) return fail(b, "There is not enough memory for this model.");
        cc = m->cap_t;
        if (!grow((void **)&m->mat, &cc, m->nt + 1, 4, MOST_TRIANGLES)) return fail(b, "There is not enough memory for this model.");
        m->cap_t = cc;
    }
    m->tri[3 * m->nt] = (uint32_t)a; m->tri[3 * m->nt + 1] = (uint32_t)c; m->tri[3 * m->nt + 2] = (uint32_t)d;
    m->mat[m->nt++] = mat;
    return 1;
}

static int material(B *b, float r, float g, float bl, float a, int tex) {
    CModel *m = b->m;
    int cap = m->nm;
    if (m->nm >= MOST_MATERIALS) return 0;                  /* (more: they share the first one) */
    if (!grow((void **)&m->mats, &cap, m->nm + 1, sizeof(Mat), MOST_MATERIALS)) return 0;
    m->mats[m->nm] = (Mat){isfinite(r) ? r : 1, isfinite(g) ? g : 1, isfinite(bl) ? bl : 1, isfinite(a) ? a : 1, tex};
    return m->nm++;
}

static int texture(B *b, uint32_t *px, int w, int h) {      /* takes px over; -1 = none */
    CModel *m = b->m;
    int cap = m->ntex;
    if (!px) return -1;
    if (m->ntex >= MOST_TEXTURES || !grow((void **)&m->tex, &cap, m->ntex + 1, sizeof(Tex), MOST_TEXTURES)) { free(px); return -1; }
    m->tex[m->ntex] = (Tex){px, w, h};
    return m->ntex++;
}

static void note(B *b, const char *t) { if (!b->m->note[0]) snprintf(b->m->note, sizeof(b->m->note), "%s", t); }

/* A file the model names (its material, pictures, data), next to it. Not above it, never absolute */
static unsigned char *side_file(B *b, const char *name, size_t *n) {
    char p[600], clean[300];
    size_t k = 0;
    if (!b->folder || !*name) return 0;
    for (const char *s = name; *s && k < sizeof(clean) - 1; s++) {      /* %20 and the like, \ as / */
        int c = (unsigned char)*s;
        if (c == '%' && s[1] && s[2]) { int v = 0; if (sscanf(s + 1, "%2x", &v) == 1) { c = v; s += 2; } }
        clean[k++] = c == '\\' ? '/' : (char)c;
    }
    clean[k] = 0;
    if (clean[0] == '/' || strstr(clean, "..") || strchr(clean, ':')) return 0;
    snprintf(p, sizeof(p), "%s/%s", b->folder, clean);
    return c_file_load(p, MOST_FILE, n, 0);
}

static int picture_from(B *b, const unsigned char *d, size_t n) {
    int w, h;
    uint32_t *px = d ? c_image_decode(d, n, &w, &h, 0) : 0;
    if (!px) { note(b, "A picture on the model could not be read."); return -1; }
    return texture(b, px, w, h);
}

/* --- Reading numbers out of text ------------------------------------------------------------------- */
typedef struct { const char *s, *e; } Text;
static void blanks(Text *t) { while (t->s < t->e && (*t->s == ' ' || *t->s == '\t' || *t->s == '\r')) t->s++; }
static int line_end(Text *t) { blanks(t); return t->s >= t->e || *t->s == '\n' || *t->s == '#'; }
static void next_line(Text *t) { const char *n = memchr(t->s, '\n', (size_t)(t->e - t->s)); t->s = n ? n + 1 : t->e; }
static int number(Text *t, float *v) {
    const char *after;
    double d;
    blanks(t);
    d = c_number_read(t->s, t->e, &after);
    if (after == t->s) {                                /* nan, inf ... */
        if (t->e - t->s >= 3 && (!strncasecmp(t->s, "nan", 3) || !strncasecmp(t->s, "inf", 3))) { while (t->s < t->e && !isspace((unsigned char)*t->s)) t->s++; *v = 0; return 1; }
        return 0;
    }
    t->s = after;
    *v = (float)d;
    return 1;
}
static int word(Text *t, char *w, int max) {
    int k = 0;
    blanks(t);
    while (t->s < t->e && !isspace((unsigned char)*t->s)) { if (k < max - 1) w[k++] = *t->s; t->s++; }
    w[k] = 0;
    return k;
}
static void rest(Text *t, char *w, int max) {           /* the rest of the line (a file name may have spaces) */
    int k = 0;
    blanks(t);
    while (t->s < t->e && *t->s != '\n' && *t->s != '\r') { if (k < max - 1) w[k++] = *t->s; t->s++; }
    while (k && (w[k - 1] == ' ' || w[k - 1] == '\t')) k--;
    w[k] = 0;
}

static int has_bytes(const unsigned char *d, size_t n, const char *w) {
    size_t l = strlen(w);
    for (size_t i = 0; i + l <= n; i++) if (!memcmp(d + i, w, l)) return 1;
    return 0;
}

/* --- STL ------------------------------------------------------------------------------------------ */
/* the same corner is in up to 8 triangles: one point for it (a table of where each place went) */
typedef struct { uint32_t *slot; uint32_t cap; } Same;
static uint32_t hash3(const float *p) { uint32_t h = 2166136261u, v[3]; memcpy(v, p, 12); for (int i = 0; i < 3; i++) h = (h ^ v[i]) * 16777619u; return h ^ h >> 15; }
static int same_point(B *b, Same *s, float x, float y, float z) {
    CModel *m = b->m;
    float p[3] = {x + 0.0f, y + 0.0f, z + 0.0f};            /* (-0 and 0 alike) */
    uint32_t h;
    if (!isfinite(x) || !isfinite(y) || !isfinite(z)) p[0] = p[1] = p[2] = 0;
    if ((uint32_t)m->nv * 2 >= s->cap) {                    /* the table: always half empty at least */
        uint32_t cap = s->cap ? s->cap * 2 : 65536, *t = malloc((size_t)cap * 4);
        if (!t) return fail(b, "There is not enough memory for this model."), -1;
        memset(t, 0xFF, (size_t)cap * 4);
        for (int i = 0; i < m->nv; i++) { uint32_t k = hash3(m->pos + 3 * i) & (cap - 1); while (t[k] != 0xFFFFFFFFu) k = (k + 1) & (cap - 1); t[k] = (uint32_t)i; }
        free(s->slot);
        s->slot = t;
        s->cap = cap;
    }
    h = hash3(p) & (s->cap - 1);
    while (s->slot[h] != 0xFFFFFFFFu) {
        if (!memcmp(m->pos + 3 * s->slot[h], p, 12)) return (int)s->slot[h];
        h = (h + 1) & (s->cap - 1);
    }
    {
        int v = point(b, p[0], p[1], p[2]);
        if (v >= 0) s->slot[h] = (uint32_t)v;
        return v;
    }
}

static int read_stl(B *b, const unsigned char *d, size_t n) {
    Same same = {0, 0};
    int ok = 1;
    uint32_t count = n >= 84 ? (uint32_t)d[80] | (uint32_t)d[81] << 8 | (uint32_t)d[82] << 16 | (uint32_t)d[83] << 24 : 0;
    int text = n >= 6 && !strncasecmp((const char *)d, "solid", 5) && has_bytes(d, n < 2000 ? n : 2000, "facet");
    uint32_t mat = (uint32_t)material(b, 0.62f, 0.66f, 0.74f, 1, -1) | FLAT;
    if (text && n >= 84 && 84 + 50 * (uint64_t)count == n) text = 0;        /* (a binary one whose header begins with "solid") */
    snprintf(b->m->format, sizeof(b->m->format), text ? "STL (text)" : "STL");
    if (!text) {
        if (n < 84 || count > (n - 84) / 50) return fail(b, "The file is cut off, or it is not an STL model.");
        if (count > MOST_TRIANGLES) return fail(b, "The model has too many triangles for Colibri.");
        for (uint32_t i = 0; i < count && ok; i++) {
            const unsigned char *f = d + 84 + (size_t)i * 50 + 12;
            int v[3];
            for (int k = 0; k < 3; k++) {
                float p[3];
                memcpy(p, f + 12 * k, 12);
                if ((v[k] = same_point(b, &same, p[0], p[2], -p[1])) < 0) ok = 0;      /* Z up -> Y up */
            }
            if (ok && v[0] != v[1] && v[1] != v[2] && v[0] != v[2]) ok = triangle(b, v[0], v[1], v[2], mat);
        }
    } else {
        Text t = {(const char *)d, (const char *)d + n};
        char w[32];
        int v[3], k = 0;
        while (t.s < t.e && ok) {
            if (!word(&t, w, sizeof(w))) { if (t.s < t.e) t.s++; continue; }
            if (!strcmp(w, "facet")) k = 0;
            else if (!strcmp(w, "vertex")) {
                float x, y, z;
                if (!number(&t, &x) || !number(&t, &y) || !number(&t, &z)) { ok = fail(b, "A point in the file is broken."); break; }
                if (k < 3 && (v[k++] = same_point(b, &same, x, z, -y)) < 0) ok = 0;
                if (k == 3 && ok && v[0] != v[1] && v[1] != v[2] && v[0] != v[2]) { ok = triangle(b, v[0], v[1], v[2], mat); k = 4; }
            }
        }
    }
    free(same.slot);
    return ok;
}

/* --- OBJ and its MTL ----------------------------------------------------------------------------- */
typedef struct { char name[64]; int mat; } Named;
typedef struct { Named *list; int n, cap; } Names;

static void read_mtl(B *b, Names *names, const char *file) {
    size_t n;
    unsigned char *d = side_file(b, file, &n);
    Text t;
    char w[64], f[300];
    int cur = -1;
    float kd[3] = {0.8f, 0.8f, 0.8f}, alpha = 1;
    if (!d) { note(b, "The file with its colours (.mtl) is missing."); return; }
    t = (Text){(const char *)d, (const char *)d + n};
    for (; t.s < t.e; next_line(&t)) {
        if (line_end(&t) || !word(&t, w, sizeof(w))) continue;
        if (!strcmp(w, "newmtl")) {
            if (!grow((void **)&names->list, &names->cap, names->n + 1, sizeof(Named), MOST_MATERIALS)) break;
            rest(&t, names->list[names->n].name, sizeof(names->list[0].name));
            cur = names->n++;
            kd[0] = kd[1] = kd[2] = 0.8f; alpha = 1;
            names->list[cur].mat = material(b, kd[0], kd[1], kd[2], alpha, -1);
        } else if (cur < 0 || names->list[cur].mat < 0) continue;
        else if (!strcmp(w, "Kd")) {
            Mat *m = &b->m->mats[names->list[cur].mat];
            if (number(&t, &kd[0])) { kd[1] = kd[2] = kd[0]; number(&t, &kd[1]); number(&t, &kd[2]); }
            m->r = kd[0]; m->g = kd[1]; m->b = kd[2];
        } else if (!strcmp(w, "d") || !strcmp(w, "Tr")) {
            if (number(&t, &alpha)) b->m->mats[names->list[cur].mat].a = !strcmp(w, "Tr") ? 1 - alpha : alpha;
        } else if (!strcmp(w, "map_Kd")) {
            size_t pn;
            unsigned char *pic;
            rest(&t, f, sizeof(f));
            for (char *o = f; *o == '-';) {                 /* options before the name: -s 1 1 1 ... (only the last word is the file) */
                char *sp = strrchr(f, ' ');
                if (!sp) break;
                memmove(f, sp + 1, strlen(sp + 1) + 1);
            }
            pic = side_file(b, f, &pn);
            if (!pic) { note(b, "A picture on the model is missing."); continue; }
            b->m->mats[names->list[cur].mat].tex = picture_from(b, pic, pn);
            free(pic);
        }
    }
    free(d);
}

/* one point per different v/vt/vn: a table of what was made already */
typedef struct { int v, t, n, out; } Corner;
typedef struct { Corner *slot; uint32_t cap, used; } Corners;
static int corner(B *b, Corners *c, int v, int t, int nn, const float *vt, const float *vn, const float *vp, const uint32_t *vc) {
    uint32_t h;
    if (c->used * 2 >= c->cap) {
        uint32_t cap = c->cap ? c->cap * 2 : 65536;
        Corner *s = malloc((size_t)cap * sizeof(Corner));
        if (!s) return fail(b, "There is not enough memory for this model."), -1;
        for (uint32_t i = 0; i < cap; i++) s[i].out = -1;
        for (uint32_t i = 0; i < c->cap; i++)
            if (c->slot[i].out >= 0) {
                uint32_t k = ((uint32_t)c->slot[i].v * 73856093u ^ (uint32_t)c->slot[i].t * 19349663u ^ (uint32_t)c->slot[i].n * 83492791u) & (cap - 1);
                while (s[k].out >= 0) k = (k + 1) & (cap - 1);
                s[k] = c->slot[i];
            }
        free(c->slot);
        c->slot = s;
        c->cap = cap;
    }
    h = ((uint32_t)v * 73856093u ^ (uint32_t)t * 19349663u ^ (uint32_t)nn * 83492791u) & (c->cap - 1);
    while (c->slot[h].out >= 0) {
        if (c->slot[h].v == v && c->slot[h].t == t && c->slot[h].n == nn) return c->slot[h].out;
        h = (h + 1) & (c->cap - 1);
    }
    {
        int o = point(b, vp[3 * v], vp[3 * v + 1], vp[3 * v + 2]);
        if (o < 0) return -1;
        if (vc) { if (!with(b, 2)) return -1; b->m->col[o] = vc[v]; }
        if (t >= 0) { if (!with(b, 1)) return -1; set_uv(b->m, o, vt[2 * t], 1 - vt[2 * t + 1]); }
        if (nn >= 0) { if (!with(b, 0)) return -1; set_normal(b->m, o, vn[3 * nn], vn[3 * nn + 1], vn[3 * nn + 2]); }
        c->slot[h] = (Corner){v, t, nn, o};
        c->used++;
        return o;
    }
}

static int byte_of(float v) { return !(v > 0) ? 0 : v >= 1 ? 255 : (int)(v * 255 + 0.5f); }      /* (nan: 0) */
static uint32_t rgb_float(float r, float g, float b) { return 0xFF000000u | (uint32_t)byte_of(r) << 16 | (uint32_t)byte_of(g) << 8 | (uint32_t)byte_of(b); }

static int read_obj(B *b, const unsigned char *d, size_t n) {
    Text t = {(const char *)d, (const char *)d + n};
    float *vp = 0, *vt = 0, *vn = 0;
    uint32_t *vc = 0;
    int np = 0, cp = 0, nt = 0, ct = 0, nn = 0, cn = 0, cc = 0, ok = 1, mat = -1, plain = material(b, 0.72f, 0.74f, 0.78f, 1, -1);
    Names names = {0, 0, 0};
    Corners corners = {0, 0, 0};
    char w[64], f[300];
    snprintf(b->m->format, sizeof(b->m->format), "OBJ");
    for (; t.s < t.e && ok; next_line(&t)) {
        if (line_end(&t) || !word(&t, w, sizeof(w))) continue;
        if (!strcmp(w, "v")) {
            float x = 0, y = 0, z = 0, r, g, bl;
            if (!grow((void **)&vp, &cp, np + 1, 12, MOST_POINTS)) { ok = fail(b, np >= MOST_POINTS ? "The model has too many points for Colibri." : "There is not enough memory for this model."); break; }
            if (vc && cc < cp) { uint32_t *q = realloc(vc, (size_t)cp * 4); if (q) { vc = q; cc = cp; } else { free(vc); vc = 0; } }
            number(&t, &x); number(&t, &y); number(&t, &z);
            vp[3 * np] = x; vp[3 * np + 1] = y; vp[3 * np + 2] = z;
            if (number(&t, &r) && number(&t, &g) && number(&t, &bl)) {          /* (colours behind the place: a common extension) */
                if (!vc && (vc = malloc((size_t)cp * 4))) { cc = cp; for (int i = 0; i < np; i++) vc[i] = 0xFFFFFFFFu; }
                if (vc) vc[np] = rgb_float(r, g, bl);
            } else if (vc) vc[np] = 0xFFFFFFFFu;
            np++;
        } else if (!strcmp(w, "vt")) {
            float u = 0, v = 0;
            if (!grow((void **)&vt, &ct, nt + 1, 8, MOST_POINTS)) { ok = fail(b, "There is not enough memory for this model."); break; }
            number(&t, &u); number(&t, &v);
            vt[2 * nt] = u; vt[2 * nt + 1] = v; nt++;
        } else if (!strcmp(w, "vn")) {
            float x = 0, y = 0, z = 0;
            if (!grow((void **)&vn, &cn, nn + 1, 12, MOST_POINTS)) { ok = fail(b, "There is not enough memory for this model."); break; }
            number(&t, &x); number(&t, &y); number(&t, &z);
            vn[3 * nn] = x; vn[3 * nn + 1] = y; vn[3 * nn + 2] = z; nn++;
        } else if (!strcmp(w, "f")) {
            int first = -1, prev = -1, k = 0, smooth = 1;
            while (!line_end(&t) && ok) {
                long idx[3] = {0, 0, 0};
                int o;
                for (int part = 0; part < 3; part++) {          /* v, v/t, v//n, v/t/n; negative: from the end */
                    const char *after;
                    double x = c_number_read(t.s, t.e, &after);
                    if (after != t.s) { idx[part] = fabs(x) < 2e9 ? (long)x : 0x7FFFFFFF; t.s = after; }
                    if (t.s < t.e && *t.s == '/') t.s++; else break;
                }
                while (t.s < t.e && !isspace((unsigned char)*t.s)) t.s++;
                idx[0] = idx[0] < 0 ? np + idx[0] : idx[0] - 1;
                idx[1] = idx[1] < 0 ? nt + idx[1] : idx[1] ? idx[1] - 1 : -1;
                idx[2] = idx[2] < 0 ? nn + idx[2] : idx[2] ? idx[2] - 1 : -1;
                if (idx[0] < 0 || idx[0] >= np || idx[1] >= nt || idx[2] >= nn || idx[1] < -1 || idx[2] < -1) { ok = fail(b, "A face names a point that is not there."); break; }
                if (idx[2] < 0) smooth = 0;
                if ((o = corner(b, &corners, (int)idx[0], (int)idx[1], (int)idx[2], vt, vn, vp, vc)) < 0) { ok = 0; break; }
                if (k == 0) first = o;
                else if (k >= 2 && ok) ok = triangle(b, first, prev, o, (uint32_t)(mat >= 0 ? mat : plain) | (smooth ? 0 : FLAT));
                prev = o;
                k++;
            }
            if (ok && !smooth && b->m->nt) for (int i = b->m->nt - (k > 2 ? k - 2 : 0); i < b->m->nt; i++) b->m->mat[i] |= FLAT;
        } else if (!strcmp(w, "usemtl")) {
            rest(&t, f, sizeof(f));
            mat = -1;
            for (int i = names.n - 1; i >= 0; i--) if (!strcmp(names.list[i].name, f)) { mat = names.list[i].mat; break; }
        } else if (!strcmp(w, "mtllib")) {
            rest(&t, f, sizeof(f));
            read_mtl(b, &names, f);
        } else if (!strcmp(w, "o") || !strcmp(w, "g")) b->m->parts++;
    }
    free(vp); free(vt); free(vn); free(vc); free(names.list); free(corners.slot);
    if (ok && !b->m->nt) return fail(b, np ? "The model has points, but no faces (Colibri shows only faces)." : "There is no model in this file.");
    return ok;
}

/* --- PLY ---------------------------------------------------------------------------------------------- */
enum { P_X, P_Y, P_Z, P_NX, P_NY, P_NZ, P_R, P_G, P_B, P_A, P_U, P_V, P_LIST, P_OTHER };
typedef struct { int type, count_type, what; } Prop;                /* type: its size in bytes, minus for signed, 5 float, 9 double */
typedef struct { char name[24]; uint64_t count; int np; Prop p[32]; } Element;

static int ply_type(const char *w) {
    static const struct { const char *n; int t; } k[] = {{"char", -1}, {"int8", -1}, {"uchar", 1}, {"uint8", 1}, {"short", -2}, {"int16", -2}, {"ushort", 2},
        {"uint16", 2}, {"int", -4}, {"int32", -4}, {"uint", 4}, {"uint32", 4}, {"float", 5}, {"float32", 5}, {"double", 9}, {"float64", 9}};
    for (unsigned i = 0; i < sizeof(k) / sizeof(k[0]); i++) if (!strcmp(w, k[i].n)) return k[i].t;
    return 0;
}
static int ply_what(const char *w) {
    static const char *const names[][3] = {{"x"}, {"y"}, {"z"}, {"nx"}, {"ny"}, {"nz"}, {"red", "diffuse_red", "r"}, {"green", "diffuse_green", "g"},
        {"blue", "diffuse_blue", "b"}, {"alpha", "a"}, {"s", "u", "texture_u"}, {"t", "v", "texture_v"}};
    for (int i = 0; i < 12; i++) for (int j = 0; j < 3; j++) if (names[i][j] && !strcmp(w, names[i][j])) return i;
    return P_OTHER;
}

typedef struct { const unsigned char *s, *e; int text, big; Text t; } Reader;
static int ply_value(Reader *r, int type, double *v) {     /* 0 = the file ends */
    if (r->text) {
        float f;
        while (r->t.s < r->t.e && isspace((unsigned char)*r->t.s)) r->t.s++;
        if (!number(&r->t, &f)) return 0;
        *v = f;
        return 1;
    }
    {
        int size = type == 5 ? 4 : type == 9 ? 8 : abs(type);
        unsigned char x[8];
        if (r->e - r->s < size) return 0;
        for (int i = 0; i < size; i++) x[i] = r->s[r->big ? size - 1 - i : i];
        r->s += size;
        switch (type) {
        case -1: *v = (int8_t)x[0]; break;
        case 1: *v = x[0]; break;
        case -2: { int16_t q; memcpy(&q, x, 2); *v = q; break; }
        case 2: { uint16_t q; memcpy(&q, x, 2); *v = q; break; }
        case -4: { int32_t q; memcpy(&q, x, 4); *v = q; break; }
        case 4: { uint32_t q; memcpy(&q, x, 4); *v = q; break; }
        case 5: { float q; memcpy(&q, x, 4); *v = q; break; }
        default: { double q; memcpy(&q, x, 8); *v = q; }
        }
        return 1;
    }
}

static int read_ply(B *b, const unsigned char *d, size_t n) {
    Element el[16];
    int ne = 0, ok = 1, mat;
    Reader r = {0};
    Text t = {(const char *)d, (const char *)d + n};
    char w[64], texture_file[300] = "";
    const char *end = 0;
    for (size_t i = 0; i + 10 <= n && i < 65536; i++) if (!memcmp(d + i, "end_header", 10)) { end = (const char *)d + i; break; }
    if (!end) return fail(b, "The file is cut off, or it is not a PLY model.");
    t.e = end;
    next_line(&t);                                          /* "ply" */
    for (; t.s < t.e; next_line(&t)) {
        if (!word(&t, w, sizeof(w))) continue;
        if (!strcmp(w, "format")) {
            word(&t, w, sizeof(w));
            r.text = !strcmp(w, "ascii");
            r.big = !strcmp(w, "binary_big_endian");
            if (!r.text && !r.big && strcmp(w, "binary_little_endian")) return fail(b, "This kind of PLY file is not known.");
        } else if (!strcmp(w, "element")) {
            float c;
            if (ne == 16) return fail(b, "The PLY file has too many kinds of parts.");
            memset(&el[ne], 0, sizeof(el[0]));
            word(&t, el[ne].name, sizeof(el[0].name));
            if (!number(&t, &c) || c < 0 || c > 1e9) return fail(b, "A count in the PLY file is broken.");
            el[ne++].count = (uint64_t)c;
        } else if (!strcmp(w, "property") && ne) {
            Element *e = &el[ne - 1];
            Prop *p;
            if (e->np == 32) return fail(b, "A part of the PLY file has too many values.");
            p = &e->p[e->np++];
            word(&t, w, sizeof(w));
            if (!strcmp(w, "list")) {
                word(&t, w, sizeof(w)); p->count_type = ply_type(w);
                word(&t, w, sizeof(w)); p->type = ply_type(w);
                word(&t, w, sizeof(w));
                p->what = !strcmp(w, "vertex_indices") || !strcmp(w, "vertex_index") ? P_LIST : P_OTHER;
                if (!p->count_type || p->count_type == 5 || p->count_type == 9) return fail(b, "A list in the PLY file is broken.");
            } else { p->type = ply_type(w); word(&t, w, sizeof(w)); p->what = ply_what(w); p->count_type = 0; }
            if (!p->type) return fail(b, "A value in the PLY file has an unknown kind.");
        } else if (!strcmp(w, "comment") && (word(&t, w, sizeof(w)), !strcasecmp(w, "TextureFile"))) rest(&t, texture_file, sizeof(texture_file));
    }
    snprintf(b->m->format, sizeof(b->m->format), r.text ? "PLY (text)" : "PLY");
    {
        const char *body = end + 10;
        while (body < (const char *)d + n && *body != '\n') body++;
        if (body < (const char *)d + n) body++;
        r.s = (const unsigned char *)body; r.e = d + n;
        r.t = (Text){body, (const char *)d + n};
    }
    mat = material(b, 0.72f, 0.74f, 0.78f, 1, -1);
    if (texture_file[0]) {
        size_t pn;
        unsigned char *pic = side_file(b, texture_file, &pn);
        if (pic) { b->m->mats[mat].tex = picture_from(b, pic, pn); free(pic); }
        else note(b, "A picture on the model is missing.");
    }
    {
        int first_point = b->m->nv, has_normals = 0;
        for (int k = 0; k < ne && ok; k++) {
            Element *e = &el[k];
            int vertex = !strcmp(e->name, "vertex"), face = !strcmp(e->name, "face");
            int colors = 0, uv = 0, normals = 0;
            for (int i = 0; i < e->np; i++) { colors |= e->p[i].what >= P_R && e->p[i].what <= P_A; uv |= e->p[i].what == P_U; normals |= e->p[i].what == P_NX; }
            if (vertex && e->count > MOST_POINTS) return fail(b, "The model has too many points for Colibri.");
            if (vertex && ((colors && !with(b, 2)) || (uv && !with(b, 1)) || (normals && !with(b, 0)))) return 0;
            has_normals |= vertex && normals;
            for (uint64_t i = 0; i < e->count && ok; i++) {
                double v[14] = {0, 0, 0, 0, 0, 0, 255, 255, 255, 255, 0, 0, 0, 0};
                int corners[256], nc = 0, float_color = 0;
                if (!r.text && (size_t)(r.e - r.s) < (size_t)e->np) return fail(b, "The file is cut off.");
                for (int j = 0; j < e->np; j++) {
                    Prop *p = &e->p[j];
                    if (p->count_type) {
                        double c, x;
                        if (!ply_value(&r, p->count_type, &c) || c < 0 || c > 1e6) return fail(b, "The file is cut off, or a list in it is broken.");
                        for (int q = 0; q < (int)c; q++) {
                            if (!ply_value(&r, p->type, &x)) return fail(b, "The file is cut off.");
                            if (p->what == P_LIST && nc < 256) corners[nc++] = (int)x;
                        }
                    } else {
                        double x;
                        if (!ply_value(&r, p->type, &x)) return fail(b, "The file is cut off.");
                        if (p->what < P_LIST) v[p->what] = x;
                        if (p->what >= P_R && p->what <= P_A && (p->type == 5 || p->type == 9)) float_color = 1;
                    }
                }
                if (vertex) {
                    int o = point(b, (float)v[P_X], (float)v[P_Y], (float)v[P_Z]);
                    if (o < 0) return 0;
                    if (normals) set_normal(b->m, o, (float)v[P_NX], (float)v[P_NY], (float)v[P_NZ]);
                    if (uv) set_uv(b->m, o, (float)v[P_U], 1 - (float)v[P_V]);
                    if (colors) {
                        double s = float_color ? 255 : 1;
                        if (float_color && v[P_A] == 255) v[P_A] = 1;
                        b->m->col[o] = rgb_float((float)(v[P_R] * s / 255), (float)(v[P_G] * s / 255), (float)(v[P_B] * s / 255)) & 0xFFFFFFu;
                        b->m->col[o] |= (uint32_t)byte_of((float)(v[P_A] * s / 255)) << 24;
                    }
                } else if (face) {
                    for (int c = 2; c < nc && ok; c++) {
                        int a = first_point + corners[0], q = first_point + corners[c - 1], z = first_point + corners[c];
                        if (corners[0] < 0 || corners[c - 1] < 0 || corners[c] < 0) { ok = fail(b, "A face names a point that is not there."); break; }
                        ok = triangle(b, a, q, z, (uint32_t)mat | (has_normals ? 0 : FLAT));
                    }
                }
            }
        }
    }
    if (ok && !b->m->nt) return fail(b, b->m->nv ? "The model has points, but no faces (Colibri shows only faces)." : "There is no model in this file.");
    return ok;
}

/* --- glTF and GLB ------------------------------------------------------------------------------------- */
typedef struct { float m[16]; } M4;             /* by columns, like glTF */
static M4 m4_one(void) { M4 r = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}; return r; }
static M4 m4_mul(M4 a, M4 b) {
    M4 r;
    for (int c = 0; c < 4; c++) for (int w = 0; w < 4; w++) { float s = 0; for (int k = 0; k < 4; k++) s += a.m[k * 4 + w] * b.m[c * 4 + k]; r.m[c * 4 + w] = s; }
    return r;
}
static void m4_point(const M4 *a, const float *p, float *out) {
    for (int w = 0; w < 3; w++) out[w] = a->m[w] * p[0] + a->m[4 + w] * p[1] + a->m[8 + w] * p[2] + a->m[12 + w];
}
static void m3_normal(const M4 *a, const float *n, float *out) {        /* with the inverse transposed (also for squeezed models) */
    const float *m = a->m;
    float c[9] = {m[5] * m[10] - m[6] * m[9], m[6] * m[8] - m[4] * m[10], m[4] * m[9] - m[5] * m[8],
                  m[9] * m[2] - m[10] * m[1], m[10] * m[0] - m[8] * m[2], m[8] * m[1] - m[9] * m[0],
                  m[1] * m[6] - m[2] * m[5], m[2] * m[4] - m[0] * m[6], m[0] * m[5] - m[1] * m[4]};
    for (int w = 0; w < 3; w++) out[w] = c[w] * n[0] + c[3 + w] * n[1] + c[6 + w] * n[2];
}

typedef struct { const unsigned char *d; size_t n; unsigned char *own; } Buf;
typedef struct { const unsigned char *d; size_t count, stride; int comps, type, normalized; } Acc;

typedef struct {
    B *b;
    const CJson *root;
    Buf *buf;
    int nbuf, *mats, *pics, visits;
    const unsigned char *bin;
    size_t bin_n;
} G;

static int comp_size(int t) { return t == 5120 || t == 5121 ? 1 : t == 5122 || t == 5123 ? 2 : t == 5125 || t == 5126 ? 4 : 0; }

static int accessor(G *g, int index, Acc *a) {           /* 1 = fine (a->d may be 0: all values 0) */
    const CJson *x = c_json_at(c_json_get(g->root, "accessors"), index), *view;
    const char *type = c_json_text(c_json_get(x, "type"));
    double count = c_json_num(c_json_get(x, "count"), -1), at = c_json_num(c_json_get(x, "byteOffset"), 0);
    int size;
    memset(a, 0, sizeof(*a));
    if (x->type != C_JSON_OBJECT || count < 0 || count > 1e9 || at < 0) return 0;
    a->type = (int)c_json_num(c_json_get(x, "componentType"), 0);
    a->comps = !strcmp(type, "SCALAR") ? 1 : !strcmp(type, "VEC2") ? 2 : !strcmp(type, "VEC3") ? 3 : !strcmp(type, "VEC4") ? 4 : 0;
    a->normalized = c_json_get(x, "normalized")->type == C_JSON_TRUE;
    a->count = (size_t)count;
    if (!(size = comp_size(a->type)) || !a->comps) return 0;
    view = c_json_at(c_json_get(g->root, "bufferViews"), (int)c_json_num(c_json_get(x, "bufferView"), -1));
    if (view->type != C_JSON_OBJECT) return c_json_get(x, "bufferView")->type == C_JSON_NONE;     /* none: all 0 */
    {
        double buf = c_json_num(c_json_get(view, "buffer"), -1), off = c_json_num(c_json_get(view, "byteOffset"), 0), len = c_json_num(c_json_get(view, "byteLength"), -1);
        double stride = c_json_num(c_json_get(view, "byteStride"), 0), each = (double)size * a->comps;
        if (buf < 0 || buf >= g->nbuf || !g->buf[(int)buf].d || off < 0 || len < 0 || off + len > (double)g->buf[(int)buf].n) return 0;
        if (stride != 0 && (stride < each || stride > 252)) return 0;
        a->stride = (size_t)(stride ? stride : each);
        if (a->count && at + (double)(a->count - 1) * (double)a->stride + each > len) return 0;
        a->d = g->buf[(int)buf].d + (size_t)off + (size_t)at;
    }
    return 1;
}
static float acc_get(const Acc *a, size_t i, int c) {
    const unsigned char *p;
    if (!a->d || i >= a->count || c >= a->comps) return 0;
    p = a->d + i * a->stride + (size_t)c * (size_t)comp_size(a->type);
    switch (a->type) {
    case 5120: return a->normalized ? fmaxf((int8_t)p[0] / 127.0f, -1) : (int8_t)p[0];
    case 5121: return a->normalized ? p[0] / 255.0f : p[0];
    case 5122: { int16_t v; memcpy(&v, p, 2); return a->normalized ? fmaxf(v / 32767.0f, -1) : v; }
    case 5123: { uint16_t v; memcpy(&v, p, 2); return a->normalized ? v / 65535.0f : v; }
    case 5125: { uint32_t v; memcpy(&v, p, 4); return (float)v; }
    default: { float v; memcpy(&v, p, 4); return v; }
    }
}
static uint32_t acc_index(const Acc *a, size_t i) {
    const unsigned char *p;
    if (!a->d || i >= a->count) return 0xFFFFFFFFu;
    p = a->d + i * a->stride;
    if (a->type == 5121) return p[0];
    if (a->type == 5123) { uint16_t v; memcpy(&v, p, 2); return v; }
    if (a->type == 5125) { uint32_t v; memcpy(&v, p, 4); return v; }
    return 0xFFFFFFFFu;
}

static int gltf_picture(G *g, int image) {
    const CJson *im = c_json_at(c_json_get(g->root, "images"), image);
    const char *uri;
    int n = c_json_count(c_json_get(g->root, "images"));
    if (image < 0 || image >= n || im->type != C_JSON_OBJECT) return -1;
    if (g->pics[image] != -2) return g->pics[image];
    g->pics[image] = -1;
    uri = c_json_text(c_json_get(im, "uri"));
    if (*uri) {
        const char *comma = strchr(uri, ',');
        size_t pn;
        unsigned char *pic;
        if (!strncmp(uri, "data:", 5)) pic = comma ? c_base64_decode(comma + 1, strlen(comma + 1), &pn) : 0;
        else pic = side_file(g->b, uri, &pn);
        if (!pic) { note(g->b, "A picture on the model is missing."); return -1; }
        g->pics[image] = picture_from(g->b, pic, pn);
        free(pic);
    } else {
        const CJson *view = c_json_at(c_json_get(g->root, "bufferViews"), (int)c_json_num(c_json_get(im, "bufferView"), -1));
        double buf = c_json_num(c_json_get(view, "buffer"), -1), off = c_json_num(c_json_get(view, "byteOffset"), 0), len = c_json_num(c_json_get(view, "byteLength"), -1);
        if (buf >= 0 && buf < g->nbuf && g->buf[(int)buf].d && off >= 0 && len >= 0 && off + len <= (double)g->buf[(int)buf].n)
            g->pics[image] = picture_from(g->b, g->buf[(int)buf].d + (size_t)off, (size_t)len);
    }
    return g->pics[image];
}

static int gltf_material(G *g, int index) {
    const CJson *mats = c_json_get(g->root, "materials"), *m = c_json_at(mats, index), *pbr = c_json_get(m, "pbrMetallicRoughness"), *f = c_json_get(pbr, "baseColorFactor");
    int count = c_json_count(mats), tex = -1;
    if (index < 0 || index >= count) index = count;         /* (the last place: the plain one) */
    if (g->mats[index] != -2) return g->mats[index];
    if (index < count) {
        const CJson *bt = c_json_get(pbr, "baseColorTexture");
        if (bt->type == C_JSON_OBJECT) {
            const CJson *tx = c_json_at(c_json_get(g->root, "textures"), (int)c_json_num(c_json_get(bt, "index"), -1));
            tex = gltf_picture(g, (int)c_json_num(c_json_get(tx, "source"), -1));
        }
    }
    g->mats[index] = material(g->b, (float)c_json_num(c_json_at(f, 0), 1), (float)c_json_num(c_json_at(f, 1), 1), (float)c_json_num(c_json_at(f, 2), 1),
                              (float)c_json_num(c_json_at(f, 3), 1), tex);
    if (index == count && !c_json_count(f)) { Mat *q = &g->b->m->mats[g->mats[index]]; q->r = q->g = q->b = 0.75f; }
    return g->mats[index];
}

static int gltf_mesh(G *g, int index, const M4 *at) {
    const CJson *prims = c_json_get(c_json_at(c_json_get(g->root, "meshes"), index), "primitives");
    for (int p = 0; p < c_json_count(prims); p++) {
        const CJson *pr = c_json_at(prims, p), *at_ = c_json_get(pr, "attributes");
        int mode = (int)c_json_num(c_json_get(pr, "mode"), 4), first = g->b->m->nv, mat;
        Acc pos, nor, uv, col, idx;
        size_t corners;
        int has_n, has_uv, has_c, has_i;
        if (c_json_get(c_json_get(pr, "extensions"), "KHR_draco_mesh_compression")->type != C_JSON_NONE) { note(g->b, "Parts packed with Draco are not shown (Colibri cannot unpack them yet)."); continue; }
        if (mode < 4 || mode > 6) { note(g->b, "Lines and single points of the model are not shown."); continue; }
        if (!accessor(g, (int)c_json_num(c_json_get(at_, "POSITION"), -1), &pos) || !pos.d || pos.comps != 3) { note(g->b, "A part of the model is damaged and left out."); continue; }
        has_n = accessor(g, (int)c_json_num(c_json_get(at_, "NORMAL"), -1), &nor) && nor.d && nor.comps == 3;
        has_uv = accessor(g, (int)c_json_num(c_json_get(at_, "TEXCOORD_0"), -1), &uv) && uv.d && uv.comps == 2;
        has_c = accessor(g, (int)c_json_num(c_json_get(at_, "COLOR_0"), -1), &col) && col.d && col.comps >= 3;
        has_i = c_json_get(pr, "indices")->type != C_JSON_NONE;
        if (has_i && (!accessor(g, (int)c_json_num(c_json_get(pr, "indices"), -1), &idx) || idx.comps != 1)) { note(g->b, "A part of the model is damaged and left out."); continue; }
        if (pos.count > MOST_POINTS || g->b->m->nv + (double)pos.count > MOST_POINTS) return fail(g->b, "The model has too many points for Colibri.");
        if ((has_n && !with(g->b, 0)) || (has_uv && !with(g->b, 1)) || (has_c && !with(g->b, 2))) return 0;
        mat = gltf_material(g, (int)c_json_num(c_json_get(pr, "material"), -1));
        for (size_t i = 0; i < pos.count; i++) {
            float p3[3] = {acc_get(&pos, i, 0), acc_get(&pos, i, 1), acc_get(&pos, i, 2)}, w[3];
            int o;
            m4_point(at, p3, w);
            if ((o = point(g->b, w[0], w[1], w[2])) < 0) return 0;
            if (has_n) { float n3[3] = {acc_get(&nor, i, 0), acc_get(&nor, i, 1), acc_get(&nor, i, 2)}; m3_normal(at, n3, w); set_normal(g->b->m, o, w[0], w[1], w[2]); }
            if (has_uv) set_uv(g->b->m, o, acc_get(&uv, i, 0), acc_get(&uv, i, 1));
            if (has_c) g->b->m->col[o] = (rgb_float(acc_get(&col, i, 0), acc_get(&col, i, 1), acc_get(&col, i, 2)) & 0xFFFFFFu) |
                                         (uint32_t)(col.comps == 4 ? byte_of(acc_get(&col, i, 3)) : 255) << 24;
        }
        corners = has_i ? idx.count : pos.count;
        {
            uint32_t flag = has_n ? 0 : FLAT, a, c, d;
            for (size_t k = 0; k + 2 < corners; k += mode == 4 ? 3 : 1) {
                size_t i0 = mode == 6 ? 0 : k, i1 = k + 1, i2 = k + 2;
                if (mode == 5 && (k & 1)) { size_t s = i1; i1 = i2; i2 = s; }     /* (a strip turns every second one) */
                a = has_i ? acc_index(&idx, i0) : (uint32_t)i0;
                c = has_i ? acc_index(&idx, i1) : (uint32_t)i1;
                d = has_i ? acc_index(&idx, i2) : (uint32_t)i2;
                if (a >= pos.count || c >= pos.count || d >= pos.count) return fail(g->b, "A triangle names a point that is not there.");
                if (a == c || c == d || a == d) continue;
                if (!triangle(g->b, first + (int)a, first + (int)c, first + (int)d, (uint32_t)mat | flag)) return 0;
            }
        }
        g->b->m->parts++;
    }
    return 1;
}

static int gltf_node(G *g, int index, M4 at, int depth) {
    const CJson *nd = c_json_at(c_json_get(g->root, "nodes"), index), *mx = c_json_get(nd, "matrix"), *kids;
    if (nd->type != C_JSON_OBJECT || depth > 32 || ++g->visits > 100000) return 1;          /* (a loop, or meant to make us work for ever) */
    if (c_json_count(mx) == 16) { M4 m; for (int i = 0; i < 16; i++) m.m[i] = (float)c_json_num(c_json_at(mx, i), 0); at = m4_mul(at, m); }
    else {
        const CJson *t = c_json_get(nd, "translation"), *r = c_json_get(nd, "rotation"), *s = c_json_get(nd, "scale");
        float x = (float)c_json_num(c_json_at(r, 0), 0), y = (float)c_json_num(c_json_at(r, 1), 0), z = (float)c_json_num(c_json_at(r, 2), 0), w = (float)c_json_num(c_json_at(r, 3), 1);
        float sx = (float)c_json_num(c_json_at(s, 0), 1), sy = (float)c_json_num(c_json_at(s, 1), 1), sz = (float)c_json_num(c_json_at(s, 2), 1);
        M4 m = {{(1 - 2 * (y * y + z * z)) * sx, (2 * (x * y + z * w)) * sx, (2 * (x * z - y * w)) * sx, 0,
                 (2 * (x * y - z * w)) * sy, (1 - 2 * (x * x + z * z)) * sy, (2 * (y * z + x * w)) * sy, 0,
                 (2 * (x * z + y * w)) * sz, (2 * (y * z - x * w)) * sz, (1 - 2 * (x * x + y * y)) * sz, 0,
                 (float)c_json_num(c_json_at(t, 0), 0), (float)c_json_num(c_json_at(t, 1), 0), (float)c_json_num(c_json_at(t, 2), 0), 1}};
        at = m4_mul(at, m);
    }
    if (c_json_get(nd, "mesh")->type == C_JSON_NUMBER && !gltf_mesh(g, (int)c_json_num(c_json_get(nd, "mesh"), -1), &at)) return 0;
    kids = c_json_get(nd, "children");
    for (int i = 0; i < c_json_count(kids); i++) if (!gltf_node(g, (int)c_json_num(c_json_at(kids, i), -1), at, depth + 1)) return 0;
    return 1;
}

static int read_gltf(B *b, const unsigned char *d, size_t n) {
    const unsigned char *json = d, *bin = 0;
    size_t json_n = n, bin_n = 0;
    char why[120];
    CJson *root;
    G g;
    int ok = 1, glb = n >= 12 && !memcmp(d, "glTF", 4);
    memset(&g, 0, sizeof(g));
    g.b = b;
    if (glb) {                                              /* GLB: a head, then the JSON and its data in pieces */
        size_t at = 12;
        json = 0;
        while (at + 8 <= n) {
            uint32_t len = (uint32_t)d[at] | (uint32_t)d[at + 1] << 8 | (uint32_t)d[at + 2] << 16 | (uint32_t)d[at + 3] << 24;
            if (len > n - at - 8) return fail(b, "The file is cut off.");
            if (!memcmp(d + at + 4, "JSON", 4) && !json) { json = d + at + 8; json_n = len; }
            else if (!memcmp(d + at + 4, "BIN\0", 4) && !bin) { bin = d + at + 8; bin_n = len; }
            at += 8 + len;
        }
        if (!json) return fail(b, "The file is cut off, or it is not a GLB model.");
    }
    snprintf(b->m->format, sizeof(b->m->format), glb ? "glTF (GLB)" : "glTF");
    snprintf(b->m->units, sizeof(b->m->units), "m");
    if (!(root = c_json_parse((const char *)json, json_n, why, sizeof(why)))) return fail(b, "The description of the model is broken (JSON).");
    g.root = root;
    {
        const CJson *version = c_json_get(c_json_get(root, "asset"), "version"), *req = c_json_get(root, "extensionsRequired");
        if (c_json_text(version)[0] == '1') { c_json_free(root); return fail(b, "This is a glTF 1.0 model; Colibri reads glTF 2.0."); }
        for (int i = 0; i < c_json_count(req); i++) {
            const char *e = c_json_text(c_json_at(req, i));
            if (!strcmp(e, "KHR_draco_mesh_compression") || !strcmp(e, "EXT_meshopt_compression")) note(b, "The model is packed in a way Colibri cannot unpack yet: parts may be missing.");
        }
    }
    g.nbuf = c_json_count(c_json_get(root, "buffers"));
    g.buf = calloc((size_t)g.nbuf + 1, sizeof(Buf));
    g.mats = malloc(((size_t)c_json_count(c_json_get(root, "materials")) + 1) * sizeof(int));
    g.pics = malloc(((size_t)c_json_count(c_json_get(root, "images")) + 1) * sizeof(int));
    if (!g.buf || !g.mats || !g.pics) { ok = fail(b, "There is not enough memory for this model."); goto done; }
    for (int i = 0; i <= c_json_count(c_json_get(root, "materials")); i++) g.mats[i] = -2;
    for (int i = 0; i <= c_json_count(c_json_get(root, "images")); i++) g.pics[i] = -2;
    for (int i = 0; i < g.nbuf; i++) {
        const CJson *bf = c_json_at(c_json_get(root, "buffers"), i);
        const char *uri = c_json_text(c_json_get(bf, "uri"));
        double len = c_json_num(c_json_get(bf, "byteLength"), 0);
        size_t got = 0;
        if (!*uri) { if (i == 0 && bin) { g.buf[i].d = bin; g.buf[i].n = bin_n; } }
        else {
            const char *comma = strchr(uri, ',');
            g.buf[i].own = !strncmp(uri, "data:", 5) ? (comma ? c_base64_decode(comma + 1, strlen(comma + 1), &got) : 0) : side_file(b, uri, &got);
            if (!g.buf[i].own) note(b, "A file with the model's data is missing.");
            g.buf[i].d = g.buf[i].own;
            g.buf[i].n = got;
        }
        if (g.buf[i].d && len > 0 && len < (double)g.buf[i].n) g.buf[i].n = (size_t)len;
    }
    {
        const CJson *scenes = c_json_get(root, "scenes"), *sc = c_json_at(scenes, (int)c_json_num(c_json_get(root, "scene"), 0)), *nodes = c_json_get(sc, "nodes");
        if (sc->type == C_JSON_OBJECT) for (int i = 0; i < c_json_count(nodes) && ok; i++) ok = gltf_node(&g, (int)c_json_num(c_json_at(nodes, i), -1), m4_one(), 0);
        else for (int i = 0; i < c_json_count(c_json_get(root, "meshes")) && ok; i++) { M4 one = m4_one(); ok = gltf_mesh(&g, i, &one); }      /* (no scene: all meshes) */
    }
done:
    for (int i = 0; g.buf && i < g.nbuf; i++) free(g.buf[i].own);
    free(g.buf); free(g.mats); free(g.pics);
    c_json_free(root);
    if (ok && !b->m->nt) return fail(b, b->m->note[0] ? b->m->note : "There is no model in this file.");
    return ok;
}

/* --- 3MF (a ZIP with XML inside) -------------------------------------------------------------------- */
typedef struct { int file, id, n; uint32_t *c; } Group3;            /* colours: basematerials, colorgroup */
typedef struct { int file, obj; char path[160]; float m[12]; } Comp3;
typedef struct {
    int file, id, pid, pindex, nv, nt, nc;
    float *v;
    uint32_t *t;                        /* 3 points, 3 colours (0 = the object's) per triangle */
    Comp3 *comp;
} Obj3;
typedef struct {
    B *b;
    CZip *zip;
    char files[64][160];
    int nfiles;
    Obj3 *obj;
    int nobj, cap_obj;
    Group3 *grp;
    int ngrp, cap_grp;
    int instances;
} T;

static uint32_t hex_color(const char *s) { uint32_t c; return c_color_hex(s, &c) ? c : 0xFFC0C4CCu; }    /* (none: grey) */
static void transform_of(const char *s, float *m) {
    static const float one[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    const char *e = s + strlen(s);
    memcpy(m, one, sizeof(one));
    for (int i = 0; i < 12; i++) {
        const char *after;
        while (s < e && isspace((unsigned char)*s)) s++;
        m[i] = (float)c_number_read(s, e, &after);
        if (after == s || !isfinite(m[i])) { memcpy(m, one, sizeof(one)); return; }
        s = after;
    }
}
static void transform_mul(const float *a, const float *b, float *out) {  /* first a, then b (rows: p' = p * M) */
    float r[12];
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) r[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j];
    for (int j = 0; j < 3; j++) r[9 + j] = a[9] * b[j] + a[10] * b[3 + j] + a[11] * b[6 + j] + b[9 + j];
    memcpy(out, r, sizeof(r));
}

static int t3_file(T *t, const char *path) {               /* read one model file of the ZIP (once): its objects and colours */
    char why[120], a[160], v[64];
    size_t n;
    unsigned char *d;
    int file, k, in_obj = -1, in_grp = -1;
    CXml x;
    while (*path == '/') path++;
    for (int i = 0; i < t->nfiles; i++) if (!strcmp(t->files[i], path)) return i;
    if (t->nfiles == 64) return -1;
    k = c_zip_find(t->zip, path);
    if (k < 0 || !(d = c_zip_read(t->zip, k, MOST_FILE, &n, why, sizeof(why)))) { note(t->b, "A part of the 3MF file is missing or damaged."); return -1; }
    file = t->nfiles++;
    snprintf(t->files[file], sizeof(t->files[0]), "%s", path);
    c_xml_start(&x, (const char *)d, n);
    while ((k = c_xml_next(&x)) != C_XML_END && !t->b->why) {
        if (k != C_XML_TAG) continue;
        if (x.closing) {
            if (!strcmp(x.local, "object")) in_obj = -1;
            if (!strcmp(x.local, "basematerials") || !strcmp(x.local, "colorgroup")) in_grp = -1;
            continue;
        }
        if (!strcmp(x.local, "model") && !file && c_xml_attr(&x, "unit", v, sizeof(v)))
            snprintf(t->b->m->units, sizeof(t->b->m->units), "%s", !strcmp(v, "millimeter") ? "mm" : !strcmp(v, "centimeter") ? "cm" : !strcmp(v, "meter") ? "m" :
                     !strcmp(v, "inch") ? "in" : !strcmp(v, "foot") ? "ft" : !strcmp(v, "micron") ? "\xC2\xB5m" : "");
        else if (!strcmp(x.local, "object")) {
            Obj3 *o;
            if (!grow((void **)&t->obj, &t->cap_obj, t->nobj + 1, sizeof(Obj3), 100000)) { fail(t->b, "The 3MF file has too many objects."); break; }
            o = &t->obj[in_obj = t->nobj++];
            memset(o, 0, sizeof(*o));
            o->file = file;
            o->id = c_xml_attr(&x, "id", v, sizeof(v)) ? atoi(v) : -1;
            o->pid = c_xml_attr(&x, "pid", v, sizeof(v)) ? atoi(v) : -1;
            o->pindex = c_xml_attr(&x, "pindex", v, sizeof(v)) ? atoi(v) : 0;
            if (x.empty) in_obj = -1;
        } else if (!strcmp(x.local, "vertex") && in_obj >= 0) {
            Obj3 *o = &t->obj[in_obj];
            int cap = o->nv;
            float p[3] = {0, 0, 0};
            if (t->b->m->nv + (double)o->nv >= MOST_POINTS) { fail(t->b, "The model has too many points for Colibri."); break; }
            if (!grow((void **)&o->v, &cap, o->nv + 1, 12, MOST_POINTS)) { fail(t->b, "There is not enough memory for this model."); break; }
            if (c_xml_attr(&x, "x", v, sizeof(v))) p[0] = (float)atof(v);
            if (c_xml_attr(&x, "y", v, sizeof(v))) p[1] = (float)atof(v);
            if (c_xml_attr(&x, "z", v, sizeof(v))) p[2] = (float)atof(v);
            memcpy(o->v + 3 * o->nv++, p, 12);
        } else if (!strcmp(x.local, "triangle") && in_obj >= 0) {
            Obj3 *o = &t->obj[in_obj];
            int cap = o->nt, pid = c_xml_attr(&x, "pid", v, sizeof(v)) ? atoi(v) : -1, p[3] = {-1, -1, -1};
            uint32_t *q;
            static const char *const vn[3] = {"v1", "v2", "v3"}, *const pn[3] = {"p1", "p2", "p3"};
            if (t->b->m->nt + (double)o->nt >= MOST_TRIANGLES) { fail(t->b, "The model has too many triangles for Colibri."); break; }
            if (!grow((void **)&o->t, &cap, o->nt + 1, 24, MOST_TRIANGLES)) { fail(t->b, "There is not enough memory for this model."); break; }
            q = o->t + 6 * o->nt++;
            for (int i = 0; i < 3; i++) { q[i] = c_xml_attr(&x, vn[i], v, sizeof(v)) ? (uint32_t)atoi(v) : 0xFFFFFFFFu; if (c_xml_attr(&x, pn[i], v, sizeof(v))) p[i] = atoi(v); }
            if (p[1] < 0) p[1] = p[0];
            if (p[2] < 0) p[2] = p[0];
            for (int i = 0; i < 3; i++) {                   /* the colour now: the groups are always before the objects */
                int g_pid = pid >= 0 ? pid : o->pid, idx = p[i] >= 0 ? p[i] : o->pindex;
                q[3 + i] = 0;
                for (int g = 0; g < t->ngrp && g_pid >= 0; g++)
                    if (t->grp[g].file == file && t->grp[g].id == g_pid) { if (idx >= 0 && idx < t->grp[g].n) q[3 + i] = t->grp[g].c[idx]; break; }
            }
        } else if (!strcmp(x.local, "component") && in_obj >= 0) {
            Obj3 *o = &t->obj[in_obj];
            int cap = o->nc;
            Comp3 *c;
            if (!grow((void **)&o->comp, &cap, o->nc + 1, sizeof(Comp3), 100000)) break;
            c = &o->comp[o->nc++];
            memset(c, 0, sizeof(*c));
            c->file = file;
            c->obj = c_xml_attr(&x, "objectid", v, sizeof(v)) ? atoi(v) : -1;
            if (c_xml_attr(&x, "p:path", c->path, sizeof(c->path)) || c_xml_attr(&x, "path", c->path, sizeof(c->path))) {}
            transform_of(c_xml_attr(&x, "transform", a, sizeof(a)) ? a : "", c->m);
        } else if (!strcmp(x.local, "basematerials") || !strcmp(x.local, "colorgroup")) {
            Group3 *g;
            if (!grow((void **)&t->grp, &t->cap_grp, t->ngrp + 1, sizeof(Group3), 100000)) break;
            g = &t->grp[in_grp = t->ngrp++];
            memset(g, 0, sizeof(*g));
            g->file = file;
            g->id = c_xml_attr(&x, "id", v, sizeof(v)) ? atoi(v) : -1;
            if (x.empty) in_grp = -1;
        } else if ((!strcmp(x.local, "base") || !strcmp(x.local, "color")) && in_grp >= 0) {
            Group3 *g = &t->grp[in_grp];
            int cap = g->n;
            if (!grow((void **)&g->c, &cap, g->n + 1, 4, 1000000)) break;
            g->c[g->n++] = hex_color(c_xml_attr(&x, "displaycolor", v, sizeof(v)) || c_xml_attr(&x, "color", v, sizeof(v)) ? v : "");
        } else if (!strcmp(x.local, "texture2dgroup")) note(t->b, "Pictures on the model are not shown yet.");
    }
    free(d);
    return file;
}

static int t3_find(T *t, int file, int id) { for (int i = 0; i < t->nobj; i++) if (t->obj[i].file == file && t->obj[i].id == id) return i; return -1; }

static int t3_add(T *t, int index, const float *m, int depth) {    /* one object, where the build puts it */
    Obj3 *o = &t->obj[index];
    int first = t->b->m->nv, colored = 0, mat;
    if (depth > 16 || ++t->instances > 1000000) return 1;
    for (int i = 0; i < t->obj[index].nc; i++) {
        Comp3 c = t->obj[index].comp[i];                /* (a copy: t3_file may move the objects) */
        int file = c.path[0] ? t3_file(t, c.path) : c.file, k;
        float mm[12];
        if (file < 0 || (k = t3_find(t, file, c.obj)) < 0 || k == index) continue;
        transform_mul(c.m, m, mm);
        if (!t3_add(t, k, mm, depth + 1)) return 0;
    }
    o = &t->obj[index];
    if (!o->nt) return 1;
    for (int i = 0; i < o->nt && !colored; i++) colored = o->t[6 * i + 3] || o->t[6 * i + 4] || o->t[6 * i + 5];
    if (colored && !with(t->b, 2)) return 0;
    mat = material(t->b, colored ? 1 : 0.72f, colored ? 1 : 0.74f, colored ? 1 : 0.78f, 1, -1);
    if (!colored)
        for (int i = 0; i < o->nv; i++) {
            const float *p = o->v + 3 * i;
            float x = p[0] * m[0] + p[1] * m[3] + p[2] * m[6] + m[9], y = p[0] * m[1] + p[1] * m[4] + p[2] * m[7] + m[10], z = p[0] * m[2] + p[1] * m[5] + p[2] * m[8] + m[11];
            if (point(t->b, x, z, -y) < 0) return 0;                        /* Z up -> Y up */
        }
    for (int i = 0; i < o->nt; i++) {
        uint32_t *q = o->t + 6 * i;
        int c[3];
        if (q[0] >= (uint32_t)o->nv || q[1] >= (uint32_t)o->nv || q[2] >= (uint32_t)o->nv) return fail(t->b, "A triangle names a point that is not there.");
        if (colored)                                    /* own points per triangle: each corner its colour */
            for (int k = 0; k < 3; k++) {
                const float *p = o->v + 3 * q[k];
                float x = p[0] * m[0] + p[1] * m[3] + p[2] * m[6] + m[9], y = p[0] * m[1] + p[1] * m[4] + p[2] * m[7] + m[10], z = p[0] * m[2] + p[1] * m[5] + p[2] * m[8] + m[11];
                if ((c[k] = point(t->b, x, z, -y)) < 0) return 0;
                t->b->m->col[c[k]] = q[3 + k] ? q[3 + k] : 0xFFB8BCC6u;
            }
        else for (int k = 0; k < 3; k++) c[k] = first + (int)q[k];
        if (!triangle(t->b, c[0], c[1], c[2], (uint32_t)mat | FLAT)) return 0;
    }
    t->b->m->parts++;
    return 1;
}

static int read_3mf(B *b, const unsigned char *d, size_t n) {
    T t;
    char why[120], root[160] = "3D/3dmodel.model", v[200];
    int ok = 1, file;
    memset(&t, 0, sizeof(t));
    t.b = b;
    snprintf(b->m->format, sizeof(b->m->format), "3MF");
    snprintf(b->m->units, sizeof(b->m->units), "mm");
    if (!(t.zip = c_zip_open(d, n, why, sizeof(why)))) return fail(b, "The 3MF file is damaged (it is no whole ZIP).");
    {
        int k = c_zip_find(t.zip, "_rels/.rels");
        size_t rn;
        unsigned char *rels = k >= 0 ? c_zip_read(t.zip, k, 1 << 20, &rn, why, sizeof(why)) : 0;
        CXml x;
        if (rels) {
            c_xml_start(&x, (const char *)rels, rn);
            while ((k = c_xml_next(&x)) != C_XML_END)
                if (k == C_XML_TAG && !strcmp(x.local, "Relationship") && c_xml_attr(&x, "Type", v, sizeof(v)) && strstr(v, "3dmodel") && c_xml_attr(&x, "Target", v, sizeof(v))) {
                    snprintf(root, sizeof(root), "%s", v);
                    break;
                }
            free(rels);
        }
    }
    file = t3_file(&t, root);
    if (file < 0 && !b->why) ok = fail(b, "The 3MF file has no model in it.");
    if (ok && !b->why) {                                /* the build: which objects, where */
        size_t mn;
        int k = c_zip_find(t.zip, root), items = 0;
        unsigned char *md = k >= 0 ? c_zip_read(t.zip, k, MOST_FILE, &mn, why, sizeof(why)) : 0;
        CXml x;
        if (md) {
            c_xml_start(&x, (const char *)md, mn);
            while ((k = c_xml_next(&x)) != C_XML_END && ok)
                if (k == C_XML_TAG && !x.closing && !strcmp(x.local, "item") && c_xml_attr(&x, "objectid", v, sizeof(v))) {
                    float m[12];
                    char path[160] = "";
                    int f = c_xml_attr(&x, "p:path", path, sizeof(path)) && path[0] ? t3_file(&t, path) : file, o = f >= 0 ? t3_find(&t, f, atoi(v)) : -1;
                    char tr[300];
                    transform_of(c_xml_attr(&x, "transform", tr, sizeof(tr)) ? tr : "", m);
                    if (o >= 0) { ok = t3_add(&t, o, m, 0); items++; }
                }
            free(md);
        }
        if (!items) for (int i = 0; i < t.nobj && ok; i++) if (t.obj[i].file == file) { float m[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}; ok = t3_add(&t, i, m, 0); }
    }
    for (int i = 0; i < t.nobj; i++) { free(t.obj[i].v); free(t.obj[i].t); free(t.obj[i].comp); }
    for (int i = 0; i < t.ngrp; i++) free(t.grp[i].c);
    free(t.obj); free(t.grp);
    c_zip_close(t.zip);
    if (b->why) return 0;
    if (ok && !b->m->nt) return fail(b, "There is no model in this file.");
    return ok;
}

/* --- Opening ------------------------------------------------------------------------------------------- */
static const char *ending(const char *name) { const char *d = name ? strrchr(name, '.') : 0; return d && !strchr(d, '/') ? d + 1 : ""; }

CModel *c_model_load(const unsigned char *d, size_t n, const char *name, const char *folder, char *why, int max) {
    CModel *m = calloc(1, sizeof(CModel));
    B b = {m, 0, folder};
    const char *e = ending(name);
    int ok;
    if (!m) { if (why && max > 0) snprintf(why, (size_t)max, "There is not enough memory for this model."); return 0; }
    if (n >= 4 && !memcmp(d, "glTF", 4)) ok = read_gltf(&b, d, n);
    else if (n >= 4 && !memcmp(d, "PK\3\4", 4)) ok = read_3mf(&b, d, n);
    else if (n >= 4 && !memcmp(d, "ply", 3) && (d[3] == '\n' || d[3] == '\r')) ok = read_ply(&b, d, n);
    else if (!strcasecmp(e, "gltf") || (n && d[0] == '{')) ok = read_gltf(&b, d, n);
    else if (!strcasecmp(e, "obj")) ok = read_obj(&b, d, n);
    else if (!strcasecmp(e, "stl") || (n >= 84 && 84 + 50 * (uint64_t)(d[80] | d[81] << 8 | d[82] << 16 | (uint32_t)d[83] << 24) == n)) ok = read_stl(&b, d, n);
    else if (n >= 5 && !strncasecmp((const char *)d, "solid", 5)) ok = read_stl(&b, d, n);
    else ok = read_obj(&b, d, n);
    if (!ok || !m->nt) {
        if (why && max > 0) snprintf(why, (size_t)max, "%s", b.why ? b.why : "There is no model in this file.");
        c_model_free(m);
        return 0;
    }
    for (int k = 0; k < 3; k++) { m->lo[k] = INFINITY; m->hi[k] = -INFINITY; }
    for (int t = 0; t < 3 * m->nt; t++) {                   /* (only the points that are used) */
        const float *p = m->pos + 3 * m->tri[t];
        for (int k = 0; k < 3; k++) { if (p[k] < m->lo[k]) m->lo[k] = p[k]; if (p[k] > m->hi[k]) m->hi[k] = p[k]; }
    }
    if (!m->parts) m->parts = 1;
    {   /* faces without normals look round where they meet at a small angle (made below, smooth_or_flat) */
        int flat = 0;
        for (int t = 0; t < m->nt && !flat; t++) flat = (m->mat[t] & FLAT) != 0;
        if (flat && (m->smooth = calloc((size_t)m->nv, 12)))
            for (int t = 0; t < m->nt; t++) {
                const uint32_t *k = m->tri + 3 * t;
                const float *a = m->pos + 3 * k[0], *b = m->pos + 3 * k[1], *c = m->pos + 3 * k[2];
                float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                float n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};      /* (as long as the face is big) */
                if (!(m->mat[t] & FLAT) || !isfinite(n[0] + n[1] + n[2])) continue;
                for (int j = 0; j < 3; j++) for (int q = 0; q < 3; q++) m->smooth[3 * k[j] + q] += n[q];
            }
    }
    return m;
}

CModel *c_model_open(const char *path, char *why, int max) {
    char folder[512];
    size_t n;
    unsigned char *d = c_file_load(path, MOST_FILE, &n, 0);
    CModel *m;
    if (!d) { if (why && max > 0) snprintf(why, (size_t)max, "The file cannot be read, or it is too big for the memory."); return 0; }
    c_path_folder(path, folder, sizeof(folder));
    m = c_model_load(d, n, path, folder, why, max);
    free(d);
    return m;
}

void c_model_free(CModel *m) {
    if (!m) return;
    for (int i = 0; i < m->ntex; i++) free(m->tex[i].px);
    free(m->pos); free(m->nor); free(m->smooth); free(m->uv); free(m->col); free(m->tri); free(m->mat); free(m->mats); free(m->tex);
    free(m->scr); free(m->depth); free(m->color);
    free(m);
}

void c_model_info(const CModel *m, CModelInfo *i) {
    memset(i, 0, sizeof(*i));
    i->points = m->nv;
    i->triangles = m->nt;
    i->parts = m->parts;
    i->pictures = m->ntex;
    for (int k = 0; k < 3; k++) i->size[k] = m->hi[k] - m->lo[k];
    snprintf(i->format, sizeof(i->format), "%s", m->format);
    snprintf(i->units, sizeof(i->units), "%s", m->units);
    snprintf(i->note, sizeof(i->note), "%s", m->note);
}

/* --- Drawing ------------------------------------------------------------------------------------------- */
#define FOV 0.6f                        /* tan of half the angle of view (about 62 degrees in all) */

static float radius(const CModel *m) {
    float dx = m->hi[0] - m->lo[0], dy = m->hi[1] - m->lo[1], dz = m->hi[2] - m->lo[2], r = 0.5f * sqrtf(dx * dx + dy * dy + dz * dz);
    return r > 1e-20f && isfinite(r) ? r : 1;
}

void c_model_view_fit(const CModel *m, CModelView *v) {
    v->turn = -0.6f;
    v->tilt = 0.42f;
    v->x = v->y = 0;
    v->distance = radius(m) / FOV * 1.25f;
}

typedef struct { float x, y, z, r, g, b, u, v; } V;     /* camera space (z: in front, > 0) and what goes with it */
typedef struct {
    float *depth;
    uint32_t *color;
    int w, h;
    float f;                            /* camera -> buffer pixels */
    const Tex *tex;
} R;

static uint32_t sample(const Tex *t, float u, float v) {
    int x, y;
    u -= floorf(u); v -= floorf(v);
    x = (int)(u * t->w); y = (int)(v * t->h);
    if (x >= t->w) x = t->w - 1;
    if (y >= t->h) y = t->h - 1;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    return t->px[(size_t)y * t->w + x];
}

static void fill(R *r, const V *a, const V *b, const V *c) {
    float ax = r->w * 0.5f + r->f * a->x / a->z, ay = r->h * 0.5f - r->f * a->y / a->z;
    float bx = r->w * 0.5f + r->f * b->x / b->z, by = r->h * 0.5f - r->f * b->y / b->z;
    float cx = r->w * 0.5f + r->f * c->x / c->z, cy = r->h * 0.5f - r->f * c->y / c->z;
    float area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax), ia, iz[3];
    float k[3][5];                                      /* per corner, divided by z: r, g, b, u, v */
    int x0, x1, y0, y1;
    const V *p[3] = {a, b, c};
    if (!(fabsf(area) > 1e-9f) || !isfinite(area)) return;
    ia = 1 / area;
    x0 = (int)floorf(fmaxf(fminf(ax, fminf(bx, cx)), -1)); x1 = (int)ceilf(fminf(fmaxf(ax, fmaxf(bx, cx)), (float)r->w + 1));     /* (far outside: a huge number) */
    y0 = (int)floorf(fmaxf(fminf(ay, fminf(by, cy)), -1)); y1 = (int)ceilf(fminf(fmaxf(ay, fmaxf(by, cy)), (float)r->h + 1));
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > r->w) x1 = r->w;
    if (y1 > r->h) y1 = r->h;
    if (x0 >= x1 || y0 >= y1) return;
    for (int i = 0; i < 3; i++) {
        iz[i] = 1 / p[i]->z;
        k[i][0] = p[i]->r * iz[i]; k[i][1] = p[i]->g * iz[i]; k[i][2] = p[i]->b * iz[i]; k[i][3] = p[i]->u * iz[i]; k[i][4] = p[i]->v * iz[i];
    }
    for (int y = y0; y < y1; y++) {
        float py = y + 0.5f;
        float *dep = r->depth + (size_t)y * r->w;
        uint32_t *col = r->color + (size_t)y * r->w;
        for (int x = x0; x < x1; x++) {
            float px = x + 0.5f;
            float w0 = ((bx - px) * (cy - py) - (by - py) * (cx - px)) * ia;
            float w1 = ((cx - px) * (ay - py) - (cy - py) * (ax - px)) * ia;
            float w2 = 1 - w0 - w1, z, s;
            float cr, cg, cb;
            if (w0 < 0 || w1 < 0 || w2 < 0) continue;
            z = w0 * iz[0] + w1 * iz[1] + w2 * iz[2];
            if (z <= dep[x]) continue;
            dep[x] = z;
            s = 1 / z;
            cr = (w0 * k[0][0] + w1 * k[1][0] + w2 * k[2][0]) * s;
            cg = (w0 * k[0][1] + w1 * k[1][1] + w2 * k[2][1]) * s;
            cb = (w0 * k[0][2] + w1 * k[1][2] + w2 * k[2][2]) * s;
            if (r->tex) {
                uint32_t t = sample(r->tex, (w0 * k[0][3] + w1 * k[1][3] + w2 * k[2][3]) * s, (w0 * k[0][4] + w1 * k[1][4] + w2 * k[2][4]) * s);
                cr *= (t >> 16 & 255) / 255.0f; cg *= (t >> 8 & 255) / 255.0f; cb *= (t & 255) / 255.0f;
            }
            col[x] = rgb_float(cr, cg, cb);
        }
    }
}

static V cut(const V *a, const V *b, float near) {        /* where a ... b crosses z = near */
    float t = (near - a->z) / (b->z - a->z);
    V r = {a->x + (b->x - a->x) * t, a->y + (b->y - a->y) * t, near, a->r + (b->r - a->r) * t, a->g + (b->g - a->g) * t, a->b + (b->b - a->b) * t,
           a->u + (b->u - a->u) * t, a->v + (b->v - a->v) * t};
    return r;
}

static void triangle_draw(R *r, V *c, float near) {
    V in[4];
    int n = 0;
    if (c[0].z >= near && c[1].z >= near && c[2].z >= near) { fill(r, &c[0], &c[1], &c[2]); return; }
    for (int i = 0; i < 3; i++) {                           /* what is behind the eye is cut off */
        V *a = &c[i], *b = &c[(i + 1) % 3];
        if (a->z >= near) in[n++] = *a;
        if ((a->z >= near) != (b->z >= near)) in[n++] = cut(a, b, near);
    }
    for (int i = 2; i < n; i++) fill(r, &in[0], &in[i - 1], &in[i]);
}

void c_model_draw(CModel *m, const CModelView *v, CWindow *c, int x, int y, int w, int h, int fine) {
    int s = c->scale > 0 ? c->scale : 1, q = fine ? 2 : 1, W, H, step = 1;
    float ct = cosf(v->turn), st = sinf(v->turn), cl = cosf(v->tilt), sl = sinf(v->tilt);
    float cx = (m->lo[0] + m->hi[0]) / 2, cy = (m->lo[1] + m->hi[1]) / 2, cz = (m->lo[2] + m->hi[2]) / 2, near = v->distance * 0.01f + radius(m) * 1e-4f;
    float light[3] = {-0.35f, 0.55f, 0.76f};
    R r;
    if (w <= 0 || h <= 0 || !m->nt) return;
    if ((size_t)w * s * h * s * 4 > (size_t)16 << 20) q = 1;               /* (a very big window: no finer pass) */
    W = w * s * q; H = h * s * q;
    if ((size_t)W * H > (size_t)m->cap_s) {
        float *dd = realloc(m->depth, (size_t)W * H * sizeof(float));
        uint32_t *cc;
        if (!dd) return;
        m->depth = dd;
        if (!(cc = realloc(m->color, (size_t)W * H * 4))) return;
        m->color = cc;
        m->cap_s = W * H;
    }
    if (!m->scr && !(m->scr = malloc((size_t)m->nv * 12))) return;
    memset(m->depth, 0, (size_t)W * H * sizeof(float));
    r = (R){m->depth, m->color, W, H, (W < H ? W : H) * 0.5f / FOV, 0};
    for (int i = 0; i < m->nv; i++) {                      /* into the camera: turn about up, tilt, then step back */
        const float *p = m->pos + 3 * i;
        float px = p[0] - cx, py = p[1] - cy, pz = p[2] - cz;
        float x1 = ct * px + st * pz, z1 = -st * px + ct * pz;
        float y2 = cl * py - sl * z1, z2 = sl * py + cl * z1;
        m->scr[3 * i] = x1 - v->x; m->scr[3 * i + 1] = y2 - v->y; m->scr[3 * i + 2] = v->distance - z2;
    }
    if (!fine && m->nt > 1500000) step = m->nt / 1500000 + 1;               /* (while turning a huge model: a part is enough) */
    for (int t = 0; t < m->nt; t += step) {
        const uint32_t *k = m->tri + 3 * t;
        uint32_t mi = m->mat[t] & ~FLAT;
        const Mat *mat = mi < (uint32_t)m->nm ? &m->mats[mi] : 0;
        float mr = mat ? mat->r : 0.72f, mg = mat ? mat->g : 0.74f, mb = mat ? mat->b : 0.78f, fn[3];
        int flat = (m->mat[t] & FLAT) || !m->nor;
        V cor[3];
        const float *a = m->scr + 3 * k[0], *b = m->scr + 3 * k[1], *e = m->scr + 3 * k[2];
        if (a[2] < near && b[2] < near && e[2] < near) continue;
        {
            float ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2], vx = e[0] - a[0], vy = e[1] - a[1], vz = e[2] - a[2];
            fn[0] = uy * vz - uz * vy; fn[1] = uz * vx - ux * vz; fn[2] = ux * vy - uy * vx;
        }
        r.tex = mat && mat->tex >= 0 && mat->tex < m->ntex && m->uv ? &m->tex[mat->tex] : 0;
        for (int j = 0; j < 3; j++) {
            const float *p = m->scr + 3 * k[j];
            float n[3], len, d, shade;
            if (flat && m->smooth) {                         /* round where the faces around meet at a small angle */
                const float *o = m->smooth + 3 * k[j];
                float x1 = ct * o[0] + st * o[2], z1 = -st * o[0] + ct * o[2], sn[3] = {x1, cl * o[1] - sl * z1, -(sl * o[1] + cl * z1)};
                float a2 = sn[0] * sn[0] + sn[1] * sn[1] + sn[2] * sn[2], b2 = fn[0] * fn[0] + fn[1] * fn[1] + fn[2] * fn[2], d2 = sn[0] * fn[0] + sn[1] * fn[1] + sn[2] * fn[2];
                if (a2 > 0 && b2 > 0 && d2 * d2 > 0.70f * a2 * b2) memcpy(n, sn, sizeof(n));    /* within about 33 degrees */
                else memcpy(n, fn, sizeof(n));
            } else if (!flat) {
                const float *o = m->nor + 3 * k[j];
                float x1 = ct * o[0] + st * o[2], z1 = -st * o[0] + ct * o[2];
                n[0] = x1; n[1] = cl * o[1] - sl * z1; n[2] = -(sl * o[1] + cl * z1);   /* (the camera's z looks the other way) */
                if (n[0] == 0 && n[1] == 0 && n[2] == 0) memcpy(n, fn, sizeof(n));
            } else memcpy(n, fn, sizeof(n));
            len = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            d = len > 0 ? fabsf(n[0] * light[0] + n[1] * light[1] - n[2] * light[2]) / len : 0.5f;   /* both sides lit */
            shade = 0.30f + 0.70f * d;
            cor[j].x = p[0]; cor[j].y = p[1]; cor[j].z = p[2];
            cor[j].r = mr * shade; cor[j].g = mg * shade; cor[j].b = mb * shade;
            if (m->col) { uint32_t q2 = m->col[k[j]]; cor[j].r *= (q2 >> 16 & 255) / 255.0f; cor[j].g *= (q2 >> 8 & 255) / 255.0f; cor[j].b *= (q2 & 255) / 255.0f; }
            cor[j].u = m->uv ? m->uv[2 * k[j]] : 0; cor[j].v = m->uv ? m->uv[2 * k[j] + 1] : 0;
        }
        triangle_draw(&r, cor, near);
    }
    /* into the window: q x q samples make one pixel; what the model does not cover stays as it was */
    {
        int rx = x * s, ry = y * s, rw = w * s, rh = h * s;
        for (int j = 0; j < rh; j++) {
            int wy = ry + j;
            if (wy < c->cy0 || wy >= c->cy1 || wy < 0 || wy >= c->ph) continue;
            for (int i = 0; i < rw; i++) {
                int wx = rx + i, n = 0;
                unsigned sr = 0, sg = 0, sb = 0;
                uint32_t *o;
                if (wx < c->cx0 || wx >= c->cx1 || wx < 0 || wx >= c->pw) continue;
                for (int b2 = 0; b2 < q; b2++)
                    for (int a2 = 0; a2 < q; a2++) {
                        size_t at = (size_t)(j * q + b2) * W + (size_t)(i * q + a2);
                        if (m->depth[at] > 0) { uint32_t p = m->color[at]; sr += p >> 16 & 255; sg += p >> 8 & 255; sb += p & 255; n++; }
                    }
                if (!n) continue;
                o = &c->pixels[(size_t)wy * c->pw + wx];
                {
                    unsigned all = (unsigned)(q * q), keep = all - (unsigned)n;
                    uint32_t was = *o;
                    *o = 0xFF000000u | ((sr + (was >> 16 & 255) * keep) / all) << 16 | ((sg + (was >> 8 & 255) * keep) / all) << 8 | (sb + (was & 255) * keep) / all;
                }
            }
        }
    }
}
