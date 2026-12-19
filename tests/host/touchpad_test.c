/* Host test: a precision touchpad's description (built like Microsoft's sample: two fingers, the
   count, the button, "Input Mode" and "report pad and button" as features), its messages, and what
   the fingers do with the pointer (kernel/hid.c, kernel/touchpad.c).
   clang -I kernel tests/host/touchpad_test.c kernel/hid.c kernel/touchpad.c -o /tmp/tp && /tmp/tp */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "hid.h"
#include "touchpad.h"

#define FINGER 0x05,0x0D, 0x09,0x22, 0xA1,0x02, 0x15,0x00, 0x25,0x01, 0x75,0x01, 0x95,0x01, 0x09,0x47, 0x81,0x02, \
    0x09,0x42, 0x81,0x02, 0x95,0x02, 0x81,0x03, 0x75,0x04, 0x95,0x01, 0x25,0x0F, 0x09,0x51, 0x81,0x02, \
    0x05,0x01, 0x15,0x00, 0x26,0xA0,0x0F, 0x75,0x10, 0x09,0x30, 0x81,0x02, 0x26,0xC4,0x09, 0x09,0x31, 0x81,0x02, 0xC0
static const uint8_t desc[] = {
    0x05,0x0D, 0x09,0x05, 0xA1,0x01, 0x85,0x01, FINGER, FINGER,
    0x05,0x0D, 0x09,0x54, 0x15,0x00, 0x25,0x05, 0x75,0x08, 0x95,0x01, 0x81,0x02,
    0x05,0x09, 0x09,0x01, 0x25,0x01, 0x75,0x01, 0x95,0x01, 0x81,0x02, 0x95,0x07, 0x81,0x03, 0xC0,
    0x05,0x0D, 0x09,0x0E, 0xA1,0x01, 0x85,0x03, 0x09,0x22, 0xA1,0x02, 0x09,0x52, 0x15,0x00, 0x25,0x0A, 0x75,0x08, 0x95,0x01,
    0xB1,0x02, 0xC0, 0x09,0x22, 0xA1,0x00, 0x85,0x04, 0x09,0x57, 0x09,0x58, 0x75,0x01, 0x95,0x02, 0x25,0x01, 0xB1,0x02,
    0x95,0x06, 0xB1,0x03, 0xC0, 0xC0,
};
static int bad;
static void must(const char *what, int ok) { printf("%s  %s\n", ok ? "ok    " : "FAILED", what); bad += !ok; }

/* a message: up to two fingers (down, id, x, y), how many, the button */
static int msg(uint8_t *r, int n, const int f[][4], int count, int button) {
    memset(r, 0, 13);
    r[0] = 1;
    for (int k = 0; k < n; k++) {
        uint8_t *p = r + 1 + 5 * k;
        p[0] = (uint8_t)(1 | f[k][0] << 1 | f[k][1] << 4);
        p[1] = (uint8_t)f[k][2]; p[2] = (uint8_t)(f[k][2] >> 8);
        p[3] = (uint8_t)f[k][3]; p[4] = (uint8_t)(f[k][3] >> 8);
    }
    r[11] = (uint8_t)count;
    r[12] = (uint8_t)button;
    return 13;
}
static int run(Touchpad *t, HidMap *m, int n, const int f[][4], int count, int button, uint64_t now, TouchEvent ev[3]) {
    uint8_t r[16];
    HidFinger hf[HID_FINGERS];
    int b, len = msg(r, n, f, count, button), k = hid_touch(m, r, len, hf, &b);
    return k < 0 ? -1 : touchpad_message(t, hf, k, b, now, ev);
}

