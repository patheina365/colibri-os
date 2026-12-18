/* Viewer for PDF: the pages below each other, with search, marking and links. The file reader reads the
   PDF and draws its pages (c_read_page: only the part one sees of a big page).
   The pages are drawn one by one while nothing else is to do (work), so that
   scrolling never waits; until a page is ready, an older picture of it stands in. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <colibri.h>

#define GAP 14                          /* between pages, points */
#define WHOLE 16000000                  /* up to so many pixels a page is drawn whole, above only the part one sees */
#define MOST_PIXELS 70000000            /* all pictures together */
#define PICTURES 40
#define MOST_LETTERS 4000000            /* texts of pages that are kept */

static CRead *pdf;
static char note[200];                  /* what a page could not show */
static int pages, W, H;
static float *pw, *ph;                  /* sizes of the pages, points */
static double *py;                      /* where each starts at zoom 1, without the gaps */
static float widest;
static float zoom;                      /* 0 = as wide as the view */
static double top, left_;               /* scrolled, in points of the view */
static struct { int page; float scale; int x, y, w, h; uint32_t *px; unsigned used; } pic[PICTURES];       /* x, y: which part of the page (real pixels) */
static unsigned clock_;
static int no_room;                     /* a page did not fit into the memory: wait for the next step of the person */

static float z(void) { float f; if (zoom > 0) return zoom; f = (W - 2 * GAP - 14) / widest; return f > 2 ? 2 : f < 0.05f ? 0.05f : f; }
static double page_top(int p) { return py[p] * z() + (p + 1) * (double)GAP; }
static double all_high(void) { return page_top(pages - 1) + ph[pages - 1] * z() + GAP; }
static float page_left(int p) { float w = pw[p] * z(), room = (float)W - 14; return (w + 2 * GAP < room ? (room - w) / 2 : GAP) - (float)left_; }
static int page_at(double y) {          /* the page that is at this height (or the next one) */
    int lo = 0, hi = pages - 1;
    while (lo < hi) { int m = (lo + hi) / 2; if (page_top(m) + ph[m] * z() < y) lo = m + 1; else hi = m; }
    return lo;
}
static void inside(void) {
    double most = all_high() - H, wide = widest * z() + 2 * GAP - (W - 14);
    if (top > most) top = most;
    if (top < 0) top = 0;
    if (left_ > wide) left_ = wide;
    if (left_ < 0) left_ = 0;
}

/* --- Letters: searching and marking ------------------------------------------------------- */
typedef struct { int n; CPdfChar *ch; } Letters;
static void letters_free(Letters *t) { if (t) { free(t->ch); free(t); } }
static Letters *letters_read(CRead *r, int page) {
    Letters *t = calloc(1, sizeof(Letters));
    if (t && !(t->ch = c_read_page_text(r, page, &t->n))) t->n = 0;
    return t;
}
static Letters **text;
static long letters;
typedef struct { int page, at; } Place;
static Place from, to;                  /* marked */
static int marking;
static struct Hit { int page, at; } *hit;
static int hits, hit_cap, hit_at, seek_page = -1, seek_left, seek_jump;
static char want[128];
static int want_code[128], want_n;

static Letters *letters_of(int p) {
    if (!text[p]) {
        if (letters > MOST_LETTERS) { for (int i = 0; i < pages; i++) if (text[i]) { letters_free(text[i]); text[i] = 0; } letters = 0; }
        text[p] = letters_read(pdf, p + 1);
        if (text[p]) letters += text[p]->n;
    }
    return text[p];
}

