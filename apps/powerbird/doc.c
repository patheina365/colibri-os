/* PowerBird -- the presentation itself: slides, objects, layouts,
   saving/opening (own text format ".pbird") and undo/redo. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "powerbird.h"

Slide **slides;
int nslides, cur, theme;
char path[256];
int modified;
int deck_gen;
static int slides_cap;

/* --- Objects ------------------------------------------------------------------ */
void obj_init(Obj *o, int type) {
    memset(o, 0, sizeof(*o));
    o->type = type;
    o->text = strdup("");
    o->font = -1;
    o->size = 20;
    o->color = C_AUTO;
    o->line = C_AUTO;
    o->fill = type == O_SHAPE ? C_AUTO : C_NONE;
    if (type == O_SHAPE) { o->align = A_CENTER; o->valign = V_MIDDLE; }
}

void obj_copy(Obj *d, const Obj *s) {
    *d = *s;
    d->text = strdup(s->text);
}

void obj_free(Obj *o) { free(o->text); o->text = 0; }

void obj_set_text(Obj *o, const char *t) {
    char *n = strdup(t);
    free(o->text);
    o->text = n;
    o->nruns = 0;
}

/* --- Formatting of parts of the text ------------------------------------------------- */
static void base_style(const Obj *o, TStyle *st) {
    st->font = o->font; st->size = o->size; st->bold = o->bold; st->underline = o->underline; st->color = o->color;
}
static void run_style(const Run *r, TStyle *st) {
    st->font = r->font; st->size = r->size; st->bold = r->bold; st->underline = r->underline; st->color = r->color;
}
static int same_style(const TStyle *a, const TStyle *b) {
    return a->font == b->font && a->size == b->size && !a->bold == !b->bold && !a->underline == !b->underline && a->color == b->color;
}

void obj_style_at(const Obj *o, int byte, TStyle *st) {
    base_style(o, st);
    for (int i = 0; i < o->nruns && o->runs[i].at <= byte; i++) run_style(&o->runs[i], st);
}

int runs_split(Obj *o, int at) {
    int len = o->text ? (int)strlen(o->text) : 0, i;
    TStyle st;
    if (at >= len) return -2;
    if (at < 0) at = 0;
    for (i = 0; i < o->nruns && o->runs[i].at < at; i++) continue;
    if (i < o->nruns && o->runs[i].at == at) return i;
    if (o->nruns >= MAX_RUNS) return -1;
    obj_style_at(o, at, &st);
    memmove(&o->runs[i + 1], &o->runs[i], (o->nruns - i) * sizeof(Run));
    o->nruns++;
    o->runs[i].at = at;
    o->runs[i].font = (signed char)st.font; o->runs[i].size = (short)st.size;
    o->runs[i].bold = (signed char)st.bold; o->runs[i].underline = (signed char)st.underline;
    o->runs[i].color = st.color; o->runs[i].pad = 0;
    return i;
}

void runs_tidy(Obj *o) {
    int len = o->text ? (int)strlen(o->text) : 0, n = 0;
    TStyle prev, cur;
    base_style(o, &prev);
    for (int i = 0; i < o->nruns; i++) {
        Run r = o->runs[i];
        if (r.at >= len) break;                                       /* nothing to format any more */
        if (i + 1 < o->nruns && o->runs[i + 1].at <= r.at) continue;  /* a later part starts at the same place */
        run_style(&r, &cur);
        if (same_style(&cur, &prev)) continue;                        /* looks like what comes before */
        o->runs[n++] = r;
        prev = cur;
    }
    o->nruns = n;
}

void runs_insert(Obj *o, int at, int n) {
    for (int i = 0; i < o->nruns; i++)
        if (o->runs[i].at > at || (o->runs[i].at == at && at > 0)) o->runs[i].at += n;
}

void runs_delete(Obj *o, int a, int b) {
    for (int i = 0; i < o->nruns; i++) {
        if (o->runs[i].at >= b) o->runs[i].at -= b - a;
        else if (o->runs[i].at > a) o->runs[i].at = a;
    }
    runs_tidy(o);
}

