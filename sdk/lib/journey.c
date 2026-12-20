/* Colibri SDK -- the hummingbird's journey (c_journey_frame).

   A picture that never ends, for while people wait (the setup getting Colibri
   ready, longer work): the hummingbird flies on and on, in colour, through
   three landscapes -- a forest, a desert, a meadow -- and back into the
   forest, with no seam (one round is c_journey_length() seconds).

   How it is made: the world slides past behind the bird in layers (sky, far
   mountains, hills with trees or cacti, the ground with grass and flowers);
   far layers slide slower than near ones, so it looks deep. Each layer's
   outline is a sum of waves that repeats exactly after one round, so the
   end joins the start. Which landscape a thing belongs to is fixed by where
   it is in the world, so nothing changes while it is on the screen; between
   two landscapes they blend over a stretch of road (the far mountains and the sky change as a whole).
   Sky and layers are drawn column by column straight into the pixels (one
   soft pixel at the top edge); trees, cacti, flowers and the bird are smooth
   shapes (paint.c). Only computing and the SDK's painting: it runs on the
   Mac too (tests/host/show.py journey). */
#include <math.h>
#include <string.h>
#include <colibri.h>

#define PI 3.14159265f
#define BIOME_LEN 2600.0f           /* points of road per landscape */
#define SPEED 160.0f                /* points per second (the near ground) */
#define LOOP (3 * BIOME_LEN)

enum { FOREST, DESERT, MEADOW };

typedef struct { float r, g, b; } Rgb;
static Rgb rgb(float r, float g, float b) { Rgb c = {r, g, b}; return c; }
static Rgb mixc(Rgb a, Rgb b, float t) { return rgb(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t); }
static Rgb sum3(const Rgb *c, const float *w) {
    return rgb(c[0].r * w[0] + c[1].r * w[1] + c[2].r * w[2], c[0].g * w[0] + c[1].g * w[1] + c[2].g * w[2],
               c[0].b * w[0] + c[1].b * w[1] + c[2].b * w[2]);
}
static uint32_t pix(Rgb c) {
    int r = (int)(c.r + 0.5f), g = (int)(c.g + 0.5f), b = (int)(c.b + 0.5f);
    r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
    return 0xFF000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}
static CColor col(Rgb c, float a) { return (pix(c) & 0xFFFFFF) | (uint32_t)(a < 0 ? 0 : a > 1 ? 255 : (int)(a * 255)) << 24; }
static float smooth(float t) { t = t < 0 ? 0 : t > 1 ? 1 : t; return t * t * (3 - 2 * t); }
static float hash(int i) {                           /* the same "random" number for the same i, 0..1 */
    uint32_t x = (uint32_t)i * 2654435761u;
    x ^= x >> 15; x *= 2246822519u; x ^= x >> 13; x *= 3266489917u; x ^= x >> 16;
    return (x & 0xFFFFFF) / 16777216.0f;
}
static float wrap(float x, float p) { x -= floorf(x / p) * p; return x < 0 ? x + p : x >= p ? x - p : x; }

/* how much of each landscape at road position c: the last fifth of each blends into the next */
static void weights(float c, float w[3]) {
    float b = wrap(c, LOOP) / BIOME_LEN, f, k;
    int i = (int)b;
    if (i > 2) i = 2;
    f = b - i;
    k = smooth((f - 0.86f) / 0.14f);
    w[0] = w[1] = w[2] = 0;
    w[i] = 1 - k;
    w[(i + 1) % 3] += k;
}

/* --- The layers ------------------------------------------------------------------ */
typedef struct {
    float speed;                    /* how fast it slides (1 = the ground) */
    float base;                     /* where its line lies, part of the height from the top */
    Rgb color[3];                   /* forest, desert, meadow */
} Layer;
static const Layer DIST = {0.12f, 0.56f, {{150, 178, 196}, {222, 186, 160}, {160, 192, 214}}};
static const Layer FAR = {0.25f, 0.60f, {{88, 120, 140}, {198, 142, 112}, {126, 168, 182}}};
static const Layer MID = {0.55f, 0.74f, {{46, 96, 74}, {222, 176, 118}, {112, 176, 82}}};
static const Layer NEAR = {1.0f, 0.875f, {{50, 98, 60}, {236, 202, 146}, {84, 156, 58}}};

/* one wave that fits a whole number of times into the round (so the end meets the start) */
static float wave(float x, float period, int n, float phase) { return sinf(2 * PI * n * x / period + phase); }