int main(void) {
    HidMap m;
    Touchpad t;
    TouchEvent ev[3];
    uint8_t out[16];
    int n;
    must("the description is read", hid_parse(desc, sizeof(desc), &m) && m.tp);
    must("two fingers, 4000 x 2500, message 1", m.tp_n == 2 && m.tp_xmax == 4000 && m.tp_ymax == 2500 && m.tp_id == 1);
    must("input mode in feature 3", m.mode_id == 3 && m.mode_len == 2);
    n = hid_touch_switch(&m, 0, out, sizeof(out));
    must("switching to fingers: 03 03", n == 2 && out[0] == 3 && out[1] == 3);
    n = hid_touch_switch(&m, 1, out, sizeof(out));
    must("pad and button on: 04 03", n == 2 && out[0] == 4 && out[1] == 3);
    must("no mouse in it", !m.ms);

    memset(&t, 0, sizeof(t)); t.xmax = 4000; t.ymax = 2500;
    { int f[][4] = {{1, 3, 1000, 1000}}; n = run(&t, &m, 1, f, 1, 0, 0, ev); must("a finger comes: nothing yet", n == 0); }
    { int f[][4] = {{0, 3, 1000, 1000}}; n = run(&t, &m, 1, f, 1, 0, 100, ev); }
    must("a short tap: a left click", n == 2 && ev[0].buttons == 1 && ev[1].buttons == 0);

    { int f[][4] = {{1, 5, 1000, 1000}}; run(&t, &m, 1, f, 1, 0, 1000, ev); }
    { int f[][4] = {{1, 5, 1400, 1000}}; n = run(&t, &m, 1, f, 1, 0, 1010, ev); }
    must("one finger moves: 140 points right", n == 1 && ev[0].dx == 140 && ev[0].dy == 0 && ev[0].buttons == 0);
    { int f[][4] = {{0, 5, 1400, 1000}}; n = run(&t, &m, 1, f, 1, 0, 1100, ev); }
    must("lifted after moving: no click", n == 0);

    { int f[][4] = {{1, 1, 1000, 1000}, {1, 2, 2000, 1000}}; run(&t, &m, 2, f, 2, 0, 2000, ev); }
    { int f[][4] = {{1, 1, 1000, 1200}, {1, 2, 2000, 1200}}; n = run(&t, &m, 2, f, 2, 0, 2020, ev); }
    must("two fingers down the pad: scrolling up (+1)", n == 1 && ev[0].wheel == 1 && ev[0].dx == 0 && ev[0].dy == 0);
    { int f[][4] = {{1, 1, 1000, 900}, {1, 2, 2000, 900}}; n = run(&t, &m, 2, f, 2, 0, 2040, ev); }
    must("... and up the pad: down (-1)", n == 1 && ev[0].wheel == -1);
    { int f[][4] = {{0, 1, 1000, 900}, {0, 2, 2000, 900}}; n = run(&t, &m, 2, f, 2, 0, 2100, ev); }
    must("lifted after scrolling: no click", n == 0);

    { int f[][4] = {{1, 7, 1000, 1000}, {1, 8, 1500, 1000}}; run(&t, &m, 2, f, 2, 0, 3000, ev); }
    { int f[][4] = {{0, 7, 1000, 1000}, {0, 8, 1500, 1000}}; n = run(&t, &m, 2, f, 2, 0, 3080, ev); }
    must("a tap with two fingers: the right button", n == 2 && ev[0].buttons == 2 && ev[1].buttons == 0);

    { int f[][4] = {{1, 9, 1000, 1000}}; n = run(&t, &m, 1, f, 1, 1, 4000, ev); }
    must("the button under the pad: left", n == 1 && ev[0].buttons == 1);
    { int f[][4] = {{1, 9, 1000, 1000}}; n = run(&t, &m, 1, f, 1, 0, 4300, ev); }
    must("... let go", n == 1 && ev[0].buttons == 0);
    { int f[][4] = {{0, 9, 1000, 1000}}; n = run(&t, &m, 1, f, 1, 0, 4320, ev); }
    must("lifting after the button: no extra click", n == 0);

    /* one finger per message: the second message says count 0 */
    { int f[][4] = {{1, 1, 500, 500}}; run(&t, &m, 1, f, 2, 0, 5000, ev); }
    { int f[][4] = {{1, 2, 900, 500}}; run(&t, &m, 1, f, 0, 0, 5005, ev); }
    must("one finger per message: both are there", t.f[0].used + t.f[1].used + t.f[2].used == 2);
    /* dragging: tap, touch again at once, move, lift */
    memset(&t, 0, sizeof(t)); t.xmax = 4000; t.ymax = 2500;
    { int f[][4] = {{1, 3, 1000, 1000}}; run(&t, &m, 1, f, 1, 0, 6000, ev); }
    { int f[][4] = {{0, 3, 1000, 1000}}; n = run(&t, &m, 1, f, 1, 0, 6080, ev); }
    must("drag: the tap clicks first", n == 2 && ev[0].buttons == 1 && ev[1].buttons == 0);
    { int f[][4] = {{1, 4, 1000, 1000}}; n = run(&t, &m, 1, f, 1, 0, 6200, ev); }
    must("drag: touched again at once: the button goes down", n == 1 && ev[0].buttons == 1);
    { int f[][4] = {{1, 4, 1400, 1000}}; n = run(&t, &m, 1, f, 1, 0, 6600, ev); }
    must("drag: moving (even after a pause) keeps it down", n == 1 && ev[0].dx == 140 && ev[0].buttons == 1);
    { int f[][4] = {{0, 4, 1400, 1000}}; n = run(&t, &m, 1, f, 1, 0, 7000, ev); }
    must("drag: lifting lets go (no extra click)", n == 1 && ev[0].buttons == 0);
    { int f[][4] = {{1, 5, 1000, 1000}}; n = run(&t, &m, 1, f, 1, 0, 7100, ev); }
    must("after a drag a touch is only a touch", n == 0);
    { int f[][4] = {{0, 5, 1000, 1000}}; run(&t, &m, 1, f, 1, 0, 7200, ev); }
    /* a double tap stays a double click */
    { int f[][4] = {{1, 6, 1000, 1000}}; run(&t, &m, 1, f, 1, 0, 8000, ev); }
    { int f[][4] = {{0, 6, 1000, 1000}}; run(&t, &m, 1, f, 1, 0, 8080, ev); }
    { int f[][4] = {{1, 7, 1000, 1000}}; n = run(&t, &m, 1, f, 1, 0, 8150, ev); }
    { int f[][4] = {{0, 7, 1000, 1000}}; n = run(&t, &m, 1, f, 1, 0, 8230, ev); }
    must("double tap: the second click comes on lifting", n == 1 && ev[0].buttons == 0);
    /* pressing the pad with the thumb at the bottom, moving another finger: a left drag, no scrolling */
    memset(&t, 0, sizeof(t)); t.xmax = 4000; t.ymax = 2500;
    { int f[][4] = {{1, 1, 1000, 2400}, {1, 2, 2000, 1000}}; run(&t, &m, 2, f, 2, 0, 9000, ev); }
    { int f[][4] = {{1, 1, 1000, 2400}, {1, 2, 2000, 1000}}; n = run(&t, &m, 2, f, 2, 1, 9050, ev); }
    must("thumb presses at the bottom: the left button", n == 1 && ev[0].buttons == 1);
    { int f[][4] = {{1, 1, 1010, 2410}, {1, 2, 2400, 1000}}; n = run(&t, &m, 2, f, 2, 1, 9100, ev); }
    must("the other finger moves: the pointer follows, button held", n == 1 && ev[0].dx == 140 && ev[0].buttons == 1 && !ev[0].wheel);
    { int f[][4] = {{1, 1, 1010, 2410}, {1, 2, 2800, 1000}}; n = run(&t, &m, 2, f, 2, 1, 9150, ev); }
    must("a thumb held perfectly still: the finger alone steers, at full speed", n == 1 && ev[0].dx == 140 && ev[0].buttons == 1);
    { int f[][4] = {{1, 1, 1010, 2410}, {1, 2, 2800, 1000}}; n = run(&t, &m, 2, f, 2, 0, 9200, ev); }
    must("... and let go", n == 1 && ev[0].buttons == 0);
    printf("%d failed\n", bad);
    {   /* a forged device: sizes and counts of 4 billion must not keep the kernel busy or overflow */
        static const uint8_t forged[] = {0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03,
            0x77, 0xFF, 0xFF, 0xFF, 0xFF, 0x97, 0xFF, 0xFF, 0xFF, 0xFF, 0x81, 0x02,
            0x05, 0x01, 0x09, 0x30, 0x77, 0xFF, 0xFF, 0xFF, 0x7F, 0x97, 0x00, 0x00, 0x00, 0x80, 0x81, 0x06, 0xC0};
        clock_t at = clock();
        hid_parse(forged, sizeof(forged), &m);
        must("a forged description with giant counts is done at once", clock() - at < CLOCKS_PER_SEC / 10);
    }
    return bad != 0;
}
