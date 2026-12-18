/* Viewer for everything else: the bytes of a file, as numbers and as letters */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <colibri.h>

#define MOST (256u << 20)
#define ROW 16
#define LETTERS (10 + ROW * 3 + 2)      /* column where the letters start */

static CTextView *view;
static unsigned char *d;
static size_t n;
static size_t *hit;                     /* found places */
static int hits, hit_at, hit_len;

static int is_hit(size_t at) {
    int lo = 0, hi = hits;
    while (lo < hi) { int m = (lo + hi) / 2; if (hit[m] + (size_t)hit_len <= at) lo = m + 1; else hi = m; }
    return lo < hits && hit[lo] <= at ? (lo == hit_at - 1 ? 2 : 1) : 0;
}

static int line(void *who, int i, char *out, unsigned char *kind, int max) {
    static const char digit[] = "0123456789ABCDEF";
    size_t at = (size_t)i * ROW;
    (void)who; (void)max;
    memset(out, ' ', LETTERS + ROW);
    snprintf(out, 9, "%08zX", at);
    out[8] = ' ';
    memset(kind, C_CODE_COMMENT, 8);
    for (int k = 0; k < ROW && at + (size_t)k < n; k++) {
        int b = d[at + (size_t)k], p = 10 + k * 3 + (k >= 8), h = is_hit(at + (size_t)k);
        int c = h ? C_CODE_TAG : b == 0 ? C_CODE_COMMENT : b >= 32 && b < 127 ? C_CODE_PLAIN : b < 32 ? C_CODE_FUNCTION : C_CODE_NUMBER;
        out[p] = digit[b >> 4];
        out[p + 1] = digit[b & 15];
        out[LETTERS + k] = b >= 32 && b < 127 ? (char)b : '.';
        kind[p] = kind[p + 1] = kind[LETTERS + k] = (unsigned char)c;
        if (at + (size_t)k + 1 == n) return LETTERS + k + 1;
    }
    return LETTERS + ROW;
}

static void again(void) { c_textview_lines(view, (int)((n + ROW - 1) / ROW), line, 0); }

static int open_(const char *path, int w, int h, CViewInfo *info) {
    int cut = 0, zero = 0, used[256] = {0}, kinds = 0;
    const CFileType *t = c_file_type(path);
    char size[32];
    (void)w; (void)h;
    d = c_file_load(path, MOST, &n, &cut);
    view = c_textview_new(0);
    if (!d || !t || !view) { snprintf(info->why, sizeof(info->why), "This file cannot be read."); return -1; }
    again();
    for (size_t i = 0; i < n; i++) { used[d[i]]++; if (!d[i]) zero++; }
    for (int i = 0; i < 256; i++) kinds += used[i] != 0;
    c_size_text(size, sizeof(size), n);
    snprintf(info->kind, sizeof(info->kind), "%s, %s", t->name, size);
    if (cut) snprintf(info->why, sizeof(info->why), "Only the first 256 MB are shown.");
    snprintf(info->facts, sizeof(info->facts), "Kind\t%s\nBytes\t%zu\nDifferent bytes\t%d of 256\nZeros\t%d %%\nChecksum (CRC-32)\t%08x\n", t->name, n, kinds,
             n ? (int)((double)zero * 100 / n) : 0, c_crc32(d, n));
    return 0;
}

static void draw(CWindow *c, CUi *ui) { c_textview_draw(view, c, ui, 0, 0, c->w, c->h); }
static int event(const CEvent *e, CUi *ui) { (void)ui; return c_textview_event(view, e); }

/* "89 50 4e 47" looks for these bytes, anything else for the letters */
static int hex(const char *t, unsigned char *out, int max) {
    int k = 0;
    while (*t) {
        if (*t == ' ') { t++; continue; }
        if (!isxdigit((unsigned char)t[0]) || !isxdigit((unsigned char)t[1]) || k == max) return 0;
        {
            char two[3] = {t[0], t[1], 0};
            out[k++] = (unsigned char)strtoul(two, 0, 16);
        }
        t += 2;
        if (*t && *t != ' ') return 0;
    }
    return k;
}

static void find(const char *text) {
    unsigned char w[256];
    int bytes = hex(text, w, 256), cap = 0;
    hits = hit_at = 0;
    hit_len = bytes ? bytes : (int)strlen(text) < 256 ? (int)strlen(text) : 256;
    if (!bytes) memcpy(w, text, (size_t)hit_len);
    for (size_t i = 0; hit_len && i + (size_t)hit_len <= n && hits < 100000; i++) {
        if (bytes ? memcmp(d + i, w, (size_t)hit_len) != 0 : strncasecmp((char *)d + i, (char *)w, (size_t)hit_len) != 0) continue;
        if (hits == cap) {
            size_t *p = realloc(hit, (size_t)(cap = cap * 2 + 64) * sizeof(size_t));
            if (!p) break;
            hit = p;
        }
        hit[hits++] = i;
        i += (size_t)hit_len - 1;
    }
    if (hits) hit_at = 1;
}

static int command(int what, int number, const char *text) {
    switch (what) {
    case C_VIEW_FIND: case C_VIEW_FIND_NEXT:
        if (what == C_VIEW_FIND) find(text);
        else if (hits) hit_at = (hit_at - 1 + (number < 0 ? hits - 1 : 1)) % hits + 1;
        again();
        if (hits) c_textview_go(view, (int)(hit[hit_at - 1] / ROW));
        return 1;
    case C_VIEW_COPY: {
        size_t k;
        char *t = c_textview_marked(view, &k);
        c_viewer_give_text(t, k);
        free(t);
        return 0;
    }
    }
    return c_textview_do(view, what, number, text);
}

static void info(CViewInfo *i) {
    i->zoom = c_textview_font_size(view) * 100 / 14;
    i->found = hits;
    i->found_at = hit_at;
}

int main(int argc, char **argv) {
    static const CViewer v = {C_VIEW_CAN_ZOOM | C_VIEW_CAN_FIND | C_VIEW_CAN_COPY, open_, draw, event, command, info, 0};
    return c_viewer_main(&v, argc, argv);
}
