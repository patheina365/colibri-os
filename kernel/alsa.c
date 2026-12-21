/* Colibri OS -- the sound card as Linux programs know it (ALSA).

   Linux programs play through libasound, and libasound talks to the kernel through
   two devices: /dev/snd/controlC0 (which cards and devices there are) and
   /dev/snd/pcmC0D0p (one stream to play). Their ioctls are answered here, in the
   numbers and struct layouts Linux documents (include/uapi/sound/asound.h); the
   sound itself goes into one of the mixer's streams (sound.c), so a Linux program
   sounds together with everything else.

   What it offers: 16-bit samples, 1 or 2 channels, any rate from 8000 to 192000
   (the mixer converts), written with write / WRITEI ("RW" access). No mmap:
   libasound then asks for the positions with SYNC_PTR. Other sample formats are
   converted by libasound ("plug", runtimes/sound/asound.conf), and several programs
   at once need no "dmix": every open of the device is a stream of its own. */

#define C_EBADFD 77
#define C_EIO 5

#define ALSA_PCM_VERSION 0x0002000F     /* 2.0.15 */
#define ALSA_CTL_VERSION 0x00020009     /* 2.0.9 */
#define ALSA_MAJOR 116

/* --- hw_params: what a program may choose, and the rules between the numbers ------- */
enum { HP_ACCESS, HP_FORMAT, HP_SUBFORMAT, HP_SAMPLE_BITS = 8, HP_FRAME_BITS, HP_CHANNELS, HP_RATE, HP_PERIOD_TIME,
       HP_PERIOD_SIZE, HP_PERIOD_BYTES, HP_PERIODS, HP_BUFFER_TIME, HP_BUFFER_SIZE, HP_BUFFER_BYTES, HP_TICK_TIME };
#define IV_OPENMIN 1
#define IV_OPENMAX 2
#define IV_INTEGER 4
#define IV_EMPTY   8
#define U32_MAX 0xFFFFFFFFu
typedef struct { u32 min, max, flags; } Ival;
typedef struct {
    u32 flags, masks[3][8], mres[5][8];
    Ival iv[12], ires[9];
    u32 rmask, cmask, info, msbits, rate_num, rate_den;
    u64 fifo_size;
    u8 sync[16], reserved[48];
} HwParams;
typedef struct {
    i32 tstamp_mode; u32 period_step, sleep_min, pad;
    u64 avail_min, xfer_align, start_threshold, stop_threshold, silence_threshold, silence_size, boundary;
    u32 proto, tstamp_type;
    u8 reserved[56];
} SwParams;
typedef struct { i64 sec, nsec; } ATime;
typedef struct {
    i32 state, pad;
    ATime trigger, tstamp;
    u64 appl_ptr, hw_ptr;
    i64 delay;
    u64 avail, avail_max, overrange;
    i32 suspended_state;
    u32 audio_tstamp_data;
    ATime audio_tstamp, driver_tstamp;
    u32 audio_tstamp_accuracy;
    u8 reserved[20];
} AStatus;
typedef struct {
    u32 flags, pad;
    union { struct { i32 state, pad1; u64 hw_ptr; ATime tstamp; i32 suspended_state, pad3; ATime audio_tstamp; } st; u8 r[64]; } s;
    union { struct { u64 appl_ptr, avail_min; } ct; u8 r[64]; } c;
} SyncPtr;
typedef struct { u32 device, subdevice; i32 stream, card; u8 id[64], name[80], subname[32]; i32 dev_class, dev_subclass;
                 u32 subdevices_count, subdevices_avail; u8 pad1[16], reserved[64]; } PcmInfo;
typedef struct { i32 card, pad; u8 id[16], driver[16], name[32], longname[80], reserved[16], mixername[80], components[128]; } CardInfo;
typedef struct { i64 result; u64 buf, frames; } Xferi;
_Static_assert(sizeof(HwParams) == 608 && sizeof(SwParams) == 136 && sizeof(AStatus) == 152 && sizeof(SyncPtr) == 136 &&
               sizeof(PcmInfo) == 288 && sizeof(CardInfo) == 376, "ALSA layouts");

