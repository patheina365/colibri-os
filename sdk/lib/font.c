/* Colibri OS -- the font engine.

   Reads real TrueType files (.ttf) from /system/fonts and draws their letters
   in any size, sharp on normal and on Retina screens. Every program can use
   every font there:

       int big = c_font("SourceSerif4-Bold", 32);
       c_text(&win, 20, 20, "Hello", big, c_theme.text);

   How a letter is made:
     1. Look up the letter's number in the font ("cmap")
     2. Read its outline: points joined by straight lines and curves ("glyf", ttf.c)
     3. For every pixel, work out exactly how much of it lies inside the
        outline ("coverage", 0..255) -- that gives soft, clean edges (paint.c)
   Letters are kept once made (cache), so each one is only drawn once. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include "colibri.h"
#include "font.h"
#include "raster.h"
#include "ttf.h"

/* --- Fonts in sizes, with their letters kept --------------------------------- */
#define MAX_FILES 48
#define MAX_FONTS 64
#define CACHE 512

typedef struct { int code; CGlyph g; } Slot;
typedef struct {
    int file, px, used, boost;          /* file, size in pixels, edge boost */
    int ascent, height;
    CGlyph ascii[128];
    char ascii_done[128];
    Slot *more;                         /* other characters: small hash table */
} SizedFont;

static TTF files[MAX_FILES];
static int file_count;
static SizedFont fonts_[MAX_FONTS];
static int fallback_file = -2;          /* FONT_STAND_IN: has the symbols the others miss */

static int load_file(const char *name) {
    size_t n = 0;
    TTF *f;
    for (int i = 0; i < file_count; i++) if (!strcmp(files[i].name, name)) return files[i].d ? i : -1;
    if (file_count == MAX_FILES) return -1;
    f = &files[file_count];
    memset(f, 0, sizeof(*f));
    snprintf(f->name, sizeof(f->name), "%s", name);
    f->d = ttf_file(name, 64u << 20, &n);
    f->size = (long)n;
    if (f->d && (n < 12 || ttf_parse(f, 0) < 0)) { free(f->d); f->d = 0; }
    file_count++;
    return f->d ? file_count - 1 : -1;
}

/* Below this many pixels a font may bring a simpler cut for small sizes:
   /system/fonts/small/<name>.ttf (fine details would only turn into specks) */
#define SMALL_CUT_PX 44

int c_font_px(const char *name, int px) {
    int file = -1, free_slot = -1;
    if (px < SMALL_CUT_PX && strlen(name) < 40) {
        char small[48];
        snprintf(small, sizeof(small), "small/%s", name);
        file = load_file(small);
    }
    if (file < 0) file = load_file(name);
    if (file < 0 || px < 4 || px > 400) return -1;
    for (int i = 0; i < MAX_FONTS; i++) {
        if (fonts_[i].used && fonts_[i].file == file && fonts_[i].px == px) return i;
        if (!fonts_[i].used && free_slot < 0 && i >= C_FONT_FIRST_FREE) free_slot = i;
    }
    if (free_slot < 0) return -1;
    return font_setup(free_slot, file, px) ? free_slot : -1;
}

int font_setup(int slot, int file, int px) {
    SizedFont *s = &fonts_[slot];
    TTF *f = &files[file];
    float sc = (float)px / f->upem;
    memset(s, 0, sizeof(*s));
    s->used = 1;
    s->file = file;
    s->px = px;
    s->ascent = (int)(f->ascender * sc + 0.5f);
    s->height = s->ascent + (int)(-f->descender * sc + 0.5f);
    return 1;
}

int font_setup_named(int slot, const char *name, int px) {
    int file = load_file(name);
    if (file < 0) return 0;
    return font_setup(slot, file, px);
}

void font_set_boost(int slot, int boost) { fonts_[slot].boost = boost; }
int font_ready(int slot) { return slot >= 0 && slot < MAX_FONTS && fonts_[slot].used; }
int font_ascent(int slot) { return fonts_[slot].ascent; }
int font_height(int slot) { return fonts_[slot].height; }

