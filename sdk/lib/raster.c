/* Colibri SDK -- coverage: how much of each pixel is inside a shape.
   Every line adds its signed area to the pixels right of it; adding up along a
   row then gives exactly how much of each pixel is covered. */
#include "raster.h"

void raster_line(float *acc, int w, int h, Line l) {
    float x0 = l.x0, y0 = l.y0, x1 = l.x1, y1 = l.y1, dir = 1, dxdy, x;
    if (y0 == y1) return;
    if (y0 > y1) { float t; dir = -1; t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
    dxdy = (x1 - x0) / (y1 - y0);
    x = x0;
    if (y0 < 0) { x -= y0 * dxdy; y0 = 0; }
    if (y1 > h) y1 = (float)h;
    for (int y = (int)y0; y < h && y < y1; y++) {
        float top = y > y0 ? (float)y : y0, bottom = y + 1 < y1 ? (float)(y + 1) : y1;
        float dy = bottom - top, xn = x + dxdy * dy, d = dy * dir;
        float xa = x < xn ? x : xn, xb = x < xn ? xn : x;
        float *row = acc + (long)y * (w + 2);
        int ia, ib;
        if (xa < 0) xa = 0;
        if (xb > w) xb = (float)w;
        ia = (int)xa;
        ib = (int)xb + ((float)(int)xb < xb);
        if (ib <= ia + 1) {
            float mid = (x + xn) * 0.5f - ia;
            row[ia] += d - d * mid;
            row[ia + 1] += d * mid;
        } else {
            float s = 1.0f / (xb - xa), fa = xa - ia, fb = xb - ib + 1;
            float a0 = 0.5f * s * (1 - fa) * (1 - fa), am = 0.5f * s * fb * fb;
            row[ia] += d * a0;
            if (ib == ia + 2) row[ia + 1] += d * (1 - a0 - am);
            else {
                float a1 = s * (1.5f - fa), a2;
                row[ia + 1] += d * (a1 - a0);
                for (int i = ia + 2; i < ib - 1; i++) row[i] += d * s;
                a2 = a1 + (ib - ia - 3) * s;
                row[ib - 1] += d * (1 - a2 - am);
            }
            row[ib] += d * am;
        }
        x = xn;
    }
}
