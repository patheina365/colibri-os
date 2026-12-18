/* Colibri OS -- a precision touchpad's fingers as mouse movements (kernel/touchpad.c).
   One finger moves the pointer, two fingers scroll, a short tap clicks (with two fingers: the
   right button), the button under the pad clicks (with two fingers on the pad: right).
   Uses nothing else from the kernel, so it can be tested on the Mac (tests/host/touchpad_test.c). */
#pragma once
#include <stdint.h>
#include "hid.h"

typedef struct { int dx, dy, buttons, wheel; } TouchEvent;
typedef struct {
    struct { int used, id, x, y; } f[HID_FINGERS];
    int xmax, ymax;                   /* the pad's size (from its description) */
    int most, moved, button;          /* most fingers since the first came; moved too far for a tap; button held */
    uint64_t since;                   /* when the first finger came */
    int rx, ry, scroll;               /* what is left over (less than a pixel, less than a step) */
} Touchpad;

/* one message (hid_touch) -> up to 3 events for the pointer; -> how many */
int touchpad_message(Touchpad *t, const HidFinger *f, int n, int button, uint64_t now_ms, TouchEvent out[3]);
