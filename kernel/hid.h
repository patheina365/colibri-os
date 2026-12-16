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
} HidMap;
#define HID_BRIGHTER 0x6F             /* names of special keys (HID usage tables, page 0x0C) */
#define HID_DARKER   0x70

/* read a description; 1 = something usable (keyboard and/or pointer and/or special keys) */
int hid_parse(const uint8_t *d, int len, HidMap *m);
/* a message as the simple 8-byte keyboard message; 0 = not a keyboard message */
int hid_keyboard(const HidMap *m, const uint8_t *r, int len, uint8_t out[8]);
/* a message as a special key: *key = the one held now, 0 = none; 0 = not such a message */
int hid_special(const HidMap *m, const uint8_t *r, int len, int *key);
/* a message as mouse movement; 0 = not a pointer message */
int hid_pointer(const HidMap *m, const uint8_t *r, int len, int *dx, int *dy, int *buttons, int *wheel);
