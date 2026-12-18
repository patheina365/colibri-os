/* Colibri's file reader -- Excel workbooks (.xlsx) for programs that take them over ("workbook"; CountBird
   imports them with it): every sheet with its cells (value, formula, look), column widths, frozen rows and
   columns, joined cells. Shared formulas come whole, their cell references moved for each cell. Read through
   c_zip and c_xml, once through each part. The text of a workbook (to read it) is doctext.c's; the names of
   cells and the texts that cells share are read here for both (cell_name, shared_strings).

   The answer, a line each, fields with tabs between (field_put: \t \n \r \\ inside a field written so):
     style  N  number-format-id  format-code  bold  underline  strike  font-rgb  fill-rgb  align  wrap
     sheet  NAME
     frozen  ROWS  COLS
     width  COL  WIDTH          (in letters, as Excel counts)
     cell  COL  ROW  STYLE  KIND  VALUE  FORMULA      (KIND: s text, n number, b TRUE/FALSE, e error; FORMULA "" or "=...")
     merge  C0  R0  C1  R1
   Columns and rows count from 0. rgb: "RRGGBB", "" = none. align: left, center, right or "". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include "colibri.h"
#include "reader.h"

#define MOST_CELLS 2000000
#define MOST_TEXT 1024
#define MOST_PART ((size_t)256 << 20)
#define MOST_SHARED (1 << 20)

typedef struct { char *b; size_t n, cap; int full; } Buf;

static void put(void *who, const char *s, size_t n) {
    Buf *o = who;
    if (o->full) return;
    if (o->n + n + 1 > o->cap) {
        size_t cap = o->cap ? o->cap * 2 : 65536;
        char *q;
        while (cap < o->n + n + 1) cap *= 2;
        if (cap > ((size_t)512 << 20) || !(q = realloc(o->b, cap))) { o->full = 1; return; }
        o->b = q;
        o->cap = cap;
    }
    memcpy(o->b + o->n, s, n);
    o->n += n;
    o->b[o->n] = 0;
}
static void field(Buf *o, const char *s) { put(o, "\t", 1); field_put(put, o, s); }
static void number_field(Buf *o, long v) { char t[24]; snprintf(t, sizeof(t), "%ld", v); field(o, t); }
static void line(Buf *o, const char *what) { if (o->n) put(o, "\n", 1); put(o, what, strlen(what)); }

static int is(const CXml *x, const char *local) { return !strcmp(x->local, local); }
static long attr_num(const CXml *x, const char *name, long otherwise) { char v[32]; return c_xml_attr(x, name, v, sizeof(v)) ? atol(v) : otherwise; }

/* text of XML added to t (at most max bytes in all, cut at a whole letter); tabs and line ends become spaces */
static void add_text(char *t, int max, const char *s, size_t n) {
    int k = (int)strlen(t);
    char *d;
    if (k >= max - 1 || !(d = malloc(n + 8))) return;
    c_xml_decode(s, n, d, (int)(n + 8));
    snprintf(t + k, (size_t)(max - k), "%s", d);
    free(d);
    k = (int)strlen(t);
    if (k == max - 1) {                                     /* (cut: not inside a letter) */
        while (k > 0 && ((unsigned char)t[k - 1] & 0xC0) == 0x80) t[--k] = 0;
        if (k > 0 && ((unsigned char)t[k - 1] & 0xC0) == 0xC0) t[--k] = 0;
    }
    for (char *p = t; *p; p++) if (*p == '\t' || *p == '\n' || *p == '\r') *p = ' ';
}

static char *part(const CZip *z, const char *name, size_t *n) {
    int i = c_zip_find(z, name);
    return i < 0 ? 0 : (char *)c_zip_read(z, i, MOST_PART, n, 0, 0);
}

/* --- For doctext.c too ---------------------------------------------------------------------------------- */
/* "B3" -> column 1, row 2; what follows it. 0 = no cell name (Excel and CountBird name cells alike) */
const char *cell_name(const char *s, int *col, int *row) {
    int c = 0, r = 0, k = 0;
    while (*s >= 'A' && *s <= 'Z' && k < 4) { c = c * 26 + (*s++ - 'A' + 1); k++; }
    if (!k || !isdigit((unsigned char)*s)) return 0;
    while (isdigit((unsigned char)*s) && r < 10000000) r = r * 10 + (*s++ - '0');
    if (!r) return 0;
    *col = c - 1; *row = r - 1;
    return s;
}

