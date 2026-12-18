/* Colibri SDK -- the text of documents, without their looks: Word (.docx), Excel (.xlsx), PowerPoint
   (.pptx), OpenDocument (.odt .ods .odp), books (.epub), Rich Text (.rtf) and Colibri's own PageBird,
   PowerBird and CountBird files. For seeing what is in them (Preview), searching, copying.
   Tables come out with tabs between the cells. Everything is read through c_zip / c_xml: a broken
   file gives less text or none, never more. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include "colibri.h"

#define MOST_TEXT ((size_t)64 << 20)
#define MOST_PART ((size_t)256 << 20)

typedef struct { char *s; size_t n, cap; int full; } Buf;
static void put(Buf *b, const char *s, size_t n) {
    if (b->full) return;
    if (b->n + n + 1 > b->cap) {
        size_t cap = (b->n + n + 1) * 2;
        char *q;
        if (cap > MOST_TEXT || !(q = realloc(b->s, cap))) { b->full = 1; return; }
        b->s = q; b->cap = cap;
    }
    memcpy(b->s + b->n, s, n);
    b->n += n;
    b->s[b->n] = 0;
}
static void puts_(Buf *b, const char *s) { put(b, s, strlen(s)); }
static void line_end(Buf *b) { if (b->n && b->s[b->n - 1] != '\n') put(b, "\n", 1); }
static void put_decoded(Buf *b, const char *s, size_t n) {          /* text of XML: &amp; ... as letters (never longer) */
    char *t = malloc(n + 8);
    if (!t) { b->full = 1; return; }
    put(b, t, (size_t)c_xml_decode(s, n, t, (int)(n + 8)));
    free(t);
}

/* --- XML into text, by rules ------------------------------------------------------------------------- */
typedef struct {
    const char *text_in;                /* only text inside these tags counts ("t"); 0: all text (but not in skip) */
    const char *lines;                  /* a line end after these (not inside a table cell: there a space) */
    const char *tabs;                   /* table cells: a tab after them */
    const char *rows;                   /* table rows: a line end after them */
    const char *breaks;                 /* these empty ones are a line end */
    const char *tab_marks;              /* these empty ones are a tab */
    const char *skip;                   /* nothing inside these (head, script ...) */
} Rules;
static int one_of(const char *list, const char *name) {          /* "p h1 h2" has name? */
    size_t l = strlen(name);
    if (!list) return 0;
    for (const char *s = list; *s;) {
        size_t k = strcspn(s, " ");
        if (k == l && !strncasecmp(s, name, l)) return 1;
        s += k;
        while (*s == ' ') s++;
    }
    return 0;
}
static void xml_text(Buf *b, const char *x, size_t n, const Rules *r) {
    CXml xm;
    int k, inside = 0, skipping = 0, in_cell = 0;
    c_xml_start(&xm, x, n);
    while ((k = c_xml_next(&xm)) != C_XML_END && !b->full) {
        if (k == C_XML_TEXT) {
            if (skipping || (r->text_in && inside <= 0)) continue;
            if (!r->text_in) {                                  /* (in HTML: runs of spaces and line ends are one space) */
                size_t from = b->n;
                put_decoded(b, xm.text, xm.text_n);
                if (!b->full) {
                    size_t o = from;
                    for (size_t i = from; i < b->n; i++) {
                        int sp = isspace((unsigned char)b->s[i]);
                        if (sp && (o == 0 || b->s[o - 1] == ' ' || b->s[o - 1] == '\n' || b->s[o - 1] == '\t')) continue;
                        b->s[o++] = sp ? ' ' : b->s[i];
                    }
                    b->n = o;
                    b->s[o] = 0;
                }
                continue;
            }
            if (xm.raw) put(b, xm.text, xm.text_n); else put_decoded(b, xm.text, xm.text_n);
            continue;
        }
        if (one_of(r->skip, xm.local)) { if (!xm.empty) skipping += xm.closing ? -1 : 1; if (skipping < 0) skipping = 0; continue; }
        if (r->text_in && one_of(r->text_in, xm.local) && !xm.empty) inside += xm.closing ? -1 : 1;
        if (xm.empty || !xm.closing) {
            if (xm.empty && one_of(r->breaks, xm.local)) put(b, "\n", 1);
            if (xm.empty && one_of(r->tab_marks, xm.local)) put(b, "\t", 1);
        }
        if (one_of(r->tabs, xm.local) && !xm.empty) in_cell += xm.closing ? -1 : 1;
        if (in_cell < 0) in_cell = 0;
        if (xm.closing || xm.empty) {
            if (one_of(r->lines, xm.local)) { if (in_cell) { if (b->n && b->s[b->n - 1] != '\t' && b->s[b->n - 1] != ' ') put(b, " ", 1); } else line_end(b); }
            if (one_of(r->tabs, xm.local)) { while (b->n && b->s[b->n - 1] == ' ') b->n--; put(b, "\t", 1); }
            if (one_of(r->rows, xm.local)) line_end(b);
        }
    }
}