/* what this card offers (from SAMPLE_BITS on) */
static const Ival hw_limits[12] = {
    {16, 16, IV_INTEGER},                               /* sample bits: 16 */
    {16, 32, IV_INTEGER},                               /* frame bits: 1 or 2 channels */
    {1, 2, IV_INTEGER},                                 /* channels */
    {8000, 192000, 0},                                  /* rate (the mixer converts; like on Linux not only whole numbers) */
    {0, U32_MAX, 0},                                    /* period time (us) */
    {16, SND_RING / 4, IV_INTEGER},                     /* period size (frames) */
    {64, SND_RING / 2, IV_INTEGER},                     /* period bytes */
    {2, 1024, IV_INTEGER},                              /* periods */
    {0, U32_MAX, 0},                                    /* buffer time */
    {32, SND_RING / 2, IV_INTEGER},                     /* buffer size: at most the stream's ring */
    {128, SND_RING, IV_INTEGER},                        /* buffer bytes */
    {0, U32_MAX, 0},                                    /* tick time */
};

static u32 iv_div32(u32 a, u32 b, u32 *r) {
    if (!b) { *r = 0; return U32_MAX; }
    *r = a % b;
    return a / b;
}
static u32 iv_muldiv32(u32 a, u32 b, u32 c, u32 *r) {
    u64 n = (u64)a * b;
    if (!c || n / c > U32_MAX) { *r = 0; return U32_MAX; }
    *r = (u32)(n % c);
    return (u32)(n / c);
}
static u32 iv_mul32(u32 a, u32 b) { u64 n = (u64)a * b; return n > U32_MAX ? U32_MAX : (u32)n; }
#define OPENMIN(i) (((i)->flags & IV_OPENMIN) != 0)
#define OPENMAX(i) (((i)->flags & IV_OPENMAX) != 0)

/* one value (an open end next to it still counts as one, as libasound sees it) */
static int iv_single(const Ival *i) { return i->min == i->max || (i->min + 1 == i->max && (OPENMIN(i) || OPENMAX(i))); }
static u32 iv_value(const Ival *i) { return OPENMIN(i) && !(i->flags & IV_INTEGER) ? i->max : i->min; }

