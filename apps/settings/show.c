/* Settings -- the little show before "Reset This PC" (see show.h).

   The cat is a little skeleton: shoulder and hip, a smooth body outline
   around them, a head, four legs that find their joints themselves
   (two-bone "inverse kinematics": given shoulder and paw, where is the
   elbow?) and a tail that swings like a wave. Poses (standing, sneaking,
   crouching, in the air, holding) are blended into each other; while
   walking, the paws follow a four-beat gait tied to the distance walked,
   so they never slide. It is one white shape with thin black gaps, the
   same look as the hummingbird glyph; the far legs are grey.

   Besides memory and maths it needs only c_ease, c_mix and c_office_polygon
   from the SDK, so for a preview it can also be built on a Mac with a small
   stand-in for those three. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <colibri.h>
#include "show.h"

#define PI 3.14159265f
#define LEN 5.9f

typedef struct { float x, y; } V;
static V vv(float x, float y) { V r = {x, y}; return r; }
static V vadd(V a, V b) { return vv(a.x + b.x, a.y + b.y); }
static V vsub(V a, V b) { return vv(a.x - b.x, a.y - b.y); }
static V vmul(V a, float k) { return vv(a.x * k, a.y * k); }
static V vlerp(V a, V b, float t) { return vv(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t); }
static float vlen(V a) { return sqrtf(a.x * a.x + a.y * a.y); }
static float clamp01(float t) { return t < 0 ? 0 : t > 1 ? 1 : t; }
static float ease_out(float t) { t = clamp01(t); return 1 - (1 - t) * (1 - t); }
static float lerp(float a, float b, float t) { return a + (b - a) * t; }
static float frac(float x) { return x - floorf(x); }
static float fmx(float a, float b) { return a > b ? a : b; }
static float fmn(float a, float b) { return a < b ? a : b; }

/* --- Drawing: smooth polygons on the window (the SDK's c_office_polygon) ----- */
static CWindow *cv;
static float S;                                 /* real pixels per point */

#define MAXP 1024
/* fill a polygon given in POINTS (screen); rgb without alpha, a = 0..1 */
static void fill(const V *p, int n, uint32_t rgb, float a) {
    static float xy[2 * MAXP];
    int ai = (int)(255 * a + 0.5f);
    if (n < 3 || ai <= 0) return;
    if (n > MAXP) n = MAXP;
    for (int i = 0; i < n; i++) { xy[2 * i] = p[i].x * S; xy[2 * i + 1] = p[i].y * S; }
    c_office_polygon(cv, xy, &n, 1, (uint32_t)(ai > 255 ? 255 : ai) << 24 | rgb, 0);
}

/* --- Shapes in the cat's own frame: tr() puts them on the screen -------------- */
static V org;                                   /* where the cat's (0, 0) is, in points */
static float zoom, rot_c, rot_s;                /* size and turn */
static V tr(V p) { return vv(org.x + zoom * (p.x * rot_c - p.y * rot_s), org.y + zoom * (p.x * rot_s + p.y * rot_c)); }

static void blob(V c, float rx, float ry, float an, uint32_t rgb, float a) {    /* an oval */
    V p[40];
    float ca = cosf(an), sa = sinf(an);
    for (int i = 0; i < 40; i++) {
        float t = i * 2 * PI / 40, ex = rx * cosf(t), ey = ry * sinf(t);
        p[i] = tr(vv(c.x + ex * ca - ey * sa, c.y + ex * sa + ey * ca));
    }
    fill(p, 40, rgb, a);
}

static V cr_point(V p0, V p1, V p2, V p3, float t) {    /* Catmull-Rom: a soft curve through points */
    float t2 = t * t, t3 = t2 * t;
    return vv(0.5f * (2 * p1.x + (-p0.x + p2.x) * t + (2 * p0.x - 5 * p1.x + 4 * p2.x - p3.x) * t2 + (-p0.x + 3 * p1.x - 3 * p2.x + p3.x) * t3),
              0.5f * (2 * p1.y + (-p0.y + p2.y) * t + (2 * p0.y - 5 * p1.y + 4 * p2.y - p3.y) * t2 + (-p0.y + 3 * p1.y - 3 * p2.y + p3.y) * t3));
}