void runs_scale(Obj *o, float k) {
    for (int i = 0; i < o->nruns; i++) {
        int v = (int)(o->runs[i].size * k + 0.5f);
        o->runs[i].size = (short)(v < 8 ? 8 : v);
    }
    runs_tidy(o);
}

void runs_take(Obj *dst, const Obj *src) {
    int i;
    dst->nruns = src->nruns;
    memcpy(dst->runs, src->runs, sizeof(dst->runs));
    for (i = 0; i < dst->nruns; i++) {
        if (dst->runs[i].size == src->size) dst->runs[i].size = (short)dst->size;
        else if (src->size > 0) {
            int v = dst->runs[i].size * dst->size / src->size;
            dst->runs[i].size = (short)(v < 8 ? 8 : v);
        }
        if (dst->runs[i].font == src->font) dst->runs[i].font = (signed char)dst->font;
        if (!dst->runs[i].bold == !src->bold) dst->runs[i].bold = (signed char)dst->bold;
        if (dst->runs[i].color == src->color) dst->runs[i].color = dst->color;
    }
    runs_tidy(dst);
}

void obj_sub_text(Obj *dst, const Obj *src, int a, int b) {
    TStyle st;
    int n = 0;
    *dst = *src;
    dst->text = malloc(b - a + 1);
    if (!dst->text) { dst->text = strdup(""); dst->nruns = 0; return; }
    memcpy(dst->text, src->text + a, b - a);
    dst->text[b - a] = 0;
    obj_style_at(src, a, &st);                  /* the look at the start becomes the look of the whole */
    dst->font = st.font; dst->size = st.size; dst->bold = st.bold; dst->underline = st.underline; dst->color = st.color;
    for (int i = 0; i < src->nruns; i++)
        if (src->runs[i].at > a && src->runs[i].at < b) { dst->runs[n] = src->runs[i]; dst->runs[n].at -= a; n++; }
    dst->nruns = n;
    runs_tidy(dst);
}

Obj *obj_add(Slide *s, int type) {
    if (s->n >= MAX_OBJS) return 0;
    obj_init(&s->o[s->n], type);
    return &s->o[s->n++];
}

void obj_remove(Slide *s, int i) {
    obj_free(&s->o[i]);
    memmove(&s->o[i], &s->o[i + 1], (s->n - i - 1) * sizeof(Obj));
    s->n--;
}

/* --- Slides and layouts ---------------------------------------------------------- */
static Obj *placeholder(Slide *s, int role, int x, int y, int w, int h, int size, int align, int valign) {
    Obj *o = obj_add(s, O_TEXT);
    if (!o) return 0;
    o->role = role;
    o->x = x; o->y = y; o->w = w; o->h = h;
    o->size = size;
    o->align = align;
    o->valign = valign;
    o->bold = role == R_TITLE;
    o->bullets = role == R_BODY;
    return o;
}

static void add_placeholders(Slide *s, int layout) {
    switch (layout) {
    case L_TITLE:
        placeholder(s, R_TITLE, 80, 140, 800, 150, 54, A_CENTER, V_BOTTOM);
        placeholder(s, R_SUBTITLE, 160, 302, 640, 90, 24, A_CENTER, V_TOP);
        break;
    case L_CONTENT:
        placeholder(s, R_TITLE, 60, 28, 840, 92, 40, A_LEFT, V_MIDDLE);
        placeholder(s, R_BODY, 60, 132, 840, 370, 24, A_LEFT, V_TOP);
        break;
    case L_SECTION:
        placeholder(s, R_TITLE, 80, 180, 800, 130, 50, A_LEFT, V_BOTTOM);
        placeholder(s, R_SUBTITLE, 80, 318, 800, 70, 22, A_LEFT, V_TOP);
        break;
    case L_TWO:
        placeholder(s, R_TITLE, 60, 28, 840, 92, 40, A_LEFT, V_MIDDLE);
        placeholder(s, R_BODY, 60, 132, 410, 370, 22, A_LEFT, V_TOP);
        placeholder(s, R_BODY, 490, 132, 410, 370, 22, A_LEFT, V_TOP);
        break;
    case L_TITLE_ONLY:
        placeholder(s, R_TITLE, 60, 28, 840, 92, 40, A_LEFT, V_MIDDLE);
        break;
    }
}

