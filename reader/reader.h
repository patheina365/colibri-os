/* Colibri's file reader -- what its parts offer each other. Only the reader (/system/bin/open) has these;
   programs ask it (sdk/lib/read.c). They kept their names from the time they were in the SDK. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "colibri.h"

/* --- ZIP files (reader/archive.c) ----------------------------------------------------------------------
   What is inside, and one file out of it (whole and with the right checksum, or not at all). The ZIP
   is read from memory (data must stay while it is open) or from its file. Names are as the ZIP says
   them (UTF-8): before writing anything with them, check them */
typedef struct CZip CZip;
typedef struct { const char *name; uint64_t size, packed; int folder, locked, readable, link; } CZipEntry;    /* locked: a password; link: a Unix link */
CZip *c_zip_open(const unsigned char *data, size_t n, char *why, int max);    /* 0 = not a (whole) ZIP; why says it */
CZip *c_zip_open_file(const char *path, char *why, int max);
int c_zip_count(const CZip *z);
int c_zip_entry(const CZip *z, int i, CZipEntry *e);                         /* 0 = ok */
int c_zip_find(const CZip *z, const char *name);                             /* -> its number, -1 = not there */
unsigned char *c_zip_read(const CZip *z, int i, size_t most, size_t *n, char *why, int max);   /* malloc'd (a 0 is not added) */
void c_zip_close(CZip *z);
/* Any archive: ZIP, TAR, TAR packed with gzip (.tar.gz, .tgz), one gzip file (.gz) */
typedef struct CArchive CArchive;
typedef struct { const char *name; uint64_t size; int folder, link, locked, readable; } CArchiveEntry;
CArchive *c_archive_open(const char *path, char *why, int max);
int c_archive_count(const CArchive *a);
int c_archive_entry(const CArchive *a, int i, CArchiveEntry *e);
unsigned char *c_archive_read(const CArchive *a, int i, size_t most, size_t *n, char *why, int max);
const char *c_archive_kind(const CArchive *a);                               /* "ZIP", "TAR (gzip)" ... */
void c_archive_close(CArchive *a);
const char *c_archive_single(const CArchive *a);                             /* a single gzip file: the name of what is in it, else 0 */

/* --- JSON (reader/json.c) --------------------------------------------------------------------------
   The whole text becomes a tree; asking for what is not there gives an empty node, never 0:
   c_json_num(c_json_at(c_json_get(root, "scale"), 1), 1) */
enum { C_JSON_NONE, C_JSON_NULL, C_JSON_FALSE, C_JSON_TRUE, C_JSON_NUMBER, C_JSON_TEXT, C_JSON_LIST, C_JSON_OBJECT };
typedef struct CJson { int type, n; double num; const char *text; struct CJson *items; const char **keys; struct CJsonDoc *doc; } CJson;
CJson *c_json_parse(const char *text, size_t n, char *why, int max);         /* 0 = broken (why says where) */
void c_json_free(CJson *root);
const CJson *c_json_get(const CJson *object, const char *key);
const CJson *c_json_at(const CJson *list, int i);
int c_json_count(const CJson *list_or_object);
double c_json_num(const CJson *o, double otherwise);
const char *c_json_text(const CJson *o);                                     /* "" when it is no text */

/* --- XML, piece by piece (reader/xml.c) -----------------------------------------------------------
   CXml x; c_xml_start(&x, text, n); while ((k = c_xml_next(&x)) != C_XML_END) ... For a tag: x.name
   ("m:color"), x.local ("color"), x.closing (</...>), x.empty (<.../>), and c_xml_attr. For text:
   x.text, x.text_n as they are (c_xml_decode makes &amp; ... into letters; x.raw: CDATA, nothing to decode) */
enum { C_XML_END, C_XML_TAG, C_XML_TEXT };
typedef struct { const char *d; size_t n, at; char name[64]; const char *local; int closing, empty, raw; const char *attrs, *text; size_t attrs_n, text_n; } CXml;
void c_xml_start(CXml *x, const char *data, size_t n);
int c_xml_next(CXml *x);
int c_xml_attr(const CXml *x, const char *name, char *out, int max);         /* 1 = it has it. "x" finds x and m:x */
int c_xml_decode(const char *s, size_t n, char *out, int max);               /* -> its length */

/* --- 3D models (reader/model.c): read; the SDK draws them ----------------------------------------------
   c_model_open also reads the files the model names next to it (never above it) */
CModel *c_model_open(const char *path, char *why, int max);
CModel *c_model_load(const unsigned char *data, size_t n, const char *name, const char *folder, char *why, int max);   /* folder: for its other files, may be 0 */
unsigned char *model_pack(const CModel *m, size_t *n);                 /* for c_model_unpack */

/* --- Tables in text: CSV, TSV (reader/table.c) ----------------------------------------------------
   sep: ',', ';', '\t', or 0 = guess it. A cell that is not there is "" */