/* i = i AND v; 1 = it changed, -1 = nothing is left */
static int iv_refine(Ival *i, const Ival *v) {
    int changed = 0;
    if (i->flags & IV_EMPTY) return -1;
    if (i->min < v->min) { i->min = v->min; i->flags = (i->flags & ~IV_OPENMIN) | (v->flags & IV_OPENMIN); changed = 1; }
    else if (i->min == v->min && !OPENMIN(i) && OPENMIN(v)) { i->flags |= IV_OPENMIN; changed = 1; }
    if (i->max > v->max) { i->max = v->max; i->flags = (i->flags & ~IV_OPENMAX) | (v->flags & IV_OPENMAX); changed = 1; }
    else if (i->max == v->max && !OPENMAX(i) && OPENMAX(v)) { i->flags |= IV_OPENMAX; changed = 1; }
    if (!(i->flags & IV_INTEGER) && (v->flags & IV_INTEGER)) { i->flags |= IV_INTEGER; changed = 1; }
    if (i->flags & IV_INTEGER) {
        if (OPENMIN(i)) { i->min++; i->flags &= ~IV_OPENMIN; }
        if (OPENMAX(i)) { i->max--; i->flags &= ~IV_OPENMAX; }
    } else if (!OPENMIN(i) && !OPENMAX(i) && i->min == i->max) i->flags |= IV_INTEGER;
    if (i->min > i->max || (i->min == i->max && (OPENMIN(i) || OPENMAX(i)))) { i->flags |= IV_EMPTY; return -1; }
    return changed;
}
/* the rules: c from a and b (op 0: a*b, 1: a/b, 2: a*b/k, 3: a*k/b) */
static Ival iv_op(int op, const Ival *a, const Ival *b, u32 k) {
    Ival c = {0, 0, 0};
    u32 r;
    switch (op) {
    case 0:
        c.min = iv_mul32(a->min, b->min); c.max = iv_mul32(a->max, b->max);
        c.flags = (OPENMIN(a) || OPENMIN(b) ? IV_OPENMIN : 0) | (OPENMAX(a) || OPENMAX(b) ? IV_OPENMAX : 0) |
                  ((a->flags & b->flags) & IV_INTEGER);
        break;
    case 1:
        c.min = iv_div32(a->min, b->max, &r);
        if (r || OPENMIN(a) || OPENMAX(b)) c.flags |= IV_OPENMIN;
        if (b->min) {
            c.max = iv_div32(a->max, b->min, &r);
            if (r) { c.max++; c.flags |= IV_OPENMAX; } else if (OPENMAX(a) || OPENMIN(b)) c.flags |= IV_OPENMAX;
        } else c.max = U32_MAX;
        break;
    case 2:
        c.min = iv_muldiv32(a->min, b->min, k, &r);
        if (r || OPENMIN(a) || OPENMIN(b)) c.flags |= IV_OPENMIN;
        c.max = iv_muldiv32(a->max, b->max, k, &r);
        if (r) { if (c.max < U32_MAX) c.max++; c.flags |= IV_OPENMAX; } else if (OPENMAX(a) || OPENMAX(b)) c.flags |= IV_OPENMAX;
        break;
    case 3:
        c.min = iv_muldiv32(a->min, k, b->max, &r);
        if (r || OPENMIN(a) || OPENMAX(b)) c.flags |= IV_OPENMIN;
        if (b->min) {
            c.max = iv_muldiv32(a->max, k, b->min, &r);
            if (r) { if (c.max < U32_MAX) c.max++; c.flags |= IV_OPENMAX; } else if (OPENMAX(a) || OPENMIN(b)) c.flags |= IV_OPENMAX;
        } else c.max = U32_MAX;
        break;
    }
    return c;
}
static const struct { u8 to, op, a, b; u32 k; } hw_rules[] = {
    {HP_SAMPLE_BITS, 1, HP_FRAME_BITS, HP_CHANNELS, 0},
    {HP_FRAME_BITS, 0, HP_SAMPLE_BITS, HP_CHANNELS, 0},
    {HP_FRAME_BITS, 3, HP_PERIOD_BYTES, HP_PERIOD_SIZE, 8},
    {HP_FRAME_BITS, 3, HP_BUFFER_BYTES, HP_BUFFER_SIZE, 8},
    {HP_CHANNELS, 1, HP_FRAME_BITS, HP_SAMPLE_BITS, 0},
    {HP_RATE, 3, HP_PERIOD_SIZE, HP_PERIOD_TIME, 1000000},
    {HP_RATE, 3, HP_BUFFER_SIZE, HP_BUFFER_TIME, 1000000},
    {HP_PERIODS, 1, HP_BUFFER_SIZE, HP_PERIOD_SIZE, 0},
    {HP_PERIOD_SIZE, 1, HP_BUFFER_SIZE, HP_PERIODS, 0},
    {HP_PERIOD_SIZE, 3, HP_PERIOD_BYTES, HP_FRAME_BITS, 8},
    {HP_PERIOD_SIZE, 2, HP_PERIOD_TIME, HP_RATE, 1000000},
    {HP_BUFFER_SIZE, 0, HP_PERIOD_SIZE, HP_PERIODS, 0},
    {HP_BUFFER_SIZE, 3, HP_BUFFER_BYTES, HP_FRAME_BITS, 8},
    {HP_BUFFER_SIZE, 2, HP_BUFFER_TIME, HP_RATE, 1000000},
    {HP_PERIOD_BYTES, 2, HP_PERIOD_SIZE, HP_FRAME_BITS, 8},
    {HP_BUFFER_BYTES, 2, HP_BUFFER_SIZE, HP_FRAME_BITS, 8},
    {HP_PERIOD_TIME, 3, HP_PERIOD_SIZE, HP_RATE, 1000000},
    {HP_BUFFER_TIME, 3, HP_BUFFER_SIZE, HP_RATE, 1000000},
};
#define IV(p, n) (&(p)->iv[(n) - HP_SAMPLE_BITS])

/* (a program asked for something impossible) what, in the log: a few times, for finding out why */
static void hw_say(const HwParams *p, const char *what, int param) {
    static int told;
    if (told++ >= 6) return;
    klog("ALSA: %s: %s %d (rate %u-%u, channels %u-%u, period %u-%u, buffer %u-%u, periods %u-%u)", current->name, what, param,
         IV(p, HP_RATE)->min, IV(p, HP_RATE)->max, IV(p, HP_CHANNELS)->min, IV(p, HP_CHANNELS)->max,
         IV(p, HP_PERIOD_SIZE)->min, IV(p, HP_PERIOD_SIZE)->max, IV(p, HP_BUFFER_SIZE)->min, IV(p, HP_BUFFER_SIZE)->max,
         IV(p, HP_PERIODS)->min, IV(p, HP_PERIODS)->max);
}

