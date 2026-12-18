/* Colibri SDK -- 3D models: drawing them with light, colours and pictures on them (in software: a depth
   buffer, perspective, smooth edges). Reading STL, OBJ, PLY, glTF / GLB and 3MF is the file reader's work
   (reader/model.c): c_read_model asks it and gets the model packed; c_model_unpack checks every number.
   Inside, up is +Y. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <ctype.h>
#include "colibri.h"
#include "model.h"

int model_finish(CModel *m) {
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
    return 1;
}

/* A model as the reader packed it (model_pack). The reader read a stranger's file and is believed in nothing:
   every count, every number of a point, material and picture is checked here. */
CModel *c_model_unpack(const void *data, size_t n, char *why, int max) {
    const unsigned char *p = data, *end = p + n;
    ModelHead h;
    CModel *m;
    uint64_t need;
    const char *bad = "The file reader sent a model that does not fit together.";
    if (n < sizeof(h)) goto broken;
    memcpy(&h, p, sizeof(h));
    p += sizeof(h);
    if (h.magic != MODEL_MAGIC || !h.nt || h.nv > MOST_POINTS || h.nt > MOST_TRIANGLES || h.nm > MOST_MATERIALS || h.ntex > MOST_TEXTURES) goto broken;
    need = (uint64_t)h.nv * (12 + (h.flags & PACK_NOR ? 12 : 0) + (h.flags & PACK_UV ? 8 : 0) + (h.flags & PACK_COL ? 4 : 0)) +
           (uint64_t)h.nt * 16 + (uint64_t)h.nm * sizeof(Mat);
    if (need > (uint64_t)(end - p)) goto broken;
    if (!(m = calloc(1, sizeof(CModel)))) { bad = "There is not enough memory for this model."; goto broken; }
    m->nv = m->cap_v = (int)h.nv;
    m->nt = m->cap_t = (int)h.nt;
    m->nm = (int)h.nm;
    m->parts = (int)h.parts > 0 && h.parts < 1u << 24 ? (int)h.parts : 1;
    h.format[sizeof(h.format) - 1] = h.units[sizeof(h.units) - 1] = h.note[sizeof(h.note) - 1] = 0;
    snprintf(m->format, sizeof(m->format), "%s", h.format);
    snprintf(m->units, sizeof(m->units), "%s", h.units);
    snprintf(m->note, sizeof(m->note), "%s", h.note);
#define TAKE(dst, len) do { size_t l_ = (size_t)(len); if (!((dst) = malloc(l_ ? l_ : 1))) goto no_room; memcpy(dst, p, l_); p += l_; } while (0)
    TAKE(m->pos, (size_t)h.nv * 12);
    if (h.flags & PACK_NOR) TAKE(m->nor, (size_t)h.nv * 12);
    if (h.flags & PACK_UV) TAKE(m->uv, (size_t)h.nv * 8);
    if (h.flags & PACK_COL) TAKE(m->col, (size_t)h.nv * 4);
    TAKE(m->tri, (size_t)h.nt * 12);
    TAKE(m->mat, (size_t)h.nt * 4);
    TAKE(m->mats, (size_t)h.nm * sizeof(Mat));
#undef TAKE
    for (size_t i = 0; i < (size_t)h.nv * 3; i++) {
        if (!isfinite(m->pos[i])) m->pos[i] = 0;
        if (m->nor && !isfinite(m->nor[i])) m->nor[i] = 0;
    }
    for (size_t i = 0; m->uv && i < (size_t)h.nv * 2; i++) if (!isfinite(m->uv[i])) m->uv[i] = 0;
    for (size_t i = 0; i < (size_t)h.nt * 3; i++) if (m->tri[i] >= h.nv) goto bad_model;
    for (size_t i = 0; i < h.nt; i++) if ((m->mat[i] & ~FLAT) >= h.nm && h.nm) goto bad_model;
    for (int i = 0; i < m->nm; i++) {
        Mat *t = &m->mats[i];
        if (!isfinite(t->r + t->g + t->b + t->a)) t->r = t->g = t->b = t->a = 1;
        if (t->tex < -1 || t->tex >= (int)h.ntex) t->tex = -1;
    }
    if (h.ntex && !(m->tex = calloc(h.ntex, sizeof(Tex)))) goto no_room;
    for (uint32_t i = 0; i < h.ntex; i++) {
        uint32_t wh[2];
        if (end - p < 8) goto bad_model;
        memcpy(wh, p, 8);
        p += 8;
        if (!wh[0] || !wh[1] || wh[0] > 16384 || wh[1] > 16384 || (uint64_t)wh[0] * wh[1] * 4 > (uint64_t)(end - p)) goto bad_model;
        if (!(m->tex[i].px = malloc((size_t)wh[0] * wh[1] * 4))) goto no_room;
        memcpy(m->tex[i].px, p, (size_t)wh[0] * wh[1] * 4);
        p += (size_t)wh[0] * wh[1] * 4;
        m->tex[i].w = (int)wh[0];
        m->tex[i].h = (int)wh[1];
        m->ntex = (int)i + 1;
    }
    if (!model_finish(m)) goto no_room;
    return m;
no_room:
    bad = "There is not enough memory for this model.";
bad_model:
    c_model_free(m);
broken:
    if (why && max > 0) snprintf(why, (size_t)max, "%s", bad);
    return 0;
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