typedef struct Csv Csv;
Csv *csv_read(const char *text, size_t n, int sep);
void csv_size(const Csv *t, int *rows, int *cols);
const char *csv_cell(const Csv *t, int row, int col);
void csv_free(Csv *t);

/* --- SVG drawings (reader/svg.c) -------------------------------------------------------------------
   c_svg_size: how big (points); c_svg_draw: m goes from the drawing's points to the window's REAL pixels */
typedef struct CSvg CSvg;
CSvg *c_svg_load(const char *text, size_t n, char *why, int max);
void c_svg_size(const CSvg *s, float *w, float *h);
void c_svg_draw(const CSvg *s, CWindow *c, CMatrix m);
const char *c_svg_note(const CSvg *s);                          /* "" or what could not be shown */
int c_svg_count(const CSvg *s);                                 /* how many shapes */
void c_svg_free(CSvg *s);

/* --- What is in a sound or film file (reader/media.c): its head only, nothing is played ---------------
   WAV, MP3, FLAC, Ogg (Vorbis, Opus), MPEG-4 (.m4a .mp4 .mov), Matroska / WebM, AVI, MIDI. 0 = known */
typedef struct {
    char kind[24], codec[24], codec2[24];   /* codec: of the sound; codec2: of the pictures */
    double seconds;
    int rate, channels, bits, kbits, width, height, tracks, format;
    char title[128], artist[128], album[128], year[16];
} CMediaInfo;
int c_media_info(const char *path, CMediaInfo *m, char *why, int max);

/* --- The text of documents (reader/doctext.c) ------------------------------------------------------
   Word, Excel, PowerPoint, OpenDocument, EPUB, RTF, PageBird, PowerBird, CountBird -> UTF-8 (malloc'd);
   table cells with tabs between. kind: what it is. 0 = none (why says why); why may also hold a note */
char *c_document_text(const char *path, size_t *n, char *kind, int kind_max, char *why, int max);

/* --- Excel workbooks for programs that take them over (reader/workbook.c): the "workbook" answer; for
   doctext.c too: cell names and the texts cells share */
char *workbook_text(const char *path, size_t *n, char *why, int max);
const char *cell_name(const char *s, int *col, int *row);       /* "B3" -> 1, 2; what follows it, 0 = no cell name */
int shared_strings(const CZip *z, char ***out);                 /* xl/sharedStrings.xml -> how many */
void shared_strings_free(char **s, int n);

/* --- The answers' fields (reader/open.c): \t \n \r \\ inside a field written so (c_read_fields undoes it) */
typedef void (*Put)(void *who, const char *s, size_t n);
void field_put(Put put, void *who, const char *s);

/* --- Markdown laid out (reader/markdown.c) ------------------------------------------------------------ */
typedef struct Md Md;
Md *md_new(const char *text, size_t n);
int md_layout(Md *m, int width, float zoom);
unsigned char *md_pack(const Md *m, size_t *n);
void md_free(Md *m);

/* --- PDF (reader/pdf.c, pdfdraw.c, pdffont.c) ------------------------------------------------------
     CPdf *p = c_pdf_open(data, n, why, sizeof(why));       the data must stay
     c_pdf_size(p, 1, &w, &h);                              in points (1/72 inch)
     c_pdf_draw(p, 1, &canvas, 0, 0, scale);                onto white, e.g. c_canvas of w * scale x h * scale real pixels */
typedef struct CPdf CPdf;
CPdf *c_pdf_open(const void *data, size_t n, char *why, int max);       /* 0: why says it in words */
void c_pdf_close(CPdf *p);
int c_pdf_pages(const CPdf *p);
void c_pdf_size(const CPdf *p, int page, float *w, float *h);            /* page: 1 ... */
void c_pdf_draw(CPdf *p, int page, CWindow *win, float x, float y, float scale);    /* x, y: where its top left corner goes (real pixels); scale: pixels per point. Inside win's c_clip */
typedef struct { int n; CPdfChar *ch; } CPdfText;
CPdfText *c_pdf_text(CPdf *p, int page);
void c_pdf_text_free(CPdfText *t);
int c_pdf_links(CPdf *p, int page, CPdfLink *out, int max);
int c_pdf_about(CPdf *p, const char *key, char *out, int max);           /* "Title", "Author" ...: 1 = it is there */
const char *c_pdf_note(const CPdf *p);                                   /* what could not be shown on the pages drawn so far, "" = nothing */

/* --- Pictures (reader/picture.c) and types (reader/types.c) ------------------------------------------- */
uint32_t *picture_decode(const unsigned char *data, size_t len, int *w, int *h, int *has_alpha);
const CFileType *types_detect(const char *name, const void *head, size_t n);
const CFileType *types_of_file(const char *path);          /* 0 = cannot be read (a folder) */
char *types_text(size_t *n);