/* narrow everything down to what is possible; 0 or -EINVAL */
static int hw_refine(HwParams *p) {
    static const u32 allowed[3] = {1u << 0 | 1u << 3, 1u << 2, 1u << 0};   /* mmap or RW interleaved, S16_LE, standard */
    HwParams before = *p;
    int round, changed = 1;
    for (int m = 0; m < 3; m++) {
        p->masks[m][0] &= allowed[m];
        for (int w = 1; w < 8; w++) p->masks[m][w] = 0;
        if (!p->masks[m][0]) { hw_say(&before, "this card cannot play that (access / format)", m); return -C_EINVAL; }
    }
    for (int i = 0; i < 12; i++) if (iv_refine(&p->iv[i], &hw_limits[i]) < 0) { hw_say(&before, "out of range", i + HP_SAMPLE_BITS); return -C_EINVAL; }
    for (round = 0; changed && round < 64; round++) {
        changed = 0;
        for (u32 r = 0; r < sizeof(hw_rules) / sizeof(hw_rules[0]); r++) {
            Ival t = iv_op(hw_rules[r].op, IV(p, hw_rules[r].a), IV(p, hw_rules[r].b), hw_rules[r].k);
            int c = iv_refine(IV(p, hw_rules[r].to), &t);
            if (c < 0) { hw_say(&before, "nothing fits, at", hw_rules[r].to); return -C_EINVAL; }
            changed |= c;
        }
    }
    p->cmask = 0;
    for (int m = 0; m < 3; m++) if (memcmp(p->masks[m], before.masks[m], 32)) p->cmask |= 1u << m;
    for (int i = 0; i < 12; i++) if (memcmp(&p->iv[i], &before.iv[i], sizeof(Ival))) p->cmask |= 1u << (i + HP_SAMPLE_BITS);
    p->info = 0x1 | 0x2 | 0x100 | 0x10 | 0x10000 | 0x80000;   /* mmap, mmap valid, interleaved, batch (moves in pieces), block transfer, pause */
    p->msbits = 16;
    if (iv_single(IV(p, HP_RATE))) { p->rate_num = iv_value(IV(p, HP_RATE)); p->rate_den = 1; }
    p->fifo_size = 0;
    return 0;
}

/* HW_PARAMS: one value for each (what a program left open: the smallest, the largest buffer) */
static int hw_choose(HwParams *p) {
    static const u8 order[] = {HP_CHANNELS, HP_RATE, HP_PERIOD_TIME, HP_PERIOD_SIZE, HP_PERIOD_BYTES, HP_PERIODS,
                               HP_BUFFER_SIZE, HP_BUFFER_BYTES, HP_BUFFER_TIME, HP_TICK_TIME};
    if (hw_refine(p) < 0) return -C_EINVAL;
    for (int m = 0; m < 3; m++) p->masks[m][0] &= -p->masks[m][0];          /* the lowest bit */
    for (u32 k = 0; k < sizeof(order); k++) {
        Ival *i = IV(p, order[k]);
        if (iv_single(i)) continue;
        if (order[k] == HP_BUFFER_SIZE || order[k] == HP_BUFFER_BYTES || order[k] == HP_BUFFER_TIME) {
            u32 last = i->min;                              /* the last: min up to max (keep an open end) */
            i->min = i->max;
            if (OPENMAX(i)) i->min--;
            if (!(OPENMIN(i) && i->min <= last)) i->flags &= ~IV_OPENMIN;
        } else {
            u32 last = i->max;                              /* the first: max down to min */
            i->max = i->min;
            if (OPENMIN(i)) i->max++;
            if (!(OPENMAX(i) && i->max >= last)) i->flags &= ~IV_OPENMAX;
        }
        if (hw_refine(p) < 0) return -C_EINVAL;
    }
    return 0;
}

/* --- One open of /dev/snd/pcmC0D0p ------------------------------------------------- */
enum { AS_OPEN, AS_SETUP, AS_PREPARED, AS_RUNNING, AS_XRUN, AS_DRAINING, AS_PAUSED, AS_SUSPENDED, AS_DISCONNECTED };
typedef struct {
    int used, id;                       /* id: the mixer's stream, -1 none yet */
    int state;
    u32 rate, channels;
    u64 period, buffer, avail_min, start_threshold, stop_threshold, boundary;
    u64 base;                           /* the stream's wr at the last PREPARE: where this program's count starts */
    u64 trigger_ms;
} AlsaPcm;
static AlsaPcm alsa_pcm[SND_STREAMS];