static int small(int c) { return c == '\n' ? ' ' : c == 0x2019 ? '\'' : c_char_lower(c); }      /* (a line end counts as a space, \u2019 as ') */
static void show_hit(void) {
    const struct Hit *h = &hit[hit_at - 1];
    Letters *t = letters_of(h->page);
    double y;
    if (!t || h->at >= t->n) return;
    y = page_top(h->page) + t->ch[h->at].y0 * z();
    if (y < top + 30 || y > top + H - 60) top = y - H / 3.0;
    {
        float x = GAP + t->ch[h->at].x0 * z();
        if (x < left_ + 20 || x > left_ + W - 80) left_ = x - W / 3.0;
    }
    inside();
}
static void seek(void) {                /* one more page */
    Letters *t = letters_of(seek_page);
    int first = hits;
    for (int i = 0; t && i + want_n <= t->n && hits < 100000; i++) {
        int k = 0;
        while (k < want_n && small(t->ch[i + k].code) == want_code[k]) k++;
        if (k < want_n) continue;
        if (hits == hit_cap) { struct Hit *q = realloc(hit, (size_t)(hit_cap * 2 + 64) * sizeof(*hit)); if (!q) break; hit = q; hit_cap = hit_cap * 2 + 64; }
        hit[hits].page = seek_page;
        hit[hits++].at = i;
        i += want_n - 1;
    }
    if (hits > first && seek_jump) { hit_at = first + 1; seek_jump = 0; show_hit(); }
    seek_page = (seek_page + 1) % pages;
    if (!--seek_left) seek_page = -1;
}
static int by_place(const void *a, const void *b) { const struct Hit *p = a, *q = b; return p->page != q->page ? p->page - q->page : p->at - q->at; }
static void find(const char *t) {
    const char *p = t;
    hits = hit_at = want_n = 0;
    snprintf(want, sizeof(want), "%s", t);
    while (*p && want_n < 127) want_code[want_n++] = small(c_utf8_decode(&p));
    seek_page = -1;
    if (!want_n) return;
    seek_page = page_at(top);
    seek_left = pages;
    seek_jump = 1;
}

static int before(Place a, Place b) { return a.page < b.page || (a.page == b.page && a.at < b.at); }
static Place place_at(int mx, int my) {
    double y = top + my;
    Place r = {page_at(y), 0};
    float x, v, best = 1e30f;
    Letters *t = letters_of(r.page);
    x = (mx - page_left(r.page)) / z();
    v = (float)((y - page_top(r.page)) / z());
    for (int i = 0; t && i < t->n; i++) {
        const CPdfChar *c = &t->ch[i];
        float dy = v < c->y0 ? c->y0 - v : v > c->y1 ? v - c->y1 : 0, mid = (c->x0 + c->x1) / 2, dx = fabsf(x - mid), d = dy * 20 + dx;
        if (c->code == '\n') continue;
        if (d < best) { best = d; r.at = x > mid ? i + 1 : i; }
    }
    return r;
}

static char *marked(size_t *n) {
    Place a = before(from, to) ? from : to, b = before(from, to) ? to : from;
    char *out = 0;
    size_t k = 0, cap = 0;
    *n = 0;
    if (!before(a, b)) return 0;
    for (int p = a.page; p <= b.page; p++) {
        Letters *t = letters_of(p);
        int i = p == a.page ? a.at : 0, e = p == b.page ? b.at : t ? t->n : 0;
        for (; t && i < e && i < t->n; i++) {
            if (k + 8 > cap) { char *q = k > C_CLIPBOARD_MAX ? 0 : realloc(out, cap = cap * 2 + 1024); if (!q) { *n = k; return out; } out = q; }
            k += (size_t)c_utf8_encode(out + k, t->ch[i].code);
        }
        if (p < b.page && out) out[k++] = '\n';
    }
    *n = k;
    return out;
}