/* how high the layer's line is (points up from its base) at world place x in one landscape */
static float ridge(const Layer *l, int biome, float x) {
    float p = LOOP * l->speed, h;
    if (l == &DIST) {                               /* the farthest line, pale */
        if (biome == FOREST) return 70 + 40 * wave(x, p, 2, 2.2f) + 22 * wave(x, p, 5, 0.3f) + 8 * wave(x, p, 13, 1.0f);
        if (biome == DESERT) {
            h = wave(x, p, 3, 0.8f) + 0.4f * wave(x, p, 7, 2.0f);
            return 40 + 40 * (h > 0.45f ? 0.45f : h);
        }
        return 40 + 22 * wave(x, p, 2, 0.5f) + 10 * wave(x, p, 6, 1.9f);
    }
    if (l == &FAR) {
        if (biome == FOREST) {                      /* jagged mountains */
            h = 70 * wave(x, p, 3, 0.4f) + 34 * wave(x, p, 7, 1.3f) + 14 * wave(x, p, 17, 2.1f);
            return 60 + h + 9 * fabsf(wave(x, p, 41, 0.2f));
        }
        if (biome == DESERT) {                      /* table mountains: flat tops, steep sides */
            h = 1.6f * wave(x, p, 4, 2.0f) + 0.5f * wave(x, p, 9, 0.7f);
            h = h > 0.55f ? 0.55f : h;
            return 30 + 85 * (h > -0.2f ? h + 0.2f : 0) / 0.75f;
        }
        return 30 + 26 * wave(x, p, 3, 1.1f) + 12 * wave(x, p, 8, 2.9f);   /* soft blue hills */
    }
    if (l == &MID) {
        if (biome == FOREST) return 22 + 18 * wave(x, p, 9, 0.3f) + 8 * wave(x, p, 21, 1.7f);
        if (biome == DESERT) {                      /* dunes: one side steeper */
            float s = wave(x, p, 11, 0.9f);
            return 26 + 30 * (s + 0.35f * wave(x, p, 22, 0.9f + PI / 2)) + 6 * wave(x, p, 29, 2.2f);
        }
        return 18 + 22 * wave(x, p, 7, 2.4f) + 7 * wave(x, p, 19, 0.6f);
    }
    return 6 + 5 * wave(x, p, 37, 0.8f) + 3 * wave(x, p, 83, 2.6f);
}

/* the road position whose landscape a world place of this layer shows (fixed for that place) */
static float far_road;                          /* (the far layer: the landscape where the bird is) */
static float place_of(const Layer *l, float x, float half_w) { return l->speed < 0.3f ? far_road : (x - half_w) / l->speed; }

static float ridge_at(const Layer *l, float x, float half_w) {
    float w[3], h = 0;
    weights(place_of(l, x, half_w), w);
    for (int b = 0; b < 3; b++) if (w[b] > 0) h += w[b] * ridge(l, b, x);
    return h;
}

/* fill below the layer's line, column by column, the top pixel soft. The sun is up on the right:
   slopes turned to it are lighter. The far forest mountains have snow on their peaks, the table
   mountains of the desert stripes of rock. */
static void draw_layer(CWindow *c, const Layer *l, float road, float haze, Rgb sky_low) {
    float S = (float)c->scale, W = c->pw / S, H = c->ph / S, off = wrap(road * l->speed, LOOP * l->speed);
    for (int px = 0; px < c->pw; px++) {
        float x = (px + 0.5f) / S, wx = off + x, w[3], h = ridge_at(l, wx, W / 2);
        float slope = (ridge_at(l, wx + 9, W / 2) - ridge_at(l, wx - 9, W / 2)) / 18, light;   /* (over 18 points: big shapes, no stripes) */
        float top = (H * l->base - h) * S, snow = 0;
        Rgb k;
        int y0, y;
        uint32_t p, *row;
        weights(place_of(l, wx, W / 2), w);
        light = -slope * (l == &NEAR ? 0.2f : 0.45f);
        light = light < -0.16f ? -0.16f : light > 0.16f ? 0.16f : light;
        k = sum3(l->color, w);
        k = rgb(k.r * (1 + light), k.g * (1 + light), k.b * (1 + light));
        k = mixc(k, sky_low, haze);
        if (l == &FAR && w[FOREST] > 0) {               /* snow above the snow line */
            float hf = ridge(l, FOREST, wx);
            if (hf > 112) snow = (hf - 112) * 0.8f * w[FOREST] * S;
        }
        if (top < 0) top = 0;
        y0 = (int)top;
        if (y0 >= c->ph) continue;
        p = pix(k);
        row = c->pixels + (long)y0 * c->pw + px;
        *row = c_mix(*row, snow > 0 ? pix(mixc(rgb(246, 248, 252), sky_low, haze * 0.5f)) : p, (uint32_t)((1 - (top - y0)) * 255));
        {   /* the light only near the top edge; deeper down the layer's own colour */
            float rim = (l == &NEAR ? 14 : l == &MID ? 34 : 80) * S;
            uint32_t plain = pix(mixc(sum3(l->color, w), sky_low, haze));
            for (y = y0 + 1; y < c->ph; y++) {
                float d = (y - top) / rim;
                c->pixels[(long)y * c->pw + px] = d >= 1 ? plain : c_mix(p, plain, (uint32_t)(d * d * 255));
            }
        }
        if (snow > 0) {
            uint32_t sp = pix(mixc(rgb(240 + 10 * light, 244 + 10 * light, 250), sky_low, haze * 0.5f));
            for (y = y0 + 1; y < c->ph && y < top + snow; y++) c->pixels[(long)y * c->pw + px] = sp;
        }
        if (l == &FAR && w[DESERT] > 0.02f) {           /* layers of rock, level across */
            float strata0 = (H * l->base - 115) * S;
            for (y = y0 + 1; y < c->ph && y < (H * l->base - 4) * S; y++) {
                int band = (int)floorf((y - strata0) / (9 * S));
                if (band & 1) c->pixels[(long)y * c->pw + px] = pix(mixc(k, rgb(k.r * 0.86f, k.g * 0.8f, k.b * 0.78f), w[DESERT]));
            }
        }
    }
}