static SndStream *ap_stream(AlsaPcm *a) { return a->id >= 0 ? &snd[a->id] : 0; }
static u64 ap_appl(AlsaPcm *a) { SndStream *s = ap_stream(a); return s ? s->wr - a->base : 0; }
static u64 ap_hw(AlsaPcm *a) {
    SndStream *s = ap_stream(a);
    u64 rd, skip;
    if (!s) return 0;
    rd = s->rd; skip = s->skip_to;
    if (rd < skip) rd = skip;
    if (rd < a->base) rd = a->base;
    return rd - a->base;
}
static u64 ap_wrap(AlsaPcm *a, u64 v) { return a->boundary ? v % a->boundary : v; }
/* (each look at the state) a stream that has played everything when draining is done */
static int ap_state(AlsaPcm *a) {
    SndStream *s = ap_stream(a);
    if (!snd_card_on && a->state != AS_OPEN) return AS_DISCONNECTED;
    if (a->state == AS_DRAINING && s && !snd_waiting(s)) { s->running = 0; a->state = AS_SETUP; }
    return a->state;
}
static void ap_time(ATime *t, u64 ms) { t->sec = (i64)(ms / 1000); t->nsec = (i64)(ms % 1000) * 1000000; }
static void ap_start(AlsaPcm *a) {
    a->state = AS_RUNNING;
    a->trigger_ms = ticks;
    snd_run(ap_stream(a), 1);
}
static void ap_release(AlsaPcm *a) {
    if (a->id >= 0 && snd[a->id].dry > 1)                                       /* (once at its end is normal) */
        klog("ALSA: %s ran out of sound %u times while playing (it wrote too late)", current->name, snd[a->id].dry - 1);
    if (a->id >= 0) snd_close(&snd[a->id], 0);
    a->id = -1;
}

static void pcm_info(PcmInfo *i) {
    memset(i, 0, sizeof(*i));
    format((char *)i->id, sizeof(i->id), "Colibri");
    format((char *)i->name, sizeof(i->name), "Colibri (all programs mixed)");
    format((char *)i->subname, sizeof(i->subname), "subdevice #0");
    i->subdevices_count = i->subdevices_avail = 1;
}

static int pcm_open(CharDev *d, int flags, void **ctx) {
    (void)d; (void)flags;
    for (int i = 0; i < SND_STREAMS; i++)
        if (!alsa_pcm[i].used) {
            memset(&alsa_pcm[i], 0, sizeof(AlsaPcm));
            alsa_pcm[i].used = 1;
            alsa_pcm[i].id = -1;
            *ctx = &alsa_pcm[i];
            return 0;
        }
    return -C_EBUSY;
}
static void pcm_close(CharDev *d, void *ctx) {
    AlsaPcm *a = ctx;
    (void)d;
    ap_release(a);
    a->used = 0;
}

static i64 pcm_hw_params(AlsaPcm *a, HwParams *user) {
    HwParams p = *user;                                     /* (the program's copy changes only when it worked) */
    int id;
    if (a->state > AS_PREPARED && a->state != AS_XRUN) return -C_EBADFD;
    if (hw_choose(&p) < 0) return -C_EINVAL;
    ap_release(a);
    a->rate = iv_value(IV(&p, HP_RATE));
    a->channels = iv_value(IV(&p, HP_CHANNELS));
    a->period = iv_value(IV(&p, HP_PERIOD_SIZE));
    a->buffer = iv_value(IV(&p, HP_BUFFER_SIZE));
    if ((id = snd_open(a->rate, a->channels, (u32)a->buffer)) < 0) { a->state = AS_OPEN; return id; }
    a->id = id;
    a->base = snd[id].wr;
    a->avail_min = a->period;
    a->start_threshold = 1;
    a->stop_threshold = a->buffer;
    for (a->boundary = a->buffer; a->boundary * 2 <= 0x7FFFFFFFFFFFFFFFull - a->buffer; a->boundary *= 2) {}
    a->state = AS_SETUP;
    *user = p;
    return 0;
}
static i64 pcm_hw_refine(HwParams *user) {
    HwParams p = *user;
    if (hw_refine(&p) < 0) return -C_EINVAL;
    *user = p;
    return 0;
}

