/* Colibri OS -- a precision touchpad's fingers as mouse movements (see touchpad.h) */
#include "touchpad.h"

#define TAP_MS 220                      /* a tap: lifted again within this ... */
#define DRAG_MS 300                     /* ... touched again within this after a tap: dragging */
#define THUMB_ZONE 18                   /* the bottom part of the pad (percent): a resting thumb there is no finger */
#define POINTER_SPAN 1400               /* the pad's whole width moves the pointer so many points */
#define SCROLL_STEPS 28                 /* the pad's whole height scrolls so many wheel steps */

static int find(Touchpad *t, int id) {
    for (int i = 0; i < HID_FINGERS; i++) if (t->f[i].used && t->f[i].id == id) return i;
    return -1;
}
static int fingers(const Touchpad *t) {
    int n = 0;
    for (int i = 0; i < HID_FINGERS; i++) n += t->f[i].used;
    return n;
}
static int thumb(const Touchpad *t, int i) { return t->ymax > 0 && t->f[i].y * 100 > t->ymax * (100 - THUMB_ZONE); }
/* the fingers that count: a thumb resting at the bottom does not (unless it is the only one) */
static int active(const Touchpad *t) {
    int n = 0, all = fingers(t);
    for (int i = 0; i < HID_FINGERS; i++) n += t->f[i].used && !thumb(t, i);
    return n ? n : all;
}

int touchpad_message(Touchpad *t, const HidFinger *f, int n, int button, uint64_t now, TouchEvent out[3]) {
    int before = fingers(t), mx = 0, my = 0, moving = 0, ev = 0, after, act, held;
    for (int k = 0; k < n; k++) {
        int i = find(t, f[k].id), dx, dy;
        if (!f[k].down) { if (i >= 0) t->f[i].used = 0; continue; }
        if (i < 0) {                                    /* a new finger: from here on */
            for (i = 0; i < HID_FINGERS && t->f[i].used; i++) ;
            if (i == HID_FINGERS) continue;
            t->f[i].used = 1; t->f[i].id = f[k].id; t->f[i].x = f[k].x; t->f[i].y = f[k].y;
            if (!before) {
                t->since = now; t->moved = 0; t->most = 0; t->rx = t->ry = t->scroll = 0;
                if (t->tapped && now - t->tapped < DRAG_MS && !button) {   /* tap, touch again: hold the button */
                    t->dragging = 1;
                    out[ev++] = (TouchEvent){0, 0, 1, 0};
                }
                t->tapped = 0;
            }
            continue;
        }
        dx = f[k].x - t->f[i].x;
        dy = f[k].y - t->f[i].y;
        t->f[i].x = f[k].x; t->f[i].y = f[k].y;
        if (thumb(t, i) && (button || t->button) && fingers(t) > 1) continue;   /* the pressing thumb does not steer (nor count, still or not) */
        mx += dx;                                       /* how the fingers that were there moved */
        my += dy;
        moving++;
    }
    after = fingers(t);
    act = active(t);
    if (act > t->most) t->most = act;
    if (moving) { mx /= moving; my /= moving; }
    if (t->xmax > 0 && (mx * 40 > t->xmax || -mx * 40 > t->xmax || my * 40 > t->ymax || -my * 40 > t->ymax)) t->moved = 1;
    if (button && !t->button) t->which = act >= 2 ? 2 : 1;  /* the button under the pad: with two fingers the right one */
    held = button ? t->which : t->dragging ? 1 : 0;
    if ((act == 1 || held) && moving && t->xmax > 0) {  /* one finger (or pressing / dragging): the pointer */
        int ax = mx * POINTER_SPAN + t->rx, ay = my * POINTER_SPAN * t->ymax / t->xmax + t->ry;
        out[ev++] = (TouchEvent){ax / t->xmax, ay / t->ymax, held, 0};
        t->rx = ax % t->xmax;
        t->ry = ay % t->ymax;
    } else if (act >= 2 && moving && t->ymax > 0) {     /* two: scrolling (the content follows the fingers) */
        int step = t->ymax / SCROLL_STEPS, w = 0;
        t->scroll += my;
        if (step < 1) step = 1;
        while (t->scroll >= step) { t->scroll -= step; w++; }
        while (t->scroll <= -step) { t->scroll += step; w--; }
        if (w || button != t->button) out[ev++] = (TouchEvent){0, 0, held, w > 0 ? 1 : w < 0 ? -1 : 0};
    } else if (button != t->button) out[ev++] = (TouchEvent){0, 0, held, 0};
    if (before && !after && t->dragging) {              /* the dragging finger lifted: let go */
        t->dragging = 0;
        if (ev < 3) out[ev++] = (TouchEvent){0, 0, button ? t->which : 0, 0};
    } else if (before && !after && !t->moved && !t->button && !button && now - t->since < TAP_MS && ev < 2) {   /* a tap */
        int b = t->most >= 2 ? 2 : 1;
        out[ev++] = (TouchEvent){0, 0, b, 0};
        out[ev++] = (TouchEvent){0, 0, 0, 0};
        if (b == 1) t->tapped = now;
    }
    t->button = button;
    return ev;
}