/* a closed soft shape through the points */
#define SPL 7
static void shape(const V *pt, int n, uint32_t rgb, float a) {
    V out[24 * SPL];
    int m = 0;
    if (n < 3 || n > 24) return;
    for (int i = 0; i < n; i++)
        for (int k = 0; k < SPL; k++)
            out[m++] = tr(cr_point(pt[(i + n - 1) % n], pt[i], pt[(i + 1) % n], pt[(i + 2) % n], (float)k / SPL));
    fill(out, m, rgb, a);
}

/* a soft line through points, thickness r[i] at each point, round ends */
static void stroke(const V *pt, const float *r, int n, float grow, uint32_t rgb, float a) {
    V c[16 * SPL + 1], side[2 * (16 * SPL + 1)];
    float cr[16 * SPL + 1];
    int m = 0, i, k;
    if (n < 2 || n > 16) return;
    for (i = 0; i < n - 1; i++)
        for (k = 0; k < SPL; k++) {
            float t = (float)k / SPL;
            c[m] = cr_point(pt[i ? i - 1 : 0], pt[i], pt[i + 1], pt[i + 2 < n ? i + 2 : n - 1], t);
            cr[m] = lerp(r[i], r[i + 1], t) + grow;
            m++;
        }
    c[m] = pt[n - 1]; cr[m] = r[n - 1] + grow; m++;
    for (i = 0; i < m; i++) {
        V d = vsub(c[i + 1 < m ? i + 1 : i], c[i ? i - 1 : 0]);
        float l = vlen(d);
        if (l < 1e-4f) d = vv(1, 0), l = 1;
        d = vmul(d, 1 / l);
        side[i] = tr(vv(c[i].x - d.y * cr[i], c[i].y + d.x * cr[i]));
        side[2 * m - 1 - i] = tr(vv(c[i].x + d.y * cr[i], c[i].y - d.x * cr[i]));
    }
    fill(side, 2 * m, rgb, a);
    blob(c[0], cr[0], cr[0], 0, rgb, a);
    blob(c[m - 1], cr[m - 1], cr[m - 1], 0, rgb, a);
}

#define WHITE 0xFFFFFF
#define BLACK 0x000000
#define FAR 0x8E8E94                            /* the legs and ear on the far side */

/* where the middle joint of a two-part limb goes (root -> joint -> end), bend = +1 / -1 */
static V joint(V root, V end, float l1, float l2, float bend) {
    V d = vsub(end, root);
    float dl = vlen(d), a, h;
    if (dl > l1 + l2 - 0.01f) dl = l1 + l2 - 0.01f;
    if (dl < fabsf(l1 - l2) + 0.01f) dl = fabsf(l1 - l2) + 0.01f;
    if (vlen(d) < 1e-4f) d = vv(0, 1);
    d = vmul(d, 1 / vlen(d));
    a = (l1 * l1 - l2 * l2 + dl * dl) / (2 * dl);
    h = sqrtf(fmx(l1 * l1 - a * a, 0));
    return vadd(vadd(root, vmul(d, a)), vmul(vv(-d.y, d.x), bend * h));
}

/* --- The cat ------------------------------------------------------------------ */
/* It looks left, one smooth white shape like the hummingbird, with a thin black
   gap where a near leg lies over the body. Units: about one point at size 1;
   (0, 0) = the ground under the middle of the body when it stands. */