/* frames from the program (checked): how many were taken, or -error */
static i64 pcm_put(AlsaPcm *a, const u8 *buf, u64 frames) {
    SndStream *s = ap_stream(a);
    int st = ap_state(a);
    u64 took;
    if (st == AS_XRUN) return -C_EPIPE;
    if (st == AS_DISCONNECTED) return -C_ENODEV;
    if (st != AS_PREPARED && st != AS_RUNNING && st != AS_PAUSED) return -C_EBADFD;
    if (!frames) return 0;
    took = snd_write(s, buf, frames);
    if (!took) return -C_EAGAIN;
    if (st == AS_PREPARED && ap_appl(a) - ap_hw(a) >= a->start_threshold) ap_start(a);
    else if (st == AS_RUNNING) snd_kick();
    return (i64)took;
}
static i64 pcm_write(CharDev *d, void *ctx, const u8 *buf, u64 n) {
    AlsaPcm *a = ctx;
    i64 r;
    (void)d;
    if (a->id < 0) return -C_EBADFD;
    r = pcm_put(a, buf, n / snd[a->id].frame);
    return r > 0 ? r * snd[a->id].frame : r;
}

/* a program that writes into the mapped ring says where it got to: as far as that, it is there to play */
static void ap_mmap_appl(AlsaPcm *a, SndStream *s, u64 appl) {
    u64 now = ap_wrap(a, ap_appl(a)), more = a->boundary ? (appl + a->boundary - now) % a->boundary : appl - now;
    int st = ap_state(a);
    if (!more || more > snd_room(s) || (st != AS_PREPARED && st != AS_RUNNING && st != AS_PAUSED)) return;
    __sync_synchronize();
    s->wr += more;
    if (st == AS_PREPARED && ap_appl(a) - ap_hw(a) >= a->start_threshold) ap_start(a);
    else if (st == AS_RUNNING) snd_kick();
}

static void pcm_status(AlsaPcm *a, AStatus *st) {
    SndStream *s = ap_stream(a);
    u32 data = st->audio_tstamp_data;
    memset(st, 0, sizeof(*st));
    st->state = ap_state(a);
    ap_time(&st->trigger, a->trigger_ms);
    ap_time(&st->tstamp, ticks);
    st->appl_ptr = ap_wrap(a, ap_appl(a));
    st->hw_ptr = ap_wrap(a, ap_hw(a));
    st->delay = s && st->state >= AS_PREPARED ? (i64)snd_delay(s) : 0;
    st->avail = s ? snd_room(s) : 0;
    st->avail_max = st->avail;
    st->audio_tstamp_data = data;
    st->driver_tstamp = st->tstamp;
}

