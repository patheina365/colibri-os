/* Colibri OS -- inside of the font engine (font.c), shared with colibri.c only */
#pragma once
#include <math.h>

typedef struct {
    short x0, y0;                   /* top left of the picture, from the pen position on the baseline */
    short w, h;
    short adv;                      /* how far the pen moves on */
    unsigned char *a;               /* w * h coverage values 0..255 */
} CGlyph;

#define C_FONT_FIRST_FREE 5         /* 0..4: the standard fonts (C_FONT_NORMAL ...) */

int c_font_px(const char *name, int px);             /* size in real pixels */
int font_setup(int slot, int file, int px);
int font_setup_named(int slot, const char *name, int px);
void font_set_boost(int slot, int boost);
int font_ready(int slot);
int font_ascent(int slot);
int font_height(int slot);
const CGlyph *font_glyph(int slot, int code);
