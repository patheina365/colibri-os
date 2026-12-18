/* Colibri SDK -- a table's cells, as the file reader sends them ("table": "rows TAB cols", then each row with
   tabs between its cells; \t \n \r \\ inside a cell written so). The reader reads CSV and TSV (reader/table.c). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "colibri.h"

struct CTable { int rows, cols; char **cell; char *text; };

/* cells: the text is taken apart in place (c_read_fields: each ends with its 0). The reader is believed nothing: no
   more cells than the answer has room for */
static CTable *unpack(char *t, size_t n) {
    CTable *tb;
    char *p, *next;
    long rows, cols;
    if (sscanf(t, "%ld\t%ld", &rows, &cols) != 2 || rows < 0 || cols < 0 || (rows && !cols) || rows > (1 << 24) || cols > (1 << 16) || (uint64_t)rows * cols > n + 1) return 0;
    if (!(tb = calloc(1, sizeof(CTable))) || !(tb->cell = calloc((size_t)(rows * cols) + 1, sizeof(char *)))) { free(tb); return 0; }
    tb->rows = (int)rows;
    tb->cols = (int)cols;
    tb->text = t;
    p = memchr(t, '\n', n);
    for (long r = 0; r < rows; r++) {
        char **row = tb->cell + r * cols;
        if (p) p++;
        next = p ? strchr(p, '\n') : 0;
        if (p && *p && *p != '\n') c_read_fields(p, row, (int)cols);    /* (an empty line or none: all "") */
        for (long c = 0; c < cols; c++) if (!row[c]) row[c] = (char *)"";
        p = next;
    }
    return tb;
}

CTable *c_read_table(CRead *r, char *why, int max) {
    size_t n;
    char *t = c_read_ask(r, "table", &n, why, max);
    CTable *tb;
    if (!t) return 0;
    if (!(tb = unpack(t, n))) { free(t); if (why && max > 0) snprintf(why, (size_t)max, "The file reader sent a table that does not fit together."); }
    return tb;
}

void c_table_size(const CTable *t, int *rows, int *cols) { *rows = t ? t->rows : 0; *cols = t ? t->cols : 0; }
const char *c_table_cell(const CTable *t, int row, int col) {
    if (!t || row < 0 || col < 0 || row >= t->rows || col >= t->cols) return "";
    return t->cell[(size_t)row * t->cols + col];
}
void c_table_free(CTable *t) { if (t) { free(t->text); free(t->cell); free(t); } }