/* --- Pictures of pages ------------------------------------------------------------------------ */
static void visible(int p, float s, int *x, int *y, int *w, int *h) {       /* the part of a page that is needed, in its real pixels */
    int S = c_scale(), fw = (int)(pw[p] * s + 0.5f), fh = (int)(ph[p] * s + 0.5f);
    *x = *y = 0; *w = fw < 1 ? 1 : fw; *h = fh < 1 ? 1 : fh;
    if ((double)fw * fh <= WHOLE) return;
    {
        double x0 = -page_left(p) * S, y0 = (top - page_top(p)) * S, x1 = x0 + W * S, y1 = y0 + H * S;
        *x = x0 < 0 ? 0 : (int)x0; *y = y0 < 0 ? 0 : (int)y0;
        *w = (x1 > fw ? fw : (int)x1) - *x; *h = (y1 > fh ? fh : (int)y1) - *y;
        if (*w < 1) *w = 1;
        if (*h < 1) *h = 1;
    }
}
static int ready(int p, float s) {      /* -> its picture, if it covers what one sees, else -1 */
    int x, y, w, h;
    visible(p, s, &x, &y, &w, &h);
    for (int i = 0; i < PICTURES; i++) if (pic[i].px && pic[i].page == p && pic[i].scale == s && pic[i].x <= x && pic[i].y <= y && pic[i].x + pic[i].w >= x + w && pic[i].y + pic[i].h >= y + h) return i;
    return -1;
}
static void make(int p, float s) {
    int x, y, w, h, i, at = 0;
    long sum = 0;
    uint32_t *px;
    visible(p, s, &x, &y, &w, &h);
    if ((double)pw[p] * s * ph[p] * s > WHOLE) {            /* a little more around it, so that scrolling does not need a new one at once */
        int fw = (int)(pw[p] * s + 0.5f), fh = (int)(ph[p] * s + 0.5f), mx = w / 3, my = h / 3;
        if (x + w > fw) x = fw - w;
        if (y + h > fh) y = fh - h;
        w += 2 * mx; h += 2 * my; x -= mx; y -= my;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (x + w > fw) w = fw - x;
        if (y + h > fh) h = fh - y;
    }
    for (;;) {                                              /* room: those not used for the longest time go */
        sum = 0;
        at = 0;
        for (i = 0; i < PICTURES; i++) { if (pic[i].px) sum += (long)pic[i].w * pic[i].h; if (!pic[i].px ? pic[at].px != 0 : pic[at].px && pic[i].used < pic[at].used) at = i; }
        if (!pic[at].px && sum + (long)w * h <= MOST_PIXELS) break;
        if (pic[at].px && sum + (long)w * h <= MOST_PIXELS) { free(pic[at].px); pic[at].px = 0; break; }
        for (at = -1, i = 0; i < PICTURES; i++) if (pic[i].px && (at < 0 || pic[i].used < pic[at].used)) at = i;
        if (at < 0) { at = 0; break; }
        free(pic[at].px);
        pic[at].px = 0;
    }
    if (!(px = c_read_page(pdf, p + 1, s, x, y, w, h, note, sizeof(note)))) {     /* the reader draws it */
        if (!(px = malloc((size_t)w * h * 4))) { no_room = 1; return; }               /* (it could not: white, and why) */
        memset(px, 255, (size_t)w * h * 4);
    } else {
        char *t = c_read_ask(pdf, "note", 0, 0, 0);
        snprintf(note, sizeof(note), "%s", t ? t : "");
        free(t);
    }
    pic[at].page = p; pic[at].scale = s; pic[at].x = x; pic[at].y = y; pic[at].w = w; pic[at].h = h;
    pic[at].px = px;
    pic[at].used = ++clock_;
}

static int work(void) {
    float s = z() * c_scale();
    if (no_room) return 0;
    int first = page_at(top), last = first;
    while (last + 1 < pages && page_top(last + 1) < top + H) last++;
    for (int p = first; p <= last; p++) if (ready(p, s) < 0) { make(p, s); c_viewer_redraw(); return 1; }
    if (seek_page >= 0) { for (int k = 0; k < 4 && seek_page >= 0; k++) seek(); if (seek_page < 0 && hits) { struct Hit h = hit_at ? hit[hit_at - 1] : hit[0]; qsort(hit, (size_t)hits, sizeof(*hit), by_place); for (int i = 0; i < hits; i++) if (hit[i].page == h.page && hit[i].at == h.at) hit_at = i + 1; } c_viewer_redraw(); return 1; }
    if ((double)widest * s * ph[last] * s <= WHOLE / 4) {   /* the neighbours, for later */
        if (last + 1 < pages && ready(last + 1, s) < 0) { make(last + 1, s); return 1; }
        if (first > 0 && ready(first - 1, s) < 0) { make(first - 1, s); return 1; }
    }
    return 0;
}