typedef struct {
    float low;                  /* the body this much lower */
    float stretch;              /* the body this much longer (in the air) */
    V head;                     /* head centre */
    float head_tilt, eye;       /* tilt (+ = nose up); eye: 1 open, > 1 wide */
    V fn, ff, hn, hf;           /* paws: front near / far, hind near / far */
    V hock;                     /* where the hock sits, seen from the hind paw */
    float tail0, tailk, tail_amp, tail_speed;   /* tail: first angle, curl, swing */
    float hip_dx;               /* the bottom moves (the wiggle before the jump) */
} Pose;

static const Pose STAND = {0, 0, {-41, -63}, 0, 1, {-26, 0}, {-18, 0}, {18, 0}, {26, 0}, {6, -12}, -1.0f, 0.15f, 0.07f, 3, 0};
static const Pose SNEAK = {6, 0, {-46, -52}, 0.12f, 1, {-26, 0}, {-18, 0}, {18, 0}, {26, 0}, {6, -11}, -0.35f, 0.06f, 0.08f, 4, 0};
static const Pose CROUCH = {14, -3, {-46, -42}, 0.2f, 1.15f, {-34, 0}, {-26, 0}, {12, 0}, {20, 0}, {8, -7}, 0.05f, 0.0f, 0.14f, 9, 0};
static const Pose LEAP = {0, 9, {-51, -55}, 0.05f, 1.3f, {-74, -30}, {-66, -24}, {60, -16}, {54, -10}, {-8, -4}, 0.1f, -0.04f, 0.04f, 6, 0};
static const Pose HOLD = {-2, 3, {-46, -60}, 0.15f, 1.2f, {-64, -40}, {-58, -34}, {6, -22}, {12, -18}, {5, -7}, -0.4f, 0.22f, 0.03f, 3, 0};

static Pose pmix(const Pose *a, const Pose *b, float t) {
    Pose r;
    const float *pa = (const float *)a, *pb = (const float *)b;
    float *pr = (float *)&r;
    for (unsigned i = 0; i < sizeof(Pose) / sizeof(float); i++) pr[i] = lerp(pa[i], pb[i], t);
    return r;
}

typedef struct {
    V pos;                      /* where (0, 0) of the cat is on the screen (points) */
    float rot, size;
    Pose pose;
    float gait, walking;        /* step phase (cycles), how much the gait shows (0..1) */
    float time;
} Cat;

#define STRIDE 22.0f
#define STANCE 0.62f
/* a paw while walking: on the ground going back, then lifted forward */
static V step(V base, float phase, float walking) {
    float u = frac(phase), dx, lift = 0;
    if (u < STANCE) dx = STRIDE * (-0.5f + u / STANCE);
    else {
        float s = (u - STANCE) / (1 - STANCE);
        dx = STRIDE * (0.5f - c_ease(s));
        lift = sinf(PI * s) * 6.5f;
    }
    return vv(base.x + dx * walking, base.y - lift * walking);
}

