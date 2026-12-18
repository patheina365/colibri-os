/* Colibri SDK -- tables in text: CSV (with , or ; between the fields) and TSV (tabs). Fields in "..."
   may hold the separator, "" for a " and line ends. The separator is guessed from the first lines
   when none is given. All the cells are in one piece of memory. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "colibri.h"

#define MOST_CELLS (20 << 20)

struct CTable { int rows, cols; size_t *at; char *text; };    /* at: rows x cols places in text, (size_t)-1 = empty */

static int guess(const char *s, size_t n) {
    static const char seps[3] = {',', ';', '\t'};
    int best = ',', best_score = -1;
    for (int k = 0; k < 3; k++) {
        int lines = 0, first = -1, same = 0, q = 0, count = 0;
        for (size_t i = 0; i < n && lines < 20; i++) {
            if (s[i] == '"') q = !q;
            else if (!q && s[i] == seps[k]) count++;
            else if (!q && s[i] == '\n') { if (first < 0) first = count; else same += count == first && count > 0; lines++; count = 0; }
        }
        if (first > 0 && same * 100 + first > best_score) { best_score = same * 100 + first; best = seps[k]; }
    }
    return best;
}

CTable *c_table_read(const char *s, size_t n, int sep) {
    CTable *t = calloc(1, sizeof(CTable));
    size_t cells = 0, cap = 0, o = 0;
    int row = 0, col = 0, cols = 0;
    if (!t || !(t->text = malloc(n * 2 + 2))) { free(t); return 0; }     /* (each field gets a 0 behind it) */
    if (n >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) { s += 3; n -= 3; }
    if (!sep) sep = guess(s, n);
    /* first the fields one after the other (row, col, where), then into their places */
    size_t *list = 0;
    for (size_t i = 0; i < n || col > 0;) {
        size_t start = o;
        int quoted = i < n && s[i] == '"';
        if (quoted) {
            for (i++; i < n; i++) {
                if (s[i] == '"') { if (i + 1 < n && s[i + 1] == '"') { t->text[o++] = '"'; i++; } else { i++; break; } }
                else t->text[o++] = s[i];
            }
            while (i < n && s[i] != sep && s[i] != '\n') i++;       /* (what follows the closing ": passed over) */
        } else
            while (i < n && s[i] != sep && s[i] != '\n') t->text[o++] = s[i++];
        if (!quoted && o > start && t->text[o - 1] == '\r') o--;
        t->text[o++] = 0;
        if (cells + 3 > cap) {
            size_t *q = cells / 3 > MOST_CELLS ? 0 : realloc(list, (cap = cap ? cap * 2 : 4096) * sizeof(size_t));
            if (!q) { free(list); c_table_free(t); return 0; }
            list = q;
        }
        list[cells++] = (size_t)row; list[cells++] = (size_t)col; list[cells++] = o - 1 > start ? start : (size_t)-1;
        if (++col > cols) cols = col;
        if (i >= n || s[i] == '\n') { row++; col = 0; if (i < n) i++; if (i >= n) break; }
        else i++;                                           /* (the separator) */
        if (cols > 16384) break;
    }
    t->rows = row; t->cols = cols;
    if ((size_t)t->rows * (size_t)t->cols > MOST_CELLS || !(t->at = malloc(((size_t)t->rows * t->cols + 1) * sizeof(size_t)))) { free(list); c_table_free(t); return 0; }
    for (size_t i = 0; i < (size_t)t->rows * t->cols; i++) t->at[i] = (size_t)-1;
    for (size_t i = 0; i < cells; i += 3) if ((int)list[i] < t->rows && (int)list[i + 1] < t->cols) t->at[list[i] * (size_t)t->cols + list[i + 1]] = list[i + 2];
    free(list);
    return t;
}

void c_table_size(const CTable *t, int *rows, int *cols) { *rows = t ? t->rows : 0; *cols = t ? t->cols : 0; }
const char *c_table_cell(const CTable *t, int r, int c) {
    size_t a;
    if (!t || r < 0 || c < 0 || r >= t->rows || c >= t->cols) return "";
    a = t->at[(size_t)r * t->cols + c];
    return a == (size_t)-1 ? "" : t->text + a;
}
void c_table_free(CTable *t) { if (!t) return; free(t->at); free(t->text); free(t); }