Slide *slide_new(int layout) {
    Slide *s = calloc(1, sizeof(Slide));
    if (!s) return 0;
    s->layout = layout;
    s->bg = C_AUTO;
    s->trans_ms = 700;
    s->thumb_dirty = 1;
    add_placeholders(s, layout);
    return s;
}

void slide_free(Slide *s) {
    if (!s) return;
    for (int i = 0; i < s->n; i++) obj_free(&s->o[i]);
    free(s->thumb);
    free(s);
}

Slide *slide_copy(const Slide *s) {
    Slide *d = malloc(sizeof(Slide));
    if (!d) return 0;
    *d = *s;
    for (int i = 0; i < s->n; i++) d->o[i].text = strdup(s->o[i].text);
    d->thumb = 0;
    d->thumb_dirty = 1;
    return d;
}

void slide_insert(int at, Slide *s) {
    if (!s) return;
    if (nslides + 1 > slides_cap) { slides_cap = slides_cap * 2 + 16; slides = realloc(slides, slides_cap * sizeof(Slide *)); }
    memmove(slides + at + 1, slides + at, (nslides - at) * sizeof(Slide *));
    slides[at] = s;
    nslides++;
}

void slide_remove(int at) {
    slide_free(slides[at]);
    memmove(slides + at, slides + at + 1, (nslides - at - 1) * sizeof(Slide *));
    nslides--;
}

/* New layout: the placeholders change, their text moves along */
void slide_set_layout(Slide *s, int layout) {
    char *texts[3][4] = {{0}};
    int counts[3] = {0}, i, used[3] = {0};
    for (i = 0; i < s->n; ) {
        Obj *o = &s->o[i];
        if (o->role) {
            int r = o->role == R_ITEM ? R_BODY - 1 : o->role - 1;
            if (o->role == R_DECO) { free(o->text); o->text = 0; }               /* Designer decoration goes */
            else if (o->role == R_ITEM && counts[r] > 0 && o->text && o->text[0]) {   /* points join the text */
                char *prev = texts[r][counts[r] - 1];
                size_t a = prev ? strlen(prev) : 0, b = strlen(o->text);
                char *j = malloc(a + b + 2);
                if (j) {
                    memcpy(j, prev ? prev : "", a);
                    j[a] = '\n';
                    memcpy(j + a + 1, o->text, b + 1);
                    free(prev);
                    texts[r][counts[r] - 1] = j;
                }
                free(o->text); o->text = 0;
            } else if (counts[r] < 4) { texts[r][counts[r]++] = o->text; o->text = 0; }
            else free(o->text);
            memmove(&s->o[i], &s->o[i + 1], (s->n - i - 1) * sizeof(Obj));
            s->n--;
        } else i++;
    }
    {   /* placeholders go first (underneath), the own objects stay on top */
        Slide *tmp = calloc(1, sizeof(Slide));
        int n0 = s->n;
        add_placeholders(tmp, layout);
        if (tmp->n + n0 > MAX_OBJS) tmp->n = MAX_OBJS - n0;
        memmove(&s->o[tmp->n], &s->o[0], n0 * sizeof(Obj));
        for (i = 0; i < tmp->n; i++) {
            int r = tmp->o[i].role - 1;
            s->o[i] = tmp->o[i];
            if (used[r] < counts[r]) { free(s->o[i].text); s->o[i].text = texts[r][used[r]]; texts[r][used[r]++] = 0; }
        }
        s->n = n0 + tmp->n;
        free(tmp);
    }
    /* text that has no place any more becomes a normal text box */
    for (int r = 0; r < 3; r++)
        for (i = used[r]; i < counts[r]; i++) {
            Obj *o;
            if (texts[r][i] && texts[r][i][0] && (o = obj_add(s, O_TEXT))) {
                free(o->text);
                o->text = texts[r][i];
                o->x = 100; o->y = 380 + 40 * i; o->w = 760; o->h = 60;
                o->size = 20;
            } else free(texts[r][i]);
        }
    s->layout = layout;
    s->thumb_dirty = 1;
}

