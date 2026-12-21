/* Colibri OS -- the screen's helpers: other cores that share big drawing work (the glass) with the screen's core.

   One helper per core but the first (at most 7), started with the screen. A helper sleeps until there is drawing
   to share: gfx_parallel opens the job, wakes them and starts on it itself; each helper that is up takes pieces
   until none are left, looks a moment longer (HELPER_AWAKE_MS, the next job of the same picture), and sleeps
   again. So the cores are not taken while nothing is drawn (Birdwatcher shows them free).

   The work: gfx_parallel(fn, items, arg) cuts 0..items into pieces; whoever is free takes the next one (the
   screen's core too), and it returns when all are done. Lock-free on purpose: the screen's core holds the kernel
   lock all the time it draws, so a helper never asks for it while it works -- it does a piece with interrupts off
   (the timer could not switch it away halfway through, which would make the screen wait for nothing), and only
   asks for the lock to fall asleep. A helper that is busy elsewhere (an interrupt waiting for the lock) simply
   takes no piece: the others, and the screen's core, take them. */
#include "kernel.h"

#define HELPERS_MAX 7
#define HELPER_AWAKE_MS 40                  /* (a helper takes a moment to wake: kept up between the pictures of
                                               an animation, asleep as soon as nothing is drawn) */

typedef struct {
    GfxPart fn;
    void *arg;
    int items, pieces;
} ParJob;

static ParJob par_job;
static volatile u64 par_word;               /* job number << 32 | the next piece; piece 0xFFFFFFFF = closed */
static volatile int par_done;               /* pieces finished */
static u32 par_number;
static int helpers;                         /* started */
static int helpers_used = 1;                /* 0: measured slower than the screen's core alone (compositor.c) */
static struct Thread *helper_thread[HELPERS_MAX];
static volatile int helper_awake[HELPERS_MAX], helper_wanted[HELPERS_MAX];

static inline void raw_cli(void) { __asm__ volatile("cli" ::: "memory"); }   /* (without the kernel lock) */
static inline void raw_sti(void) { __asm__ volatile("sti" ::: "memory"); }

/* take the next piece and do it; 1 = there may be more (or someone else was quicker), 0 = none left */
static int par_piece(int who) {
    u64 w = __atomic_load_n(&par_word, __ATOMIC_ACQUIRE);
    u32 piece = (u32)w;
    int from, to;
    if (piece == 0xFFFFFFFFu || (int)piece >= par_job.pieces) return 0;
    if (!__atomic_compare_exchange_n(&par_word, &w, w + 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return 1;
    from = (int)((i64)par_job.items * piece / par_job.pieces);              /* (the job cannot change before */
    to = (int)((i64)par_job.items * (piece + 1) / par_job.pieces);          /*  this piece is done) */
    if (to > from) par_job.fn(from, to, par_job.arg, who);
    __atomic_add_fetch(&par_done, 1, __ATOMIC_RELEASE);
    return 1;
}

static void helper_main(void) {
    int me = -1;
    u64 f;
    while (me < 0) {                                         /* (its number: once gfx_helpers_start has noted it) */
        f = irq_save();
        for (int i = 0; i < HELPERS_MAX; i++) if (helper_thread[i] == cur) me = i;
        if (me < 0) worker_sleep(10);
        irq_restore(f);
    }
    for (;;) {
        u64 last;
        f = irq_save();
        while (!helper_wanted[me]) worker_sleep(0);
        helper_wanted[me] = 0;
        helper_awake[me] = 1;
        irq_restore(f);
        last = time_ms();
        while (time_ms() - last < HELPER_AWAKE_MS) {
            int did;
            raw_cli();                                       /* a piece is never interrupted */
            did = par_piece(me + 1);
            raw_sti();
            if (did) last = time_ms();
            else __asm__ volatile("pause");
        }
        helper_awake[me] = 0;
    }
}

/* (with the screen, once the other cores run) */
void gfx_helpers_start(void) {
    int n = smp_online - 1;
    if (n > HELPERS_MAX) n = HELPERS_MAX;
    for (int i = helpers; i < n; i++) {
        helper_thread[i] = worker_start("Screen helper", helper_main);
        if (!helper_thread[i]) break;
        helpers = i + 1;
    }
    if (helpers) klog("Screen: %d helper core%s share the glass", helpers, helpers == 1 ? "" : "s");
}

/* wake the sleeping helpers (they are awake from the screen's next pause on); how many are awake now */
int gfx_helpers_wake(void) {
    int awake = 0;
    for (int i = 0; i < helpers; i++) {
        if (helper_awake[i]) awake++;
        else if (!helper_wanted[i]) { helper_wanted[i] = 1; worker_wake(helper_thread[i]); }
    }
    return awake;
}

/* fn(from, to, arg, who) for all of 0..items, shared; who: 0 = the screen's core, 1.. = a helper (its own scratch) */
void gfx_parallel(GfxPart fn, int items, void *arg) {
    int awake, was_on = irq_enabled();
    if (items <= 0) return;
    if (!helpers || !helpers_used || items < 2) { fn(0, items, arg, 0); return; }   /* (alone: nobody woken for nothing) */
    awake = gfx_helpers_wake();                              /* (they join as they wake: the job is open for them) */
    (void)awake;
    __atomic_store_n(&par_word, (u64)par_number << 32 | 0xFFFFFFFFu, __ATOMIC_RELEASE);    /* closed while it changes */
    par_number++;
    par_job.fn = fn;
    par_job.arg = arg;
    par_job.items = items;
    par_job.pieces = items < 4 * (helpers + 1) ? items : 4 * (helpers + 1);   /* (pieces for all: a late one takes the rest) */
    par_done = 0;
    __atomic_store_n(&par_word, (u64)par_number << 32, __ATOMIC_RELEASE);
    if (was_on) raw_cli();
    while (par_piece(0)) {}
    while (__atomic_load_n(&par_done, __ATOMIC_ACQUIRE) < par_job.pieces) __asm__ volatile("pause");
    __atomic_store_n(&par_word, (u64)par_number << 32 | 0xFFFFFFFFu, __ATOMIC_RELEASE);
    if (was_on) raw_sti();
}

int gfx_helpers(void) { return helpers; }
void gfx_helpers_use(int on) { helpers_used = on; }