static i64 pcm_ioctl(CharDev *d, void *ctx, u64 cmd, u64 arg) {
    AlsaPcm *a = ctx;
    SndStream *s = ap_stream(a);
    u32 nr = (u32)cmd & 0xFFFF, size = (u32)(cmd >> 16) & 0x3FFF;
    if ((nr >> 8) != 'A') return -C_ENOTTY;
    if (size && !user_ok(arg, size)) return -C_EFAULT;
    switch (nr & 0xFF) {
    case 0x00: *(i32 *)arg = ALSA_PCM_VERSION; return 0;                       /* PVERSION */
    case 0x01: pcm_info((PcmInfo *)arg); return 0;                             /* INFO */
    case 0x02: case 0x03: case 0x04: case 0x22: return 0;                       /* TSTAMP, TTSTAMP, USER_PVERSION, HWSYNC */
    case 0x10: return pcm_hw_refine((HwParams *)arg);                           /* HW_REFINE */
    case 0x11: return pcm_hw_params(a, (HwParams *)arg);                        /* HW_PARAMS */
    case 0x12:                                                                  /* HW_FREE */
        if (a->state > AS_PREPARED && a->state != AS_XRUN) return -C_EBADFD;
        ap_release(a);
        a->state = AS_OPEN;
        return 0;
    case 0x13: {                                                                /* SW_PARAMS */
        SwParams *p = (SwParams *)arg;
        if (a->state == AS_OPEN) return -C_EBADFD;
        a->avail_min = p->avail_min ? p->avail_min : 1;
        a->start_threshold = p->start_threshold;
        a->stop_threshold = p->stop_threshold;
        if (p->boundary >= a->buffer) a->boundary = p->boundary;
        return 0;
    }
    case 0x20: case 0x24: pcm_status(a, (AStatus *)arg); return 0;              /* STATUS, STATUS_EXT */
    case 0x21: {                                                                /* DELAY */
        int st = ap_state(a);
        if (st == AS_XRUN) return -C_EPIPE;
        *(i64 *)arg = s && st >= AS_PREPARED ? (i64)snd_delay(s) : 0;
        return 0;
    }
    case 0x23: {                                                                /* SYNC_PTR */
        SyncPtr *p = (SyncPtr *)arg;
        if (!(p->flags & 4) && p->c.ct.avail_min) a->avail_min = p->c.ct.avail_min;   /* (not AVAIL_MIN: the program sets it) */
        if (!(p->flags & 2) && s) ap_mmap_appl(a, s, p->c.ct.appl_ptr);        /* (not APPL: it wrote into the mapped ring) */
        memset(&p->s, 0, sizeof(p->s));
        p->s.st.state = ap_state(a);
        p->s.st.hw_ptr = ap_wrap(a, ap_hw(a));
        ap_time(&p->s.st.tstamp, ticks);
        p->c.ct.appl_ptr = ap_wrap(a, ap_appl(a));                              /* (RW access: only writing moves it) */
        p->c.ct.avail_min = a->avail_min;
        return 0;
    }
    case 0x40:                                                                  /* PREPARE */
        if (!s) return -C_EBADFD;
        if (!snd_card_on) return -C_ENODEV;
        snd_run(s, 0);
        snd_drop(s);
        a->base = s->origin = s->wr;                                           /* (position 0 = the start of the mapped ring) */
        a->state = AS_PREPARED;
        return 0;
    case 0x41:                                                                  /* RESET */
        if (!s) return -C_EBADFD;
        snd_drop(s);
        a->base = s->origin = s->wr;                                           /* (position 0 = the start of the mapped ring) */
        return 0;
    case 0x42:                                                                  /* START */
        if (ap_state(a) != AS_PREPARED) return -C_EBADFD;
        ap_start(a);
        return 0;
    case 0x43:                                                                  /* DROP */
        if (!s || a->state == AS_OPEN) return -C_EBADFD;
        snd_run(s, 0);
        snd_drop(s);
        a->state = AS_SETUP;
        return 0;
    case 0x44: {                                                                /* DRAIN: until all is played */
        int st = ap_state(a);
        if (!s || st == AS_OPEN || st == AS_DISCONNECTED) return -C_EBADFD;
        if (st == AS_SETUP) return 0;
        if (st == AS_XRUN || (st == AS_PREPARED && !snd_waiting(s))) { snd_run(s, 0); a->state = AS_SETUP; return 0; }
        if (st == AS_PREPARED || st == AS_PAUSED) ap_start(a);
        a->state = AS_DRAINING;
        if (ap_state(a) == AS_SETUP) return 0;
        return chardev_later(d, ctx);                                           /* (comes again until it is played) */
    }
    case 0x45: {                                                                /* PAUSE (1 = pause, 0 = go on) */
        int st = ap_state(a);
        if (arg && st == AS_RUNNING) { snd_run(s, 0); a->state = AS_PAUSED; return 0; }
        if (!arg && st == AS_PAUSED) { snd_run(s, 1); a->state = AS_RUNNING; return 0; }
        return -C_EBADFD;
    }
    case 0x46: case 0x49: *(u64 *)arg = 0; return 0;                           /* REWIND, FORWARD: not possible (0 frames) */
    case 0x47: return -C_ENOSYS;                                                /* RESUME (libasound then prepares) */
    case 0x48:                                                                  /* XRUN */
        if (s) snd_run(s, 0);
        a->state = AS_XRUN;
        return 0;
    case 0x50: {                                                                /* WRITEI_FRAMES */
        Xferi *x = (Xferi *)arg;
        i64 r;
        if (!s) return -C_EBADFD;
        if (!s->frame || x->frames > (u64)SND_RING / s->frame) return -C_EINVAL;   /* (frames * frame must not wrap past the check) */
        if (!user_ok(x->buf, x->frames * s->frame)) return -C_EFAULT;
        r = pcm_put(a, (const u8 *)x->buf, x->frames);
        if (r == -C_EAGAIN) return chardev_later(d, ctx);                       /* full: waits (or -EAGAIN when it may not) */
        if (r < 0) return r;
        x->result = r;
        return 0;
    }
    case 0x32: {                                                                /* CHANNEL_INFO: where a channel lies in the mapped ring */
        u32 *c = (u32 *)arg;
        if (!s || c[0] >= s->channels) return -C_EINVAL;
        *(i64 *)(c + 2) = 0;                                                    /* offset */
        c[4] = c[0] * 16;                                                       /* first (bits) */
        c[5] = s->channels * 16;                                                /* step (bits) */
        return 0;
    }
    case 0x51: case 0x52: case 0x53: return -C_EINVAL;                          /* reading, non-interleaved */
    case 0x60: case 0x61: return -C_ENOSYS;                                     /* LINK, UNLINK */
    }
    return -C_ENOTTY;
}