/* --- The view ------------------------------------------------------------------------------------- */
static void spread(CWindow *c, int p, int a, int b, CColor color) {         /* letters a..b of a page lit up, joined to bars */
    Letters *t = letters_of(p);
    float f = z(), x0 = page_left(p), y0 = (float)(page_top(p) - top);
    for (int i = a; t && i < b && i < t->n;) {
        CPdfChar r = t->ch[i];
        int k = i + 1;
        if (r.code == '\n') { i++; continue; }
        while (k < b && k < t->n && t->ch[k].code != '\n' && fabsf(t->ch[k].y1 - r.y1) < (r.y1 - r.y0) / 2 && t->ch[k].x0 >= r.x0) { if (t->ch[k].x1 > r.x1) r.x1 = t->ch[k].x1; k++; }
        c_fill(c, (int)(x0 + r.x0 * f), (int)(y0 + r.y0 * f), (int)((r.x1 - r.x0) * f + 1.5f), (int)((r.y1 - r.y0) * f + 1), color);
        i = k;
    }
}

static void draw(CWindow *c, CUi *ui) {
    int S = c->scale, first;
    float s;
    long at;
    Place a = before(from, to) ? from : to, b = before(from, to) ? to : from;
    if (c->w != W && zoom <= 0) { double part = top / (all_high() > 1 ? all_high() : 1); W = c->w; H = c->h; top = part * all_high(); }     /* as wide as before: the same place stays */
    W = c->w; H = c->h;
    inside();
    s = z() * S;
    c_fill(c, 0, 0, W, H, c_theme.dark ? C_RGB(34, 36, 44) : C_RGB(214, 217, 224));
    first = page_at(top);
    for (int p = first; p < pages && page_top(p) < top + H; p++) {
        int X = (int)floorf(page_left(p) * S + 0.5f), Y = (int)floor((page_top(p) - top) * S + 0.5), w = (int)(pw[p] * s + 0.5f), h = (int)(ph[p] * s + 0.5f), i = ready(p, s);
        c_fill(c, X / S - 1, Y / S - 1, w / S + 3, h / S + 3, C_RGBA(0, 0, 0, 40));
        if (i < 0) {
            c_fill(c, X / S, Y / S, w / S, h / S, C_RGB(255, 255, 255));
            for (int k = 0; k < PICTURES; k++) if (pic[k].px && pic[k].page == p && pic[k].scale != s) {       /* the old one, stretched */
                float f = s / pic[k].scale;
                c_clip(c, X / S, Y / S, w / S, h / S);
                c_image_scaled(c, (X + (int)(pic[k].x * f)) / S, (Y + (int)(pic[k].y * f)) / S, (int)(pic[k].w * f) / S, (int)(pic[k].h * f) / S, pic[k].px, pic[k].w, pic[k].h, 0);
                c_clip(c, 0, 0, 0, 0);
                break;
            }
        } else {
            pic[i].used = ++clock_;
            for (int y = 0; y < pic[i].h; y++) {
                int yy = Y + pic[i].y + y, x0 = X + pic[i].x, sx = 0, n = pic[i].w;
                if (yy < 0 || yy >= c->ph) continue;
                if (x0 < 0) { sx = -x0; n -= sx; x0 = 0; }
                if (x0 + n > c->pw) n = c->pw - x0;
                if (n > 0) memcpy(c->pixels + (size_t)yy * c->pw + x0, pic[i].px + (size_t)y * pic[i].w + sx, (size_t)n * 4);
            }
        }
        for (int k = 0; k < hits; k++) if (hit[k].page == p) spread(c, p, hit[k].at, hit[k].at + want_n, k == hit_at - 1 ? C_RGBA(255, 140, 0, 130) : C_RGBA(255, 214, 10, 100));
        if (before(a, b) && p >= a.page && p <= b.page) spread(c, p, p == a.page ? a.at : 0, p == b.page ? b.at : 1 << 30, (c_theme.accent & 0xFFFFFF) | 0x60000000u);
    }
    at = (long)top;
    if (c_scrollbar(c, ui, W - 14, 0, 14, H, (long)all_high(), H, &at)) top = (double)at;
}

