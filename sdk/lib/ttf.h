/* Colibri SDK -- inside: reading TrueType files (font.c: the system's letters, outline.c: fonts in files) */
#pragma once
#include "colibri.h"

typedef struct {
    char name[48];
    unsigned char *d;
    long size;
    int upem, glyphs, loca_long, hmetrics;
    int ascender, descender, line_gap;
    uint32_t loca, glyf, hmtx, cmap;            /* offsets of the tables; cmap = the chosen subtable */
    int cmap_format;
    uint32_t first;                             /* where the font starts (a collection, .ttc, holds several) */
} TTF;

/* TrueType numbers are big-endian; reading behind the end gives 0 */
static inline unsigned ttf_u8(const TTF *f, uint32_t o) { return o < (uint32_t)f->size ? f->d[o] : 0; }
static inline unsigned ttf_u16(const TTF *f, uint32_t o) { return (ttf_u8(f, o) << 8) | ttf_u8(f, o + 1); }
static inline int ttf_s16(const TTF *f, uint32_t o) { return (int16_t)ttf_u16(f, o); }
static inline uint32_t ttf_u32(const TTF *f, uint32_t o) { return (ttf_u16(f, o) << 16) | ttf_u16(f, o + 2); }

/* The system's fonts: <c_fonts_folder>/<name>.ttf. FONT_STAND_IN has the letters the others lack */
extern const char *c_fonts_folder;                              /* "/system/fonts" (the tests on the Mac look elsewhere) */
#define FONT_STAND_IN "DejaVuSans"
unsigned char *ttf_file(const char *name, size_t most, size_t *n);     /* the whole file (malloc'd), 0 = not there */

uint32_t ttf_table(const TTF *f, const char *tag);              /* where it is, 0 = not there */
int ttf_name(const TTF *f, int which, char *out, int max);      /* 1 family, 2 style, 4 full name, 5 version (UTF-8). -> length */
int ttf_parse(TTF *f, int part);                                /* d and size are set. part = 1: a piece of a font (PDF), tables may be missing. 0 = ok */
int ttf_glyph(const TTF *f, int c);                             /* the number of a letter (Unicode), 0 = not there */
uint32_t ttf_map(const TTF *f, int platform, int encoding);     /* a certain character table, 0 = not there ... */
int ttf_map_get(const TTF *f, uint32_t map, uint32_t c);        /* ... and looking into it */
int ttf_advance(const TTF *f, int g);                           /* font units */
uint32_t ttf_offset(const TTF *f, int g, uint32_t *len);        /* where its outline is; len 0 = it has none */
void ttf_outline(const TTF *f, int g, CPath *p, CMatrix m, int depth);      /* m: font units -> where you want it */
