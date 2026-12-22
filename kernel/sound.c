/* Colibri OS -- sound: one mixer for every program.

   Every program that plays something gets a stream: a ring of its own samples
   (16-bit, 1 or 2 channels, at its own rate). The sound card's driver (hda.c)
   asks the mixer for the next piece; the mixer takes from every stream that
   plays, brings it to the card's rate (48000 a second, stereo), adds them up and
   puts the volume on top. So all programs sound at once, and the volume and
   "mute" are the same for all of them.

   Three ways in, one mixer below (docs/SYSTEM-LAYER.md):
     Colibri apps     SYS_SOUND opens a stream as a file: write = play, close =
                      play the rest (sdk: c_audio_open / c_audio_write ...)
     Linux programs   /dev/snd/pcmC0D0p and /dev/snd/controlC0, the way Linux
                      sound cards look (ALSA): libasound and everything built on
                      it (apulse's libpulse for Firefox, SDL ...) work unchanged
     the volume       SET_VOLUME / SET_MUTE (Settings, the bar at the top, the
                      "sound" command)

   Who touches what: a stream's ring is filled by system calls (with the kernel
   lock) and emptied by the driver's worker (without it). Each side moves only
   its own counter (wr / rd), so they never wait for each other. Everything
   else the worker reads is set before the stream is marked open.
   tests/host/sound_test.c checks the mixer and alsa.c on the Mac (SOUND_HOST). */
#ifndef SOUND_HOST
#include "kernel.h"
#endif

#define SND_RATE      48000
#define SND_STREAMS   16
#define SND_RING      (128 * 1024)      /* bytes per stream: 680 ms of stereo at 48000 */
#define SND_VOLUME    "system.volume"
#define SND_MUTE      "system.mute"

enum { SS_FREE, SS_OPEN, SS_CLOSING };  /* CLOSING: plays what is left, then the mixer frees it */

typedef struct {
    volatile int state;
    volatile int running;               /* the mixer takes from it */
    u32 rate, channels, frame;          /* frame: bytes per frame */
    i16 *ring;                          /* stays with the slot for its next user */
    u32 size;                           /* frames in the ring (ALSA: the program's buffer size) */
    u64 origin;                         /* frame wr..rd = origin lies at the ring's start (ALSA: since its PREPARE) */
    volatile u64 wr, rd;                /* frames written / taken since the slot was made (only go up) */
    u32 dry;                            /* (mixer) how often it ran out while playing */
    int fed;                            /* (mixer) it had sound at the last piece */
    volatile u64 skip_to;               /* (writer) "throw away what is before this": the mixer moves rd */
    u32 frac;                           /* (mixer) where between two frames it stands, 1/65536 */
} SndStream;

static SndStream snd[SND_STREAMS];
static int snd_volume = -1, snd_muted;  /* -1: not read from the settings yet */
static volatile int snd_card_on;        /* a card plays what the mixer gives */
static volatile u32 snd_lead;           /* frames the card has from the mixer but not played yet (at 48000) */
static char snd_card_name[64], snd_out_name[48], snd_why[96];
static int snd_state = C_SOUND_WAIT;   /* (until the kernel loop has looked: hda.c sound_service) */
static void (*snd_wake)(void);          /* the driver: something new to play */

static void snd_settings(void) {
    if (snd_volume >= 0) return;
    snd_volume = (int)prefs_get_int(SND_VOLUME, 50);
    snd_muted = (int)prefs_get_int(SND_MUTE, 0);
    if (snd_volume < 0 || snd_volume > 100) snd_volume = 50;
}
int sound_volume(void) { snd_settings(); return snd_volume; }
int sound_muted(void) { snd_settings(); return snd_muted; }
void sound_volume_set(int v) {
    snd_settings();
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    if (v == snd_volume) return;
    snd_volume = v;
    prefs_set_int(SND_VOLUME, C_PREF_INT, v);
}
void sound_mute_set(int on) {
    snd_settings();
    if (!!on == snd_muted) return;
    snd_muted = !!on;
    prefs_set_int(SND_MUTE, C_PREF_INT, snd_muted);
}