/* xl/sharedStrings.xml: one text per <si>, its <t> pieces joined, without the reading hints (<rPh>) */
int shared_strings(const CZip *z, char ***out) {
    size_t n;
    char *d = part(z, "xl/sharedStrings.xml", &n), **s = 0, t[MOST_TEXT];
    int count = 0, cap = 0, in_t = 0, hint = 0, k;
    CXml x;
    *out = 0;
    if (!d) return 0;
    t[0] = 0;
    c_xml_start(&x, d, n);
    while ((k = c_xml_next(&x)) != C_XML_END && count < MOST_SHARED) {
        if (k == C_XML_TEXT) { if (in_t && !hint) add_text(t, sizeof(t), x.text, x.text_n); continue; }
        if (is(&x, "rPh") && !x.empty) hint = !x.closing;
        else if (is(&x, "t") && !x.empty) in_t = !x.closing;
        else if (is(&x, "si") && (x.closing || x.empty)) {
            if (count == cap) { char **q = realloc(s, (size_t)(cap = cap * 2 + 256) * sizeof(char *)); if (!q) break; s = q; }
            if (!(s[count] = strdup(t))) break;
            count++;
            t[0] = 0;
        }
    }
    free(d);
    *out = s;
    return count;
}
void shared_strings_free(char **s, int n) { for (int i = 0; i < n; i++) free(s[i]); free(s); }

/* --- Shared formulas: moved for another cell ------------------------------------------------------------------ */
/* the references (not those with $) moved by dc columns, dr rows */
static void moved(const char *f, int dc, int dr, char *out, int most) {
    int n = 0, quoted = 0;
    while (*f && n < most - 24) {
        const char *s = f;
        int cabs = 0, rabs = 0, col = 0, row = 0, letters = 0, digits = 0;
        if (*f == '"') { quoted = !quoted; out[n++] = *f++; continue; }
        if (quoted) { out[n++] = *f++; continue; }
        if (n && (isalnum((unsigned char)out[n - 1]) || out[n - 1] == '_' || out[n - 1] == '.')) { out[n++] = *f++; continue; }
        if (*s == '$') { cabs = 1; s++; }
        while (isalpha((unsigned char)*s) && letters < 4) { col = col * 26 + (toupper((unsigned char)*s) - 'A' + 1); s++; letters++; }
        if (*s == '$') { rabs = 1; s++; }
        while (isdigit((unsigned char)*s) && digits < 8) { row = row * 10 + (*s - '0'); s++; digits++; }
        if (!letters || letters > 3 || !digits || isalnum((unsigned char)*s) || *s == '(' || *s == '_') { out[n++] = *f++; continue; }
        if (!cabs) col += dc;
        if (!rabs) row += dr;
        if (col < 1 || row < 1) { n += snprintf(out + n, (size_t)(most - n), "#REF!"); f = s; continue; }
        {
            char l[4];
            int k = 0;
            for (int c = col; c > 0 && k < 3; c = (c - 1) / 26) l[k++] = (char)('A' + (c - 1) % 26);
            if (cabs) out[n++] = '$';
            while (k) out[n++] = l[--k];
            n += snprintf(out + n, (size_t)(most - n), "%s%d", rabs ? "$" : "", row);
        }
        f = s;
    }
    out[n] = 0;
}

typedef struct { char *f; int c, r; } Shared;