void deck_dirty_all(void) {
    for (int i = 0; i < nslides; i++) slides[i]->thumb_dirty = 1;
}

void deck_clear(void) {
    while (nslides) slide_remove(nslides - 1);
    cur = 0;
    deck_gen++;
}

void deck_new(void) {
    deck_clear();
    slide_insert(0, slide_new(L_TITLE));
    theme = 0;
    path[0] = 0;
    modified = 0;
    undo_reset();
}

/* --- Text format ------------------------------------------------------------------
   POWERBIRD 1
   theme Midnight
   slide <layout> <transition> <ms> <background>
   notes <text>
   obj <type> <shape> <x> <y> <w> <h> <fill> <line> <line w> <size> <bold> <underline>
       <colour> <align> <valign> <bullets> <role>
   font <family name or ->
   text <text>          (\n = new line, \\ = backslash)
   image <file>
   fit 1                (picture fills its box, cut to shape)
   anim <kind> <order> <start>                                                         */
typedef struct { char *s; size_t n, cap; } Buf;

static void add(Buf *b, const char *t, size_t n) {
    if (b->n + n + 1 > b->cap) { b->cap = (b->n + n + 1) * 2 + 1024; b->s = realloc(b->s, b->cap); }
    memcpy(b->s + b->n, t, n);
    b->n += n;
    b->s[b->n] = 0;
}
static void addf(Buf *b, const char *fmt, long a, long c, long d, long e) {
    char t[256];
    int n = snprintf(t, sizeof(t), fmt, a, c, d, e);
    add(b, t, n);
}
static void add_escaped(Buf *b, const char *key, const char *t) {
    add(b, key, strlen(key));
    add(b, " ", 1);
    for (; *t; t++) {
        if (*t == '\n') add(b, "\\n", 2);
        else if (*t == '\\') add(b, "\\\\", 2);
        else if (*t != '\r') add(b, t, 1);
    }
    add(b, "\n", 1);
}

static void slide_out(Buf *b, const Slide *s) {
    addf(b, "slide %ld %ld %ld 0x%08lX\n", s->layout, s->trans, s->trans_ms, (long)s->bg);
    if (s->notes[0]) add_escaped(b, "notes", s->notes);
    for (int j = 0; j < s->n; j++) {
        const Obj *o = &s->o[j];
        addf(b, "obj %ld %ld ", o->type, o->shape, 0, 0);
        addf(b, "%ld %ld %ld %ld ", o->x, o->y, o->w, o->h);
        addf(b, "0x%08lX 0x%08lX %ld %ld ", (long)o->fill, (long)o->line, o->line_w, o->size);
        addf(b, "%ld %ld 0x%08lX %ld ", o->bold, o->underline, (long)o->color, o->align);
        addf(b, "%ld %ld %ld\n", o->valign, o->bullets, o->role, 0);
        add_escaped(b, "font", o->font >= 0 && o->font < family_count ? families[o->font].name : "-");
        add_escaped(b, "text", o->text);
        for (int k = 0; k < o->nruns; k++) {                     /* parts with their own look */
            const Run *r = &o->runs[k];
            addf(b, "run %ld %ld %ld %ld ", r->at, r->size, r->bold, r->underline);
            addf(b, "0x%08lX %ld\n", (long)r->color, r->font, 0, 0);
            if (r->font >= 0 && r->font < family_count) add_escaped(b, "runfont", families[(int)r->font].name);
        }
        if (o->image[0]) add_escaped(b, "image", o->image);
        if (o->fit) addf(b, "fit %ld\n", o->fit, 0, 0, 0);
        if (o->anim) addf(b, "anim %ld %ld %ld\n", o->anim, o->anim_order, o->anim_start, 0);
    }
}