static float gap;                               /* the thin black line (cat units) */
static void line(const V *pt, int n) {          /* a thin black line, thinner at both ends */
    float r[8];
    for (int i = 0; i < n; i++) r[i] = gap * (0.3f + 0.7f * sinf(PI * (i + 0.5f) / n));
    stroke(pt, r, n, 0, BLACK, 1);
}
static void leg_front(V shoulder, V paw, uint32_t rgb, int lined) {
    V e = joint(shoulder, paw, 19, 20, -1), pts[3] = {shoulder, e, paw};
    float r[3] = {6.6f, 3.7f, 3.1f};
    stroke(pts, r, 3, 0, rgb, 1);
    blob(vadd(paw, vv(-1.6f, -0.6f)), 4.3f, 2.9f, 0, rgb, 1);
    if (lined) {                                /* the line behind the upper arm, into the chest */
        V d = vsub(e, shoulder), nrm;
        d = vmul(d, 1 / fmx(vlen(d), 0.01f));
        nrm = vv(-d.y, d.x);
        if (nrm.x < 0) nrm = vmul(nrm, -1);     /* the side towards the tail */
        {
            V l[3] = {vadd(shoulder, vadd(vmul(d, -5), vmul(nrm, 4.0f))), vadd(shoulder, vadd(vmul(d, 2), vmul(nrm, 5.8f))),
                      vadd(shoulder, vadd(vmul(d, 9), vmul(nrm, 4.4f)))};
            line(l, 3);
        }
    }
}
static void leg_hind(V hip, V paw, V hock_off, uint32_t rgb, int lined) {
    V hock = vadd(paw, hock_off), knee = joint(hip, hock, 19, 18, 1), pts[4] = {hip, knee, hock, paw};
    float r[4] = {10.5f, 5.4f, 3.3f, 3.0f};
    stroke(pts, r, 4, 0, rgb, 1);
    blob(vadd(paw, vv(-1.6f, -0.6f)), 4.3f, 2.9f, 0, rgb, 1);
    if (lined) {                                /* the round line in front of the thigh */
        V l[6];
        float a1 = atan2f(knee.y - hip.y, knee.x - hip.x), a0 = PI * 1.3f;
        for (int i = 0; i < 6; i++) {
            float an = lerp(a0, a1 + 0.35f, i / 5.0f), rr = lerp(9.0f, 7.0f, i / 5.0f);
            l[i] = vadd(hip, vv(rr * cosf(an), rr * sinf(an)));
        }
        line(l, 6);
    }
}

static const ShowMask *held;                    /* the hummingbird in its paws (or 0) */
static float held_flap;
static void draw_bird(const ShowMask *m, V centre, float size_pt, float an, float flap, float a);
static int bird_pt;
static V mouth_local(void) { return vv(-80, -46); }   /* where the caught bird sits */