/* --- Things standing on the layers ------------------------------------------------- */
static CPaint pen;
static CMatrix base_m;                          /* points -> pixels */
static CPath path;

static void shape_fill(CColor color) { c_paint_fill(&pen, &path, base_m, 0, color); c_path_clear(&path); }
static void oval(float x, float y, float rx, float ry, CColor color) { c_path_circle(&path, x, y, rx, ry); shape_fill(color); }
static void tri(float x0, float y0, float x1, float y1, float x2, float y2, CColor color) {
    c_path_move(&path, x0, y0); c_path_line(&path, x1, y1); c_path_line(&path, x2, y2); c_path_close(&path);
    shape_fill(color);
}
static void bar(float x, float y, float w, float h, CColor color) { c_path_rect(&path, x, y, w, h); shape_fill(color); }
static void stem(float x0, float y0, float x1, float y1, float r, CColor color) {   /* a thin line with round ends */
    float dx = x1 - x0, dy = y1 - y0, n = sqrtf(dx * dx + dy * dy);
    if (n < 0.01f) return;
    dx = dx / n * r; dy = dy / n * r;
    c_path_move(&path, x0 - dy, y0 + dx); c_path_line(&path, x1 - dy, y1 + dx);
    c_path_line(&path, x1 + dy, y1 - dx); c_path_line(&path, x0 + dy, y0 - dx); c_path_close(&path);
    shape_fill(color);
}

static void fir(float x, float y, float h, float v, float haze, Rgb sky_low) {
    Rgb g = mixc(mixc(rgb(30, 78, 52), rgb(52, 104, 66), v), sky_low, haze);
    Rgb d = mixc(g, rgb(10, 30, 20), 0.25f);
    bar(x - h * 0.03f, y - h * 0.18f, h * 0.06f, h * 0.2f, col(mixc(rgb(86, 60, 40), sky_low, haze), 1));
    for (int k = 0; k < 3; k++) {                  /* three tiers, smaller to the top */
        float b = y - h * (0.12f + 0.26f * k), t = y - h * (0.55f + 0.2f * k), r = h * (0.27f - 0.06f * k);
        tri(x - r, b, x + r, b, x, t, col(k & 1 ? d : g, 1));
    }
}
static void round_tree(float x, float y, float h, float v, float haze, Rgb sky_low) {
    Rgb g = mixc(mixc(rgb(72, 148, 60), rgb(110, 170, 70), v), sky_low, haze);
    stem(x, y, x, y - h * 0.5f, h * 0.05f, col(mixc(rgb(110, 80, 52), sky_low, haze), 1));
    oval(x, y - h * 0.68f, h * 0.34f, h * 0.3f, col(g, 1));
    oval(x - h * 0.17f, y - h * 0.55f, h * 0.22f, h * 0.19f, col(mixc(g, rgb(40, 100, 40), 0.25f), 1));
    oval(x + h * 0.08f, y - h * 0.8f, h * 0.16f, h * 0.13f, col(mixc(g, rgb(255, 255, 200), 0.15f), 1));
}
static void cactus(float x, float y, float h, float v, float haze, Rgb sky_low) {
    CColor g = col(mixc(mixc(rgb(70, 128, 82), rgb(98, 148, 90), v), sky_low, haze), 1);
    float r = h * 0.09f;
    stem(x, y, x, y - h, r, g);
    stem(x - r * 2.6f, y - h * 0.45f, x - r * 2.6f, y - h * 0.75f, r * 0.75f, g);     /* the arms */
    stem(x - r * 2.6f, y - h * 0.45f, x, y - h * 0.45f, r * 0.75f, g);
    if (v > 0.4f) {
        stem(x + r * 2.4f, y - h * 0.58f, x + r * 2.4f, y - h * 0.82f, r * 0.7f, g);
        stem(x + r * 2.4f, y - h * 0.58f, x, y - h * 0.58f, r * 0.7f, g);
    }
}
static void rock(float x, float y, float s, float haze, Rgb sky_low) {
    oval(x, y - s * 0.3f, s, s * 0.55f, col(mixc(rgb(170, 120, 92), sky_low, haze), 1));
    oval(x - s * 0.25f, y - s * 0.5f, s * 0.5f, s * 0.25f, col(mixc(rgb(205, 160, 125), sky_low, haze), 1));
}