/* --- The volume keys (USB and PS/2 keyboards) -------------------------------------- */
static int key_dir, key_unsaved;
static u64 key_next, key_shown_until, key_changed;
static void key_step(int dir) {
    snd_settings();
    if (!dir) snd_muted = !snd_muted;
    else {
        int v = snd_volume + dir * 5;
        snd_volume = v < 0 ? 0 : v > 100 ? 100 : v;
        snd_muted = 0;
    }
    key_unsaved = 1;
    key_changed = time_ms();
    key_shown_until = key_changed + 1500;
}
/* dir: 1 louder, -1 quieter, 0 (with held) mute on / off; (0, 0): the key was let go.
   held: louder / quieter repeats while the key is down (USB; PS/2 keyboards repeat by themselves) */
void sound_key(int dir, int held) {
    u64 f = irq_save();                                 /* (also from the USB interrupt) */
    if (dir || held) key_step(dir);
    key_dir = held ? dir : 0;
    key_next = time_ms() + 450;
    irq_restore(f);
}
/* (compositor) the bar on the screen: the volume, -1 = not shown now */
int sound_shown(int *muted) {
    if (time_ms() >= key_shown_until) return -1;
    *muted = snd_muted;
    return snd_volume;
}
static void sound_keys_service(void) {                 /* kernel loop: holding a key, saving the volume */
    u64 now = time_ms();
    if (key_dir && now >= key_next) { key_step(key_dir); key_next = now + 120; }
    if (key_unsaved && now - key_changed > 1500) {      /* (not while somebody still turns it) */
        key_unsaved = 0;
        prefs_set_int(SND_VOLUME, C_PREF_INT, snd_volume);
        prefs_set_int(SND_MUTE, C_PREF_INT, snd_muted);
    }
}

/* --- Streams (system calls, with the kernel lock) ---------------------------------- */
static void snd_kick(void) { if (snd_card_on && snd_wake) snd_wake(); }

/* A new stream (frames: its ring, 0 = as big as it can be): its number, or -error */
static int snd_open(u32 rate, u32 channels, u32 frames) {
    SndStream *s = 0;
    int i;
    if (rate < 4000 || rate > 192000 || channels < 1 || channels > 2) return -C_EINVAL;
    if (!snd_card_on) return -C_ENODEV;
    for (i = 0; i < SND_STREAMS && !s; i++) if (snd[i].state == SS_FREE) s = &snd[i];
    if (!s) return -C_EBUSY;
    if (!s->ring) {
        u64 p = pages_alloc(SND_RING / PAGE_SIZE);
        if (!p) return -C_ENOMEM;
        s->ring = (i16 *)p;
    }
    s->rate = rate;
    s->channels = channels;
    s->frame = 2 * channels;
    s->size = frames && frames <= SND_RING / s->frame ? frames : SND_RING / s->frame;
    s->skip_to = s->rd = s->origin = s->wr;
    s->dry = s->fed = 0;
    s->frac = 0;
    s->running = 0;
    __sync_synchronize();               /* (all of the above before the worker may look) */
    s->state = SS_OPEN;
    return (int)(s - snd);
}
/* frames still to be taken by the mixer */
static u64 snd_waiting(SndStream *s) {
    u64 rd = s->rd, skip = s->skip_to;
    return s->wr - (rd > skip ? rd : skip);
}
static u64 snd_room(SndStream *s) {
    u64 w = snd_waiting(s);
    return w < s->size ? s->size - w : 0;
}
/* frames from the program's memory (checked by the caller): how many were taken (0 = full) */
static u64 snd_write(SndStream *s, const u8 *data, u64 frames) {
    u64 room = snd_room(s), at, first;
    if (!snd_card_on) return frames;                   /* no card (any more): it is gone at once */
    if (frames > room) frames = room;
    at = (s->wr - s->origin) % s->size;
    first = s->size - at;
    if (first > frames) first = frames;
    memcpy((u8 *)s->ring + at * s->frame, data, first * s->frame);
    memcpy(s->ring, data + first * s->frame, (frames - first) * s->frame);
    __sync_synchronize();               /* (the samples before the counter that says they are there) */
    s->wr += frames;
    return frames;
}
static void snd_run(SndStream *s, int on) {
    s->running = on;
    if (on) snd_kick();
}
static void snd_drop(SndStream *s) { s->skip_to = s->wr; }
/* rest: 1 = play what is left first (a Colibri app), 0 = stop now (ALSA) */
static void snd_close(SndStream *s, int rest) {
    if (!rest) snd_drop(s);
    if (!snd_card_on) { s->running = 0; s->state = SS_FREE; return; }   /* (no worker that could still look) */
    s->running = 1;
    s->state = SS_CLOSING;
    snd_kick();
}
/* frames of this stream not heard yet: waiting + what the card holds */
static u64 snd_delay(SndStream *s) { return snd_waiting(s) + (u64)snd_lead * s->rate / SND_RATE; }