static void draw_cat(const Cat *c) {
    const Pose *p = &c->pose;
    float low = p->low, w = c->walking, bob = w * 1.4f * sinf(c->gait * 4 * PI + 0.6f);
    V sh = vv(-22 - p->stretch, -38 + low + bob), hp = vv(19 + p->stretch + p->hip_dx, -40 + low * 0.75f + bob);
    V mid = vlerp(sh, hp, 0.5f);
    V fn = step(p->fn, c->gait + 0.25f, w), ff = step(p->ff, c->gait + 0.75f, w);
    V hn = step(p->hn, c->gait, w), hf = step(p->hf, c->gait + 0.5f, w);
    V head = vadd(p->head, vv(-p->stretch, low * 0.25f + bob * 0.6f));
    float ht = p->head_tilt, ca = cosf(ht), sa = sinf(ht);
    org = c->pos; zoom = c->size; rot_c = cosf(c->rot); rot_s = sinf(c->rot);
    gap = 1.0f / c->size;
#define H(x, y) vadd(head, vv((x) * ca - (y) * sa, (x) * sa + (y) * ca))
    /* the far side first, in grey */
    leg_hind(vadd(hp, vv(4, 0)), hf, p->hock, FAR, 0);
    leg_front(vadd(sh, vv(5, 0)), ff, FAR, 0);
    {
        V e2[5] = {H(-1, -8), H(3, -19), H(5.5f, -21.5f), H(8, -16), H(10, -5)};
        shape(e2, 5, FAR, 1);
    }
    /* the tail: a wave running along it */
    {
        V t[10];
        float r[10], an = p->tail0;
        t[0] = vadd(hp, vv(10, -8));
        for (int i = 1; i < 10; i++) {
            an += p->tailk + p->tail_amp * sinf(c->time * p->tail_speed - i * 0.65f);
            t[i] = vadd(t[i - 1], vv(cosf(an) * 6.0f, sinf(an) * 6.0f));
        }
        for (int i = 0; i < 10; i++) r[i] = lerp(4.6f, 2.6f, i / 9.0f);
        stroke(t, r, 10, 0, WHITE, 1);
    }
    /* the body: one smooth outline -- deep chest, slim waist, round bottom */
    {
        V b[12] = {
            vadd(sh, vv(-4, -15)), vadd(sh, vv(10, -16.5f)), vadd(mid, vv(0, -15.5f)), vadd(hp, vv(-2, -15)),
            vadd(hp, vv(10, -11)), vadd(hp, vv(14, -1)), vadd(hp, vv(6, 9)), vadd(mid, vv(4, 9.5f)),
            vadd(sh, vv(6, 11)), vadd(sh, vv(-6, 9)), vadd(sh, vv(-12, 1)), vadd(sh, vv(-13, -9)),
        };
        shape(b, 12, WHITE, 1);
    }
    /* neck and head */
    {
        V nk[3] = {vadd(sh, vv(-7, -6)), vlerp(vadd(sh, vv(-7, -6)), H(3, 2), 0.55f), H(3, 2)};
        float r[3] = {10.5f, 8.5f, 8};
        V hd[10] = {H(-1, -11.5f), H(-9, -9.5f), H(-14, -4.5f), H(-17.5f, 0.5f), H(-16, 4.5f),
                    H(-11, 7.5f), H(-3, 9.5f), H(6, 7), H(10.5f, 0), H(8, -8)};
        V e1[5] = {H(-11.5f, -5), H(-11, -17), H(-9.5f, -23), H(-5, -16), H(-1, -10)};
        stroke(nk, r, 3, 0, WHITE, 1);
        shape(e1, 5, WHITE, 1);
        shape(hd, 10, WHITE, 1);
        {   /* the eye: an almond like the bird's, blinking once */
            float open = p->eye;
            if (c->time > 2.45f && c->time < 2.61f) open *= 0.15f + 0.85f * fabsf(c->time - 2.53f) / 0.08f;
            blob(H(-8, -2.2f), 2.2f + 0.35f * (open - 1), 1.75f * open, ht - 0.18f, BLACK, 1);
        }
        {   /* whiskers: three fine lines out into the dark */
            for (int i = 0; i < 3; i++) {
                V wl[3] = {H(-14, 3 + i * 1.2f), H(-21, 1.5f + i * 2.4f), H(-27, 0.5f + i * 3.8f)};
                float wr[3] = {0.45f, 0.35f, 0.2f};
                stroke(wl, wr, 3, 0, WHITE, 0.7f);
            }
        }
    }
#undef H
    /* near legs, with a thin black gap against the body */
    leg_hind(hp, hn, p->hock, WHITE, 1);
    if (held) {                                 /* the caught bird, under the near front paw */
        V m = mouth_local();
        draw_bird(held, tr(m), (float)bird_pt, c->rot - 0.15f, held_flap, 1);
        org = c->pos; zoom = c->size; rot_c = cosf(c->rot); rot_s = sinf(c->rot);
    }
    leg_front(sh, fn, WHITE, 1);
}