static unsigned char *part(CZip *z, const char *name, size_t *n) {
    int k = c_zip_find(z, name);
    return k < 0 ? 0 : c_zip_read(z, k, MOST_PART, n, 0, 0);
}
static int xml_part(Buf *b, CZip *z, const char *name, const Rules *r) {
    size_t n;
    unsigned char *d = part(z, name, &n);
    if (!d) return 0;
    xml_text(b, (const char *)d, n, r);
    free(d);
    return 1;
}

/* --- Excel: cells by their names (B3), the texts they share in sharedStrings.xml -------------------------- */
/* "B3" -> column 1, row 2; what follows it. 0 = no cell name (Excel and CountBird name cells alike) */
static const char *cell_name(const char *s, int *col, int *row) {
    int c = 0, r = 0, k = 0;
    while (*s >= 'A' && *s <= 'Z' && k < 4) { c = c * 26 + (*s++ - 'A' + 1); k++; }
    if (!k || !isdigit((unsigned char)*s)) return 0;
    while (isdigit((unsigned char)*s) && r < 10000000) r = r * 10 + (*s++ - '0');
    if (!r) return 0;
    *col = c - 1; *row = r - 1;
    return s;
}
static void xlsx(Buf *b, CZip *z) {
    size_t n;
    char **shared = 0, v[256], name[300];
    int nshared = 0, cap = 0;
    unsigned char *d = part(z, "xl/sharedStrings.xml", &n);
    if (d) {                                                   /* the shared texts, one per <si> */
        Buf one = {0};
        CXml x;
        int k, in_t = 0;
        c_xml_start(&x, (const char *)d, n);
        while ((k = c_xml_next(&x)) != C_XML_END) {
            if (k == C_XML_TAG && !strcmp(x.local, "t") && !x.empty) in_t = !x.closing;
            else if (k == C_XML_TEXT && in_t) put_decoded(&one, x.text, x.text_n);
            else if (k == C_XML_TAG && !strcmp(x.local, "si") && (x.closing || x.empty)) {
                if (nshared == cap) { char **q = realloc(shared, (size_t)(cap = cap * 2 + 256) * sizeof(char *)); if (!q) break; shared = q; }
                shared[nshared++] = one.s ? one.s : strdup("");
                memset(&one, 0, sizeof(one));
                if (nshared > 4000000) break;
            }
        }
        free(one.s);
        free(d);
    }
    for (int sheet = 1; sheet < 1000 && !b->full; sheet++) {   /* the sheets one after the other */
        CXml x;
        int k, col = 0, want = 0, type = 0, in_v = 0;
        snprintf(name, sizeof(name), "xl/worksheets/sheet%d.xml", sheet);
        if (!(d = part(z, name, &n))) break;
        if (sheet > 1) puts_(b, "\n");
        { char t[64]; snprintf(t, sizeof(t), "Sheet %d\n", sheet); puts_(b, t); }
        c_xml_start(&x, (const char *)d, n);
        while ((k = c_xml_next(&x)) != C_XML_END && !b->full) {
            if (k == C_XML_TAG) {
                if (!strcmp(x.local, "row")) { if (x.closing || x.empty) line_end(b); else col = 0; }
                else if (!strcmp(x.local, "c") && !x.closing) {
                    { int c2, r2; want = c_xml_attr(&x, "r", v, sizeof(v)) && cell_name(v, &c2, &r2) ? c2 : col; }
                    type = c_xml_attr(&x, "t", v, sizeof(v)) ? (v[0] == 's' && !v[1] ? 's' : v[0]) : 0;
                    if (want > 16383) want = 16383;
                    while (col < want) { put(b, "\t", 1); col++; }
                    if (x.empty) { put(b, "\t", 1); col++; }
                } else if (!strcmp(x.local, "c") && x.closing) { put(b, "\t", 1); col++; }
                else if ((!strcmp(x.local, "v") || !strcmp(x.local, "t")) && !x.empty) in_v = !x.closing;
            } else if (in_v) {
                if (type == 's') { int i = atoi(x.text); if (i >= 0 && i < nshared) puts_(b, shared[i]); }
                else if (type == 'b') puts_(b, x.text[0] == '1' ? "TRUE" : "FALSE");
                else put_decoded(b, x.text, x.text_n);
            }
        }
        free(d);
    }
    for (int i = 0; i < nshared; i++) free(shared[i]);
    free(shared);
}