char *deck_to_string(void) {
    Buf b = {0};
    add(&b, "POWERBIRD 1\n", 12);              /* (sdk/lib/doctext.c reads this too: a new version or layout -> change it there) */
    add_escaped(&b, "theme", themes[theme].name);
    addf(&b, "cur %ld\n", cur, 0, 0, 0);
    for (int i = 0; i < nslides; i++) slide_out(&b, slides[i]);
    return b.s;
}

/* a fingerprint of everything that is seen on a slide */
uint32_t slide_look(const Slide *s) {
    Buf b = {0};
    uint32_t h;
    slide_out(&b, s);
    h = b.s ? c_crc32(b.s, b.n) : 0;
    free(b.s);
    return h;
}

static void unescape(const char *s, const char *e, char *out, int max) {
    int n = 0;
    while (s < e && n < max - 1) {
        if (*s == '\\' && s + 1 < e) { s++; out[n++] = *s == 'n' ? '\n' : *s; s++; }
        else out[n++] = *s++;
    }
    out[n] = 0;
}

static long num(const char **p) {
    char *end;
    long v = strtol(*p, &end, 0);
    *p = end;
    return v;
}

int deck_from_string(const char *str) {
    const char *p = str;
    Slide *s = 0;
    Obj *o = 0;
    int new_cur = 0, got = 0;
    static char text[65536];
    if (!str || strncmp(str, "POWERBIRD", 9)) return -1;
    deck_clear();
    deck_gen++;
    theme = 0;
    while (*p) {
        const char *e = strchr(p, '\n'), *a;
        if (!e) e = p + strlen(p);
        a = strchr(p, ' ');
        if (!a || a > e) a = e;
        if (a < e) a++;
        if (!strncmp(p, "theme ", 6)) {
            unescape(a, e, text, sizeof(text));
            for (int i = 0; i < theme_count; i++) if (!strcmp(themes[i].name, text)) theme = i;
        } else if (!strncmp(p, "cur ", 4)) {
            new_cur = (int)num(&a);
        } else if (!strncmp(p, "slide ", 6)) {
            s = calloc(1, sizeof(Slide));
            if (!s) break;
            s->layout = (int)num(&a);
            s->trans = (int)num(&a);
            s->trans_ms = (int)num(&a);
            s->bg = (CColor)num(&a);
            s->thumb_dirty = 1;
            if (s->trans < 0 || s->trans >= T_COUNT) s->trans = 0;
            if (s->trans_ms < 100 || s->trans_ms > 5000) s->trans_ms = 700;
            slide_insert(nslides, s);
            o = 0;
            got = 1;
        } else if (!strncmp(p, "notes ", 6) && s) {
            unescape(a, e, s->notes, NOTES_MAX);
        } else if (!strncmp(p, "obj ", 4) && s) {
            o = obj_add(s, (int)num(&a));
            if (o) {
                o->shape = (int)num(&a);
                o->x = (int)num(&a); o->y = (int)num(&a); o->w = (int)num(&a); o->h = (int)num(&a);
                o->fill = (CColor)num(&a); o->line = (CColor)num(&a);
                o->line_w = (int)num(&a); o->size = (int)num(&a);
                o->bold = (int)num(&a); o->underline = (int)num(&a);
                o->color = (CColor)num(&a);
                o->align = (int)num(&a); o->valign = (int)num(&a);
                o->bullets = (int)num(&a); o->role = (int)num(&a);
                if (o->type < 0 || o->type > O_IMAGE) o->type = O_TEXT;
                if (o->shape < 0 || o->shape >= SH_COUNT) o->shape = 0;
                if (o->role < 0 || o->role > R_DECO) o->role = 0;
                if (o->size < 4 || o->size > 300) o->size = 20;
            }
        } else if (!strncmp(p, "font ", 5) && o) {
            unescape(a, e, text, sizeof(text));
            o->font = -1;
            for (int i = 0; i < family_count; i++) if (!strcmp(families[i].name, text)) o->font = i;
        } else if (!strncmp(p, "text ", 5) && o) {
            unescape(a, e, text, sizeof(text));
            obj_set_text(o, text);
        } else if (!strncmp(p, "run ", 4) && o) {
            int at = (int)num(&a), len = (int)strlen(o->text);
            if (o->nruns < MAX_RUNS && at >= 0 && at < len && (!o->nruns || at > o->runs[o->nruns - 1].at)) {
                Run *r = &o->runs[o->nruns++];
                r->at = at;
                r->size = (short)num(&a); r->bold = (signed char)(num(&a) != 0); r->underline = (signed char)(num(&a) != 0);
                r->color = (CColor)num(&a); num(&a);
                r->font = -1; r->pad = 0;
                if (r->size < 4 || r->size > 300) r->size = (short)o->size;
            }
        } else if (!strncmp(p, "runfont ", 8) && o && o->nruns) {
            unescape(a, e, text, sizeof(text));
            for (int i = 0; i < family_count; i++) if (!strcmp(families[i].name, text)) o->runs[o->nruns - 1].font = (signed char)i;
        } else if (!strncmp(p, "image ", 6) && o) {
            unescape(a, e, o->image, sizeof(o->image));
        } else if (!strncmp(p, "fit ", 4) && o) {
            o->fit = num(&a) != 0;
        } else if (!strncmp(p, "anim ", 5) && o) {
            o->anim = (int)num(&a);
            o->anim_order = (int)num(&a);
            o->anim_start = (int)num(&a);
            if (o->anim < 0 || o->anim >= AN_COUNT) o->anim = 0;
            if (o->anim_start < 0 || o->anim_start > AS_AFTER) o->anim_start = 0;
        }
        p = *e ? e + 1 : e;
    }
    if (!got) slide_insert(0, slide_new(L_TITLE));
    for (int i = 0; i < nslides; i++) anim_renumber(slides[i]);
    cur = new_cur < 0 ? 0 : new_cur >= nslides ? nslides - 1 : new_cur;
    return 0;
}

