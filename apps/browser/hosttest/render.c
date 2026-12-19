/* Host test: render an HTML file into a PNG-able PPM.
   render <file.html> <width> <out.ppm> [max_height] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../browser.h"
#ifdef WITH_JS
#include "../js.h"
#include <unistd.h>
static Document *hook_doc;
static Layout *hook_lay;
static int hook_w, hook_n;
static double hook_ms;
static double now(void);
static void hook_layout(void *arg) {
    (void)arg;
    double h0 = now();
    css_compute(hook_doc, hook_w);
    double h1 = now();
    layout_free(hook_lay);
    memset(hook_lay, 0, sizeof(*hook_lay));
    layout_document(hook_doc, hook_lay, hook_w, 800);
    hook_n++;
    hook_ms += now() - h0;
    if (getenv("HOOKLOG")) fprintf(stderr, "forced layout %d: %.1f ms (css %.1f)\n", hook_n, now() - h0, h1 - h0);
}
#endif

static char *fetch(const char *url, size_t *n) {
    char cmd[4096];
    unsigned h = 5381;
    for (const char *p = url; *p; p++) h = h * 33 + (unsigned char)*p;
    snprintf(cmd, sizeof(cmd), "mkdir -p /tmp/bt/cache; f=/tmp/bt/cache/%08x; [ -f $f ] || curl -sL --compressed --max-time 20 -A 'Mozilla/5.0' '%s' -o $f; cat $f", h, url);
    FILE *p = popen(cmd, "r");
    if (!p) return 0;
    CBuf b = {0};
    char tmp[65536];
    size_t k;
    while ((k = fread(tmp, 1, sizeof(tmp), p)) > 0) c_buf_add(&b, tmp, k);
    pclose(p);
    *n = b.len;
    return b.data;
}

static Image *images;
Image *image_get(const char *url) {
    for (Image *i = images; i; i = i->next) if (!strcmp(i->url, url)) return i;
    Image *im = calloc(1, sizeof(Image));
    im->url = strdup(url);
    im->state = IMG_FAILED;
    CUrl u;
    if (getenv("NOIMG")) { im->next = images; images = im; return im; }
    if (c_url_parse(url, &u) == 0 && (!strcmp(u.scheme, "http") || !strcmp(u.scheme, "https"))) {
        size_t n;
        unsigned char *d = (unsigned char *)fetch(url, &n);
        if (d && image_decode(d, n, im) == 0) im->state = IMG_OK;
        else fprintf(stderr, "image failed: %s\n", url);
        free(d);
    } else if (c_url_parse(url, &u) == 0 && !strcmp(u.scheme, "file")) {
        FILE *f = fopen(u.path, "rb");
        if (f) {
            fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
            unsigned char *d = malloc(n);
            fread(d, 1, n, f); fclose(f);
            if (image_decode(d, n, im) == 0) im->state = IMG_OK;
            else fprintf(stderr, "image failed: %s\n", url);
            free(d);
        }
    }
    im->next = images;
    images = im;
    return im;
}

static char *read_file(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); *n = ftell(f); fseek(f, 0, SEEK_SET);
    char *d = malloc(*n + 1);
    fread(d, 1, *n, f); d[*n] = 0; fclose(f);
    return d;
}

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }

/* the style sheets of <link rel=stylesheet>: from the web (cached) or from a file */
static void load_css(Document *d) {
    for (int i = 0; i < d->ncss; i++) {
        if (!d->css[i].url) continue;
        CUrl u;
        if (c_url_parse(d->css[i].url, &u) == 0 && strcmp(u.scheme, "file")) {
            size_t m;
            d->css[i].text = fetch(d->css[i].url, &m);
            fprintf(stderr, "css %s: %zu bytes\n", d->css[i].url, m);
        } else if (c_url_parse(d->css[i].url, &u) == 0 && !strcmp(u.scheme, "file")) {
            size_t m;
            char *t = read_file(u.path, &m);
            if (t) d->css[i].text = t;
        }
    }
}

#ifdef WITH_JS
/* run the page's scripts for up to $JS ms (1500), laying out again when they change the page */
static void run_js(Document *d, Layout *l, const char *url, int W) {
    double j0 = now();
    JsPage *js = js_page_new(d, url);
    hook_doc = d; hook_lay = l; hook_w = W;
    js_set_layout_hook(js, hook_layout, 0);
    js_set_view(js, W, 800, 0);
    double busy_late = 0; int ticks_late = 0;
    int limit = atoi(getenv("JS")) > 1 ? atoi(getenv("JS")) : 1500, changed = 0;
    while (js && now() - j0 < limit) {
        double k0 = now();
        int next = js_tick(js);
        if (now() - j0 > 6000) { busy_late += now() - k0; ticks_late++; }

        int ch = js_take_changes(js);
        changed |= ch;
        if (getenv("STEADY") && (ch & JS_CH_DOM) && now() - j0 > 3000) {
            /* like the UI: style + lay out again after a script changed the page */
            static int nre; static double re_ms;
            double r0 = now();
            css_compute(d, W); layout_free(l); memset(l, 0, sizeof(*l)); layout_document(d, l, W, 800);
            re_ms += now() - r0; nre++;
            fprintf(stderr, "steady relayout %d at %.0f ms: %.1f ms (total %.0f)\n", nre, now() - j0, now() - r0, re_ms);
        }
        if (next < 0) break;
        usleep((next > 20 ? 20 : next) * 1000);
    }
    if (getenv("STEADY")) fprintf(stderr, "steady js: %.0f ms in %d ticks after 6 s\n", busy_late, ticks_late);
    char nav[2048];
    if (js && js_take_nav(js, nav, sizeof(nav))) fprintf(stderr, "js navigates to %s\n", nav);
    fprintf(stderr, "js: %.0f ms, changes %d, forced layouts %d (%.0f ms), title now: %s\n", now() - j0, changed, hook_n, hook_ms, d->title);
    if (getenv("DOM")) { CBuf b = {0}; html_serialize(d->root, &b, 0); fwrite(b.data, 1, b.len, stdout); c_buf_free(&b); }
    if (changed & JS_CH_DOM) {
        css_compute(d, W);
        layout_free(l);
        memset(l, 0, sizeof(*l));
        layout_document(d, l, W, 800);
    }
    js_page_free(js);
}
#endif