static void zoom_to(float f, int mx, int my) {
    double y = top + my;
    int p = page_at(y);
    float old = z(), px = (mx - page_left(p)) / old;
    double v = (y - page_top(p)) / old;
    zoom = f > 16 ? 16 : f < 0.1f ? 0.1f : f;
    top = page_top(p) + v * zoom - my;
    left_ = 0;
    left_ = page_left(p) + px * zoom - mx;
    inside();
}
static int current(void) { int p = page_at(top + H / 3.0); return p; }
static void go(int p) { top = page_top(p < 0 ? 0 : p >= pages ? pages - 1 : p) - GAP; inside(); }

static int event(const CEvent *e, CUi *ui) {
    static int px, py_, moved;
    (void)ui;
    no_room = 0;                                            /* (perhaps it fits now) */
    switch (e->type) {
    case EV_WHEEL:
        if (e->mods & MOD_CTRL) zoom_to(z() * (e->wheel > 0 ? 1.15f : 1 / 1.15f), e->x, e->y);
        else if (e->mods & MOD_SHIFT) left_ -= e->wheel * 60;
        else top -= e->wheel * 60;
        inside();
        return 1;
    case EV_MOUSE_DOWN:
        if (e->x >= W - 14) return 1;
        px = e->x; py_ = e->y; moved = 0;
        to = place_at(e->x, e->y);
        if (!(e->mods & MOD_SHIFT)) from = to;
        marking = 1;
        return 1;
    case EV_MOUSE_MOVE:
        if (!marking) return e->buttons & 1;
        if (abs(e->x - px) + abs(e->y - py_) > 4) moved = 1;
        if (!moved) return 0;
        if (e->y < 0) top -= 20;
        if (e->y > H) top += 20;
        inside();
        to = place_at(e->x, e->y);
        return 1;
    case EV_MOUSE_UP:
        if (marking && !moved) {                            /* a click: is there a link? */
            static CPdfLink l[200];
            int p = page_at(top + e->y), n = c_read_page_links(pdf, p + 1, l, 200);
            float x = (e->x - page_left(p)) / z(), y = (float)((top + e->y - page_top(p)) / z());
            for (int i = 0; i < n; i++) if (x >= l[i].x0 && x < l[i].x1 && y >= l[i].y0 && y < l[i].y1) { go(l[i].page - 1); break; }
            from = to;
        }
        marking = 0;
        return 1;
    case EV_KEY:
        switch (e->key) {
        case K_UP: top -= 50; break;
        case K_DOWN: top += 50; break;
        case K_PAGE_UP: top -= H - 40; break;
        case K_PAGE_DOWN: top += H - 40; break;
        case K_LEFT: if (widest * z() + 2 * GAP > W) left_ -= 50; else go(current() - 1); break;
        case K_RIGHT: if (widest * z() + 2 * GAP > W) left_ += 50; else go(current() + 1); break;
        case K_HOME: top = 0; break;
        case K_END: top = all_high(); break;
        case K_ESC: to = from; break;
        default: return 0;
        }
        inside();
        return 1;
    }
    return 0;
}

static int command(int what, int number, const char *t) {
    no_room = 0;
    switch (what) {
    case C_VIEW_ZOOM_IN: zoom_to(z() * 1.25f, W / 2, H / 2); return 1;
    case C_VIEW_ZOOM_OUT: zoom_to(z() / 1.25f, W / 2, H / 2); return 1;
    case C_VIEW_ZOOM_FIT: { int p = current(); zoom = 0; left_ = 0; go(p); return 1; }
    case C_VIEW_ZOOM_REAL: zoom_to(1, W / 2, H / 2); return 1;
    case C_VIEW_PAGE: go(number - 1); return 1;
    case C_VIEW_FIND: find(t); return 1;
    case C_VIEW_FIND_NEXT: if (hits) { hit_at = (hit_at - 1 + (number < 0 ? hits - 1 : 1)) % hits + 1; show_hit(); } return 1;
    case C_VIEW_SELECT_ALL: from = (Place){0, 0}; to = (Place){pages - 1, 1 << 30}; return 1;
    case C_VIEW_COPY: { size_t n; char *m = marked(&n); c_viewer_give_text(m, n); free(m); return 0; }
    }
    return 0;
}