/* --- styles.xml: what each look ("s" of a cell) is ------------------------------------------------------------ */
static void styles(Buf *o, const char *d, size_t n) {
    struct { long id; char code[160]; } *fmt = calloc(400, sizeof(*fmt));
    struct { int bold, under, strike; char rgb[8]; } *font = calloc(256, sizeof(*font));
    char (*fill)[8] = calloc(256, 8);
    int nfmt = 0, nfont = -1, nfill = -1, nxf = 0, where = 0, solid = 0, k;
    struct { long id, font, fill; int wrap; char align[8]; } xf = {0};
    enum { NONE, FONTS, FILLS, XFS };
    CXml x;
    if (!d || !fmt || !font || !fill) { free(fmt); free(font); free(fill); return; }
    c_xml_start(&x, d, n);
    while ((k = c_xml_next(&x)) != C_XML_END && !o->full) {
        char v[256];
        if (k != C_XML_TAG) continue;
        if (is(&x, "fonts") || is(&x, "fills") || is(&x, "cellXfs")) { where = x.closing || x.empty ? NONE : is(&x, "fonts") ? FONTS : is(&x, "fills") ? FILLS : XFS; continue; }
        if (is(&x, "numFmt") && !x.closing && nfmt < 400 && c_xml_attr(&x, "formatCode", v, sizeof(v))) {
            fmt[nfmt].id = attr_num(&x, "numFmtId", -1);
            snprintf(fmt[nfmt++].code, sizeof(fmt[0].code), "%s", v);
        } else if (where == FONTS) {
            if (is(&x, "font") && !x.closing) { if (nfont < 255) nfont++; memset(&font[nfont], 0, sizeof(font[0])); }
            else if (nfont < 0 || x.closing) continue;
            else if (is(&x, "b")) font[nfont].bold = !c_xml_attr(&x, "val", v, sizeof(v)) || v[0] == '1' || v[0] == 't';
            else if (is(&x, "u")) font[nfont].under = !c_xml_attr(&x, "val", v, sizeof(v)) || strcmp(v, "none");
            else if (is(&x, "strike")) font[nfont].strike = !c_xml_attr(&x, "val", v, sizeof(v)) || v[0] == '1' || v[0] == 't';
            else if (is(&x, "color") && c_xml_attr(&x, "rgb", v, sizeof(v)) && strlen(v) >= 6 && !(strlen(v) == 8 && !strncmp(v, "00", 2)))
                snprintf(font[nfont].rgb, 8, "%.6s", v + strlen(v) - 6);
        } else if (where == FILLS) {
            if (is(&x, "fill") && !x.closing) { if (nfill < 255) nfill++; fill[nfill][0] = 0; solid = 0; }
            else if (nfill < 0 || x.closing) continue;
            else if (is(&x, "patternFill")) solid = c_xml_attr(&x, "patternType", v, sizeof(v)) && !strcmp(v, "solid");
            else if (is(&x, "fgColor") && solid && c_xml_attr(&x, "rgb", v, sizeof(v)) && strlen(v) >= 6 && !(strlen(v) == 8 && !strncmp(v, "00", 2)))
                snprintf(fill[nfill], 8, "%.6s", v + strlen(v) - 6);
        } else if (where == XFS) {
            if (is(&x, "xf") && !x.closing) {
                memset(&xf, 0, sizeof(xf));
                xf.id = attr_num(&x, "numFmtId", 0); xf.font = attr_num(&x, "fontId", -1); xf.fill = attr_num(&x, "fillId", -1);
            }
            if (is(&x, "alignment") && !x.closing) {
                if (c_xml_attr(&x, "horizontal", v, sizeof(v)))
                    snprintf(xf.align, sizeof(xf.align), "%s", !strcmp(v, "left") ? "left" : !strcmp(v, "center") || !strcmp(v, "centerContinuous") ? "center" : !strcmp(v, "right") ? "right" : "");
                xf.wrap = c_xml_attr(&x, "wrapText", v, sizeof(v)) && (v[0] == '1' || v[0] == 't');
            }
            if (is(&x, "xf") && (x.closing || x.empty) && nxf < 65536) {        /* one look is whole */
                const char *code = "";
                int fo = xf.font >= 0 && xf.font <= nfont ? (int)xf.font : -1, fi = xf.fill >= 0 && xf.fill <= nfill ? (int)xf.fill : -1;
                for (int i = 0; i < nfmt; i++) if (fmt[i].id == xf.id) code = fmt[i].code;
                line(o, "style");
                number_field(o, nxf++); number_field(o, xf.id); field(o, code);
                number_field(o, fo >= 0 && font[fo].bold); number_field(o, fo >= 0 && font[fo].under); number_field(o, fo >= 0 && font[fo].strike);
                field(o, fo >= 0 ? font[fo].rgb : ""); field(o, fi >= 0 ? fill[fi] : ""); field(o, xf.align); number_field(o, xf.wrap);
            }
        }
    }
    free(fmt); free(font); free(fill);
}