/* Saving goes through the SDK: "<file>.tmp" first, then put in place in one step,
   so the old presentation is never lost. 0 = saved, -1 = could not save */
int deck_save(const char *file) {
    char *s = deck_to_string();
    int r;
    if (!s) return -1;
    r = c_save_file(file, s, strlen(s));
    free(s);
    if (r) return -1;
    snprintf(path, sizeof(path), "%s", file);
    modified = 0;
    return 0;
}

int deck_load(const char *file) {
    FILE *f = fopen(file, "r");
    long n;
    char *d;
    int r;
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > 64L * 1024 * 1024) { fclose(f); return -1; }
    d = malloc(n + 1);
    if (!d) { fclose(f); return -1; }
    n = (long)fread(d, 1, n, f);
    d[n] = 0;
    fclose(f);
    if (strncmp(d, "POWERBIRD", 9)) { free(d); return -2; }
    r = deck_from_string(d);
    free(d);
    if (r == 0) {
        snprintf(path, sizeof(path), "%s", file);
        modified = 0;
        cur = 0;
        undo_reset();
    }
    return r;
}

/* --- Animation order -------------------------------------------------------------
   Animated objects carry their place in the order; after any change the places
   are counted 1, 2, 3 ... again (same order, no gaps, no doubles). */
void anim_renumber(Slide *s) {
    int idx[MAX_OBJS], n = 0, i, j;
    for (i = 0; i < s->n; i++) {
        if (!s->o[i].anim) { s->o[i].anim_order = 0; continue; }
        if (s->o[i].anim_order <= 0) s->o[i].anim_order = 1 << 20;     /* new ones go last */
        idx[n++] = i;
    }
    for (i = 1; i < n; i++)                                           /* sort by place, then by position */
        for (j = i; j > 0; j--) {
            const Obj *a = &s->o[idx[j - 1]], *b = &s->o[idx[j]];
            if (a->anim_order < b->anim_order || (a->anim_order == b->anim_order && idx[j - 1] < idx[j])) break;
            int t = idx[j]; idx[j] = idx[j - 1]; idx[j - 1] = t;
        }
    for (i = 0; i < n; i++) s->o[idx[i]].anim_order = i + 1;
}

int anim_count(const Slide *s) {
    int n = 0;
    for (int i = 0; i < s->n; i++) if (s->o[i].anim) n++;
    return n;
}