/* the mapped ring (offset 0): the stream's own pages. Status and control are not mapped:
   libasound then asks with SYNC_PTR. */
static i64 pcm_mmap_page(CharDev *d, void *ctx, u64 off, u64 *phys, int *cache) {
    AlsaPcm *a = ctx;
    (void)d;
    if (a->id < 0 || off >= SND_RING) return -C_EINVAL;
    *phys = (u64)snd[a->id].ring + off;                                         /* (kernel memory: address = physical) */
    *cache = CD_CACHE_WB;
    return 0;
}

static int pcm_poll(CharDev *d, void *ctx) {
    AlsaPcm *a = ctx;
    SndStream *s = ap_stream(a);
    int st = ap_state(a);
    (void)d;
    if (st == AS_DRAINING) return 0;
    if (!s || (st != AS_PREPARED && st != AS_RUNNING && st != AS_PAUSED)) return 4 | 8;   /* POLLOUT | POLLERR: look at the state */
    return snd_room(s) >= a->avail_min ? 4 : 0;
}

/* --- /dev/snd/controlC0: the card and its devices ---------------------------------- */
static int ctl_open(CharDev *d, int flags, void **ctx) { (void)d; (void)flags; *ctx = 0; return 0; }
static i64 ctl_ioctl(CharDev *d, void *ctx, u64 cmd, u64 arg) {
    u32 nr = (u32)cmd & 0xFFFF, size = (u32)(cmd >> 16) & 0x3FFF;
    (void)d; (void)ctx;
    if ((nr >> 8) != 'U') return -C_ENOTTY;
    if (size && !user_ok(arg, size)) return -C_EFAULT;
    switch (nr & 0xFF) {
    case 0x00: *(i32 *)arg = ALSA_CTL_VERSION; return 0;                       /* PVERSION */
    case 0x01: {                                                                /* CARD_INFO */
        CardInfo *c = (CardInfo *)arg;
        memset(c, 0, sizeof(*c));
        format((char *)c->id, sizeof(c->id), "Colibri");
        format((char *)c->driver, sizeof(c->driver), "Colibri");
        format((char *)c->name, sizeof(c->name), "Colibri");
        format((char *)c->longname, sizeof(c->longname), "Colibri: %s", snd_card_name);
        format((char *)c->mixername, sizeof(c->mixername), "Colibri");
        return 0;
    }
    case 0x10: {                                                                /* ELEM_LIST: no mixer controls (the volume is Colibri's) */
        u32 *l = (u32 *)arg;
        l[2] = l[3] = 0;                                                        /* used, count */
        return 0;
    }
    case 0x16: case 0x32: case 0x42: return 0;                                  /* SUBSCRIBE_EVENTS, PREFER_SUBDEVICE (pcm, rawmidi) */
    case 0x30: {                                                                /* PCM_NEXT_DEVICE: just one, device 0 */
        i32 *dev = (i32 *)arg;
        *dev = *dev < 0 ? 0 : -1;
        return 0;
    }
    case 0x31: {                                                                /* PCM_INFO */
        PcmInfo *i = (PcmInfo *)arg;
        if (i->device != 0 || i->subdevice > 0 || i->stream != 0) return -C_ENOENT;
        pcm_info(i);
        return 0;
    }
    case 0x20: case 0x40: case 0x43: *(i32 *)arg = -1; return 0;                /* hwdep, rawmidi, ump: none */
    case 0xd1: *(i32 *)arg = 0; return 0;                                       /* POWER_STATE: on */
    }
    return -C_ENOTTY;
}
static i64 ctl_read(CharDev *d, void *ctx, u8 *buf, u64 n) { (void)d; (void)ctx; (void)buf; (void)n; return -C_EAGAIN; }   /* no events */
static int ctl_poll(CharDev *d, void *ctx) { (void)d; (void)ctx; return 0; }

static CharDev alsa_ctl_dev = {"snd/controlC0", ALSA_MAJOR, 0, 0, ctl_open, 0, ctl_read, 0, ctl_ioctl, 0, ctl_poll, 0, 0, 0, 0};
static CharDev alsa_pcm_dev = {"snd/pcmC0D0p", ALSA_MAJOR, 16, 0, pcm_open, pcm_close, 0, pcm_write, pcm_ioctl, pcm_mmap_page, pcm_poll, 0, 0, 0, 0};

static void snd_alsa_register(void) {
    static int done;
    if (done) return;
    done = 1;
    chardev_register(&alsa_ctl_dev);
    chardev_register(&alsa_pcm_dev);
}