/* --- One sheet ------------------------------------------------------------------------------------------ */
static void sheet(Buf *o, const char *d, size_t n, char **strs, int nstrs, long *cells) {
    Shared *sh = 0;
    int nsh = 0, k, c = 0, r = 0, last_c = -1, last_r = 0, st = 0, in = 0, si = -1, is_shared = 0, has_f = 0;
    char ty[16] = "", value[MOST_TEXT] = "", formula[MOST_TEXT] = "", v[64];
    enum { OUT, IN_V, IN_F, IN_T };
    CXml x;
    c_xml_start(&x, d, n);
    while ((k = c_xml_next(&x)) != C_XML_END && *cells < MOST_CELLS && !o->full) {
        if (k == C_XML_TEXT) {
            if (in == IN_V || in == IN_T) add_text(value, sizeof(value), x.text, x.text_n);
            else if (in == IN_F) add_text(formula, sizeof(formula), x.text, x.text_n);
            continue;
        }
        if (is(&x, "pane") && !x.closing && c_xml_attr(&x, "state", v, sizeof(v)) && strstr(v, "frozen")) {
            line(o, "frozen");
            number_field(o, c_xml_attr(&x, "ySplit", v, sizeof(v)) ? (long)atof(v) : 0);
            number_field(o, c_xml_attr(&x, "xSplit", v, sizeof(v)) ? (long)atof(v) : 0);
            continue;
        }
        if (is(&x, "col") && !x.closing && c_xml_attr(&x, "width", v, sizeof(v))) {            /* column widths */
            for (long col = attr_num(&x, "min", 0) - 1; col < attr_num(&x, "max", 0) && col < 16384; col++)
                if (col >= 0) { line(o, "width"); number_field(o, col); field(o, v); }
            continue;
        }
        if (is(&x, "mergeCell") && !x.closing && c_xml_attr(&x, "ref", v, sizeof(v))) {          /* joined cells */
            char *colon = strchr(v, ':');
            int c0, r0, c1, r1;
            if (colon) *colon = 0;
            if (colon && cell_name(v, &c0, &r0) && cell_name(colon + 1, &c1, &r1) && c0 <= c1 && r0 <= r1) {
                line(o, "merge");
                number_field(o, c0); number_field(o, r0); number_field(o, c1); number_field(o, r1);
            }
            continue;
        }
        if (is(&x, "row") && !x.closing) { last_r = (int)attr_num(&x, "r", last_r + 2) - 1; last_c = -1; continue; }
        if (is(&x, "v") && !x.empty) { in = x.closing ? OUT : IN_V; continue; }
        if (is(&x, "t") && !x.empty) { in = x.closing ? OUT : IN_T; continue; }
        if (is(&x, "f")) {
            if (!x.closing) {
                is_shared = c_xml_attr(&x, "t", v, sizeof(v)) && !strcmp(v, "shared");
                si = (int)attr_num(&x, "si", -1);
                has_f = 1;
                if (!x.empty) { in = IN_F; snprintf(formula, sizeof(formula), "="); }
            } else in = OUT;
            continue;
        }
        if (!is(&x, "c")) continue;
        if (!x.closing) {                                   /* a cell begins */
            if (c_xml_attr(&x, "r", v, sizeof(v)) && cell_name(v, &c, &r)) { last_c = c; last_r = r; }
            else { c = ++last_c; r = last_r; }
            st = (int)attr_num(&x, "s", 0);
            if (!c_xml_attr(&x, "t", ty, sizeof(ty))) ty[0] = 0;
            value[0] = formula[0] = 0;
            has_f = is_shared = 0;
            si = -1;
            if (!x.empty) continue;
        }
        /* the cell is whole */
        in = OUT;
        if (has_f && is_shared && si >= 0 && si < MOST_SHARED) {
            if (formula[0] == '=' && formula[1]) {          /* the first of these formulas: kept for the others */
                if (si >= nsh) {
                    int want = si + 64;
                    Shared *q = realloc(sh, (size_t)want * sizeof(Shared));
                    if (q) { memset(q + nsh, 0, (size_t)(want - nsh) * sizeof(Shared)); sh = q; nsh = want; }
                }
                if (si < nsh) { free(sh[si].f); sh[si].f = strdup(formula); sh[si].c = c; sh[si].r = r; }
            } else if (si < nsh && sh[si].f) moved(sh[si].f, c - sh[si].c, r - sh[si].r, formula, sizeof(formula));
        }
        if (formula[0] == '=' && !formula[1]) formula[0] = 0;
        {
            char kind[2] = "n";
            if (!strcmp(ty, "s")) { int i = atoi(value); snprintf(value, sizeof(value), "%s", i >= 0 && i < nstrs ? strs[i] : ""); kind[0] = 's'; }
            else if (!strcmp(ty, "inlineStr") || !strcmp(ty, "str")) kind[0] = 's';
            else if (!strcmp(ty, "b")) { snprintf(value, sizeof(value), "%s", value[0] == '1' ? "TRUE" : "FALSE"); kind[0] = 'b'; }
            else if (!strcmp(ty, "e")) kind[0] = 'e';
            else if (value[0]) {                            /* a number: as plain as it goes */
                double dv = strtod(value, 0);
                snprintf(value, sizeof(value), "%.15g", dv);
                if (strchr(value, 'e')) snprintf(value, sizeof(value), "%.10f", dv);
            }
            if (value[0] || formula[0] || st) {
                line(o, "cell");
                number_field(o, c); number_field(o, r); number_field(o, st);
                field(o, kind); field(o, value); field(o, formula);
                (*cells)++;
            }
        }
    }
    for (int i = 0; i < nsh; i++) free(sh[i].f);
    free(sh);
}