/* --- The mixer (the driver's worker, without the kernel lock) ----------------------- */
/* 1 = there is something to play (the card may rest when not) */
int sound_busy(void) {
    for (int i = 0; i < SND_STREAMS; i++) {
        SndStream *s = &snd[i];
        if (s->state != SS_FREE && s->running && snd_waiting(s)) return 1;
    }
    return 0;
}

/* The next frames for the card: stereo, 48000 a second. lead: what the card still has
   from before (for the programs' "delay"). */
/* Programs may send as much sound at once as they like: it must never crackle. Added up it can go past the
   loudest a sample can be; cut off there, that crackles (several test sounds in a row did). So a limiter, as
   every system has one: when the sum gets too loud, the whole mix is turned down at once (within a few
   samples) and back up slowly (about a tenth of a second) -- the sound keeps its shape, only quieter for a
   moment. What still gets past the top while it turns down is bent softly, never cut. */
#define LIMIT_AT    30000                       /* the limiter keeps the mix at or below this */
#define LIMIT_UP    12                          /* back up: 1/4096 of the way each frame (about 0.1 s) */
static i32 limit_gain = 65536;                  /* (mixer) 65536 = full */

static i16 soft_top(i32 v) {                    /* above LIMIT_AT: bent towards the top, never past it */
    const i32 room = 32767 - LIMIT_AT;
    i32 a = v < 0 ? -v : v, y;
    if (a <= LIMIT_AT) return (i16)v;
    y = LIMIT_AT + (i32)((i64)room * (a - LIMIT_AT) / ((a - LIMIT_AT) + room));
    return (i16)(v < 0 ? -y : y);
}

