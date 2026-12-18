/* Feeds the file reader (reader/, /system/bin/open) with damaged files, on the Mac, with the compiler's
   memory checker on: tests/host/fuzz.py builds and starts it. The questions are asked as programs ask them
   (c_read_..., c_image_decode, c_unpack ...), the reader answers them right here (read_here), and what it
   sends is taken apart by the SDK as in a program. What the reader sends is also damaged and given to the
   SDK: it must believe the reader nothing.
     fuzz <reader> <rounds> <seed> files... */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include "colibri.h"
#include "textview.h"
#include "stubs.h"

void reader_here(void);                 /* reader/open.c: every question is answered in this program */

/* the damaged file, written with the right ending (the reader reads files) */
static const char *as_file(const unsigned char *d, size_t n, const char *ending) {
    static char file[400];
    FILE *f;
    snprintf(file, sizeof(file), "%s/fuzz-%d.%s", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", (int)getpid(), getenv("NAME") ? getenv("NAME") : ending);
    if (!(f = fopen(file, "wb"))) return 0;
    fwrite(d, 1, n, f);
    fclose(f);
    return file;
}
static void ask(CRead *r, const char *q) { size_t n; free(c_read_ask(r, q, &n, 0, 0)); }
static unsigned rnd(void);
static void damage(unsigned char *d, size_t n) {           /* a few bytes of an answer changed */
    for (unsigned k = 1 + rnd() % 6; k && n; k--) d[rnd() % n] = (unsigned char)rnd();
}

static unsigned rnd_state;
static unsigned rnd(void) { rnd_state = rnd_state * 1103515245u + 12345u; return rnd_state >> 8; }

static void try_image(const unsigned char *d, size_t n) {
    int w, h, a;
    uint32_t *px = c_image_decode(d, n, &w, &h, &a);
    if (px) { volatile uint32_t last = px[(size_t)w * h - 1]; (void)last; }
    free(px);
}
static void try_text(const unsigned char *d, size_t n) {
    static const char *const names[] = {"python", "c", "rust", "html", "css", "json", "yaml", "ini", "shell", "diff", "latex", "sql", "php", "make"};
    const CFileType *t = c_file_type_of("x.bin", d, n > 4096 ? 4096 : n);
    size_t k;
    char *u = c_text_to_utf8(d, n, &k);
    (void)t;
    for (unsigned i = 0; u && i < sizeof(names) / sizeof(names[0]); i++) {
        const CCodeLang *l = c_code_lang(names[i]);
        int state = 0;
        for (char *p = u, *e = u + k; p < e;) {
            char *q = memchr(p, '\n', (size_t)(e - p));
            int len = (int)((q ? q : e) - p);
            unsigned char *kind = malloc((size_t)len + 1);
            char *line = malloc((size_t)len + 1);       /* (its own piece of memory: reading past its end is noticed) */
            memcpy(line, p, (size_t)len);
            state = c_code_line(l, state, line, len, kind);
            free(line);
            free(kind);
            p += len + 1;
        }
    }
    free(u);
}

/* Editing: random keys; after each the list of lines and rows must be what one gets from scratch,
   and undoing everything gives the file back, byte for byte */
static void same(CTextView *t) {
    int l = 0, rows = t->rows;
    Place *was = malloc((size_t)(rows + 1) * sizeof(Place));
    for (size_t i = 0; i <= t->n; i++) if (i == 0 || t->text[i - 1] == '\n') { if (l >= t->lines || t->start[l] != i) { fprintf(stderr, "line %d starts wrong\n", l); abort(); } l++; }
    if (l != t->lines || t->start[l] != t->n + 1) { fprintf(stderr, "%d lines, not %d\n", l, t->lines); abort(); }
    if (t->row && t->wrap_cols) {
        long top = t->top;
        memcpy(was, t->row, (size_t)rows * sizeof(Place));
        free(t->row); t->row = 0; t->rows = t->row_cap = t->wrap_cols = 0;
        tv_lay_out(t);
        if (rows != t->rows || memcmp(was, t->row, (size_t)rows * sizeof(Place))) { fprintf(stderr, "rows differ\n"); abort(); }
        t->top = top;
    }
    free(was);
}
static void try_edit(const unsigned char *d, size_t n) {
    static const int keys[] = {K_LEFT, K_RIGHT, K_UP, K_DOWN, K_HOME, K_END, K_PAGE_DOWN, K_PAGE_UP, K_ENTER, K_ENTER, K_TAB, K_BACKSPACE, K_BACKSPACE, K_DELETE,
                               'a', 'b', ' ', ' ', 'x', 0xE4, 0x20AC, '"', '/', '*', '{'};
    CTextView *t = c_textview_new(C_TEXT_EDIT | (rnd() % 2 ? C_TEXT_WRAP : C_TEXT_NUMBERS));
    const char *why;
    CWindow w = {0};
    CUi ui = {0};
    size_t m;
    unsigned char *back;
    (void)n;
    w.scale = 1;
    if (c_textview_load(t, getenv("FUZZ_LAST"), 1 << 24, &why) == 0) {
        c_textview_draw(t, &w, &ui, 0, 0, 200 + (int)(rnd() % 300), 200);
        for (int i = 0; i < 60; i++) {
            CEvent e = {0};
            e.type = EV_KEY;
            e.key = keys[rnd() % (sizeof(keys) / sizeof(keys[0]))];
            if (rnd() % 4 == 0) e.mods = MOD_SHIFT;
            if (rnd() % 5 == 0) { e.mods |= MOD_CTRL; if (rnd() % 2) e.key = "zyxcva"[rnd() % 6]; }
            if (t->n > 1 << 22) break;
            c_textview_event(t, &e);
            same(t);
            if (rnd() % 8 == 0) c_textview_find(t, "a");
            c_textview_draw(t, &w, &ui, 0, 0, t->w, 200);
        }
        while (t->done) c_textview_command(t, 'z');
        same(t);
        {
            char path[600];
            snprintf(path, sizeof(path), "%s.saved", getenv("FUZZ_LAST"));
            if (c_textview_save(t, path) < 0) abort();
            back = c_file_load(path, 1 << 25, &m, 0);
            if (!back || m != n || memcmp(back, d, n)) { fprintf(stderr, "saving changed the file (%zu, was %zu bytes)\n", m, n); abort(); }
            free(back);
        }
    } else { c_textview_draw(t, &w, &ui, 0, 0, 300, 200); c_textview_mark_all(t); free(c_textview_marked(t, &m)); }
    c_textview_free(t);
}

static void try_font(const unsigned char *d, size_t n) {
    COutline *o = c_outline_open(d, n);
    CPath p = {0};
    const char *file = as_file(d, n, "ttf");
    CRead *r = c_read_open(file, 0);
    int w, h;
    ask(r, "info");
    free(c_read_pixels(r, "sample 200 0.5", &w, &h, 0, 0));
    c_read_close(r);
    remove(file);
    if (!o) return;
    for (int g = 0, c = c_outline_count(o); g < c && g < 300; g++) { c_path_clear(&p); c_outline_glyph(o, g, &p, c_matrix_none); c_outline_advance(o, g); }
    { char nm[100]; for (int k = 0; k < 8; k++) c_outline_name(o, k, nm, sizeof(nm)); } c_outline_char(o, 'A'); c_outline_named(o, "Aacute"); c_outline_code(o, 65); c_outline_cid(o, 100); c_outline_mapped(o, 1, 0, 65);
    c_path_free(&p);
    c_outline_free(o);
}
static void try_pdf(const unsigned char *d, size_t n) {
    const char *file = as_file(d, n, "pdf");
    CRead *r = c_read_open(file, 0);
    uint32_t *px;
    int k;
    CPdfLink l[20];
    if (!r) return;
    ask(r, "info");
    ask(r, "pagesizes");
    for (int i = 1; i <= 2; i++) {
        free(c_read_page(r, i, 0.5f, 0, 0, 300, 400, 0, 0));
        free(c_read_page_text(r, i, &k));
        c_read_page_links(r, i, l, 20);
        ask(r, "note");
    }
    px = c_read_page(r, 1, 0.2f, 0, 0, 0, 0, 0, 0);
    free(px);
    ask(r, "text");
    c_read_close(r);
    remove(file);
}

static void try_model(const unsigned char *d, size_t n) {
    const char *file = as_file(d, n, "stl");
    CRead *r = c_read_open(file, C_READ_FOLDERS);
    CModel *m = c_read_model(r, 0, 0);
    CWindow w = {0};
    CModelView v;
    CModelInfo i;
    size_t pn;
    unsigned char *pk = c_read_ask(r, "model", &pn, 0, 0);
    ask(r, "info");
    c_read_close(r);
    remove(file);
    for (int round = 0; round < 2; round++) {
        if (round) {                                        /* the reader's answer damaged: the SDK checks it */
            if (!pk) break;
            damage(pk, pn);
            c_model_free(m);
            m = c_model_unpack(pk, pn, 0, 0);
        }
        if (!m) continue;
        c_model_info(m, &i);
        w.scale = 1;
        w.pw = w.w = w.cx1 = 64; w.ph = w.h = w.cy1 = 48;
        w.pixels = calloc(64 * 48, 4);
        c_model_view_fit(m, &v);
        c_model_draw(m, &v, &w, 0, 0, 64, 48, 1);
        v.distance *= 0.05f; v.tilt = 1.5f;                 /* (into the model: the cut at the eye) */
        c_model_draw(m, &v, &w, 0, 0, 64, 48, 0);
        free(w.pixels);
    }
    free(pk);
    c_model_free(m);
}

/* archives: listed, every part read, and unpacked into a folder of their own (that must be gone again after a failure) */
#include <ftw.h>
#include <sys/stat.h>
int c_sysinfo(CSysInfo *s) { memset(s, 0, sizeof(*s)); s->mem_total = 2ull << 30; s->mem_free = 1ull << 30; return 0; }
int c_disk_info(CDiskInfo *d) { memset(d, 0, sizeof(*d)); return 0; }
int c_processes(CProcess *l, int max) { (void)l; (void)max; return 0; }
static int rm1(const char *p, const struct stat *s, int f, struct FTW *w) { (void)s; (void)f; (void)w; return remove(p); }
int c_remove_all(const char *p) { return nftw(p, rm1, 16, FTW_DEPTH | FTW_PHYS); }
static void try_archive(const unsigned char *d, size_t n) {
    char dir[300], file[400], made[600], why[200];
    const char *tmp = getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
    CRead *r;
    FILE *f;
    snprintf(dir, sizeof(dir), "%s/fuzz-archive-%d", tmp, (int)getpid());
    c_remove_all(dir);
    mkdir(dir, 0755);
    snprintf(file, sizeof(file), "%s/x.%s", dir, getenv("NAME") ? getenv("NAME") : "zip");
    if (!(f = fopen(file, "wb"))) return;
    fwrite(d, 1, n, f);
    fclose(f);
    if ((r = c_read_open(file, 0))) {
        char q[32];
        ask(r, "info");
        ask(r, "list");
        for (int i = 0; i < 40; i++) { snprintf(q, sizeof(q), "part %d", i); ask(r, q); }
        c_read_close(r);
    }
    if (c_unpack(file, made, sizeof(made), why, sizeof(why), 0, 0) < 0) {        /* nothing may be left but the archive */
        int left = 0;
        DIR *dd = opendir(dir);
        struct dirent *de;
        while (dd && (de = readdir(dd))) left += de->d_name[0] != '.' || (strcmp(de->d_name, ".") && strcmp(de->d_name, ".."));
        if (dd) closedir(dd);
        if (left != 1) { fprintf(stderr, "something was left behind after a failed unpack (%s)\n", why); abort(); }
    }
    c_remove_all(dir);
}

static void try_table(const unsigned char *d, size_t n) {
    const char *file = as_file(d, n, "csv");
    CRead *r = c_read_open(file, 0);
    CTable *t = c_read_table(r, 0, 0);
    int rows, cols;
    c_read_close(r);
    remove(file);
    if (!t) return;
    c_table_size(t, &rows, &cols);
    for (int i = 0; i < rows && i < 200; i++) for (int k = 0; k < cols && k < 50; k++) (void)strlen(c_table_cell(t, i, k));
    (void)strlen(c_table_cell(t, rows, cols));
    c_table_free(t);
}
static void try_markdown(const unsigned char *d, size_t n) {
    const char *file = as_file(d, n, "md");
    CRead *r = c_read_open(file, 0);
    CMarkdown *m = c_read_markdown(r, 400, 1, 0, 0), *m2 = c_read_markdown(r, 120, 1.5f, 0, 0);
    CWindow w = {0};
    size_t pn;
    unsigned char *pk = c_read_ask(r, "markdown 300 1", &pn, 0, 0);
    int y;
    c_read_close(r);
    remove(file);
    if (pk) { damage(pk, pn); c_markdown_free(c_markdown_unpack(pk, pn, 1)); }   /* (damaged: checked) */
    free(pk);
    for (CMarkdown *k = m; k; k = k == m ? m2 : 0) {
        c_markdown_draw(k, &w, 0, 0, 0, 300);
        if (c_markdown_find(k, "a b")) c_markdown_found(k, 1, &y);
        c_markdown_draw(k, &w, 0, 0, 0, 300);
    }
    c_markdown_free(m);
    c_markdown_free(m2);
}

static void try_document(const unsigned char *d, size_t n) {       /* (through a file: the readers open it themselves) */
    const char *file = as_file(d, n, "docx");
    CRead *r = c_read_open(file, 0);
    ask(r, "text");
    ask(r, "info");
    c_read_close(r);
    remove(file);
}

static void try_svg(const unsigned char *d, size_t n) {
    const char *file = as_file(d, n, "svg");
    CRead *r = c_read_open(file, 0);
    int w, h;
    ask(r, "info");
    free(c_read_pixels(r, "drawing 0.2 0 0 80 60", &w, &h, 0, 0));
    free(c_read_picture(r, 50, 40, &w, &h, 0, 0, 0));
    c_read_close(r);
    remove(file);
}
/* an Excel workbook for CountBird, a Word document, a 3MF model (NAME=docx, 3mf). The input is a bundle of its parts ("@@@ name" lines before each), damaged
   as a whole and packed into a ZIP here with the right checksums: so the damage reaches the XML, not only the ZIP */
static void put16(FILE *f, unsigned v) { fputc((int)(v & 255), f); fputc((int)(v >> 8 & 255), f); }
static void put32(FILE *f, uint32_t v) { put16(f, v & 0xFFFF); put16(f, v >> 16); }
static void try_workbook(const unsigned char *d, size_t n) {
    const char *file = as_file((const unsigned char *)"", 0, "xlsx");
    struct { const char *name; size_t nl; const unsigned char *at; size_t len; uint32_t crc, off; } part[16];
    int np = 0;
    FILE *f;
    CRead *r;
    for (size_t i = 0; i + 4 < n && np < 16; i++)
        if ((i == 0 || d[i - 1] == '\n') && !memcmp(d + i, "@@@ ", 4)) {
            const unsigned char *nl = memchr(d + i + 4, '\n', n - i - 4);
            if (!nl) break;
            if (np) part[np - 1].len = (size_t)(d + i - part[np - 1].at);
            part[np].name = (const char *)d + i + 4;
            part[np].nl = (size_t)(nl - (d + i + 4));
            part[np].at = nl + 1;
            part[np].len = (size_t)(d + n - (nl + 1));
            np++;
        }
    if (!(f = fopen(file, "wb"))) return;
    for (int k = 0; k < np; k++) {                         /* stored, no packing */
        part[k].crc = c_crc32(part[k].at, part[k].len);
        part[k].off = (uint32_t)ftell(f);
        put32(f, 0x04034b50); put16(f, 20); put16(f, 0); put16(f, 0); put16(f, 0); put16(f, 0);
        put32(f, part[k].crc); put32(f, (uint32_t)part[k].len); put32(f, (uint32_t)part[k].len); put16(f, (unsigned)part[k].nl); put16(f, 0);
        fwrite(part[k].name, 1, part[k].nl, f); fwrite(part[k].at, 1, part[k].len, f);
    }
    {
        uint32_t dir = (uint32_t)ftell(f), size;
        for (int k = 0; k < np; k++) {
            put32(f, 0x02014b50); put16(f, 20); put16(f, 20); put16(f, 0); put16(f, 0); put16(f, 0); put16(f, 0);
            put32(f, part[k].crc); put32(f, (uint32_t)part[k].len); put32(f, (uint32_t)part[k].len); put16(f, (unsigned)part[k].nl);
            put16(f, 0); put16(f, 0); put16(f, 0); put16(f, 0); put32(f, 0); put32(f, part[k].off);
            fwrite(part[k].name, 1, part[k].nl, f);
        }
        size = (uint32_t)ftell(f) - dir;
        put32(f, 0x06054b50); put16(f, 0); put16(f, 0); put16(f, (unsigned)np); put16(f, (unsigned)np); put32(f, size); put32(f, dir); put16(f, 0);
    }
    fclose(f);
    r = c_read_open(file, 0);
    if (getenv("SHOW")) { size_t m; char w[200] = "", *t = c_read_ask(r, "workbook", &m, w, sizeof(w)); printf("%s\n", t ? t : w); free(t); }   /* (to see it work) */
    ask(r, "workbook");
    ask(r, "text");
    ask(r, "info");
    c_model_free(c_read_model(r, 0, 0));                   /* (3MF models are ZIPs of XML too: NAME=3mf) */
    c_read_close(r);
    remove(file);
}
static void try_media(const unsigned char *d, size_t n) {
    const char *file = as_file(d, n, "mp3");
    CRead *r = c_read_open(file, 0);
    ask(r, "info");
    c_read_close(r);
    remove(file);
}

static const struct { const char *name; void (*run)(const unsigned char *, size_t); } readers[] = {{"image", try_image}, {"text", try_text}, {"edit", try_edit}, {"font", try_font}, {"pdf", try_pdf},
                                                                                                    {"model", try_model}, {"archive", try_archive}, {"table", try_table}, {"markdown", try_markdown}, {"document", try_document}, {"svg", try_svg}, {"media", try_media}, {"workbook", try_workbook}};

int main(int argc, char **argv) {
    int rounds = argc > 2 ? atoi(argv[2]) : 0;
    void (*run)(const unsigned char *, size_t) = 0;
    for (unsigned i = 0; argc > 4 && i < sizeof(readers) / sizeof(readers[0]); i++) if (!strcmp(argv[1], readers[i].name)) run = readers[i].run;
    if (!run) return 2;
    reader_here();
    rnd_state = (unsigned)atoi(argv[3]);
    for (int f = 4; f < argc; f++) {
        FILE *in = fopen(argv[f], "rb");
        static unsigned char file[8 << 20];
        size_t n = in ? fread(file, 1, sizeof(file), in) : 0;
        if (in) fclose(in);
        for (int r = 0; r < rounds; r++) {
            size_t m = r && rnd() % 4 == 0 ? rnd() % (n + 1) : n;
            unsigned char *d = malloc(m + 1);
            memcpy(d, file, m);
            for (unsigned k = r ? rnd() % 12 : 0; k && m; k--) {
                size_t at = rnd() % 3 ? rnd() % m : rnd() % (m < 200 ? m : 200);
                switch (rnd() % 4) {
                case 0: d[at] = (unsigned char)rnd(); break;
                case 1: d[at] = 0xFF; break;
                case 2: d[at] ^= (unsigned char)(1u << rnd() % 8); break;
                case 3: for (size_t i = at; i < m && i < at + 4; i++) d[i] = rnd() % 2 ? 0x7F : 0; break;
                }
            }
            { FILE *o = fopen(getenv("FUZZ_LAST"), "wb"); if (o) { fwrite(d, 1, m, o); fclose(o); } }
            alarm(getenv("SLOW") ? 100 : 20);                                  /* an endless loop ends here */
            run(d, m);
            free(d);
        }
    }
    printf("%s: fine\n", argv[1]);
    return 0;
}
