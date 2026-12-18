/* Colibri's file reader: /system/bin/open -- the one place in the system that reads files from others.

   Programs ask it (sdk/lib/read.c: c_read_open, c_read_text, c_read_picture ...; also c_file_type and
   c_image_decode). People ask it in the Terminal and over SSH with the same questions:

     open FILE                     opens it with its app (as a double click does)
     open --info FILE              what it is: kind, size, pages, picture size, title, length ...
     open --text FILE              its text (Word, Excel, PowerPoint, OpenDocument, EPUB, RTF, PDF, text)
     open --list FILE              what is in an archive (ZIP, TAR, .tar.gz, .gz)
     open --table FILE             the cells of a table (CSV, TSV), as tab separated text
     open --type FILE ...          the kind of each file
     open --picture [WxH] FILE -o OUT.png      a picture, a drawing or a PDF's first page as PNG
     open --page N FILE -o OUT.png             page N of a PDF as PNG
     open --ask "QUESTION; ..." FILE           the reader's questions themselves (sdk/include/colibri.h lists them)

   The work is always done by "open --serve FILE": started confined (C_SPAWN_CONFINED), so it may read only
   the file's folder, write nothing, start nothing, reach no network. A broken or wicked file can end it,
   never the program that asked. read.h says how they talk. */
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include "colibri.h"
#include "reader.h"
#include "read.h"
#include "filetype.h"

#define MOST_FILE ((size_t)512 << 20)
#define MOST_PICTURE (16384 * 16384)

/* --- One file (or bytes that came with a question) ------------------------------------------------- */
typedef struct {
    char path[512];                     /* "" = the bytes came with the question */
    char name[256];                     /* its name: the ending tells its kind */
    unsigned char *data;                /* the whole file, read when it is needed (or the bytes given) */
    size_t n;
    int loaded;
    const CFileType *type;
    CPdf *pdf;
    CArchive *archive;
    Md *md;
    CSvg *svg;
} File;

typedef struct { unsigned char *b; size_t n, cap; int full; } Out;

