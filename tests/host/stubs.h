/* What the readers use of the rest of the SDK (nothing here draws) */
#pragma once
#include <sys/time.h>
CTheme c_theme;
static char *clip;
static size_t clip_n;
static const char *saved_to;
void c_image_scaled(CWindow *w, int x, int y, int dw, int dh, const uint32_t *px, int pw, int ph, int cover) { (void)w; (void)x; (void)y; (void)dw; (void)dh; (void)px; (void)pw; (void)ph; (void)cover; }
const char *c_path_name(const char *path) { const char *s = strrchr(path, '/'); return s ? s + 1 : path; }
int c_scale(void) { return 1; }
int c_font(const char *name, int size) { (void)name; (void)size; return 5; }
int c_font_height(int f) { (void)f; return 18; }
int c_text_width(const char *t, int f) { (void)f; return 8 * c_utf8_count(t, -1); }
int c_text(CWindow *w, int x, int y, const char *t, int f, CColor c) { (void)w; (void)x; (void)y; (void)c; return c_text_width(t, f); }
void c_fill(CWindow *w, int x, int y, int a, int b, CColor c) { (void)w; (void)x; (void)y; (void)a; (void)b; (void)c; }
void c_round_rect(CWindow *w, int x, int y, int a, int b, int r, CColor c) { (void)w; (void)x; (void)y; (void)a; (void)b; (void)r; (void)c; }
void c_circle(CWindow *w, int x, int y, int r, CColor c) { (void)w; (void)x; (void)y; (void)r; (void)c; }
void c_clip(CWindow *w, int x, int y, int a, int b) { w->cx0 = x; w->cy0 = y; w->cx1 = x + a; w->cy1 = y + b; }
int c_scrollbar(CWindow *w, CUi *u, int x, int y, int a, int h, long t, long s, long *at) { (void)w; (void)u; (void)x; (void)y; (void)a; (void)h; (void)t; (void)s; (void)at; return 0; }
uint64_t c_millis(void) { static uint64_t t; return t += 300; }
int c_notify(const char *t) { (void)t; return 0; }
int c_copy_text(const char *t, size_t n) { free(clip); clip = malloc(n + 1); memcpy(clip, t, n); clip[n] = 0; clip_n = n; return 0; }
char *c_paste_text(size_t *n) { if (!clip) return 0; if (n) *n = clip_n; return strdup(clip); }
int c_save_file(const char *path, const void *d, size_t n) { FILE *f = fopen(path, "wb"); if (!f) return -1; fwrite(d, 1, n, f); fclose(f); return 0; }
uint32_t c_crc32(const void *data, size_t len) {
    const unsigned char *p = data;
    uint32_t c = ~0u;
    while (len--) { c ^= *p++; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320 & -(c & 1)); }
    return ~c;
}
void c_theme_load(void) {}
void c_size_text(char *out, int max, unsigned long long n) { snprintf(out, (size_t)max, "%llu bytes", n); }
const char *c_tr(const char *t) { return t; }        /* (no translations here) */