/* --- EPUB: the chapters in the order of the book (its .opf file) ------------------------------------------ */
static void epub(Buf *b, CZip *z) {
    static const Rules html = {0, "p h1 h2 h3 h4 h5 h6 div li title blockquote pre", "td th", "tr", "br", 0, "head script style"};
    size_t n;
    char opf[300] = "", folder[300] = "", v[300], file[700];
    unsigned char *d = part(z, "META-INF/container.xml", &n);
    CXml x;
    int k;
    if (d) {
        c_xml_start(&x, (const char *)d, n);
        while ((k = c_xml_next(&x)) != C_XML_END) if (k == C_XML_TAG && !strcmp(x.local, "rootfile") && c_xml_attr(&x, "full-path", opf, sizeof(opf))) break;
        free(d);
    }
    if (!opf[0] || !(d = part(z, opf, &n))) return;
    if (strrchr(opf, '/')) snprintf(folder, sizeof(folder), "%.*s/", (int)(strrchr(opf, '/') - opf), opf);
    {   /* the manifest (id -> file), then the spine (the order) */
        char (*ids)[64] = 0, (*files)[300] = 0;
        int count = 0, cap = 0;
        c_xml_start(&x, (const char *)d, n);
        while ((k = c_xml_next(&x)) != C_XML_END && !b->full) {
            if (k != C_XML_TAG || x.closing) continue;
            if (!strcmp(x.local, "item") && count < 10000) {
                if (count == cap) {
                    void *a = realloc(ids, (size_t)(cap = cap * 2 + 64) * 64), *bb;
                    if (!a) break;
                    ids = a;
                    if (!(bb = realloc(files, (size_t)cap * 300))) break;
                    files = bb;
                }
                c_xml_attr(&x, "id", ids[count], 64);
                c_xml_attr(&x, "href", files[count], 300);
                count++;
            } else if (!strcmp(x.local, "itemref") && c_xml_attr(&x, "idref", v, sizeof(v)))
                for (int i = 0; i < count; i++)
                    if (!strcmp(ids[i], v)) { snprintf(file, sizeof(file), "%s%s", folder, files[i]); xml_part(b, z, file, &html); line_end(b); break; }
        }
        free(ids); free(files);
    }
    free(d);
}

/* --- RTF: the letters, without the commands ------------------------------------------------------------- */
static const unsigned short cp1252[32] = {0x20AC, 0x81, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0x8D, 0x17D, 0x8F,
                                          0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0x9D, 0x17E, 0x178};
static void rtf(Buf *b, const char *s, size_t n) {
    int depth = 0, skip_at = -1, skip_next = 0;          /* skip_at: a group that is not text ({\*..}, fonts, pictures ...) */
    char u[8];
    for (size_t i = 0; i < n && !b->full; i++) {
        char c = s[i];
        if (c == '{') { depth++; if (i + 2 < n && s[i + 1] == '\\' && s[i + 2] == '*' && skip_at < 0) skip_at = depth; continue; }
        if (c == '}') { if (depth == skip_at) skip_at = -1; depth--; continue; }
        if (c == '\\' && i + 1 < n) {
            char word[32];
            int k = 0, num = 0, neg = 0, has = 0;
            c = s[++i];
            if (c == '\'' && i + 2 < n) {                          /* \'e4: a letter of the Windows table */
                int v = 0;
                for (int j = 1; j <= 2; j++) { char h = s[i + j]; v = v * 16 + (isdigit((unsigned char)h) ? h - '0' : (tolower((unsigned char)h) - 'a' + 10) & 15); }
                i += 2;
                if (skip_next) { skip_next--; continue; }
                if (skip_at < 0) put(b, u, (size_t)c_utf8_encode(u, v >= 0x80 && v < 0xA0 ? cp1252[v - 0x80] : v));
                continue;
            }
            if (!isalpha((unsigned char)c)) { if (skip_at < 0 && (c == '\\' || c == '{' || c == '}')) put(b, &c, 1); continue; }
            while (i < n && isalpha((unsigned char)s[i]) && k < 31) word[k++] = s[i++];
            word[k] = 0;
            if (i < n && s[i] == '-') { neg = 1; i++; }
            while (i < n && isdigit((unsigned char)s[i])) { num = num * 10 + (s[i++] - '0'); has = 1; if (num > 100000000) num = 100000000; }
            if (i < n && s[i] != ' ') i--;                      /* (a space after the word belongs to it) */
            if (neg) num = -num;
            if (one_of("fonttbl colortbl stylesheet info pict object header footer listtable themedata", word) && skip_at < 0) skip_at = depth;
            if (skip_at >= 0) continue;
            if (!strcmp(word, "par") || !strcmp(word, "line") || !strcmp(word, "row")) put(b, "\n", 1);
            else if (!strcmp(word, "tab") || !strcmp(word, "cell")) put(b, "\t", 1);
            else if (!strcmp(word, "u") && has) { put(b, u, (size_t)c_utf8_encode(u, num < 0 ? num + 65536 : num ? num : 0xFFFD)); skip_next = 1; }
            continue;
        }
        if (c == '\r' || c == '\n') continue;
        if (skip_next) { skip_next--; continue; }
        if (skip_at < 0) put(b, &c, 1);
    }
}