static void barrel(float x, float y, float s, float haze, Rgb sky_low) {     /* a round cactus with ribs */
    Rgb g = mixc(rgb(84, 140, 84), sky_low, haze);
    oval(x, y - s * 0.55f, s * 0.6f, s * 0.6f, col(g, 1));
    for (int k = -1; k <= 1; k++) stem(x + k * s * 0.28f, y - s * 0.1f, x + k * s * 0.22f, y - s, s * 0.04f, col(mixc(g, rgb(30, 70, 40), 0.35f), 1));
    oval(x, y - s * 1.1f, s * 0.13f, s * 0.1f, col(rgb(236, 80, 120), 1));              /* its flower */
}
static void pear(float x, float y, float s, float haze, Rgb sky_low) {     /* a prickly pear: flat pads */
    CColor g = col(mixc(rgb(96, 150, 92), sky_low, haze), 1), d = col(mixc(rgb(70, 124, 74), sky_low, haze), 1);
    oval(x, y - s * 0.45f, s * 0.32f, s * 0.45f, g);
    oval(x - s * 0.3f, y - s * 0.95f, s * 0.24f, s * 0.32f, d);
    oval(x + s * 0.28f, y - s * 1.05f, s * 0.26f, s * 0.34f, g);
    oval(x + s * 0.28f, y - s * 1.42f, s * 0.08f, s * 0.07f, col(rgb(220, 60, 90), 1));
}
static void bush(float x, float y, float s, float v, float haze, Rgb sky_low) {    /* round, with blossoms or berries */
    Rgb g = mixc(rgb(76, 146, 62), sky_low, haze);
    static const Rgb dot[3] = {{240, 120, 160}, {250, 240, 250}, {200, 40, 60}};
    oval(x - s * 0.4f, y - s * 0.45f, s * 0.55f, s * 0.45f, col(mixc(g, rgb(40, 100, 40), 0.2f), 1));
    oval(x + s * 0.35f, y - s * 0.5f, s * 0.6f, s * 0.5f, col(g, 1));
    oval(x, y - s * 0.8f, s * 0.5f, s * 0.42f, col(mixc(g, rgb(200, 230, 140), 0.15f), 1));
    for (int k = 0; k < 7; k++)
        oval(x + s * (hash((int)(v * 1000) + k) - 0.5f) * 1.6f, y - s * (0.3f + 0.7f * hash((int)(v * 977) + k * 3)),
             s * 0.07f, s * 0.07f, col(mixc(dot[(int)(v * 2.99f)], sky_low, haze), 1));
}
static void mushroom(float x, float y, float s, float v) {
    bar(x - s * 0.12f, y - s * 0.55f, s * 0.24f, s * 0.55f, col(rgb(238, 232, 214), 1));
    c_path_move(&path, x - s * 0.5f, y - s * 0.5f);
    c_path_curve(&path, x - s * 0.45f, y - s * 1.1f, x + s * 0.45f, y - s * 1.1f, x + s * 0.5f, y - s * 0.5f);
    c_path_close(&path);
    shape_fill(col(v < 0.5f ? rgb(214, 44, 40) : rgb(176, 110, 60), 1));
    if (v < 0.5f) for (int k = 0; k < 3; k++) oval(x + s * (k - 1) * 0.24f, y - s * (0.7f + 0.08f * (k & 1)), s * 0.06f, s * 0.05f, col(rgb(255, 255, 255), 1));
}
static float now_t;                             /* (the time of this picture, for things that move by themselves) */
static void tumbleweed(float x, float y, float s, float v) {     /* rolls in the wind, bouncing */
    float a = now_t * 5 + v * 9, hop = fabsf(sinf(now_t * 3.1f + v * 7)) * s * 0.9f, cx = x, cy = y - s - hop;
    oval(cx, y - 1, s * 0.9f, s * 0.2f, col(rgb(150, 110, 70), 0.25f));                    /* its shadow */
    for (int k = 0; k < 7; k++) {
        float b = a + k * PI / 7;
        stem(cx - cosf(b) * s, cy - sinf(b) * s, cx + cosf(b) * s * 0.9f, cy + sinf(b) * s * 0.8f, 0.9f, col(rgb(168, 132, 86), 0.9f));
    }
}
static void daisy(float x, float y, float r) {
    for (int k = 0; k < 7; k++) oval(x + cosf(k * 2 * PI / 7) * r, y + sinf(k * 2 * PI / 7) * r, r * 0.65f, r * 0.65f, col(rgb(252, 252, 248), 1));
    oval(x, y, r * 0.6f, r * 0.6f, col(rgb(250, 196, 40), 1));
}
static void tulip(float x, float y, float r, Rgb c) {
    c_path_move(&path, x - r, y - r); c_path_line(&path, x - r * 0.5f, y - r * 0.2f); c_path_line(&path, x, y - r);
    c_path_line(&path, x + r * 0.5f, y - r * 0.2f); c_path_line(&path, x + r, y - r);
    c_path_curve(&path, x + r, y + r * 0.8f, x - r, y + r * 0.8f, x - r, y - r); c_path_close(&path);
    shape_fill(col(c, 1));
}