static void make_glyph(SizedFont *s, int code, CGlyph *out) {
    TTF *f = &files[s->file];
    int g = ttf_glyph(f, code);
    float sc;
    memset(out, 0, sizeof(*out));
    if (!g && code > 32) {                  /* not in this font: take it from the fallback */
        if (fallback_file == -2) fallback_file = load_file(FONT_STAND_IN);
        if (fallback_file >= 0 && fallback_file != s->file && ttf_glyph(&files[fallback_file], code)) {
            f = &files[fallback_file];
            g = ttf_glyph(f, code);
        }
    }
    sc = (float)s->px / f->upem;
    out->adv = (int)(ttf_advance(f, g) * sc + 0.5f);
    {
        uint32_t len, o = ttf_offset(f, g, &len);
        int xmin, ymin, xmax, ymax, w, h;
        CPath path = {0};
        CMatrix m = {sc, 0, 0, -sc, 0, 0};          /* y goes down on screen */
        if (!len) return;                   /* empty (space) */
        xmin = (int)floorf(ttf_s16(f, o + 2) * sc) - 1;
        ymin = (int)floorf(ttf_s16(f, o + 4) * sc) - 1;
        xmax = (int)ceilf(ttf_s16(f, o + 6) * sc) + 1;
        ymax = (int)ceilf(ttf_s16(f, o + 8) * sc) + 1;
        w = xmax - xmin;
        h = ymax - ymin;
        if (w <= 0 || h <= 0 || w > 1000 || h > 1000) return;
        out->a = calloc((size_t)w, (size_t)h);
        if (!out->a) return;
        m.e = (float)-xmin;
        m.f = (float)ymax;
        ttf_outline(f, g, &path, m, 0);
        raster_path(&path, c_matrix_none, w, h, out->a);
        c_path_free(&path);
        if (s->boost) for (int i = 0; i < w * h; i++) { int v = out->a[i]; out->a[i] = (unsigned char)(v + v * (255 - v) * s->boost / (255 * 100)); }    /* thin edges a bit stronger */
        out->x0 = xmin;
        out->y0 = -ymax;
        out->w = w;
        out->h = h;
    }
}

const CGlyph *font_glyph(int slot, int code) {
    SizedFont *s = &fonts_[slot];
    if (code >= 0 && code < 128) {
        if (!s->ascii_done[code]) { make_glyph(s, code, &s->ascii[code]); s->ascii_done[code] = 1; }
        return &s->ascii[code];
    }
    if (!s->more && !(s->more = calloc(CACHE, sizeof(Slot)))) return &s->ascii['?'];
    for (int i = 0, k = (code * 2654435761u) % CACHE; i < CACHE; i++, k = (k + 1) % CACHE) {
        if (s->more[k].code == code) return &s->more[k].g;
        if (!s->more[k].code) {
            s->more[k].code = code;
            make_glyph(s, code, &s->more[k].g);
            return &s->more[k].g;
        }
    }
    return font_glyph(slot, '?');
}

/* --- Which fonts are there ----------------------------------------------------- */
/* The font's own full name (e.g. "Source Serif 4 Bold") from its "name" table */
int c_font_name(int font, char *out, int max) {
    if (max > 0) out[0] = 0;
    if (!font_ready(font) || max < 2) return 0;
    return ttf_name(&files[fonts_[font].file], 4, out, max) || ttf_name(&files[fonts_[font].file], 1, out, max) ? (int)strlen(out) : 0;
}

int c_font_list(char names[][48], int max) {
    DIR *d = opendir(c_fonts_folder);
    struct dirent *e;
    int n = 0;
    if (!d) return 0;
    while ((e = readdir(d)) && n < max) {
        int l = (int)strlen(e->d_name);
        if (l < 5 || l > 50 || strcasecmp(e->d_name + l - 4, ".ttf")) continue;
        memcpy(names[n], e->d_name, l - 4);
        names[n][l - 4] = 0;
        n++;
    }
    closedir(d);
    /* sorted by name */
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && strcmp(names[j - 1], names[j]) > 0; j--) {
            char t[48];
            memcpy(t, names[j], 48); memcpy(names[j], names[j - 1], 48); memcpy(names[j - 1], t, 48);
        }
    return n;
}