/* --- Colibri's own files: their text, in the order of the document -------------------------------------- */
static const char *after_line(const char *s, const char *e) { const char *q = memchr(s, '\n', (size_t)(e - s)); return q ? q + 1 : e; }
static void pagebird(Buf *b, const char *s, size_t n) {           /* "P ... <n> ...", then n bytes of text, its looks, a picture */
    const char *e = s + n;
    for (const char *p = after_line(s, e); p < e && !b->full;) {
        if (p[0] == 'P' && p[1] == ' ') {
            long v[12] = {0};
            int k = 0;
            const char *q = p + 2, *after;
            while (k < 12 && q < e && *q != '\n') { v[k++] = (long)c_number_read(q, e, &after); if (after == q) break; q = after; while (q < e && *q == ' ') q++; }
            p = after_line(p, e);
            if (v[5] < 0 || v[5] > e - p) break;
            put(b, p, (size_t)v[5]); put(b, "\n", 1);
            p = after_line(p + v[5], e);                        /* the text's line end */
            p = after_line(p, e);                               /* its looks */
            if (v[10] > 0) { if (v[10] > e - p) break; p = after_line(p + v[10], e); }  /* a picture */
        } else p = after_line(p, e);
    }
}
static void unescape_line(Buf *b, const char *s, const char *e) {
    for (; s < e && *s != '\n'; s++) {
        if (*s == '\\' && s + 1 < e && s[1] != '\n') { s++; put(b, *s == 'n' ? "\n" : s, 1); }
        else put(b, s, 1);
    }
}
static void powerbird(Buf *b, const char *s, size_t n) {
    const char *e = s + n;
    int slide = 0;
    for (const char *p = s; p < e && !b->full; p = after_line(p, e)) {
        if (!strncmp(p, "slide ", 6)) { char t[32]; slide++; snprintf(t, sizeof(t), "%sSlide %d\n", slide > 1 ? "\n" : "", slide); puts_(b, t); }
        else if (!strncmp(p, "text ", 5)) { unescape_line(b, p + 5, e); line_end(b); }
        else if (!strncmp(p, "notes ", 6)) { puts_(b, "Notes: "); unescape_line(b, p + 6, e); line_end(b); }
    }
}
static void countbird(Buf *b, const char *s, size_t n) {      /* sheets ("S\tname"), cells ("B3\tlook\ttext") as rows with tabs */
    const char *e = s + n;
    int row = 0, col = 0, any = 0;
    for (const char *p = after_line(s, e); p < e && !b->full; p = after_line(p, e)) {
        int c, r;
        if (p[0] == 'S' && p[1] == '\t') { if (any) puts_(b, "\n\n"); put(b, p + 2, (size_t)(after_line(p, e) - p - 2)); row = col = 0; any = 1; continue; }
        { const char *after = cell_name(p, &c, &r); if (!after || *after != '\t') continue; }
        if (r < row || (r == row && c < col)) continue;     /* (they come in order) */
        if (r > row) { for (int k = row; k < r && k < row + 100; k++) put(b, "\n", 1); row = r; col = 0; }
        while (col < c && col < 1000) { put(b, "\t", 1); col++; }
        {
            const char *t = memchr(p, '\t', (size_t)(e - p)), *t2 = t ? memchr(t + 1, '\t', (size_t)(e - t - 1)) : 0, *end = after_line(p, e);
            if (t2 && t2 < end) put(b, t2 + 1, (size_t)(end - t2 - 1 - (end[-1] == '\n')));
        }
    }
}