/* --- The hummingbird ------------------------------------------------------------ */
static void draw_bird(const ShowMask *m, V centre, float size_pt, float an, float flap, float a) {
    float ca = cosf(an), sa = sinf(an), sc = size_pt * S / (float)(m->h > m->w ? m->h : m->w);   /* real px per mask px */
    float hw = m->w * sc * 0.75f, hh = m->h * sc * 0.75f, R = sqrtf(hw * hw + hh * hh);
    float cx = centre.x * S, cy = centre.y * S, fy = 1 - 0.28f * flap;
    int x0 = (int)(cx - R), x1 = (int)(cx + R) + 1, y0 = (int)(cy - R), y1 = (int)(cy + R) + 1, ai = (int)(255 * a);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > cv->pw) x1 = cv->pw;
    if (y1 > cv->ph) y1 = cv->ph;
    for (int y = y0; y < y1; y++) {
        uint32_t *row = cv->pixels + (long)y * cv->pw;
        for (int x = x0; x < x1; x++) {
            /* back from the screen into the picture: turn back, undo the size and the flap */
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            float u = (dx * ca + dy * sa) / sc, v = (-dx * sa + dy * ca) / sc;
            float mx, my, fx2, fy2;
            int ix, iy, val;
            if (v < 0) v /= fy;                 /* the wings (upper half) beat */
            mx = u + m->w * 0.5f - 0.5f;
            my = v + m->h * 0.5f - 0.5f;
            if (mx < -1 || my < -1 || mx >= m->w || my >= m->h) continue;
            ix = (int)floorf(mx); iy = (int)floorf(my); fx2 = mx - ix; fy2 = my - iy;
            {
                float s00 = (ix >= 0 && iy >= 0) ? m->a[iy * m->w + ix] : 0;
                float s10 = (ix + 1 < m->w && iy >= 0) ? m->a[iy * m->w + ix + 1] : 0;
                float s01 = (ix >= 0 && iy + 1 < m->h) ? m->a[(iy + 1) * m->w + ix] : 0;
                float s11 = (ix + 1 < m->w && iy + 1 < m->h) ? m->a[(iy + 1) * m->w + ix + 1] : 0;
                val = (int)(lerp(lerp(s00, s10, fx2), lerp(s01, s11, fx2), fy2));
            }
            if (val > 0) row[x] = c_mix(row[x], 0xFF000000u | WHITE, (uint32_t)(val * ai / 255));
        }
    }
}

/* --- The story ------------------------------------------------------------------- */
static float W, Hh;                                 /* stage in points */
#define T_BIRD0 0.4f
#define T_BIRD1 1.7f
#define T_WALK0 1.3f
#define T_WALK1 3.2f
#define T_CROUCH 3.2f
#define T_WIGGLE 3.5f
#define T_JUMP 3.95f
#define T_CATCH 4.42f

static float cat_size(void) { return Hh * 0.0024f; }
static V bird_home(void) { return vv(W * 0.40f, Hh * 0.36f); }
static V cat_stop(void) { return vv(W * 0.72f, Hh * 0.78f); }

static V bird_at(float t, float *tilt) {           /* the hummingbird's centre before it is caught */
    V home = bird_home(), p;
    float u = c_ease((t - T_BIRD0) / (T_BIRD1 - T_BIRD0)), h = t - T_BIRD1;
    V a = vv(-W * 0.08f, Hh * 0.16f), b = vv(W * 0.18f, Hh * 0.04f), c = vv(W * 0.30f, Hh * 0.46f);
    float k = 1 - u;
    p = vadd(vadd(vmul(a, k * k * k), vmul(b, 3 * k * k * u)), vadd(vmul(c, 3 * k * u * u), vmul(home, u * u * u)));
    *tilt = 0.25f * sinf(u * PI) - 0.1f;
    if (h > 0) {                                    /* hovering: a lazy figure eight */
        p = vadd(p, vv(7 * sinf(1.3f * h), 5 * sinf(2.6f * h)));
        *tilt = -0.1f + 0.06f * sinf(1.3f * h);
    }
    if (t > T_JUMP - 0.15f) {                       /* it sees the cat: a startled hop */
        float s = c_ease((t - (T_JUMP - 0.15f)) / 0.2f);
        p.y -= 14 * s;
        *tilt -= 0.2f * s;
    }
    return p;
}

static V catch_point(void) { float tl; return bird_at(T_CATCH, &tl); }
static V rotv(V p, float an) { return vv(p.x * cosf(an) - p.y * sinf(an), p.x * sinf(an) + p.y * cosf(an)); }

/* the jump: where it starts, where the cat's (0, 0) must be at the catch so the
   bird is exactly in its paws, and how the body turns on the way */