void sound_mix(i16 *out, u32 frames, u32 lead) {
    static i32 sum[2 * 1024];
    int vol = snd_volume < 0 ? 50 : snd_volume;
    i32 gain = snd_muted ? 0 : vol * vol * 65536 / 10000;  /* (squared: half the slider sounds like half) */
    while (frames) {
        u32 n = frames > 1024 ? 1024 : frames, k;
        memset(sum, 0, n * 8);
        for (int i = 0; i < SND_STREAMS; i++) {
            SndStream *s = &snd[i];
            u64 rd, wr;
            u32 step;
            if (s->state == SS_FREE || !s->running) continue;
            rd = s->rd;
            if (rd < s->skip_to) { rd = s->skip_to; s->frac = 0; }
            wr = s->wr;
            __sync_synchronize();       /* (the counter before the samples it covers) */
            step = (u32)(((u64)s->rate << 16) / SND_RATE);
            if (rd >= wr) {                             /* nothing there while it plays: the program is late (or done) */
                if (s->fed && s->state == SS_OPEN) s->dry++;
                s->fed = 0;
                s->rd = rd;
                if (s->state == SS_CLOSING) { s->running = 0; s->state = SS_FREE; }
                continue;
            }
            for (k = 0; k < n && rd < wr; k++) {
                const i16 *a = s->ring + (rd - s->origin) % s->size * s->channels;
                const i16 *b = rd + 1 < wr ? s->ring + (rd + 1 - s->origin) % s->size * s->channels : a;
                i32 f = (i32)(s->frac >> 1), l, r;          /* (15 bits, so the products fit) */
                l = a[0] + ((b[0] - a[0]) * f >> 15);
                r = s->channels == 2 ? a[1] + ((b[1] - a[1]) * f >> 15) : l;
                sum[2 * k] += l;
                sum[2 * k + 1] += r;
                s->frac += step;
                rd += s->frac >> 16;
                s->frac &= 0xFFFF;
            }
            s->rd = rd;
            if (k < n && s->state == SS_OPEN) s->dry++;                /* (ran out in the middle of a piece) */
            s->fed = k == n;
            if (s->state == SS_CLOSING && rd >= wr) { s->running = 0; s->state = SS_FREE; }
        }
        for (k = 0; k < 2 * n; k += 2) {
            i32 l = (i32)(((i64)sum[k] * gain) >> 16), r = (i32)(((i64)sum[k + 1] * gain) >> 16);
            i32 peak = l < 0 ? -l : l, pr = r < 0 ? -r : r;
            if (pr > peak) peak = pr;
            if ((i32)(((i64)peak * limit_gain) >> 16) > LIMIT_AT) {     /* too loud: down, quickly */
                i32 want = (i32)((i64)LIMIT_AT * 65536 / peak);
                limit_gain -= (limit_gain - want + 3) >> 2;
            } else if (limit_gain < 65536) {                            /* back up, slowly */
                limit_gain += ((65536 - limit_gain) >> LIMIT_UP) + 1;
                if (limit_gain > 65536) limit_gain = 65536;
            }
            out[k] = soft_top((i32)(((i64)l * limit_gain) >> 16));
            out[k + 1] = soft_top((i32)(((i64)r * limit_gain) >> 16));
        }
        out += 2 * n;
        frames -= n;
    }
    snd_lead = lead;
}

/* --- The card (its driver) ---------------------------------------------------------- */
static void snd_alsa_register(void);                  /* alsa.c */
/* (with the kernel lock) a card plays from now on. wake: call it when there is something new */
void sound_card_ready(const char *card, const char *out, void (*wake)(void)) {
    snd_settings();
    format(snd_card_name, sizeof(snd_card_name), "%s", card);
    format(snd_out_name, sizeof(snd_out_name), "%s", out);
    snd_why[0] = 0;
    snd_wake = wake;
    snd_state = C_SOUND_WORKS;
    snd_card_on = 1;
    snd_alsa_register();
    klog("Sound: %s plays (%s), volume %d %%%s", card, out, snd_volume, snd_muted ? ", muted" : "");
}
void sound_card_output(const char *out) { format(snd_out_name, sizeof(snd_out_name), "%s", out); }
/* (with the kernel lock) the card stopped for good; its worker no longer runs */
void sound_card_gone(const char *why) {
    snd_card_on = 0;
    snd_wake = 0;
    snd_lead = 0;
    snd_state = C_SOUND_FAILED;
    format(snd_why, sizeof(snd_why), "%s", why);
    for (int i = 0; i < SND_STREAMS; i++)
        if (snd[i].state == SS_CLOSING) { snd[i].running = 0; snd[i].state = SS_FREE; }
    klog("Sound: %s", why);
}
void sound_card_none(int starting, const char *why) {
    snd_state = starting ? C_SOUND_WAIT : C_SOUND_NONE;
    format(snd_why, sizeof(snd_why), "%s", why ? why : "");
}

/* --- Colibri apps: SYS_SOUND -------------------------------------------------------- */
/* An app's stream is a file without a name: write plays (whole frames; full -> -EAGAIN, the
   call waits), close plays the rest first. */
