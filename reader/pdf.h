/* Colibri's file reader -- inside of the PDF reader: pdf.c (the file: objects, packed data, pages),
   pdfdraw.c (what a page draws) and pdffont.c (its letters) */
#pragma once
#include "colibri.h"
#include "reader.h"

enum { O_NULL, O_BOOL, O_INT, O_REAL, O_TEXT, O_NAME, O_LIST, O_DICT, O_STREAM, O_REF, O_WORD };
typedef struct Obj {
    unsigned char t;
    int n;                              /* TEXT: bytes; LIST: entries; DICT, STREAM: pairs; REF: which version */
    union { long i; double r; char *s; struct Obj *a; } v;      /* REF: i = its number; DICT: a = name, value, name, value ... */
    size_t at, len;                     /* STREAM: where its bytes are in the file; len 0 = look for the end */
    int num, gen;                       /* STREAM: the object it is (for the cipher, and to know it again) */
} Obj;

/* Memory that is only given back all together */
typedef struct Block Block;
typedef struct { Block *first; size_t used, all, most; } Arena;
void *pdf_arena_get(Arena *a, size_t n);    /* 0 when the limit is reached */
void pdf_arena_free(Arena *a);
void pdf_arena_clear(Arena *a);             /* empty, but ready to be filled again */

typedef struct { const unsigned char *d; size_t n, i; Arena *a; int depth; CPdf *pdf; int num, gen; } Lex;     /* num: decrypt texts for this object (0 = no) */
int pdf_lex_obj(Lex *l, Obj *o);            /* the next object or word; 0 = the end */
void pdf_lex_space(Lex *l);

typedef struct { unsigned char kind; unsigned gen; size_t at; Obj *o; unsigned char busy; } Entry;     /* kind 1: at = place in the file; 2: in object stream `at`, number `gen` there */
typedef struct { Obj *page; Obj *res; float box[4]; int turn; } Page;
struct CPdf {
    const unsigned char *d;
    size_t n;
    Arena a;
    Entry *x;
    int count;                          /* objects */
    Obj trailer;
    Page *page;
    int pages;
    int cipher;                         /* 0 none, 1 RC4, 2 AES-128, 3 AES-256 */
    int cipher_text;                    /* the same for texts */
    unsigned char key[32];
    int key_n;
    char note[200];                     /* what could not be shown */
    struct Font *fonts;
    struct Pic *pics;
    size_t pics_bytes;
    Obj *hidden;                        /* layers that are switched off */
    struct { int num; unsigned char *d; size_t n; int *at, *id, first, count; } *packs;    /* object streams, unpacked */
    int pack_n;
};

Obj *pdf_get(CPdf *p, const Obj *o);                        /* follows references; never 0 */
Obj *pdf_key(CPdf *p, const Obj *dict, const char *key);    /* an entry of a dictionary (or stream), references followed; never 0 */
const Obj *pdf_raw(const Obj *dict, const char *key);       /* ... as it stands there, 0 = none */
Obj *pdf_at(CPdf *p, const Obj *list, int i);
double pdf_num(const Obj *o, double otherwise);
int pdf_is(const Obj *o, const char *name);                 /* is it this name? */
int pdf_numbers(CPdf *p, const Obj *list, float *v, int max);
/* The unpacked bytes of a stream (malloc'd). last: when it is packed as a picture, the name of that packing
   ("DCTDecode" ...) and its settings in *how; the bytes are still packed that way then */
unsigned char *pdf_data(CPdf *p, const Obj *stream, size_t *n, const char **last, Obj **how);
unsigned long long pdf_bits(const unsigned char *d, size_t n, size_t at, int bits);   /* bits (1-32) at bit number at, 0 behind the end */
void pdf_note(CPdf *p, const char *text);

void pdf_pics_free(CPdf *p);                /* pdfdraw.c */

/* pdffont.c */
typedef struct Font Font;
typedef struct { int code, bytes; float width; int uni[4], unis; int glyph; } Char;     /* width: 1 = the size of the font */
Font *pdf_font_load(CPdf *p, const Obj *font);
void pdf_fonts_free(CPdf *p);
int pdf_font_next(Font *f, const unsigned char *s, int n, Char *c);         /* the next letter of a text -> bytes used */
const CPath *pdf_font_path(Font *f, const Char *c, CMatrix *m);             /* its outline; m: to the size 1. 0 = nothing to draw */
int pdf_font_type3(Font *f, const Char *c, Obj **proc, Obj **res, CMatrix *m);
void pdf_font_lines(Font *f, float *up, float *down);

/* fax.c */
unsigned char *fax_unpack(const unsigned char *in, size_t n, int k, int w, int h, int aligned, int black1, size_t *out_n);     /* rows of (w + 7) / 8 bytes, 1 = white */