char *workbook_text(const char *path, size_t *n, char *why, int max) {
    CZip *z = c_zip_open_file(path, why, max);
    char *wb, *rels, *st, **strs = 0;
    size_t wn, rn = 0, sn = 0;
    int nstrs = 0, nsheet = 0, k;
    long cells = 0;
    Buf o = {0};
    CXml x;
    if (!z) return 0;
    if (!(wb = part(z, "xl/workbook.xml", &wn))) {
        c_zip_close(z);
        if (why && max > 0) snprintf(why, (size_t)max, "This is not an Excel workbook (.xlsx).");
        return 0;
    }
    rels = part(z, "xl/_rels/workbook.xml.rels", &rn);
    nstrs = shared_strings(z, &strs);
    st = part(z, "xl/styles.xml", &sn);
    styles(&o, st, sn);
    free(st);
    c_xml_start(&x, wb, wn);
    while ((k = c_xml_next(&x)) != C_XML_END && nsheet < 256 && !o.full) {     /* every sheet, in the workbook's order */
        char name[256], rid[64], target[256] = "", tname[300], *d;
        size_t dn;
        if (k != C_XML_TAG || !is(&x, "sheet") || x.closing || !c_xml_attr(&x, "name", name, sizeof(name))) continue;
        if (rels && c_xml_attr(&x, "id", rid, sizeof(rid))) {            /* (r:id) */
            CXml y;
            char v[64];
            c_xml_start(&y, rels, rn);
            while (c_xml_next(&y) != C_XML_END)
                if (is(&y, "Relationship") && !y.closing && c_xml_attr(&y, "Id", v, sizeof(v)) && !strcmp(v, rid)) { c_xml_attr(&y, "Target", target, sizeof(target)); break; }
        }
        if (!target[0]) snprintf(target, sizeof(target), "worksheets/sheet%d.xml", nsheet + 1);
        if (target[0] == '/') snprintf(tname, sizeof(tname), "%s", target + 1);
        else snprintf(tname, sizeof(tname), "xl/%s", target);
        if (!(d = part(z, tname, &dn))) continue;
        line(&o, "sheet");
        field(&o, name);
        sheet(&o, d, dn, strs, nstrs, &cells);
        free(d);
        nsheet++;
    }
    shared_strings_free(strs, nstrs);
    free(wb);
    free(rels);
    c_zip_close(z);
    if (o.full || !nsheet) {
        free(o.b);
        if (why && max > 0) snprintf(why, (size_t)max, "%s", o.full ? "This workbook is too big." : "There are no sheets in this workbook.");
        return 0;
    }
    put(&o, "\n", 1);
    *n = o.n;
    return o.b;
}