static int snd_app_id(void *ctx) { return (int)(u64)ctx - 1; }
static void snd_app_close(CharDev *d, void *ctx) { (void)d; snd_close(&snd[snd_app_id(ctx)], 1); }
static i64 snd_app_write(CharDev *d, void *ctx, const u8 *buf, u64 n) {
    SndStream *s = &snd[snd_app_id(ctx)];
    u64 frames = n / s->frame, took;
    (void)d;
    if (!frames) return n ? -C_EINVAL : 0;
    took = snd_write(s, buf, frames);
    if (!took) return -C_EAGAIN;
    if (!s->running) snd_run(s, 1);
    else snd_kick();
    return (i64)(took * s->frame);
}
static int snd_app_poll(CharDev *d, void *ctx) { (void)d; return snd_room(&snd[snd_app_id(ctx)]) ? 4 : 0; }
static CharDev snd_app_dev = {"sound", 0, 0, 0, 0, snd_app_close, 0, snd_app_write, 0, 0, snd_app_poll, 0, 0, 0, 0};

static SndStream *snd_app_fd(int fd) {
    OpenFile *o = fd_get(fd);
    if (!o || !o->chr || chardev_of(o->chr) != &snd_app_dev) return 0;
    return &snd[snd_app_id(o->chr->ctx)];
}

i64 sound_syscall(u64 what, u64 a, u64 b) {
    SndStream *s;
    switch (what) {
    case C_SOUND_INFO: {
        CSoundInfo *i = (CSoundInfo *)a;
        if (!user_ok(a, sizeof(CSoundInfo))) return -C_EFAULT;
        snd_settings();
        memset(i, 0, sizeof(*i));
        i->state = snd_state;
        i->volume = snd_volume;
        i->muted = snd_muted;
        for (int k = 0; k < SND_STREAMS; k++) if (snd[k].state != SS_FREE && snd[k].running && snd_waiting(&snd[k])) i->playing++;
        format(i->card, sizeof(i->card), "%s", snd_card_name);
        format(i->output, sizeof(i->output), "%s", snd_out_name);
        format(i->why, sizeof(i->why), "%s", snd_why);
        return 0;
    }
    case C_SOUND_OPEN: {
        int fd, id;
        for (fd = 0; fd < MAX_FILES && current->files[fd].used; fd++) {}
        if (fd == MAX_FILES) return -C_EMFILE;
        if ((id = snd_open((u32)a, (u32)b, 0)) < 0) return id;
        memset(&current->files[fd], 0, sizeof(OpenFile));
        current->files[fd].chr = chardev_open_nameless(&snd_app_dev, (void *)(u64)(id + 1));
        if (!current->files[fd].chr) { snd[id].state = SS_FREE; return -C_ENFILE; }
        current->files[fd].used = 1;
        current->files[fd].flags = C_O_WRONLY;
        return fd;
    }
    case C_SOUND_ROOM: return (s = snd_app_fd((int)a)) ? (i64)snd_room(s) : -C_EBADF;
    case C_SOUND_WAITING: return (s = snd_app_fd((int)a)) ? (i64)snd_delay(s) : -C_EBADF;
    case C_SOUND_PAUSE:
        if (!(s = snd_app_fd((int)a))) return -C_EBADF;
        snd_run(s, !b);
        return 0;
    case C_SOUND_STOP:
        if (!(s = snd_app_fd((int)a))) return -C_EBADF;
        snd_drop(s);
        return 0;
    case C_SOUND_OUTPUTS:
        if (b < 1 || b > 4096 || !user_ok(a, b)) return -C_EFAULT;
        return hda_outputs((char *)a, (int)b);
    case C_SOUND_PICKED: {
        char t[64];
        if (b < 1 || b > 4096 || !user_ok(a, b)) return -C_EFAULT;
        if (prefs_get("sound.output", 0, t, sizeof(t)) < 0) t[0] = 0;     /* (a text: ends with 0) */
        format((char *)a, (int)b, "%s", t);
        return 0;
    }
    case C_SOUND_PICK: {
        char t[64];
        if (!user_string(a, t, sizeof(t))) return -C_EFAULT;
        prefs_set("sound.output", C_PREF_TEXT, t, (int)strlen(t));
        hda_pick(t);
        klog("Sound: %s", t[0] ? t : "the output is picked by itself");
        return 0;
    }
    }
    return -C_EINVAL;
}