#define ROT_END 0.12f
static void jump_plan(V *from, V *to, float *arc, float *launch) {
    float sz = cat_size();
    V to0;
    *from = cat_stop();
    *arc = Hh * 0.10f;
    to0 = vsub(catch_point(), vmul(mouth_local(), sz));
    *launch = 0.6f * atan2f(-(to0.y - from->y - 4 * *arc), -(to0.x - from->x));
    *to = vsub(catch_point(), rotv(vmul(mouth_local(), sz), ROT_END));
}

static void cat_at(float t, Cat *c) {
    float sz = cat_size(), x;
    V stop = cat_stop(), start = vv(W + 110 * sz, stop.y);
    memset(c, 0, sizeof(*c));
    c->size = sz;
    c->time = t;
    if (t < T_CROUCH) {                             /* walking in, slowing down at the end */
        float u = (t - T_WALK0) / (T_WALK1 - T_WALK0);
        x = lerp(start.x, stop.x, ease_out(u));
        c->pos = vv(x, stop.y);
        c->gait = (start.x - x) / sz * STANCE / STRIDE;
        c->walking = 1 - c_ease((u - 0.8f) / 0.2f);
        c->pose = pmix(&STAND, &SNEAK, c_ease(u * 1.6f));
        return;
    }
    c->gait = (start.x - stop.x) / sz * STANCE / STRIDE;
    if (t < T_JUMP) {                               /* down, then the wiggle */
        float d = c_ease((t - T_CROUCH) / 0.3f), wg = t > T_WIGGLE ? sinf((t - T_WIGGLE) * 2 * PI * 6.5f) : 0;
        c->pos = stop;
        c->pose = pmix(&SNEAK, &CROUCH, d);
        c->pose.hip_dx = 2.6f * wg * c_ease((t - T_WIGGLE) / 0.1f);
        return;
    }
    {
        V from, to;
        float arc, launch, j = clamp01((t - T_JUMP) / (T_CATCH - T_JUMP));
        jump_plan(&from, &to, &arc, &launch);
        if (t < T_CATCH) {                          /* the jump: an arc */
            c->pos = vv(lerp(from.x, to.x, j), lerp(from.y, to.y, j) - arc * 4 * j * (1 - j));
            c->rot = lerp(launch, ROT_END, c_ease(j)) * c_ease(j * 5);
            c->pose = pmix(&CROUCH, &LEAP, c_ease(j * 2.4f));
            return;
        }
        {                                           /* caught: both tumble forward and fall out */
            float f = t - T_CATCH;
            c->pos = vv(to.x - 110 * f + 25 * f * f, to.y + 0.5f * 1800 * f * f - 90 * f);
            c->rot = ROT_END - (0.9f * f + 4.2f * f * f);
            c->pose = pmix(&LEAP, &HOLD, c_ease(f / 0.2f));
        }
    }
}

static void oval_abs(V c, float rx, float ry, uint32_t rgb, float a) {     /* on the screen, in points */
    V p[32];
    for (int i = 0; i < 32; i++) p[i] = vv(c.x + rx * cosf(i * 2 * PI / 32), c.y + ry * sinf(i * 2 * PI / 32));
    fill(p, 32, rgb, a);
}

static void draw_scene(float t, const ShowMask *bird) {
    Cat c;
    float tilt, flap = fabsf(sinf(t * 2 * PI * 7.5f));
    bird_pt = show_bird_points((int)Hh);
    held = 0;
    if (t > T_WALK0) {
        float floor_y = cat_stop().y, hgt;
        cat_at(t, &c);
        hgt = clamp01((floor_y - c.pos.y) / (Hh * 0.22f));
        if (c.pos.y < floor_y + 20) for (int k = 0; k < 3; k++)    /* a soft shadow under it */
            oval_abs(vv(c.pos.x + 2 * c.size, floor_y + 1), (52 - 12 * k) * c.size * (1 - 0.5f * hgt),
                     (3.6f - 0.8f * k) * c.size, BLACK, 0.3f * (1 - hgt));
        if (t >= T_CATCH && bird) { held = bird; held_flap = 0.35f * flap; }
        draw_cat(&c);
        held = 0;
    }
    if (!bird || t < T_BIRD0 || t >= T_CATCH) return;
    {
        V b = bird_at(t, &tilt);
        draw_bird(bird, b, (float)bird_pt, tilt, flap, 1);
    }
}

