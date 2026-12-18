/* Colibri SDK -- inside: straight lines to coverage, shared by font.c (letters) and paint.c (shapes) */
#pragma once
#include "colibri.h"
typedef struct { float x0, y0, x1, y1; } Line;
/* Adds one line to the table acc: h rows of w + 2 numbers. Adding up a row from the left then gives how
   much of each pixel is inside (the sign: which way round). The line must lie within 0 <= x <= w */
void raster_line(float *acc, int w, int h, Line l);

/* The coverage (0..255) of a whole path in a table of w x h, which is all 0 before (paint.c) */
void raster_path(const CPath *p, CMatrix m, int w, int h, unsigned char *out);
