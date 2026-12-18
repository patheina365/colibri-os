/* Colibri SDK -- inside: Markdown laid out by the file reader (reader/markdown.c) travels to the program
   packed: a head, the items, the words (each with a 0 behind it). sdk/lib/markdown.c takes it apart again. */
#pragma once
#include <stdint.h>

enum { MD_TEXT, MD_BOX, MD_DOT };
enum { MD_FONT_TEXT, MD_FONT_BOLD, MD_FONT_MONO, MD_FONT_H1, MD_FONT_H2, MD_FONT_H3, MD_FONTS };
#define MD_MAGIC 0x4B52414Du                    /* "MARK" */
typedef struct { uint32_t magic, items, words, height; } MdHead;
typedef struct { int32_t x, y, w, h, kind, font, link; uint32_t color, at, n; } MdItem;
void markdown_fonts(int *font, float zoom);     /* MD_FONTS of them */
