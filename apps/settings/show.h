/* Settings -- the little show before "Reset This PC" erases everything:
   on a black stage the hummingbird flies in, a cat sneaks up, wiggles and
   pounces, and both tumble out of the picture. Black and white, drawn with
   smooth shapes, so it looks the same on every screen. */
#pragma once
#include <stdint.h>
#include <colibri.h>

typedef struct {                /* the hummingbird as a grey picture (0..255), cut tight */
    const uint8_t *a;
    int w, h;                   /* real pixels */
} ShowMask;

float show_length(void);                    /* seconds */
int show_bird_points(int screen_h);         /* how big to draw the bird glyph (points) */
/* one picture at time t (0 .. show_length): the background fades from
   see-through (t = 0) to black (t = 0.5); bird may be 0 */
void show_frame(CWindow *win, const ShowMask *bird, float t);   /* the whole window */