static void add(Out *o, const void *p, size_t n) {
    if (o->full) return;
    if (o->n + n + 1 > o->cap) {
        size_t cap = o->cap ? o->cap : 4096;
        unsigned char *q;
        while (cap < o->n + n + 1) cap *= 2;
        if (cap > READ_MOST || !(q = realloc(o->b, cap))) { o->full = 1; return; }
        o->b = q;
        o->cap = cap;
    }
    memcpy(o->b + o->n, p, n);
    o->n += n;
    o->b[o->n] = 0;
}
static void say(Out *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(Out *o, const char *fmt, ...) {
    char t[1024];
    va_list a;
    int n;
    va_start(a, fmt);
    n = vsnprintf(t, sizeof(t), fmt, a);
    va_end(a);
    add(o, t, (size_t)(n < 0 ? 0 : n >= (int)sizeof(t) ? (int)sizeof(t) - 1 : n));
}
/* a fact: "name TAB value" (tabs and line ends in the value become spaces) */
static void fact(Out *o, const char *name, const char *value) {
    char v[600];
    int k = 0;
    if (!value || !value[0]) return;
    for (; *value && k < (int)sizeof(v) - 1; value++) v[k++] = *value == '\t' || *value == '\n' || *value == '\r' ? ' ' : *value;
    v[k] = 0;
    say(o, "%s\t%s\n", name, v);
}
static void fact_n(Out *o, const char *name, double v) { say(o, "%s\t%.10g\n", name, v); }

static int fail(char *why, const char *t) { snprintf(why, 200, "%s", t); return -1; }

static int load(File *f, char *why) {
    if (f->loaded) return f->data ? 0 : fail(why, "The file cannot be read, or it is too big for the memory.");
    f->loaded = 1;
    f->data = c_file_load(f->path, MOST_FILE, &f->n, 0);
    return f->data ? 0 : fail(why, "The file cannot be read, or it is too big for the memory.");
}

static const CFileType *type_of(File *f) {
    if (!f->type) {
        unsigned char head[4096];
        size_t n = 0;
        if (f->loaded || !f->path[0]) { n = f->n < sizeof(head) ? f->n : sizeof(head); if (n) memcpy(head, f->data, n); }
        else {
            int fd = open(f->path, O_RDONLY);
            long r = fd >= 0 ? (long)read(fd, head, sizeof(head)) : -1;
            if (fd >= 0) close(fd);
            n = r > 0 ? (size_t)r : 0;
        }
        f->type = types_detect(f->name, head, n);
    }
    return f->type;
}
static int is(File *f, const char *id) { return !strcmp(type_of(f)->id, id); }
static int group(File *f) { return type_of(f)->group; }

/* the file as clean UTF-8 text (.svgz unpacked first) */
static char *utf8_of(File *f, size_t *n, char *why) {
    char *u;
    if (load(f, why) < 0) return 0;
    if (f->n >= 2 && f->data[0] == 0x1F && f->data[1] == 0x8B) {
        size_t m;
        unsigned char *x = c_inflate_gzip(f->data, f->n, &m);
        if (!x) { fail(why, "The packed file is damaged."); return 0; }
        u = c_text_to_utf8(x, m, n);
        free(x);
    } else u = c_text_to_utf8(f->data, f->n, n);
    if (!u) fail(why, "There is not enough memory for it.");
    return u;
}

/* --- Pictures ------------------------------------------------------------------------------------- */
static int canvas(CWindow *c, int w, int h, uint32_t fill) {      /* real pixels (scale 1) */
    memset(c, 0, sizeof(*c));
    c->id = -1;
    c->scale = 1;
    c->w = c->pw = w;
    c->h = c->ph = h;
    if (w <= 0 || h <= 0 || (long)w * h > MOST_PICTURE || !(c->pixels = malloc((size_t)w * h * 4))) return -1;
    for (size_t i = 0; i < (size_t)w * h; i++) c->pixels[i] = fill;
    c_clip(c, 0, 0, 0, 0);
    return 0;
}

static void picture_out(Out *o, const uint32_t *px, int w, int h, int alpha) {
    ReadPicture p = {READ_PICTURE_MAGIC, (uint32_t)w, (uint32_t)h, (uint32_t)(alpha != 0)};
    add(o, &p, sizeof(p));
    add(o, px, (size_t)w * h * 4);
}

/* the size that fits into W x H (0 = no limit there), never bigger than w x h */
static void fit(int w, int h, int W, int H, int *fw, int *fh) {
    double k = 1;
    if (W > 0 && w > W) k = (double)W / w;
    if (H > 0 && h * k > H) k = (double)H / h;
    *fw = (int)(w * k + 0.5);
    *fh = (int)(h * k + 0.5);
    if (*fw < 1) *fw = 1;
    if (*fh < 1) *fh = 1;
}

static CSvg *svg_of(File *f, char *why) {
    size_t n;
    char *u;
    if (f->svg) return f->svg;
    u = utf8_of(f, &n, why);
    f->svg = u ? c_svg_load(u, n, why, 200) : 0;
    free(u);
    return f->svg;
}

static CPdf *pdf_of(File *f, char *why) {
    if (f->pdf) return f->pdf;
    if (load(f, why) < 0) return 0;
    return f->pdf = c_pdf_open(f->data, f->n, why, 200);
}

static COutline *font_of(File *f, char *why) {
    COutline *o;
    if (load(f, why) < 0) return 0;
    if (f->n >= 4 && !memcmp(f->data, "wOF", 3)) { fail(why, "Web fonts (WOFF) are packed in a way Colibri cannot read yet."); return 0; }
    if (!(o = c_outline_open(f->data, f->n))) fail(why, "This font is damaged, or of a kind Colibri does not know.");
    return o;
}

static int picture(File *f, int W, int H, Out *o, char *why) {
    int g = group(f), w, h, fw, fh, alpha = 0;
    CWindow c;
    if (W < 0 || H < 0 || W > 32768 || H > 32768) return fail(why, "That size is not possible.");
    if (g == C_TYPE_IMAGE) {
        uint32_t *px;
        if (load(f, why) < 0) return -1;
        if (!(px = picture_decode(f->data, f->n, &w, &h, &alpha))) return fail(why, "Colibri cannot read this kind of picture yet, or the file is damaged.");
        fit(w, h, W, H, &fw, &fh);
        if (fw == w && fh == h) { picture_out(o, px, w, h, alpha); free(px); return 0; }
        if (canvas(&c, fw, fh, 0) < 0) { free(px); return fail(why, "There is not enough memory for this picture."); }
        c_image_scaled(&c, 0, 0, fw, fh, px, w, h, 0);
        free(px);
        picture_out(o, c.pixels, fw, fh, alpha);
        free(c.pixels);
        return 0;
    }
    if (g == C_TYPE_VECTOR) {
        float sw, sh, k;
        CSvg *s = svg_of(f, why);
        if (!s) return -1;
        c_svg_size(s, &sw, &sh);
        if (!(sw > 0) || !(sh > 0) || sw > 1e6f || sh > 1e6f) { sw = 300; sh = 150; }
        if (!W && !H) { W = (int)ceilf(sw); H = (int)ceilf(sh); }
        k = W > 0 ? W / sw : H / sh;
        if (H > 0 && sh * k > H) k = H / sh;
        fw = (int)(sw * k + 0.5f); fh = (int)(sh * k + 0.5f);
        if (canvas(&c, fw < 1 ? 1 : fw, fh < 1 ? 1 : fh, 0) < 0) return fail(why, "There is not enough memory for this drawing.");
        c_svg_draw(s, &c, (CMatrix){k, 0, 0, k, 0, 0});
        picture_out(o, c.pixels, c.w, c.h, 1);
        free(c.pixels);
        return 0;
    }
    if (g == C_TYPE_PDF) {
        float pw, ph, k;
        CPdf *p = pdf_of(f, why);
        if (!p) return -1;
        c_pdf_size(p, 1, &pw, &ph);
        if (!W && !H) { W = (int)ceilf(pw); H = (int)ceilf(ph); }
        k = W > 0 ? W / pw : H / ph;
        if (H > 0 && ph * k > H) k = H / ph;
        fw = (int)(pw * k + 0.5f); fh = (int)(ph * k + 0.5f);
        if (canvas(&c, fw < 1 ? 1 : fw, fh < 1 ? 1 : fh, 0xFFFFFFFFu) < 0) return fail(why, "There is not enough memory for this page.");
        c_pdf_draw(p, 1, &c, 0, 0, k);
        picture_out(o, c.pixels, c.w, c.h, 0);
        free(c.pixels);
        return 0;
    }
    return fail(why, "This file is no picture.");
}

/* PDF: part x, y, w, h (real pixels) of page n at scale (pixels per point), on white */
static int page(File *f, int n, float scale, int x, int y, int w, int h, Out *o, char *why) {
    CPdf *p = pdf_of(f, why);
    CWindow c;
    if (!p) return -1;
    if (n < 1 || n > c_pdf_pages(p)) return fail(why, "There is no such page.");
    if (!(scale > 0.001f) || scale > 64) return fail(why, "That size is not possible.");
    if (w <= 0 || h <= 0) {                                 /* the whole page */
        float pw, ph;
        c_pdf_size(p, n, &pw, &ph);
        x = y = 0;
        w = (int)(pw * scale + 0.5f);
        h = (int)(ph * scale + 0.5f);
    }
    if (canvas(&c, w, h, 0xFFFFFFFFu) < 0) return fail(why, "There is not enough memory for this page.");
    c_pdf_draw(p, n, &c, (float)-x, (float)-y, scale);
    picture_out(o, c.pixels, w, h, 0);
    free(c.pixels);
    return 0;
}

/* SVG: part x, y, w, h (real pixels) of the drawing at scale k (pixels per point), see-through */
static int drawing(File *f, float k, int x, int y, int w, int h, Out *o, char *why) {
    CSvg *s = svg_of(f, why);
    CWindow c;
    if (!s) return -1;
    if (!(k > 0.0001f) || k > 4096) return fail(why, "That size is not possible.");
    if (canvas(&c, w, h, 0) < 0) return fail(why, "There is not enough memory for this drawing.");
    c_svg_draw(s, &c, (CMatrix){k, 0, 0, k, (float)-x, (float)-y});
    picture_out(o, c.pixels, w, h, 1);
    free(c.pixels);
    return 0;
}

/* fonts: a sentence in several sizes and the letters, drawn with the font itself; w: real pixels wide */
static const struct { int size; const char *text; } sample_lines[] = {
    {14, "The quick brown fox jumps over the lazy dog. 0123456789"}, {20, "The quick brown fox jumps over the lazy dog."},
    {28, "The quick brown fox jumps over the lazy dog."}, {40, "Quick brown fox, lazy dog."}, {64, "Aa Bb Gg Qq 123"},
    {0, 0},
    {30, "ABCDEFGHIJKLMNOPQRSTUVWXYZ"}, {30, "abcdefghijklmnopqrstuvwxyz"}, {30, "0123456789 .,:;!?&@#%*()[]{}"},
    {30, "\xC3\x84\xC3\x96\xC3\x9C \xC3\xA4\xC3\xB6\xC3\xBC\xC3\x9F \xC3\xA9\xC3\xA8\xC3\xAA \xC3\xB1 \xC3\xA7 \xE2\x82\xAC \xC2\xA3 \xE2\x80\x9C\xE2\x80\x9D \xE2\x80\x93"}};

static void sample_line(CWindow *c, CPaint *g, COutline *font, const char *s, float x, float y, float size, CColor color) {
    CPath p = {0};
    float pen = x;
    while (*s) {
        int ch = c_utf8_decode(&s), gl = c_outline_char(font, ch);
        CMatrix m = {size, 0, 0, -size, pen, y};
        if (pen > c->cx1) break;
        c_outline_glyph(font, gl, &p, m);
        pen += c_outline_advance(font, gl) * size;
    }
    c_paint_fill(g, &p, c_matrix_none, 0, color);
    c_path_free(&p);
}

static int sample(File *f, int w, float k, Out *o, char *why) {   /* k: real pixels per point (zoom and the screen's scale) */
    COutline *font = font_of(f, why);
    CWindow c;
    CPaint g;
    float y = 0, h = 0;
    int n = (int)(sizeof(sample_lines) / sizeof(sample_lines[0]));
    if (!font) return -1;
    if (w < 16 || w > 16384 || !(k > 0.1f) || k > 16) { c_outline_free(font); return fail(why, "That size is not possible."); }
    for (int i = 0; i < n; i++) h += sample_lines[i].text ? sample_lines[i].size * 1.35f + 10 : 24;
    if (canvas(&c, w, (int)(h * k + 0.5f), 0) < 0) { c_outline_free(font); return fail(why, "There is not enough memory for it."); }
    c_paint_start(&g, &c);
    for (int i = 0; i < n; i++) {
        float size = sample_lines[i].size * k;
        if (!sample_lines[i].text) { c_fill(&c, 0, (int)y, w, (int)(k + 0.5f) > 0 ? (int)(k + 0.5f) : 1, c_theme.line); y += 24 * k; continue; }
        sample_line(&c, &g, font, sample_lines[i].text, sample_lines[i].size < 30 ? 32 * k : 0, y + size * 0.85f, size, c_theme.text);
        y += size * 1.35f + 10 * k;
    }
    c_paint_end(&g);
    c_outline_free(font);
    picture_out(o, c.pixels, c.w, c.h, 1);
    free(c.pixels);
    return 0;
}

/* --- Text ----------------------------------------------------------------------------------------- */
static int text(File *f, Out *o, char *why) {
    int g = group(f);
    if (g == C_TYPE_OFFICE || g == C_TYPE_COLIBRI) {
        char kind[64], w2[200] = "";
        size_t n;
        char *t;
        if (!f->path[0]) return fail(why, "Ask about the file itself.");
        if (!(t = c_document_text(f->path, &n, kind, sizeof(kind), w2, sizeof(w2)))) return fail(why, w2);
        add(o, t, n);
        free(t);
        return 0;
    }
    if (g == C_TYPE_PDF) {
        CPdf *p = pdf_of(f, why);
        if (!p) return -1;
        for (int i = 1; i <= c_pdf_pages(p) && !o->full; i++) {
            CPdfText *t = c_pdf_text(p, i);
            for (int k = 0; t && k < t->n; k++) { char u[8]; int l = c_utf8_encode(u, t->ch[k].code); add(o, u, (size_t)l); }
            c_pdf_text_free(t);
            if (i < c_pdf_pages(p)) add(o, "\n\f\n", 3);
        }
        return 0;
    }
    if (g >= C_TYPE_MARKDOWN || g == C_TYPE_TABLE || g == C_TYPE_VECTOR || is(f, "empty")) {
        size_t n;
        char *u = utf8_of(f, &n, why);
        if (!u) return -1;
        add(o, u, n);
        free(u);
        return 0;
    }
    return fail(why, "This file has no text that Colibri can read.");
}

/* a field of an answer: \t \n \r \\ inside it written so (the SDK's c_read_fields undoes it) */
void field_put(Put put, void *who, const char *s) {
    const char *from = s;
    for (; *s; s++) {
        const char *e = *s == '\t' ? "\\t" : *s == '\n' ? "\\n" : *s == '\r' ? "\\r" : *s == '\\' ? "\\\\" : 0;
        if (!e) continue;
        if (s > from) put(who, from, (size_t)(s - from));
        put(who, e, 2);
        from = s + 1;
    }
    if (s > from) put(who, from, (size_t)(s - from));
}
static void out_put(void *o, const char *s, size_t n) { add(o, s, n); }
static void cell_out(Out *o, const char *s) { field_put(out_put, o, s); }

/* a table: "rows TAB cols", then each row, its cells with tabs between */
static int table(File *f, Out *o, char *why) {
    size_t n;
    char *u;
    Csv *t;
    int rows, cols;
    const char *e = strrchr(f->name, '.');
    if (group(f) != C_TYPE_TABLE) return fail(why, "This file is no table (CSV, TSV).");
    if (!(u = utf8_of(f, &n, why))) return -1;
    t = csv_read(u, n, e && (!strcasecmp(e, ".tsv") || !strcasecmp(e, ".tab")) ? '\t' : 0);
    free(u);
    if (!t) return fail(why, "The table is too big for the memory.");
    csv_size(t, &rows, &cols);
    say(o, "%d\t%d\n", rows, cols);
    for (int r = 0; r < rows && !o->full; r++) {
        for (int c = 0; c < cols; c++) { if (c) add(o, "\t", 1); cell_out(o, csv_cell(t, r, c)); }
        add(o, "\n", 1);
    }
    csv_free(t);
    return 0;
}

/* --- Archives ------------------------------------------------------------------------------------- */
static CArchive *archive_of(File *f, char *why) {
    if (!f->archive) {
        if (!f->path[0]) { fail(why, "Ask about the file itself."); return 0; }
        f->archive = c_archive_open(f->path, why, 200);
    }
    return f->archive;
}

/* "kind TAB files TAB the name of a single gzip file", then "size TAB how TAB name" (how: d folder, l link, p password,
   r readable; names as fields, c_read_list takes it apart) */
static int list(File *f, Out *o, char *why) {
    CArchive *a = archive_of(f, why);
    const char *single;
    if (!a) return -1;
    single = c_archive_single(a);
    say(o, "%s\t%d\t", c_archive_kind(a), c_archive_count(a));
    if (single) cell_out(o, single);
    add(o, "\n", 1);
    for (int i = 0; i < c_archive_count(a) && !o->full; i++) {
        CArchiveEntry e;
        c_archive_entry(a, i, &e);
        say(o, "%llu\t%s%s%s%s\t", (unsigned long long)e.size, e.folder ? "d" : "", e.link ? "l" : "", e.locked ? "p" : "", e.readable ? "r" : "");
        cell_out(o, e.name);
        add(o, "\n", 1);
    }
    return 0;
}

static int part(File *f, int i, Out *o, char *why) {
    CArchive *a = archive_of(f, why);
    unsigned char *d;
    size_t n;
    if (!a) return -1;
    if (i < 0 || i >= c_archive_count(a)) return fail(why, "There is no such file in the archive.");
    if (!(d = c_archive_read(a, i, (size_t)READ_MOST - 64, &n, why, 200))) return -1;
    add(o, d, n);
    free(d);
    return o->full ? fail(why, "This file is too big to be unpacked here.") : 0;
}

/* --- What it is ----------------------------------------------------------------------------------- */
static void length_text(char *t, int max, double s) {
    long v = (long)(s + 0.5);
    if (v >= 3600) snprintf(t, (size_t)max, "%ld:%02ld:%02ld", v / 3600, v / 60 % 60, v % 60);
    else snprintf(t, (size_t)max, "%ld:%02ld", v / 60, v % 60);
}

/* the facts of each group (w2: room for why something could not be read) */
static void info_image(File *f, Out *o, char *w2) {
    int w, h, alpha = 0;
    uint32_t *px = load(f, w2) == 0 ? picture_decode(f->data, f->n, &w, &h, &alpha) : 0;
    if (!px) { fact(o, "note", w2[0] ? w2 : "Colibri cannot read this kind of picture yet, or the file is damaged."); return; }
    free(px);
    fact_n(o, "width", w); fact_n(o, "height", h); fact(o, "alpha", alpha ? "yes" : "no");
}
static void info_vector(File *f, Out *o, char *w2) {
    CSvg *s = svg_of(f, w2);
    float sw, sh;
    if (!s) { fact(o, "note", w2); return; }
    c_svg_size(s, &sw, &sh);
    fact_n(o, "width", sw); fact_n(o, "height", sh); fact_n(o, "shapes", c_svg_count(s)); fact(o, "note", c_svg_note(s));
}
static void info_pdf(File *f, Out *o, char *w2) {
    static const char *const keys[] = {"Title", "Author", "Subject", "Creator", "Producer"};
    CPdf *p = pdf_of(f, w2);
    char v[200], k[16];
    float pw, ph;
    if (!p) { fact(o, "note", w2); return; }
    fact_n(o, "pages", c_pdf_pages(p));
    c_pdf_size(p, 1, &pw, &ph);
    fact_n(o, "width", pw); fact_n(o, "height", ph);
    for (int i = 0; i < 5; i++)
        if (c_pdf_about(p, keys[i], v, sizeof(v))) { snprintf(k, sizeof(k), "%s", keys[i]); k[0] = (char)(k[0] - 'A' + 'a'); fact(o, k, v); }
}
static void info_model(File *f, Out *o, char *w2) {
    CModel *m = f->path[0] ? c_model_open(f->path, w2, 200) : 0;
    CModelInfo i;
    if (!m) { fact(o, "note", w2[0] ? w2 : "Ask about the file itself."); return; }
    c_model_info(m, &i);
    fact_n(o, "points", i.points); fact_n(o, "triangles", i.triangles); fact_n(o, "parts", i.parts); fact_n(o, "pictures", i.pictures);
    fact_n(o, "x", i.size[0]); fact_n(o, "y", i.size[1]); fact_n(o, "z", i.size[2]);
    fact(o, "format", i.format); fact(o, "units", i.units); fact(o, "note", i.note);
    c_model_free(m);
}
static void info_archive(File *f, Out *o, char *w2) {
    CArchive *a = archive_of(f, w2);
    unsigned long long all = 0;
    int files = 0, folders = 0, links = 0, locked = 0;
    if (!a) { fact(o, "note", w2); return; }
    for (int i = 0; i < c_archive_count(a); i++) {
        CArchiveEntry e;
        c_archive_entry(a, i, &e);
        if (e.folder) folders++; else if (e.link) links++; else { files++; all += e.size; }
        locked += e.locked;
    }
    fact(o, "archive", c_archive_kind(a));
    fact_n(o, "files", files); fact_n(o, "folders", folders); fact_n(o, "links", links); fact_n(o, "locked", locked);
    say(o, "unpacked\t%llu\n", all);
}
static void info_font(File *f, Out *o, char *w2) {
    COutline *font = font_of(f, w2);
    char v[160];
    if (!font) { fact(o, "note", w2); return; }
    if (c_outline_name(font, 1, v, sizeof(v))) fact(o, "family", v);
    if (c_outline_name(font, 2, v, sizeof(v))) fact(o, "style", v);
    if (c_outline_name(font, 4, v, sizeof(v))) fact(o, "fullname", v);
    if (c_outline_name(font, 5, v, sizeof(v))) fact(o, "version", v);
    fact_n(o, "letters", c_outline_count(font));
    c_outline_free(font);
}
static void info_media(File *f, Out *o, char *w2) {
    CMediaInfo m;
    char len[32];
    if (!f->path[0]) { fact(o, "note", "Ask about the file itself."); return; }
    if (c_media_info(f->path, &m, w2, 200) < 0) { fact(o, "note", w2); return; }
    fact(o, "media", m.kind); fact(o, "codec", m.codec); fact(o, "picturecodec", m.codec2);
    if (m.seconds > 0) { fact_n(o, "seconds", m.seconds); length_text(len, sizeof(len), m.seconds); fact(o, "length", len); }
    if (m.rate) fact_n(o, "rate", m.rate);
    if (m.channels) fact_n(o, "channels", m.channels);
    if (m.bits) fact_n(o, "bits", m.bits);
    if (m.kbits) fact_n(o, "kbits", m.kbits);
    if (m.width) { fact_n(o, "width", m.width); fact_n(o, "height", m.height); }
    if (m.tracks) fact_n(o, "tracks", m.tracks);
    fact(o, "title", m.title); fact(o, "artist", m.artist); fact(o, "album", m.album); fact(o, "year", m.year);
}
static void info_document(File *f, Out *o, char *w2) {
    char kind[64];
    size_t n;
    char *t2 = f->path[0] ? c_document_text(f->path, &n, kind, sizeof(kind), w2, 200) : 0;
    if (!t2) { fact(o, "note", w2[0] ? w2 : "Ask about the file itself."); return; }
    fact(o, "document", kind);
    fact(o, "note", w2);
    free(t2);
}
static void info_text(File *f, Out *o, char *w2) {
    int code = 0;
    size_t n, lines = 1;
    char *u;
    if (load(f, w2) < 0) { fact(o, "note", w2); return; }
    if ((u = c_text_decode(f->data, f->n, &n, &code))) {
        for (size_t i = 0; i < n; i++) lines += u[i] == '\n';
        fact(o, "encoding", c_text_code_name(code));
        say(o, "lines\t%zu\n", lines);
        free(u);
    }
}

static int info(File *f, Out *o, char *why) {
    const CFileType *t = type_of(f);
    char w2[200] = "";
    struct stat st;
    fact(o, "type", t->id);
    fact(o, "kind", t->name);
    fact(o, "group", c_type_group(t->group));
    if (f->path[0] && stat(f->path, &st) == 0) say(o, "size\t%llu\n", (unsigned long long)st.st_size);
    else if (!f->path[0]) say(o, "size\t%llu\n", (unsigned long long)f->n);
    switch (t->group) {
    case C_TYPE_IMAGE: info_image(f, o, w2); break;
    case C_TYPE_VECTOR: info_vector(f, o, w2); break;
    case C_TYPE_PDF: info_pdf(f, o, w2); break;
    case C_TYPE_MODEL: info_model(f, o, w2); break;
    case C_TYPE_ARCHIVE: info_archive(f, o, w2); break;
    case C_TYPE_FONT: info_font(f, o, w2); break;
    case C_TYPE_SOUND: case C_TYPE_FILM: info_media(f, o, w2); break;
    case C_TYPE_OFFICE: case C_TYPE_COLIBRI: info_document(f, o, w2); break;
    default: if (t->group >= C_TYPE_MARKDOWN || t->group == C_TYPE_TABLE) info_text(f, o, w2);
    }
    (void)why;
    return 0;
}

/* --- Answers -------------------------------------------------------------------------------------- */
static int answer(File *f, const char *q, Out *o, char *why) {
    char w[32];
    int a = 0, b = 0, c = 0, d = 0, e = 0;
    float s = 0;
    if (sscanf(q, "%31s", w) != 1) return fail(why, "What is the question?");
    c_theme_load();                                         /* (light or dark, as the screen is now) */
    if (!strcmp(w, "crash")) __builtin_trap();            /* (on purpose, to try what programs do when a file breaks the reader) */
    if (!strcmp(w, "types")) { size_t n; char *t = types_text(&n); if (!t) return fail(why, "There is not enough memory."); add(o, t, n); free(t); return 0; }
    if (!f->path[0] && !f->data && strcmp(w, "type")) return fail(why, "There is no file to read.");
    if (!strcmp(w, "type")) { say(o, "%s\n", type_of(f)->id); return 0; }
    if (!strcmp(w, "info")) return info(f, o, why);
    if (!strcmp(w, "text")) return text(f, o, why);
    if (!strcmp(w, "table")) return table(f, o, why);
    if (!strcmp(w, "list")) return list(f, o, why);
    if (!strcmp(w, "part") && sscanf(q, "%*s %d", &a) == 1) return part(f, a, o, why);
    if (!strcmp(w, "picture") && sscanf(q, "%*s %d %d", &a, &b) == 2) return picture(f, a, b, o, why);
    if (!strcmp(w, "sample") && sscanf(q, "%*s %d %f", &a, &s) == 2) return sample(f, a, s, o, why);
    if (!strcmp(w, "drawing") && sscanf(q, "%*s %f %d %d %d %d", &s, &a, &b, &c, &d) == 5) return drawing(f, s, a, b, c, d, o, why);
    if (!strcmp(w, "page") && sscanf(q, "%*s %d %f %d %d %d %d", &a, &s, &b, &c, &d, &e) >= 2) return page(f, a, s, b, c, d, e, o, why);
    if (!strcmp(w, "pagesizes") || !strcmp(w, "pagetext") || !strcmp(w, "links") || !strcmp(w, "note")) {
        CPdf *p = pdf_of(f, why);
        if (!p) return -1;
        if (w[0] == 'n') { add(o, c_pdf_note(p), strlen(c_pdf_note(p))); return 0; }
        if (w[4] == 's') {
            for (int i = 1; i <= c_pdf_pages(p); i++) { float pw, ph; c_pdf_size(p, i, &pw, &ph); say(o, "%.3f %.3f\n", (double)pw, (double)ph); }
            return 0;
        }
        if (sscanf(q, "%*s %d", &a) != 1 || a < 1 || a > c_pdf_pages(p)) return fail(why, "There is no such page.");
        if (w[0] == 'l') {
            static CPdfLink l[1000];
            int n = c_pdf_links(p, a, l, 1000);
            add(o, l, (size_t)(n > 0 ? n : 0) * sizeof(CPdfLink));
        } else {
            CPdfText *t = c_pdf_text(p, a);
            if (t) add(o, t->ch, (size_t)t->n * sizeof(CPdfChar));
            c_pdf_text_free(t);
        }
        return 0;
    }
    if (!strcmp(w, "workbook")) {
        size_t n;
        char *t;
        if (!f->path[0]) return fail(why, "Ask about the file itself.");
        if (!is(f, "xlsx")) return fail(why, "This file is no Excel workbook (.xlsx).");
        if (!(t = workbook_text(f->path, &n, why, 200))) return -1;
        add(o, t, n);
        free(t);
        return 0;
    }
    if (!strcmp(w, "model")) {
        CModel *m;
        unsigned char *pk;
        size_t n;
        if (!f->path[0]) return fail(why, "Ask about the file itself.");
        if (!(m = c_model_open(f->path, why, 200))) return -1;
        pk = model_pack(m, &n);
        c_model_free(m);
        if (!pk) return fail(why, "There is not enough memory for this model.");
        add(o, pk, n);
        free(pk);
        return 0;
    }
    if (!strcmp(w, "markdown") && sscanf(q, "%*s %d %f", &a, &s) == 2) {
        unsigned char *pk;
        size_t n;
        if (a < 50 || a > 100000 || !(s > 0.1f) || s > 10) return fail(why, "That size is not possible.");
        if (!f->md) {
            char *u = utf8_of(f, &n, why);
            if (!u) return -1;
            f->md = md_new(u, n);
            free(u);
            if (!f->md) return fail(why, "There is not enough memory for it.");
        }
        md_layout(f->md, a, s);
        if (!(pk = md_pack(f->md, &n))) return fail(why, "There is not enough memory for it.");
        add(o, pk, n);
        free(pk);
        return 0;
    }
    return fail(why, "The file reader does not know this question.");
}

static void file_free(File *f) {
    if (f->pdf) c_pdf_close(f->pdf);
    if (f->archive) c_archive_close(f->archive);
    if (f->md) md_free(f->md);
    if (f->svg) c_svg_free(f->svg);
    if (!f->path[0]) f->data = 0;                           /* (given bytes belong to the one who gave them) */
    free(f->data);
    memset(f, 0, sizeof(*f));
}

/* a question inside the reader itself (c_file_type, c_image_decode ... of its own parts) or in the tests on the
   Mac: answered right here, for the file at path or for the bytes given */
static void *here(const char *path, int how, const char *q, const void *data, size_t n, const char *name, size_t *out_n, char *why, int max) {
    File g;
    Out o = {0};
    char w2[200] = "";
    (void)how;
    memset(&g, 0, sizeof(g));
    if (path && path[0] && !n) {
        snprintf(g.path, sizeof(g.path), "%s", path);
        snprintf(g.name, sizeof(g.name), "%s", path);
    } else {
        snprintf(g.name, sizeof(g.name), "%s", name ? name : "");
        g.data = (unsigned char *)data;
        g.n = n;
        g.loaded = 1;
    }
    if (out_n) *out_n = 0;
    if (answer(&g, q, &o, w2) < 0 || o.full) {
        if (why && max > 0) snprintf(why, (size_t)max, "%s", o.full ? "The answer is too big." : w2);
        free(o.b);
        o.b = 0;
    } else if (out_n) *out_n = o.n;
    if (!g.path[0]) g.data = 0;                             /* (the bytes belong to the one who gave them) */
    file_free(&g);
    return o.b;
}
void reader_here(void) { read_here = here; }

/* --- The service: questions through the pipe, answers in the shared memory (read.h) ----------------- */
#define SHARED 2
static unsigned char *map;
static size_t room;

static int map_room(size_t want) {
    unsigned char *m;
    if (want <= room) return 0;
    if (!(m = c_shared_map(SHARED, want))) return -1;
    c_shared_unmap(map, room);
    map = m;
    room = want;
    return 0;
}

static int read_all(int fd, void *p, size_t n) {
    while (n) {
        long k = read(fd, p, n);
        if (k <= 0) return -1;
        p = (char *)p + k;
        n -= (size_t)k;
    }
    return 0;
}

/* the next question; nobody asks for READ_IDLE_MS: the reader ends (a program may run 64 at most), the next
   question starts a new one */
static int wait_question(ReadAsk *q) {
    uint64_t since = c_millis();
    unsigned nap = 0;
    fcntl(0, F_SETFL, O_NONBLOCK);
    for (;;) {
        long k = read(0, q, sizeof(*q));
        if (k > 0) {
            fcntl(0, F_SETFL, 0);
            return k == (long)sizeof(*q) || read_all(0, (char *)q + k, sizeof(*q) - (size_t)k) == 0 ? 0 : -1;
        }
        if (k == 0 || errno != EAGAIN) return -1;           /* the one who asked is gone */
        if (c_millis() - since > READ_IDLE_MS) exit(READ_IDLE_EXIT);
        usleep(nap);
        nap = c_millis() - since > 1000 ? 50000 : nap < 10000 ? nap + 1000 : nap;     /* (quiet for a while: looks less often) */
    }
}

static int serve(const char *path) {
    File f;
    memset(&f, 0, sizeof(f));
    if (strcmp(path, "-")) {
        snprintf(f.path, sizeof(f.path), "%s", path);
        snprintf(f.name, sizeof(f.name), "%s", path);
    }
    reader_here();
    for (;;) {
        ReadAsk q;
        ReadAnswer a;
        char name[READ_TEXT_MOST + 1], question[READ_TEXT_MOST + 1], why[200] = "";
        Out o = {0};
        File given, *use = &f;
        int r;
        if (wait_question(&q) < 0) return 0;               /* the one who asked is gone */
        if (q.magic != READ_MAGIC || q.name_n > READ_TEXT_MOST || q.question_n > READ_TEXT_MOST || q.data_n > READ_MOST || q.room > READ_MOST || q.data_n > q.room) return 1;
        if (read_all(0, name, q.name_n) < 0 || read_all(0, question, q.question_n) < 0) return 1;
        name[q.name_n] = question[q.question_n] = 0;
        if (map_room((size_t)q.room) < 0) return 1;
        if (q.data_n) {                                     /* about these bytes: a copy of its own (the memory is also for the answer) */
            memset(&given, 0, sizeof(given));
            snprintf(given.name, sizeof(given.name), "%s", name);
            if (!(given.data = malloc((size_t)q.data_n))) { snprintf(why, sizeof(why), "There is not enough memory to read this."); r = -1; goto told; }
            memcpy(given.data, map, (size_t)q.data_n);
            given.n = (size_t)q.data_n;
            given.loaded = 1;
            use = &given;
        } else if (!f.path[0] && name[0]) {                 /* only a name (the kind by its ending) */
            memset(&given, 0, sizeof(given));
            snprintf(given.name, sizeof(given.name), "%s", name);
            given.loaded = 1;
            use = &given;
        }
        r = answer(use, question, &o, why);
        if (o.full) { r = -1; snprintf(why, sizeof(why), "The answer is too big."); }
        if (use != &f) { free(use->data); use->data = 0; file_free(use); }
    told:
        if (r < 0) { o.n = 0; add(&o, why[0] ? why : "This file cannot be read.", strlen(why[0] ? why : "This file cannot be read.")); }
        if (o.n > room) {                                   /* the memory grows */
            size_t want = room ? room : (size_t)1 << 20;
            while (want < o.n) want *= 2;
            if (ftruncate(SHARED, (off_t)want) < 0 || map_room(want) < 0) {
                free(o.b);
                o = (Out){0};
                r = -1;
                add(&o, "There is not enough memory for the answer.", 42);
            }
        }
        if (o.n) memcpy(map, o.b, o.n);
        a.magic = READ_MAGIC;
        a.status = r < 0;
        a.size = o.n;
        a.room = room;
        free(o.b);
        if (write(1, &a, sizeof(a)) != (long)sizeof(a)) return 1;
    }
}

/* --- The command ---------------------------------------------------------------------------------- */
static void out(const char *t, size_t n) {
    while (n) { long k = write(1, t, n); if (k <= 0) return; t += k; n -= (size_t)k; }
}

static void usage(void) {
    static const char t[] =
        "open FILE ...                     open each with its app (open calculator: start an app)\n"
        "open --info FILE                  what it is: kind, size, pages, picture size, title ...\n"
        "open --text FILE                  its text (Word, Excel, PowerPoint, OpenDocument, EPUB, RTF, PDF, text)\n"
        "open --list FILE                  what is in an archive (ZIP, TAR, .tar.gz, .gz)\n"
        "open --table FILE                 the cells of a table (CSV, TSV), with tabs between\n"
        "open --type FILE ...              the kind of each file\n"
        "open --types                      all kinds of files Colibri knows\n"
        "open --picture [WxH] FILE -o OUT.png   a picture, drawing or PDF page 1 as PNG (fitted into W x H)\n"
        "open --page N FILE -o OUT.png     page N of a PDF as PNG\n"
        "open --ask \"QUESTION; ...\" FILE   any of the reader's questions, the answer as it comes (\"crash\": the reader ends\n"
        "                                  itself on purpose -- the next question starts a new one)\n"
        "The file is read by a part of the system that may do nothing else: a broken file cannot harm anything.\n";
    out(t, sizeof(t) - 1);
}

static void whole(const char *path, char *out_, int max) {
    char cwd[400];
    if (path[0] == '/' || !getcwd(cwd, sizeof(cwd))) snprintf(out_, (size_t)max, "%s", path);
    else snprintf(out_, (size_t)max, "%s/%s", strcmp(cwd, "/") ? cwd : "", path);
}

static int ask(const char *what, const char *file, const char *q, const char *png, int folders) {
    char path[600], why[200] = "";
    size_t n;
    CRead *r;
    unsigned char *a;
    whole(file, path, sizeof(path));
    if (!(r = c_read_open(path, folders ? C_READ_FOLDERS : 0))) { fprintf(stderr, "open: no memory\n"); return 1; }
    if (!strcmp(what, "list")) {                            /* what is in an archive: size and name */
        CReadList *l = c_read_list(r, why, sizeof(why));
        c_read_close(r);
        if (!l) { fprintf(stderr, "open: %s: %s\n", file, why); return 1; }
        for (int i = 0; i < l->n; i++) {
            char size[24];
            if (l->e[i].folder) snprintf(size, sizeof(size), "folder");
            else if (l->e[i].link) snprintf(size, sizeof(size), "link");
            else c_size_text(size, sizeof(size), l->e[i].size);
            printf("%10s  %s%s\n", size, l->e[i].name, l->e[i].locked ? "  (password)" : "");
        }
        c_read_list_free(l);
        return 0;
    }
    a = c_read_ask(r, q, &n, why, sizeof(why));
    c_read_close(r);
    if (!a) { fprintf(stderr, "open: %s: %s\n", file, why); return 1; }
    if (png) {
        ReadPicture p;
        if (n < sizeof(p) || (memcpy(&p, a, sizeof(p)), p.magic != READ_PICTURE_MAGIC) || (uint64_t)p.w * p.h * 4 != n - sizeof(p)) { fprintf(stderr, "open: %s: no picture came\n", file); free(a); return 1; }
        if (c_image_save(png, (uint32_t *)(a + sizeof(p)), (int)p.w, (int)p.h) != 0) { fprintf(stderr, "open: %s cannot be written\n", png); free(a); return 1; }
        printf("%s: %u x %u\n", png, p.w, p.h);
    } else if (!strcmp(what, "info")) {
        for (char *l = (char *)a, *nx; l && *l; l = nx) {   /* "kind: PDF document" */
            char *tab = strchr(l, '\t');
            if ((nx = strchr(l, '\n'))) *nx++ = 0;
            if (tab) { *tab = 0; printf("%-12s %s\n", l, tab + 1); }
        }
    } else if (!strcmp(what, "table")) {
        char *l = strchr((char *)a, '\n');
        if (l) out(l + 1, n - (size_t)(l + 1 - (char *)a));
    } else {
        out((char *)a, n);
        if (n && a[n - 1] != '\n') out("\n", 1);
    }
    free(a);
    return 0;
}

int main(int argc, char **argv) {
    const char *what = 0, *png = 0, *size = 0;
    int page_n = 0, bad = 0, files = 0;
    if (argc >= 3 && !strcmp(argv[1], "--serve")) return serve(argv[2]);
    if (argc < 2 || !strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")) { usage(); return argc < 2; }
    if (!strcmp(argv[1], "--types")) {
        size_t n;
        char *t = read_common("types", 0, 0, 0, &n, 0, 0);
        if (!t) { fprintf(stderr, "open: the file reader cannot be started\n"); return 1; }
        out(t, n);
        free(t);
        return 0;
    }
    if (argv[1][0] == '-' && argv[1][1] == '-') what = argv[1] + 2;
    for (int i = what ? 2 : 1; i < argc; i++) {             /* the options that follow */
        if (!strcmp(argv[i], "-o") && i + 1 < argc) { png = argv[++i]; argv[i - 1] = argv[i] = 0; }
        else if (what && !strcmp(what, "page") && !page_n && atoi(argv[i]) > 0) { page_n = atoi(argv[i]); argv[i] = 0; }
        else if (what && !strcmp(what, "picture") && !size && strchr(argv[i], 'x') && atoi(argv[i]) > 0) { size = argv[i]; argv[i] = 0; }
    }
    for (int i = what ? 2 : 1; i < argc; i++) if (argv[i]) files++;
    if (!files) { usage(); return 1; }
    if (!what) {                                            /* open FILE: with its app */
        for (int i = 1; i < argc; i++) {
            char path[600];
            if (!argv[i]) continue;
            whole(argv[i], path, sizeof(path));
            struct stat st;
            if (stat(path, &st) != 0 && !strchr(argv[i], '/')) snprintf(path, sizeof(path), "/apps/%s", argv[i]);   /* open calculator */
            if (stat(path, &st) != 0) { fprintf(stderr, "open: %s: not there\n", argv[i]); bad = 1; continue; }
            if (c_open_path(path) < 0) { fprintf(stderr, "open: %s: no app opens it\n", argv[i]); bad = 1; }
        }
        return bad;
    }
    if (!strcmp(what, "ask")) {                             /* open --ask "info; text" FILE: one reader, the questions in turn */
        const char *qs = 0, *file = 0;
        char path[600], list[1024], why[200];
        CRead *r;
        for (int i = 2; i < argc; i++) if (argv[i]) { if (!qs) qs = argv[i]; else if (!file) file = argv[i]; }
        if (!qs || !file) { usage(); return 1; }
        whole(file, path, sizeof(path));
        snprintf(list, sizeof(list), "%s", qs);
        if (!(r = c_read_open(path, 0))) return 1;
        for (char *q = strtok(list, ";"); q; q = strtok(0, ";")) {
            size_t n;
            unsigned char *a;
            while (*q == ' ') q++;
            why[0] = 0;
            if (!(a = c_read_ask(r, q, &n, why, sizeof(why)))) { fprintf(stderr, "open: %s: %s\n", q, why); fflush(stderr); bad = 1; continue; }
            out((char *)a, n);
            if (n && a[n - 1] != '\n') out("\n", 1);
            free(a);
        }
        c_read_close(r);
        return bad;
    }
    for (int i = 2; i < argc; i++) {
        char q[64];
        if (!argv[i]) continue;
        if (!strcmp(what, "type")) {
            const CFileType *t;
            char path[600];
            whole(argv[i], path, sizeof(path));
            if (!(t = c_file_type(path))) { printf("%s: cannot be read (a folder?)\n", argv[i]); bad = 1; }
            else printf("%s: %s (%s)\n", argv[i], t->name, t->id);
            continue;
        }
        if (files > 1) printf("%s%s:\n", i > 2 ? "\n" : "", argv[i]);
        if (!strcmp(what, "info") || !strcmp(what, "text") || !strcmp(what, "list") || !strcmp(what, "table"))
            bad |= ask(what, argv[i], what, 0, 0);
        else if (!strcmp(what, "picture") || !strcmp(what, "page")) {
            int w = 0, h = 0;
            if (!png) { fprintf(stderr, "open: where to? Add -o OUT.png\n"); return 1; }
            if (size) sscanf(size, "%dx%d", &w, &h);
            if (!strcmp(what, "page")) snprintf(q, sizeof(q), "page %d 2", page_n > 0 ? page_n : 1);
            else snprintf(q, sizeof(q), "picture %d %d", w, h);
            bad |= ask(what, argv[i], q, png, 0);
        } else { usage(); return 1; }
    }
    return bad;
}
