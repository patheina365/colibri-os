/* Host test harness: lets the engine run on the Mac (no Colibri kernel).
   c_syscall answers only what drawing needs; fonts are read from system/fonts. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "colibri.h"

long c_syscall(long nr, long a, long b, long c, long d, long e) {
    (void)b; (void)c; (void)d; (void)e;
    if (nr == SYS_SETTING_GET && a == SET_SCALE) { const char *s = getenv("SCALE"); return s ? atoi(s) : 2; }
    return -38;
}

FILE *host_fopen(const char *path, const char *mode) {
    char p[1024];
    if (!strncmp(path, "/system/", 8)) {
        snprintf(p, sizeof(p), "%s/system/%s", getenv("COLIBRI_ROOT"), path + 8);
        return fopen(p, mode);
    }
    return fopen(path, mode);
}
#include <time.h>
uint64_t c_millis(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

#include <colibri.h>
int c_dialog_kept_event(CEvent *e) { (void)e; return 0; }

/* pictures: in Colibri c_image_decode asks the file reader (sdk/lib/read.c); here its decoder does it right away */
uint32_t *picture_decode(const unsigned char *data, size_t len, int *w, int *h, int *has_alpha);
uint32_t *c_image_decode(const unsigned char *data, size_t len, int *w, int *h, int *has_alpha) { return picture_decode(data, len, w, h, has_alpha); }

/* file types: in Colibri the file reader answers (sdk/lib/read.c); here nobody does */
void *read_common(const char *question, const void *data, size_t n, const char *name, size_t *out_n, char *why, int max) {
    (void)question; (void)data; (void)n; (void)name; (void)out_n; (void)why; (void)max;
    return 0;
}

/* fonts: the SDK reads them from c_fonts_folder; here from $COLIBRI_ROOT/system/fonts */
extern const char *c_fonts_folder;
__attribute__((constructor)) static void host_fonts(void) {
    static char dir[1024];
    const char *root = getenv("COLIBRI_ROOT");
    if (!root) return;
    snprintf(dir, sizeof(dir), "%s/system/fonts", root);
    c_fonts_folder = dir;
}

/* the system's own small windows (sdk/lib/dialog.c) and the picture reader: not in this test */
int c_ask_window(const char *title, const char *text, const char *yes, const char *no) {
    (void)title; (void)text; (void)yes; (void)no;
    return 3;                                           /* cancelled */
}
int c_sudo_window(const char *title, const char *text) { (void)title; (void)text; return 3; }
uint32_t *c_image_load(const char *path, int *w, int *h) { (void)path; (void)w; (void)h; return 0; }
