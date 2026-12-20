/* Colibri OS -- understanding keyboards, mice and touchpads that speak the
   full HID language.

   Simple keyboards and mice can talk "boot language": always the same
   8 bytes (keyboard) or 3-4 bytes (mouse). Many devices only talk the full
   language: they first send a description ("report descriptor") that says
   where in their messages the keys, buttons and movements are. Examples:
   the Surface Type Cover (keyboard + touchpad in one), many laptops,
   gaming keyboards.

   This file reads such a description and then turns each message into the
   simple form the rest of Colibri knows. It uses nothing else from the
   kernel, so it can also be tested on the Mac. */
#pragma once
#include <stdint.h>

#define HID_FINGERS 5

typedef struct HidMap {
    int ids;                          /* messages start with a number (report id) */
    /* keyboard */
    int kb, kb_id;                    /* found one; its message number */
    int mod_pos[8];                   /* Ctrl, Shift, Alt, Win (left, right): bit, -1 = none */
    int keys_pos, keys_n, keys_size;  /* list of pressed keys */
    int keys_umin, keys_lmin;
    int bm_pos, bm_n, bm_min;         /* or: one bit per key */
    /* pointer (mouse, touchpad in mouse mode) */
    int ms, ms_id;
    int btn_pos, btn_n;
    int x_pos, x_size, y_pos, y_size, w_pos, w_size;
    /* the special keys: brightness, loudness, play ... ("consumer" page) */
    int cs, cs_id, cs_bright;                         /* (cs_bright: the brightness keys are among them) */
    int cs_pos, cs_n, cs_size, cs_umin, cs_lmin;      /* list of pressed keys, cs_pos -1 = none */
    int cb_n, cb_pos[16], cb_use[16];                 /* or: one bit per key, and which key it is */
    /* a precision touchpad (as Windows calls it): it says where each finger is, once it is asked to
       ("Input Mode" = 3, a feature message); before that it acts as a plain mouse */
    int tp, tp_id, tp_n;                              /* found one; its message number; fingers per message */
    int tp_tip[HID_FINGERS], tp_cid[HID_FINGERS], tp_cid_size;          /* per finger: touching (1 bit), its number */
    int tp_x[HID_FINGERS], tp_y[HID_FINGERS], tp_xy_size;              /* ... where */
    int tp_xmax, tp_ymax;                             /* the largest x and y */
    int tp_count_pos, tp_count_size, tp_btn_pos;      /* how many fingers in this message; the button under the pad (-1: none) */
    int mode_id, mode_pos, mode_size, mode_len;       /* the feature "Input Mode": number, place, bits; its whole length in bytes */
    int sel_id, sel_pos[2], sel_len;                  /* the feature "report the pad and the button" (both 1), if there is one */
} HidMap;
#define HID_BRIGHTER 0x6F             /* names of special keys (HID usage tables, page 0x0C) */
#define HID_DARKER   0x70
#define HID_MUTE     0xE2
#define HID_LOUDER   0xE9
#define HID_QUIETER  0xEA

/* read a description; 1 = something usable (keyboard and/or pointer and/or special keys) */
int hid_parse(const uint8_t *d, int len, HidMap *m);
/* a message as the simple 8-byte keyboard message; 0 = not a keyboard message */
int hid_keyboard(const HidMap *m, const uint8_t *r, int len, uint8_t out[8]);
/* a message as a special key: *key = the one held now, 0 = none; 0 = not such a message */
int hid_special(const HidMap *m, const uint8_t *r, int len, int *key);
/* a precision touchpad's message: the fingers in it (touching or just lifted: down) and the button;
   -> how many, -1 = not such a message */
typedef struct { int x, y, id, down; } HidFinger;
int hid_touch(const HidMap *m, const uint8_t *r, int len, HidFinger f[HID_FINGERS], int *button);
/* the feature message that switches a touchpad to fingers (what = 0) or to "report pad and button" (what = 1)
   -> its length (with the number), 0 = there is none */
int hid_touch_switch(const HidMap *m, int what, uint8_t *out, int max);
/* a message as mouse movement; 0 = not a pointer message */
int hid_pointer(const HidMap *m, const uint8_t *r, int len, int *dx, int *dy, int *buttons, int *wheel);