/* the stage: a faint light in the middle and a thin floor line (computed once) */
static uint32_t *stage;
static int stage_w, stage_h;
static void make_stage(void) {
    if (stage && stage_w == cv->pw && stage_h == cv->ph) return;
    free(stage);
    stage = malloc((size_t)cv->pw * cv->ph * 4);
    stage_w = cv->pw; stage_h = cv->ph;
    if (!stage) return;
    {
        float cx = cv->pw * 0.55f, cy = cv->ph * 0.62f, R = cv->pw * 0.62f, fy = cat_stop().y * S + S * 0.5f;
        for (int y = 0; y < cv->ph; y++)
            for (int x = 0; x < cv->pw; x++) {
                float d = sqrtf((x - cx) * (x - cx) + (y - cy) * (y - cy) * 1.8f) / R, g = 22 * (1 - d * d);
                float fl = fabsf(y + 0.5f - fy) < S * 0.5f ? 70 * (1 - fmn(fabsf(x - cx) / (cv->pw * 0.42f), 1)) : 0;
                int v = (int)((g > 0 ? g : 0) + fl * fl / 70);
                if (v > 255) v = 255;
                stage[(long)y * cv->pw + x] = 0xFF000000u | (uint32_t)v << 16 | (uint32_t)v << 8 | (uint32_t)v;
            }
    }
}

float show_length(void) { return LEN; }
int show_bird_points(int screen_h) { return screen_h * 11 / 100; }

void show_frame(CWindow *c, const ShowMask *bird, float t) {
    long n = (long)c->pw * c->ph;
    float a = c_ease(t / 0.5f);
    cv = c;
    S = (float)c->scale;
    W = c->pw / S; Hh = c->ph / S;
    make_stage();
    if (stage) {                                    /* the stage, fading in over what was there */
        uint32_t al = (uint32_t)(120 + 135 * a);
        if (al >= 255) memcpy(c->pixels, stage, (size_t)n * 4);
        else for (long i = 0; i < n; i++) c->pixels[i] = al << 24 | (stage[i] & 0xFFFFFF);
    } else for (long i = 0; i < n; i++) c->pixels[i] = 0xFF000000u;
    draw_scene(t, bird);
    /* the catch: a few feathers fly off, then sail down slowly */
    if (t > T_CATCH && t < T_CATCH + 1.6f) {
        float f = t - T_CATCH;
        V cp = catch_point();
        for (int i = 0; i < 7; i++) {
            float an = -PI * 0.15f - i * PI * 0.8f / 6 + 0.25f * sinf(i * 7.1f), sp = 150 + 90 * frac(i * 0.618f);
            float go = f / (1 + 5 * f), fade = 1 - c_ease((f - 0.7f) / 0.9f);
            V p = vv(cp.x + cosf(an) * sp * go + 10 * sinf(f * 4 + i), cp.y + sinf(an) * sp * go + 38 * f * f + 14 * f);
            float fa = an + 1.6f * sinf(f * 5 + i * 1.3f), len = 7.0f + 2.5f * frac(i * 0.37f);
            V fe[14];
            for (int k = 0; k < 14; k++) {          /* a small feather: a thin leaf shape */
                float q = k * 2 * PI / 14, ex = len * cosf(q), ey = 2.2f * sinf(q) * (0.6f + 0.4f * cosf(q));
                fe[k] = vv(p.x + ex * cosf(fa) - ey * sinf(fa), p.y + ex * sinf(fa) + ey * cosf(fa));
            }
            fill(fe, 14, WHITE, 0.9f * fade);
        }
    }
}