/* --- All of it ---------------------------------------------------------------------------------------------- */
char *c_document_text(const char *path, size_t *n, char *kind, int kind_max, char *why, int max) {
    static const Rules word = {"t", "p", "tc", "tr", "br cr", "tab", 0};
    static const Rules slides = {"t", "p", 0, 0, "br", 0, 0};
    const CFileType *t = c_file_type(path);
    const char *id = t ? t->id : "";
    Buf b = {0};
    char tmp[200];
    if (!why) { why = tmp; max = sizeof(tmp); }
    why[0] = 0;
    if (kind && kind_max > 0) snprintf(kind, (size_t)kind_max, "%s", t ? t->name : "Document");
    if (!strcmp(id, "rtf") || !strcmp(id, "page") || !strcmp(id, "pbird") || !strcmp(id, "count")) {
        size_t fn;
        char *d = c_file_load(path, MOST_PART, &fn, 0);
        if (!d) { snprintf(why, (size_t)max, "The file cannot be read, or it is too big."); return 0; }
        /* the apps' own formats, by their versions (apps/pagebird/doc.c, apps/powerbird/doc.c, apps/countbird: they write them) */
        static const struct { const char *head, *app; int first, last; void (*read)(Buf *, const char *, size_t); } birds[] = {
            {"PAGEBIRD ", "PageBird", 1, 1, pagebird}, {"POWERBIRD ", "PowerBird", 1, 1, powerbird}, {"COUNTBIRD ", "CountBird", 1, 2, countbird}};
        int done = 0;
        if (!strcmp(id, "rtf")) { rtf(&b, d, fn); done = 1; }
        for (unsigned k = 0; k < sizeof(birds) / sizeof(birds[0]) && !done; k++) {
            size_t l = strlen(birds[k].head);
            int version;
            if (fn < l || strncmp(d, birds[k].head, l)) continue;
            done = 1;
            version = atoi(d + l);
            if (version > birds[k].last) snprintf(why, (size_t)max, "This file was made by a newer %s: Preview reads its files up to version %d.", birds[k].app, birds[k].last);
            else if (version < birds[k].first) snprintf(why, (size_t)max, "This %s file has a version Preview does not know (%d).", birds[k].app, version);
            else birds[k].read(&b, d, fn);
        }
        if (!done) snprintf(why, (size_t)max, "This file is not what its name says.");
        free(d);
    } else {
        CZip *z = c_zip_open_file(path, why, max);
        char name[64];
        if (!z) return 0;
        if (!strcmp(id, "docx")) { if (!xml_part(&b, z, "word/document.xml", &word)) snprintf(why, (size_t)max, "The document has no text part (word/document.xml)."); }
        else if (!strcmp(id, "xlsx")) xlsx(&b, z);
        else if (!strcmp(id, "pptx"))
            for (int i = 1; i < 10000 && !b.full; i++) {
                char head[32];
                snprintf(name, sizeof(name), "ppt/slides/slide%d.xml", i);
                if (c_zip_find(z, name) < 0) break;
                snprintf(head, sizeof(head), "%sSlide %d\n", i > 1 ? "\n" : "", i);
                puts_(&b, head);
                xml_part(&b, z, name, &slides);
            }
        else if (!strcmp(id, "odt") || !strcmp(id, "ods") || !strcmp(id, "odp")) {
            static const Rules od = {"p h", "p h page", "table-cell", "table-row", "line-break", "tab", "annotation"};
            if (!xml_part(&b, z, "content.xml", &od)) snprintf(why, (size_t)max, "The document has no text part (content.xml).");
        } else if (!strcmp(id, "epub")) epub(&b, z);
        else snprintf(why, (size_t)max, "Colibri cannot read the text of this kind of file yet.");
        c_zip_close(z);
    }
    if (!b.s && !why[0]) snprintf(why, (size_t)max, "There is no text in it.");
    if (b.full && !why[0]) snprintf(why, (size_t)max, "Only the first 64 MB of its text are shown.");
    if (!b.s) return 0;
    *n = b.n;
    return b.s;
}