/* the animated objects in their order; returns how many */
static int anim_sorted(const Slide *s, int *idx) {
    int n = 0;
    for (int i = 0; i < s->n; i++) {
        int j;
        if (!s->o[i].anim) continue;
        for (j = n++; j > 0 && s->o[idx[j - 1]].anim_order > s->o[i].anim_order; j--) idx[j] = idx[j - 1];
        idx[j] = i;
    }
    return n;
}

int anim_steps(const Slide *s, int *step, int *start) {
    int idx[MAX_OBJS], n = anim_sorted(s, idx), k = 0, how = AS_WITH;
    for (int i = 0; i < s->n; i++) { step[i] = 0; start[i] = AS_CLICK; }
    for (int j = 0; j < n; j++) {
        int as = s->o[idx[j]].anim_start;
        if (j == 0 || as != AS_WITH) { k++; how = j == 0 && as == AS_AFTER ? AS_WITH : as; }
        step[idx[j]] = k;
        start[idx[j]] = how;
    }
    return k;
}

void anim_set_steps(Slide *s, const int *key, const int *start) {
    int idx[MAX_OBJS], n = anim_sorted(s, idx);
    for (int i = 1; i < n; i++)                                       /* by key; inside a step the order stays */
        for (int j = i; j > 0 && key[idx[j - 1]] > key[idx[j]]; j--) { int t = idx[j]; idx[j] = idx[j - 1]; idx[j - 1] = t; }
    for (int j = 0; j < n; j++) {
        Obj *o = &s->o[idx[j]];
        o->anim_order = j + 1;
        if (j && key[idx[j]] == key[idx[j - 1]]) o->anim_start = AS_WITH;
        else if (start[idx[j]] == AS_CLICK) o->anim_start = AS_CLICK;
        else o->anim_start = j ? AS_AFTER : AS_WITH;
    }
}

/* --- Undo / redo: whole copies of the presentation as text ---------------------- */
#define UNDO_MAX 64
static char *undo_stack[UNDO_MAX], *redo_stack[UNDO_MAX];
static int undo_n, redo_n;

static void push(char **st, int *n, char *s) {
    if (*n == UNDO_MAX) { free(st[0]); memmove(st, st + 1, (UNDO_MAX - 1) * sizeof(char *)); (*n)--; }
    st[(*n)++] = s;
}

void undo_push(void) {
    push(undo_stack, &undo_n, deck_to_string());
    while (redo_n) free(redo_stack[--redo_n]);
    modified = 1;
}

/* Undo/redo build the slides anew; the small pictures of slides that look
   the same as before are kept, so only the changed ones are drawn again. */
static void restore(char *s) {
    int t = theme, n_old = nslides, i, j;
    uint32_t *old_hash = malloc((n_old + 1) * sizeof(uint32_t));
    uint32_t **old_thumb = calloc(n_old + 1, sizeof(uint32_t *));
    if (old_hash && old_thumb)
        for (i = 0; i < n_old; i++) {
            if (slides[i]->thumb_dirty || !slides[i]->thumb) continue;
            old_hash[i] = slide_look(slides[i]);
            old_thumb[i] = slides[i]->thumb;
            slides[i]->thumb = 0;
        }
    deck_from_string(s);
    free(s);
    if (old_hash && old_thumb && t == theme)
        for (i = 0; i < nslides; i++) {
            uint32_t h = slide_look(slides[i]);
            for (j = 0; j < n_old; j++)
                if (old_thumb[j] && old_hash[j] == h) {
                    slides[i]->thumb = old_thumb[j];
                    slides[i]->thumb_dirty = 0;
                    old_thumb[j] = 0;
                    break;
                }
        }
    if (old_thumb) for (j = 0; j < n_old; j++) free(old_thumb[j]);
    free(old_hash);
    free(old_thumb);
    if (t != theme) deck_dirty_all();
    modified = 1;
}

int undo(void) {
    if (!undo_n) return 0;
    push(redo_stack, &redo_n, deck_to_string());
    restore(undo_stack[--undo_n]);
    return 1;
}