/* a window of W x 800 points: whole repaints and 80-point scroll steps, as the UI does them */
static void bench(Layout *l, int W, int scale) {
    CWindow v = {0};
    v.scale = scale; v.w = W; v.h = 800; v.pw = W * v.scale; v.ph = 800 * v.scale;
    v.pixels = calloc((size_t)v.pw * v.ph, 4);
    int reps = 0; double b0 = now();
    for (int y = 0; y + 800 <= l->height && reps < 20; y += 400, reps++) { c_clip(&v, 0, 0, 0, 0); paint_layout(&v, l, 0, 0, W, y, 800); }
    double b1 = now();
    int steps = 0;
    for (int y = 0; y + 880 <= l->height && steps < 60; y += 80, steps++) {
        memmove(v.pixels, v.pixels + (size_t)80 * v.scale * v.pw, (size_t)v.pw * 4 * (800 - 80) * v.scale);
        c_clip(&v, 0, 0, 0, 0); paint_layout(&v, l, 0, 720, W, y + 720, 80);
    }
    double b2 = now();
    fprintf(stderr, "bench: full repaint %.1f ms (x%d), scroll step %.2f ms (x%d), %dx%d px\n",
            reps ? (b1 - b0) / reps : 0, reps, steps ? (b2 - b1) / steps : 0, steps, v.pw, v.ph);
}

/* every item of the layout, for comparing */
static void print_items(const Layout *l) {
    for (int i = 0; i < l->n; i++) {
        const Item *it = &l->items[i];
        fprintf(stderr, "item %2d kind=%d L%d %4d,%4d %4dx%3d f%d text=%.40s\n", i, it->kind, it->layer, it->x, it->y, it->w, it->h,
                it->font, it->kind == 1 && it->text ? it->text : "");
    }
}

/* the picture as a PPM file */
static void write_ppm(const char *path, const CWindow *win) {
    FILE *o = fopen(path, "wb");
    fprintf(o, "P6\n%d %d\n255\n", win->pw, win->ph);
    for (long i = 0; i < (long)win->pw * win->ph; i++) {
        uint32_t p = win->pixels[i];
        unsigned char rgb[3] = {(p >> 16) & 255, (p >> 8) & 255, p & 255};
        fwrite(rgb, 1, 3, o);
    }
    fclose(o);
}

int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage\n"); return 1; }
    size_t n;
    char *data = read_file(argv[1], &n);
    if (!data) { perror(argv[1]); return 1; }
    int W = atoi(argv[2]);
    int maxh = argc > 4 ? atoi(argv[4]) : 3000;
    char url[2048];
    char real[1024];
    realpath(argv[1], real);
    snprintf(url, sizeof(url), "file://%s", real);
    if (argc > 5) snprintf(url, sizeof(url), "%s", argv[5]);
    double t0 = now();
    Document *d = html_parse(data, n, url);
    double t1 = now();
    load_css(d);
    css_compute(d, W);
    double t2 = now();
    Layout l = {0};
    layout_document(d, &l, W, 800);
    double t3 = now();
#ifdef WITH_JS
    if (getenv("JS") && js_page_has_scripts(d)) {
        run_js(d, &l, url, W);
        t3 = now();
    }
#endif
    int H = l.height < maxh ? l.height : maxh;
    if (H < 50) H = 50;
    CWindow win = {0};
    win.scale = c_scale();
    win.w = W; win.h = H;
    win.pw = W * win.scale; win.ph = H * win.scale;
    win.pixels = calloc((size_t)win.pw * win.ph, 4);
    c_clip(&win, 0, 0, 0, 0);
    paint_layout(&win, &l, 0, 0, W, 0, H);
    double t4 = now();
    if (getenv("BENCH")) bench(&l, W, win.scale);
    fprintf(stderr, "title: %s\nparse %.1f ms, css %.1f ms, layout %.1f ms (%d items, h=%d), paint %.1f ms\n",
            d->title, t1 - t0, t2 - t1, t3 - t2, l.n, l.height, t4 - t3);
    if (getenv("PROF")) { extern void prof_report(void); prof_report(); }
    if (getenv("ITEMS")) print_items(&l);
    write_ppm(argv[3], &win);
    return 0;
}
