/* Colibri OS -- WiFi: is the sign-off real?

   With protected management frames (802.11w) the router's "you are signed off" counts only when it
   is encrypted: anyone could send the other kind. But a router that has forgotten us (restarted,
   threw us out) has no key for us any more and can only send the plain kind -- the BSD stack drops
   it, and the PC stays "connected" to nobody. The standard's way out (SA Query): ask the router,
   encrypted, whether it still knows us. It answers: the sign-off was a fake. It does not: join again.

   Only the decisions are here, without the driver, so that tests/host/signoff_test.c can check them. */
#pragma once
#include <stdint.h>

enum { SIGNOFF_NOTHING, SIGNOFF_ASK, SIGNOFF_FAKE, SIGNOFF_REJOIN };      /* what the driver shall do now */
enum { QUERY_ANSWERED, QUERY_RUNS, QUERY_FAILED };                        /* how the last question stands */

typedef struct {
    int asking;                 /* the number of questions so far, 0 = all is well */
    uint64_t asked_at, quiet_until;         /* ms */
    unsigned long heard;        /* packets only for us when the first question went out */
} Signoff;

#define SIGNOFF_QUESTIONS 3
#define SIGNOFF_PAUSE     400   /* ms between the questions */

/* Called with every poll. signed_off: a plain sign-off came since the last call; query: see above;
   for_us: count of encrypted packets only for us (one more: the router knows us). */
static inline int signoff_step(Signoff *s, uint64_t now, int signed_off, int query, unsigned long for_us) {
    if (!s->asking) {
        if (!signed_off || now < s->quiet_until) return SIGNOFF_NOTHING;
        s->asking = 1;
        s->asked_at = now;
        s->heard = for_us;
        return SIGNOFF_ASK;
    }
    if (for_us != s->heard || query == QUERY_ANSWERED) {
        s->asking = 0;
        s->quiet_until = now + 2000;
        return SIGNOFF_FAKE;
    }
    if (now - s->asked_at < SIGNOFF_PAUSE) return SIGNOFF_NOTHING;        /* (an answer may still be on its way) */
    if (s->asking < SIGNOFF_QUESTIONS) {
        s->asking++;
        s->asked_at = now;
        return SIGNOFF_ASK;
    }
    s->asking = 0;
    s->quiet_until = now + 10000;                                         /* time to join */
    return SIGNOFF_REJOIN;
}