static void info(CViewInfo *i) {
    i->page = current() + 1;
    i->pages = pages;
    i->zoom = (int)(z() * 100 + 0.5f);
    i->found = hits;
    i->found_at = hit_at;
    i->can = C_VIEW_CAN_ZOOM | C_VIEW_CAN_FIND | C_VIEW_CAN_COPY | (pages > 1 || widest * z() + 2 * GAP > W ? C_VIEW_CAN_ARROWS : 0);
    snprintf(i->why, sizeof(i->why), "%s", no_room ? "Not enough memory to show this page." : note);
}

static int open_(const char *path, int w, int h, CViewInfo *i) {
    static const char *const keys[] = {"title", "author", "subject", "creator", "producer"}, *const names[] = {"Title", "Author", "Subject", "Made with", "Written by"};
    char t[200], size[32], *facts, *sizes, *s;
    int k = 0;
    double y = 0;
    W = w; H = h;
    pdf = c_read_open(path, 0);
    c_read_wait(pdf, 120000);                               /* (a big page may take a while) */
    if (!(facts = c_read_ask(pdf, "info", 0, i->why, sizeof(i->why)))) return -1;
    if (!c_read_fact(facts, "pages", t, sizeof(t))) {
        if (!c_read_fact(facts, "note", i->why, sizeof(i->why))) snprintf(i->why, sizeof(i->why), "This PDF cannot be read.");
        free(facts);
        return -1;
    }
    pages = atoi(t);
    if (pages < 1 || pages > 1000000 || !(sizes = c_read_ask(pdf, "pagesizes", 0, i->why, sizeof(i->why)))) { free(facts); return -1; }
    pw = calloc((size_t)pages, sizeof(float));
    ph = calloc((size_t)pages, sizeof(float));
    py = calloc((size_t)pages, sizeof(double));
    text = calloc((size_t)pages, sizeof(*text));
    if (!pw || !ph || !py || !text) return -1;
    s = sizes;
    for (int p = 0; p < pages; p++) {                       /* "w h" a line (points): checked, the reader is believed nothing */
        float a = 0, b = 0;
        if (s && sscanf(s, "%f %f", &a, &b) == 2 && a > 1 && b > 1 && a < 100000 && b < 100000) { pw[p] = a; ph[p] = b; }
        else { pw[p] = 612; ph[p] = 792; }
        if (s && (s = strchr(s, '\n'))) s++;
        py[p] = y; y += ph[p];
        if (pw[p] > widest) widest = pw[p];
    }
    free(sizes);
    c_read_fact(facts, "size", t, sizeof(t));
    c_size_text(size, sizeof(size), strtoull(t, 0, 10));
    snprintf(i->kind, sizeof(i->kind), "PDF document, %d page%s", pages, pages == 1 ? "" : "s");
    for (int q = 0; q < 5; q++)
        if (c_read_fact(facts, keys[q], t, sizeof(t)) && (k += snprintf(i->facts + k, sizeof(i->facts) - (size_t)k, "%s\t%s\n", names[q], t)) >= (int)sizeof(i->facts))
            k = (int)sizeof(i->facts) - 1;                  /* (full: the rest is left out) */
    snprintf(i->facts + k, sizeof(i->facts) - (size_t)k, "Pages\t%d\nPage size\t%.0f x %.0f mm\nFile size\t%s\n", pages, pw[0] * 0.352778, ph[0] * 0.352778, size);
    free(facts);
    return 0;
}

int main(int argc, char **argv) {
    static const CViewer v = {C_VIEW_CAN_ZOOM | C_VIEW_CAN_FIND | C_VIEW_CAN_COPY, open_, draw, event, command, info, work};
    return c_viewer_main(&v, argc, argv);
}