/* the things of one layer that are on the screen now: one place every `gap` points, most of them used */
typedef void (*Thing)(float x, float y, int biome, float v1, float v2, float haze, Rgb sky_low);
static void things(CWindow *c, const Layer *l, float road, float gap, float haze, Rgb sky_low, Thing draw) {
    float S = (float)c->scale, W = c->pw / S, H = c->ph / S, period = LOOP * l->speed;
    float off = wrap(road * l->speed, period);
    int n = (int)(period / gap + 0.5f);
    float step = period / n;
    int k0 = (int)floorf((off - 120) / step), k1 = (int)ceilf((off + W + 120) / step);
    for (int k = k0; k <= k1; k++) {
        int i = ((k % n) + n) % n;
        float wx = i * step + step * 0.8f * hash(i * 3 + 1), x = k * step + step * 0.8f * hash(i * 3 + 1) - off;
        float w[3], pick = hash(i * 3 + 2);
        int biome = 0;
        weights(place_of(l, wx, W / 2), w);
        while (biome < 2 && pick > w[biome]) pick -= w[biome++];
        draw(x, H * l->base - ridge_at(l, wx, W / 2) + 2, biome, hash(i * 7 + 5), hash(i * 11 + 3), haze, sky_low);
    }
}
static void mid_thing(float x, float y, int biome, float v1, float v2, float haze, Rgb sky_low) {
    if (biome == FOREST) {
        if (v1 < 0.82f) fir(x, y, 70 + 70 * v1, v2, haze, sky_low);
        else if (v1 < 0.92f) round_tree(x, y, 70 + 30 * v2, v2 * 0.3f, haze, sky_low);
        else rock(x, y, 12 + 8 * v2, haze, sky_low);
        return;
    }
    if (biome == DESERT) {
        if (v1 < 0.28f) cactus(x, y, 44 + 34 * v2, v2, haze, sky_low);
        else if (v1 < 0.4f) rock(x, y, 10 + 12 * v2, haze, sky_low);
        else if (v1 < 0.5f) barrel(x, y, 12 + 6 * v2, haze, sky_low);
        else if (v1 < 0.58f) pear(x, y, 18 + 8 * v2, haze, sky_low);
        return;
    }
    if (v1 < 0.33f) round_tree(x, y, 60 + 45 * v2, v2, haze, sky_low);
    else if (v1 < 0.62f) bush(x, y, 14 + 8 * v2, v2, haze, sky_low);
}
static void near_thing(float x, float y, int biome, float v1, float v2, float haze, Rgb sky_low) {
    static const Rgb petal[4] = {{232, 64, 72}, {250, 210, 60}, {250, 250, 245}, {170, 90, 210}};
    (void)haze; (void)sky_low;
    if (biome == FOREST) {                          /* ferns, mushrooms, stones */
        CColor g = col(rgb(40 + 30 * v2, 96 + 30 * v2, 52), 1);
        if (v1 < 0.5f) for (int k = -2; k <= 2; k++) stem(x, y, x + k * 7, y - 16 - 6 * v2 + fabsf((float)k) * 4, 1.6f, g);
        else if (v1 < 0.62f) mushroom(x, y, 9 + 5 * v2, v2);
        else if (v1 < 0.7f) oval(x, y - 3, 6 + 4 * v2, 4 + 2 * v2, col(rgb(118, 122, 112), 1));
        return;
    }
    if (biome == DESERT) {                          /* pebbles, dry bushes, now and then a tumbleweed */
        if (v1 < 0.25f) oval(x, y - 2, 4 + 4 * v2, 2.5f + 2 * v2, col(rgb(186, 140, 104), 1));
        else if (v1 < 0.33f)
            for (int k = -2; k <= 2; k++) stem(x, y, x + k * 6, y - 10 - 4 * v2, 1.1f, col(rgb(150, 120, 80), 1));
        else if (v1 < 0.355f) tumbleweed(x, y, 10 + 4 * v2, v2);
        return;
    }
    {                                               /* grass and flowers */
        CColor g = col(rgb(70 + 30 * v2, 150 + 25 * v2, 52), 1);
        stem(x, y, x - 4, y - 13 - 6 * v2, 1.3f, g);
        stem(x + 3, y, x + 5, y - 16 - 5 * v1, 1.3f, g);
        if (v1 < 0.6f) {
            float fx = x + 9, fy = y - 18 - 12 * v2;
            stem(x + 8, y, fx, fy, 1.1f, g);
            stem(x + 8, y - 6, x + 13, y - 10, 1.6f, g);              /* a leaf */
            if (v1 < 0.2f) daisy(fx, fy, 2.6f);
            else if (v1 < 0.35f) tulip(fx, fy, 3.6f, petal[(int)(v2 * 3.99f) == 2 ? 0 : (int)(v2 * 3.99f)]);
            else {
                oval(fx, fy, 4.2f, 4.2f, col(petal[(int)(v2 * 3.99f)], 1));
                oval(fx, fy, 1.7f, 1.7f, col(rgb(250, 190, 40), 1));
            }
        }
    }
}