int redo(void) {
    if (!redo_n) return 0;
    push(undo_stack, &undo_n, deck_to_string());
    restore(redo_stack[--redo_n]);
    return 1;
}

void undo_reset(void) {
    while (undo_n) free(undo_stack[--undo_n]);
    while (redo_n) free(redo_stack[--redo_n]);
}
int can_undo(void) { return undo_n > 0; }
int can_redo(void) { return redo_n > 0; }

/* --- A sample presentation that shows what PowerBird can do --------------------- */
static Obj *text_box(Slide *s, int x, int y, int w, int h, int size, const char *t) {
    Obj *o = obj_add(s, O_TEXT);
    if (!o) return 0;
    o->x = x; o->y = y; o->w = w; o->h = h; o->size = size;
    obj_set_text(o, t);
    return o;
}
static Obj *shape(Slide *s, int sh, int x, int y, int w, int h, CColor fill, const char *t) {
    Obj *o = obj_add(s, O_SHAPE);
    if (!o) return 0;
    o->shape = sh;
    o->x = x; o->y = y; o->w = w; o->h = h;
    o->fill = fill;
    o->size = 20;
    o->bold = 1;
    obj_set_text(o, t);
    return o;
}

void deck_sample(void) {
    Slide *s;
    Obj *o;
    deck_clear();
    theme = 1;
    s = slide_new(L_TITLE);
    obj_set_text(&s->o[0], "Welcome to PowerBird");
    obj_set_text(&s->o[1], "Presentations for Colibri OS");
    s->trans = T_FADE;
    slide_insert(nslides, s);

    s = slide_new(L_CONTENT);
    obj_set_text(&s->o[0], "What you can do");
    obj_set_text(&s->o[1], "Write titles and bullet points\nMove and resize everything with the mouse\n"
                           "Shapes, lines, arrows and pictures\nFonts, sizes, colours and alignment\n"
                           "Designs, layouts and transitions\nUndo and redo (Ctrl+Z, Ctrl+Y)");
    s->trans = T_PUSH;
    slide_insert(nslides, s);

    s = slide_new(L_TWO);
    obj_set_text(&s->o[0], "Shapes and pictures");
    obj_set_text(&s->o[1], "Insert tab: pick a shape\nDrag on the slide to draw it\nType to put text inside");
    s->o[2].w = 0;                                       /* the right side gets a picture instead */
    obj_remove(s, 2);
    o = obj_add(s, O_IMAGE);
    if (o) { o->x = 500; o->y = 140; o->w = 400; o->h = 225; snprintf(o->image, sizeof(o->image), "/apps/powerbird/data/mountains.png"); }
    shape(s, SH_STAR, 520, 390, 110, 110, C_RGB(255, 204, 0), "");
    shape(s, SH_HEART, 650, 395, 110, 100, C_RGB(255, 69, 90), "");
    o = shape(s, SH_ARROW, 780, 400, 130, 90, C_AUTO, "Go");
    s->trans = T_WIPE;
    slide_insert(nslides, s);

    s = slide_new(L_SECTION);
    obj_set_text(&s->o[0], "Slide show");
    obj_set_text(&s->o[1], "Press F5 to start. Click, Space or arrows move on, Esc ends the show.");
    s->trans = T_ZOOM;
    slide_insert(nslides, s);

    s = slide_new(L_TITLE_ONLY);
    obj_set_text(&s->o[0], "Plan in three steps");
    o = shape(s, SH_CHEVRON, 80, 200, 260, 120, C_AUTO, "Idea");
    o = shape(s, SH_CHEVRON, 350, 200, 260, 120, C_RGB(170, 120, 255), "Slides");
    o = shape(s, SH_CHEVRON, 620, 200, 260, 120, C_RGB(52, 199, 89), "Show");
    o = text_box(s, 80, 380, 800, 60, 22, "Every slide can have its own transition.");
    if (o) o->align = A_CENTER;
    s->trans = T_CIRCLE;
    slide_insert(nslides, s);
    path[0] = 0;
    modified = 0;
    cur = 0;
    undo_reset();
}
