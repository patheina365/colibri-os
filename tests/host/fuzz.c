/* Feeds the SDK's file readers with damaged files, on the Mac, with the compiler's
   memory checker on: tests/host/fuzz.py builds and starts it.
     fuzz <reader> <rounds> <seed> files... */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include "colibri.h"
#include "textview.h"
#include "stubs.h"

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
    if (!o) return;
    for (int g = 0, c = c_outline_count(o); g < c && g < 300; g++) { c_path_clear(&p); c_outline_glyph(o, g, &p, c_matrix_none); c_outline_advance(o, g); }
    { char nm[100]; for (int k = 0; k < 8; k++) c_outline_name(o, k, nm, sizeof(nm)); } c_outline_char(o, 'A'); c_outline_named(o, "Aacute"); c_outline_code(o, 65); c_outline_cid(o, 100); c_outline_mapped(o, 1, 0, 65);
    c_path_free(&p);
    c_outline_free(o);
}
static void try_pdf(const unsigned char *d, size_t n) {
    extern const char *c_fonts_folder;
    char why[200];
    CPdf *p;
    CWindow w = {0};
    if (getenv("FONTS")) c_fonts_folder = getenv("FONTS");
    p = c_pdf_open(d, n, why, sizeof(why));
    if (!p) return;
    w.scale = 1;
    w.pw = w.w = w.cx1 = 300; w.ph = w.h = w.cy1 = 400;
    w.pixels = calloc(300 * 400, 4);
    for (int i = 1; i <= c_pdf_pages(p) && i <= 2; i++) {
        CPdfLink l[20];
        float a, b;
        c_pdf_size(p, i, &a, &b);
        c_pdf_draw(p, i, &w, 0, 0, 0.5f);
        c_pdf_text_free(c_pdf_text(p, i));
        c_pdf_links(p, i, l, 20);
    }
    c_pdf_about(p, "Title", why, sizeof(why));
    free(w.pixels);
    c_pdf_close(p);
}

static void try_model(const unsigned char *d, size_t n) {
    char why[200];
    CModel *m = c_model_load(d, n, getenv("NAME") ? getenv("NAME") : "x", 0, why, sizeof(why));
    CWindow w = {0};
    CModelView v;
    CModelInfo i;
    if (!m) return;
    c_model_info(m, &i);
    w.scale = 1;
    w.pw = w.w = w.cx1 = 64; w.ph = w.h = w.cy1 = 48;
    w.pixels = calloc(64 * 48, 4);
    c_model_view_fit(m, &v);
    c_model_draw(m, &v, &w, 0, 0, 64, 48, 1);
    v.distance *= 0.05f; v.tilt = 1.5f;                 /* (into the model: the cut at the eye) */
    c_model_draw(m, &v, &w, 0, 0, 64, 48, 0);
    free(w.pixels);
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
    CArchive *a;
    FILE *f;
    snprintf(dir, sizeof(dir), "%s/fuzz-archive-%d", tmp, (int)getpid());
    c_remove_all(dir);
    mkdir(dir, 0755);
    snprintf(file, sizeof(file), "%s/x.%s", dir, getenv("NAME") ? getenv("NAME") : "zip");
    if (!(f = fopen(file, "wb"))) return;
    fwrite(d, 1, n, f);
    fclose(f);
    if ((a = c_archive_open(file, why, sizeof(why)))) {
        for (int i = 0; i < c_archive_count(a); i++) {
            CArchiveEntry e;
            size_t m;
            c_archive_entry(a, i, &e);
            free(c_archive_read(a, i, 1 << 24, &m, why, sizeof(why)));
        }
        c_archive_close(a);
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
    CTable *t = c_table_read((const char *)d, n, 0);
    int r, c;
    if (!t) return;
    c_table_size(t, &r, &c);
    for (int i = 0; i < r && i < 200; i++) for (int k = 0; k < c && k < 50; k++) (void)strlen(c_table_cell(t, i, k));
    c_table_free(t);
}
static void try_markdown(const unsigned char *d, size_t n) {
    CMarkdown *m = c_markdown_new((const char *)d, n);
    CWindow w = {0};
    if (!m) return;
    c_markdown_layout(m, 400, 1);
    c_markdown_layout(m, 120, 1.5f);
    c_markdown_draw(m, &w, 0, 0, 0, 300);
    c_markdown_free(m);
}

static void try_document(const unsigned char *d, size_t n) {       /* (through a file: the readers open it themselves) */
    char file[400], kind[64], why[200];
    size_t m;
    FILE *f;
    snprintf(file, sizeof(file), "%s/fuzz-doc-%d.%s", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", (int)getpid(), getenv("NAME") ? getenv("NAME") : "docx");
    if (!(f = fopen(file, "wb"))) return;
    fwrite(d, 1, n, f);
    fclose(f);
    free(c_document_text(file, &m, kind, sizeof(kind), why, sizeof(why)));
    remove(file);
}

static void try_svg(const unsigned char *d, size_t n) {
    char why[200];
    CSvg *g = c_svg_load((const char *)d, n, why, sizeof(why));
    CWindow w = {0};
    if (!g) return;
    w.scale = 1;
    w.pw = w.w = w.cx1 = 80; w.ph = w.h = w.cy1 = 60;
    w.pixels = calloc(80 * 60, 4);
    c_svg_draw(g, &w, (CMatrix){0.2f, 0, 0, 0.2f, 0, 0});
    free(w.pixels);
    c_svg_free(g);
}
static void try_media(const unsigned char *d, size_t n) {
    char file[400], why[200];
    CMediaInfo m;
    FILE *f;
    snprintf(file, sizeof(file), "%s/fuzz-media-%d", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", (int)getpid());
    if (!(f = fopen(file, "wb"))) return;
    fwrite(d, 1, n, f);
    fclose(f);
    c_media_info(file, &m, why, sizeof(why));
    remove(file);
}

static const struct { const char *name; void (*run)(const unsigned char *, size_t); } readers[] = {{"image", try_image}, {"text", try_text}, {"edit", try_edit}, {"font", try_font}, {"pdf", try_pdf},
                                                                                                    {"model", try_model}, {"archive", try_archive}, {"table", try_table}, {"markdown", try_markdown}, {"document", try_document}, {"svg", try_svg}, {"media", try_media}};

int main(int argc, char **argv) {
    int rounds = argc > 2 ? atoi(argv[2]) : 0;
    void (*run)(const unsigned char *, size_t) = 0;
    for (unsigned i = 0; argc > 4 && i < sizeof(readers) / sizeof(readers[0]); i++) if (!strcmp(argv[1], readers[i].name)) run = readers[i].run;
    if (!run) return 2;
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