/* --- Life in the air ---------------------------------------------------------------- */
/* a far bird: two thin wings, beating (a = how much is seen) */
static void far_bird(float x, float y, float s, float beat, Rgb c, float a) {
    float up = s * (0.15f + 0.45f * beat);
    stem(x - s, y - up, x, y, s * 0.09f, col(c, a));
    stem(x, y, x + s, y - up, s * 0.09f, col(c, a));
}
static void flock(float W, float H, float t, float a) {          /* a V of birds, slowly across */
    float period = 34, f = wrap(t, period) / period, x0 = W * 1.15f - f * W * 1.5f, y0 = H * 0.2f + 18 * sinf(t * 0.4f);
    for (int i = 0; i < 7; i++) {
        int side = i & 1 ? 1 : -1, row = (i + 1) / 2;
        far_bird(x0 + row * 16, y0 + side * row * 9, 5, 0.5f + 0.5f * sinf(t * 7 + i * 1.7f), rgb(50, 60, 70), a);
    }
}
static void vultures(float W, float H, float t, float a) {       /* two big birds gliding in circles over the desert */
    for (int i = 0; i < 2; i++) {
        float an = t * 0.35f + i * PI, x = W * (0.62f + 0.07f * i) + 70 * cosf(an), y = H * 0.3f + 22 * sinf(an);
        far_bird(x, y, 13, 0.25f + 0.1f * sinf(t * 1.3f + i), rgb(60, 44, 40), a);
    }
}
static void sun_rays(float W, float H, float a) {                /* light falling through the forest, from the upper right */
    for (int i = 0; i < 5; i++) {
        float x = W * (0.25f + 0.17f * i), wd = 30 + 26 * hash(i + 300);
        c_path_move(&path, x, 0); c_path_line(&path, x + wd, 0);
        c_path_line(&path, x - H * 0.45f + wd * 2.2f, H * 0.9f); c_path_line(&path, x - H * 0.45f, H * 0.9f); c_path_close(&path);
        shape_fill(col(rgb(255, 250, 220), a * (0.05f + 0.04f * hash(i + 310))));
    }
}
static void leaves(float W, float H, float t, float a) {         /* a few leaves sailing down */
    for (int i = 0; i < 9; i++) {
        float f = wrap(t / (9 + 5 * hash(i + 500)) + hash(i + 510), 1), x = W * (1.05f - f * 1.2f) + 40 * sinf(t * 1.4f + i);
        float y = H * (f * 1.1f - 0.05f), an = t * 2.4f + i, r = 5 + 2 * hash(i + 520);
        CMatrix keep = base_m, m = {cosf(an) * base_m.a, sinf(an) * base_m.a, -sinf(an) * base_m.a, cosf(an) * base_m.a, x * base_m.a, y * base_m.a};
        base_m = m;
        oval(0, 0, r, r * 0.45f, col(hash(i + 530) < 0.5f ? rgb(206, 120, 40) : rgb(170, 160, 50), a * 0.9f));
        base_m = keep;
    }
}
static void butterflies(float W, float H, float t, float a) {    /* fluttering over the flowers */
    static const Rgb wingc[3] = {{250, 140, 40}, {90, 150, 240}, {245, 230, 90}};
    for (int i = 0; i < 4; i++) {
        float x = W * (0.12f + 0.24f * i) + 50 * sinf(t * 0.7f + i * 2) + 20 * sinf(t * 2.1f + i);
        float y = H * 0.8f + 26 * sinf(t * 1.1f + i * 1.3f) + 8 * sinf(t * 4.3f + i);
        float open = 0.25f + 0.75f * fabsf(sinf(t * 14 + i * 1.9f));
        Rgb c = wingc[i % 3];
        oval(x - 4 * open, y - 3, 4.5f * open, 4, col(c, a));
        oval(x + 4 * open, y - 3, 4.5f * open, 4, col(c, a));
        oval(x - 3 * open, y + 2, 3 * open, 2.6f, col(mixc(c, rgb(0, 0, 0), 0.2f), a));
        oval(x + 3 * open, y + 2, 3 * open, 2.6f, col(mixc(c, rgb(0, 0, 0), 0.2f), a));
        stem(x, y - 4, x, y + 4, 0.8f, col(rgb(40, 30, 30), a));
    }
}

