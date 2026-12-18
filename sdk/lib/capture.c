/* Colibri OS SDK -- seeing the screen (see colibri.h; the kernel's side: kernel/capture.c) */
#include <colibri.h>
#include <string.h>

int c_capture_ask(const char *what) { return (int)c_syscall(SYS_CAPTURE, C_CAP_ASK, (long)what, 0, 0, 0); }
int c_capture_area(int h, CRect area) {
    CCapture c;
    memset(&c, 0, sizeof(c));
    c.area = area;
    return (int)c_syscall(SYS_CAPTURE, C_CAP_AREA, h, (long)&c, 0, 0);
}
int c_capture_state(int h, CCapture *c) { return (int)c_syscall(SYS_CAPTURE, C_CAP_STATE, h, (long)c, 0, 0); }
int c_capture_frame(int h, CCapture *c, uint32_t *pixels, int all) {
    c->pixels = pixels;
    c->all = all;
    return (int)c_syscall(SYS_CAPTURE, C_CAP_FRAME, h, (long)c, 0, 0);
}
void c_capture_end(int h) { c_syscall(SYS_CAPTURE, C_CAP_END, h, 0, 0, 0); }
int c_captures(CCaptureUse list[C_CAPTURES]) { return (int)c_syscall(SYS_CAPTURE, C_CAP_LIST, 0, (long)list, 0, 0); }

/* an arrow, its tip at the mouse: white with a dark rim */
CRect c_capture_mouse(const CCapture *c, uint32_t *px) {
    static const char *const shape[19] = {
        "#", "##", "#.#", "#..#", "#...#", "#....#", "#.....#", "#......#", "#.......#", "#........#", "#.........#",
        "#......#####", "#...#..#", "#..# #..#", "#.#  #..#", "##    #..#", "#     #..#", "       #..#", "       ###"};
    int s = c->area.w > 0 && c->w > c->area.w ? 2 : 1;
    CRect r = {c->mouse_x, c->mouse_y, 12 * s, 19 * s};
    if (c->mouse_x < 0) return (CRect){0, 0, 0, 0};
    for (int y = 0; y < 19 * s; y++)
        for (int x = 0; x < (int)strlen(shape[y / s]) * s; x++) {
            char k = shape[y / s][x / s];
            int X = c->mouse_x + x, Y = c->mouse_y + y;
            if (k != ' ' && X < c->w && Y < c->h) px[(size_t)Y * (size_t)c->w + (size_t)X] = k == '#' ? 0xFF101014 : 0xFFFFFFFF;
        }
    if (r.x + r.w > c->w) r.w = c->w - r.x;
    if (r.y + r.h > c->h) r.h = c->h - r.y;
    return r;
}
