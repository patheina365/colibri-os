/* The decisions in drivers/wifi/signoff.h, on the Mac:
     clang -o /tmp/t tests/host/signoff_test.c && /tmp/t        "0 failed" */
#include <stdio.h>
#include "../../drivers/wifi/signoff.h"

static int bad;
static void must(const char *what, int ok) { printf("%s  %s\n", ok ? "ok    " : "FAILED", what); bad += !ok; }

/* ms milliseconds of polling every "step" ms; counts what came out. answer_at / packet_at: ms, 0 = never */
static void run(Signoff *s, uint64_t from, int ms, int step, int flood, int answer_at, int packet_at, int out[4]) {
    int query = QUERY_ANSWERED;
    for (int i = 0; i < 4; i++) out[i] = 0;
    for (int t = 0; t < ms; t += step) {
        int r;
        if (answer_at && t >= answer_at && query == QUERY_RUNS) query = QUERY_ANSWERED;
        r = signoff_step(s, from + (uint64_t)t, flood || t == 0, query, packet_at && t >= packet_at ? 8 : 7);
        out[r]++;
        if (r == SIGNOFF_ASK) query = answer_at && t >= answer_at ? QUERY_ANSWERED : QUERY_RUNS;
        else if (query == QUERY_RUNS) query = QUERY_FAILED;
        if (r == SIGNOFF_FAKE || r == SIGNOFF_REJOIN) query = QUERY_ANSWERED;
    }
}

int main(void) {
    int n[4];
    for (int step = 5; step <= 250; step += 245) {           /* busy loop, quiet loop */
        Signoff s = {0};
        printf("a poll every %d ms\n", step);
        run(&s, 1000, 60000, step, 0, 0, 0, n);
        must("one sign-off, nobody answers: 3 questions, joins once", n[SIGNOFF_ASK] == 3 && n[SIGNOFF_REJOIN] == 1 && !n[SIGNOFF_FAKE]);
        s = (Signoff){0};
        run(&s, 1000, 60000, step, 1, 0, 0, n);
        must("sign-offs without end: joins every 11 to 12 s, not in a loop", n[SIGNOFF_REJOIN] >= 4 && n[SIGNOFF_REJOIN] <= 6);
        s = (Signoff){0};
        run(&s, 1000, 5000, step, 0, step, 0, n);
        must("the router answers: it was a fake, stays", n[SIGNOFF_FAKE] == 1 && !n[SIGNOFF_REJOIN]);
        s = (Signoff){0};
        run(&s, 1000, 5000, step, 0, 0, 500, n);
        must("a packet for us comes: stays", n[SIGNOFF_FAKE] == 1 && !n[SIGNOFF_REJOIN]);
    }
    {
        Signoff s = {0};
        int any = 0;
        for (int t = 0; t < 60000; t += 50) any |= signoff_step(&s, (uint64_t)t, 0, QUERY_FAILED, 7);
        must("no sign-off: does nothing", !any);
    }
    printf("%d failed\n", bad);
    return bad != 0;
}