/* --- The hummingbird -------------------------------------------------------------- */
static CMatrix bird_m;
static void b_fill(CColor color) { c_paint_fill(&pen, &path, bird_m, 0, color); c_path_clear(&path); }
static void b_oval(float x, float y, float rx, float ry, float turn, CColor color) {
    CMatrix keep = bird_m, r = {cosf(turn), sinf(turn), -sinf(turn), cosf(turn), x, y};
    c_path_circle(&path, 0, 0, rx, ry);
    bird_m = c_matrix_mul(r, keep);
    b_fill(color);
    bird_m = keep;
}
/* a wing: a long leaf from the shoulder, turned by `an` (0 = straight back) */
static void wing(float an, float len, CColor color, int feathers) {
    CMatrix keep = bird_m, r = {cosf(an), sinf(an), -sinf(an), cosf(an), 4, -10};
    c_path_move(&path, 0, 0);
    c_path_curve(&path, -len * 0.3f, -9, -len * 0.8f, -9, -len, -2);
    c_path_curve(&path, -len * 0.75f, 4, -len * 0.3f, 6, 0, 3);
    c_path_close(&path);
    bird_m = c_matrix_mul(r, keep);
    b_fill(color);
    if (feathers) {                                     /* the long flight feathers: darker lines to the tip */
        for (int k = 0; k < 4; k++) {
            float e = -len * (0.62f + 0.1f * k), f = -len * (0.25f + 0.06f * k);
            c_path_move(&path, f, -1.2f - k * 0.6f); c_path_line(&path, e, -3.5f + k * 1.6f);
            c_path_line(&path, e, -2.6f + k * 1.6f); c_path_line(&path, f, 0.2f - k * 0.6f); c_path_close(&path);
            b_fill(C_RGBA(14, 70, 56, 150));
        }
        c_path_move(&path, -2, -1); c_path_curve(&path, -len * 0.2f, -7, -len * 0.4f, -6, -len * 0.45f, -2);
        c_path_curve(&path, -len * 0.3f, 2, -len * 0.15f, 3, -2, 2); c_path_close(&path);
        b_fill(C_RGBA(120, 220, 170, 150));             /* light on the shoulder */
    }
    bird_m = keep;
}
static void bird(float cx, float cy, float size, float tilt, float t) {
    float S = c_matrix_scale(base_m), k = size / 100.0f, beat = sinf(t * 2 * PI * 9.0f);
    float up = 1.15f + 0.9f * beat;                     /* the wing goes from far up to down behind */
    CMatrix m = {k * cosf(tilt) * S, k * sinf(tilt) * S, -k * sinf(tilt) * S, k * cosf(tilt) * S, cx * S, cy * S};
    bird_m = m;
    /* the blur of the beating wings: a faint fan */
    for (int i = 0; i < 5; i++) wing(0.25f + 0.45f * i, 74, C_RGBA(190, 225, 210, 40), 0);
    wing(up + 0.25f, 70, C_RGBA(30, 110, 84, 235), 0);    /* the far wing */
    for (int k = 0; k < 4; k++) {                         /* the tail: four feathers, fanned, white tips */
        float an = -0.2f + 0.14f * k + 0.04f * sinf(t * 3), ca = cosf(an), sa = sinf(an);
        float bx = -24, by = 6, tx = bx - 46 * ca, ty = by + 46 * sa;
        c_path_move(&path, bx, by - 3); c_path_line(&path, tx + 2 * sa, ty - 4 * ca); c_path_line(&path, tx - 3 * ca, ty + 1);
        c_path_line(&path, tx - 2 * sa, ty + 4 * ca); c_path_line(&path, bx, by + 3); c_path_close(&path);
        b_fill(k & 1 ? C_RGB(26, 84, 68) : C_RGB(18, 62, 52));
        b_oval(tx + 2 * ca, ty - 2 * sa, 3.4f, 2.2f, -an, C_RGBA(240, 244, 240, 220));
    }
    b_oval(0, 2, 34, 16, -0.12f, C_RGB(34, 158, 108));    /* the body */
    b_oval(-4, -6, 26, 7, -0.12f, C_RGB(58, 190, 130));   /* (light on the back) */
    b_oval(6, 10, 24, 8, -0.1f, C_RGB(228, 236, 226));    /* the belly */
    b_oval(-10, 12, 18, 5, -0.1f, C_RGBA(150, 170, 150, 90));   /* (shadow under the belly) */
    b_oval(28, 5, 11, 9, 0.2f, C_RGB(206, 28, 72));       /* the red throat */
    b_oval(30, 3, 5, 3.4f, 0.2f, C_RGB(255, 120, 150));
    b_oval(34, -8, 14, 13, 0, C_RGB(30, 140, 98));        /* the head */
    b_oval(31, -14, 8, 4, -0.3f, C_RGB(70, 196, 140));
    c_path_move(&path, 45, -10); c_path_line(&path, 100, -6); c_path_line(&path, 100, -4.6f);
    c_path_line(&path, 45, -4); c_path_close(&path);
    b_fill(C_RGB(36, 34, 38));                            /* the long beak */
    b_oval(39, -10, 2.8f, 2.8f, 0, C_RGB(12, 12, 14));    /* the eye */
    b_oval(40, -11, 0.9f, 0.9f, 0, C_RGB(255, 255, 255));
    wing(up, 72, C_RGBA(44, 150, 110, 245), 1);           /* the near wing */
}

