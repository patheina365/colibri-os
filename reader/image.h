/* Colibri's file reader -- inside: what picture.c shares with the other readers (pdf.c) */
#pragma once
#include <stddef.h>

/* Undoes the PNG filter (0 none, 1 left, 2 up, 3 average, 4 Paeth) of one row of n bytes in place.
   prev: the row above, already undone (0 for the first); bpp: bytes per pixel, at least 1 */
void image_unfilter_row(unsigned char *row, const unsigned char *prev, size_t n, int bpp, int filter);
