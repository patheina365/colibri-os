/* Seeing the screen (kernel/capture.c): what a program gets without the person's yes (nothing),
   and that it works after it. Run it in the Terminal; say yes, choose a part, then stop it in
   the menu bar. "0 failed" at the end. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <colibri.h>

static int bad;
static void must(const char *what, int ok) { printf("%s  %s\n", ok ? "ok    " : "FAILED", what); bad += !ok; }

int main(int argc, char **argv) {
    static uint32_t px[64];
    static CCaptureUse list[C_CAPTURES];
    CCapture c;
    uint32_t *p;
    CEvent e;
    int h, r, frames = 0, parts = 0;
    (void)argc; (void)argv;
    memset(&c, 0, sizeof(c));
    must("a picture without asking", c_capture_frame(1, &c, px, 1) < 0);
    h = c_capture_ask("Checks that nobody looks in secret");
    must("asking gives a number", h > 0);
    must("not allowed yet", c_capture_state(h, &c) == C_CAPTURE_ASKING);
    must("no picture yet", c_capture_frame(h, &c, px, 1) < 0);
    must("asking twice", c_capture_ask("again") < 0);
    memset(&c, 0, sizeof(c));
    c.area = (CRect){0, 0, 8, 8};
    must("saying yes to myself", c_syscall(SYS_CAPTURE, C_CAP_ANSWER, h, (long)&c, 0, 0) == -C_EPERM);
    must("stopping someone", c_syscall(SYS_CAPTURE, C_CAP_STOP, h, 0, 0, 0) == -C_EPERM);
    must("the list says who asks", c_captures(list) >= 1);
    must("still not allowed", c_capture_state(h, &c) == C_CAPTURE_ASKING);
    while ((r = c_capture_state(h, &c)) == C_CAPTURE_ASKING) c_event(&e, 50);
    if (r == C_CAPTURE_REFUSED) { must("refused: no picture", c_capture_frame(h, &c, px, 1) < 0); printf("refused, %d failed\n", bad); return bad != 0; }
    must("allowed", r == C_CAPTURE_ON && c.w > 0 && c.h > 0);
    must("a bad address", c_capture_frame(h, &c, (uint32_t *)0x1000, 1) < 0);
    p = malloc((size_t)c.w * (size_t)c.h * 4);
    while ((r = c_capture_frame(h, &c, p, 0)) >= 0) { if (r) frames++; parts += r; c_event(&e, 33); }
    must("pictures came", frames > 0);
    must("ended in the menu bar", c_capture_state(h, &c) == C_CAPTURE_ENDED && c_capture_frame(h, &c, p, 1) < 0);
    printf("%d x %d, %d pictures, %d parts, %d failed\n", c.w, c.h, frames, parts, bad);
    return bad != 0;
}