/* --- The whole picture --------------------------------------------------------------- */
float c_journey_length(void) { return LOOP / SPEED; }

void c_journey_frame(CWindow *c, float t) {
    static const Rgb sky_top[3] = {{118, 168, 196}, {84, 146, 214}, {62, 142, 232}};
    static const Rgb sky_low[3] = {{206, 226, 214}, {252, 214, 158}, {196, 226, 250}};
    float S = (float)c->scale, W = c->pw / S, H = c->ph / S;
    float road = wrap(t * SPEED, LOOP), w[3];
    now_t = t;
    Rgb top, low;
    far_road = road + W * 0.42f;
    weights(far_road, w);                                 /* the landscape where the bird is */
    top = sum3(sky_top, w);
    low = sum3(sky_low, w);
    for (int y = 0; y < c->ph; y++) {                     /* the sky */
        uint32_t p = pix(mixc(top, low, smooth((float)y / (c->ph * 0.72f))));
        uint32_t *row = c->pixels + (long)y * c->pw;
        for (int x = 0; x < c->pw; x++) row[x] = p;
    }
    c_paint_start(&pen, c);
    {
        CMatrix m = {S, 0, 0, S, 0, 0};
        base_m = m;
    }
    if (w[DESERT] > 0) {                                  /* the desert sun, with a glow */
        for (int g = 4; g >= 1; g--) oval(W * 0.76f, H * 0.2f, 40.0f + g * 22, 40.0f + g * 22, col(rgb(255, 236, 170), w[DESERT] * 0.08f));
        oval(W * 0.76f, H * 0.2f, 42, 42, col(rgb(255, 238, 180), w[DESERT]));
    }
    if (w[MEADOW] > 0) oval(W * 0.8f, H * 0.17f, 26, 26, col(rgb(255, 250, 220), w[MEADOW] * 0.9f));
    {                                                     /* clouds, slow (none over the desert) */
        float a = w[FOREST] * 0.55f + w[MEADOW] * 0.95f, period = LOOP * 0.2f, off = wrap(road * 0.2f, period);
        if (a > 0.02f)
            for (int i = 0; i < 8; i++) {
                float x = wrap(i * period / 8 + 60 * hash(i) - off, period) - 120, y = H * (0.1f + 0.22f * hash(i + 40));
                float s = 0.7f + 0.6f * hash(i + 80);
                if (x > W + 120) continue;
                oval(x, y, 46 * s, 15 * s, col(rgb(255, 255, 255), a * 0.8f));
                oval(x + 26 * s, y - 9 * s, 30 * s, 16 * s, col(rgb(255, 255, 255), a * 0.8f));
                oval(x - 22 * s, y - 4 * s, 24 * s, 12 * s, col(rgb(255, 255, 255), a * 0.7f));
            }
    }
    if (w[FOREST] + w[MEADOW] > 0.05f) flock(W, H, t, w[FOREST] * 0.6f + w[MEADOW] * 0.8f);
    if (w[DESERT] > 0.05f) vultures(W, H, t, w[DESERT] * 0.75f);
    draw_layer(c, &DIST, road, 0.55f, low);
    draw_layer(c, &FAR, road, 0.35f, low);
    draw_layer(c, &MID, road, 0.06f, low);
    things(c, &MID, road, 58, 0.06f, low, mid_thing);
    draw_layer(c, &NEAR, road, 0, low);
    things(c, &NEAR, road, 22, 0, low, near_thing);
    if (w[FOREST] > 0.05f) { sun_rays(W, H, w[FOREST]); leaves(W, H, t, w[FOREST]); }
    if (w[MEADOW] > 0.05f) butterflies(W, H, t, w[MEADOW]);
    {                                                     /* the bird: bobbing a little, leaning into it */
        float bob = sinf(t * 2 * PI * 0.45f), size = H * 0.13f;
        if (size < 60) size = 60;
        bird(W * 0.42f, H * 0.42f + bob * H * 0.03f, size, -0.06f - 0.08f * cosf(t * 2 * PI * 0.45f), t);
    }
    c_path_free(&path);
    c_paint_end(&pen);
}
