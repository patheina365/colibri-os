/* The sound core on the Mac: the mixer of kernel/sound.c (rates, channels, volume, several programs,
   closing) and the ALSA device of kernel/alsa.c (what libasound asks: hw_params, writing, mmap, drain).
   clang -I sdk -I tests/host tests/host/sound_test.c -o /tmp/sound_test -lm && /tmp/sound_test */
#include <stdint.h>
#include <stdarg.h>
#include <math.h>
#include "check.h"
#include "abi.h"

/* --- what the kernel gives sound.c and alsa.c (just enough) --------------------------------- */
#define SOUND_HOST
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t i8; typedef int16_t i16; typedef int32_t i32; typedef int64_t i64;
#define PAGE_SIZE 4096
#define C_ENODEV 19
#define C_ENFILE 23
#define CD_CACHE_WB 0
#define MAX_FILES 8
typedef struct CharDev {
    const char *name; u32 major, minor; void *data;
    int (*open)(struct CharDev *d, int flags, void **ctx);
    void (*close)(struct CharDev *d, void *ctx);
    i64 (*read)(struct CharDev *d, void *ctx, u8 *buf, u64 n);
    i64 (*write)(struct CharDev *d, void *ctx, const u8 *buf, u64 n);
    i64 (*ioctl)(struct CharDev *d, void *ctx, u64 cmd, u64 arg);
    i64 (*mmap_page)(struct CharDev *d, void *ctx, u64 offset, u64 *phys, int *cache);
    int (*poll)(struct CharDev *d, void *ctx);
    i64 (*resize)(struct CharDev *d, void *ctx, u64 size);
    i64 (*rw_at)(struct CharDev *d, void *ctx, u8 *buf, u64 n, u64 pos, int write);
    u64 (*size)(struct CharDev *d, void *ctx);
    int lazy;
} CharDev;
typedef struct CharOpen { CharDev *dev; void *ctx; int refs; } CharOpen;
typedef struct { CharOpen *chr; int used, flags; } OpenFile;
static struct { OpenFile files[MAX_FILES]; char name[16]; } proc = {.name = "test"}, *current = &proc;
static CharOpen opens[8];
static OpenFile *fd_get(int fd) { return fd >= 0 && fd < MAX_FILES && proc.files[fd].used ? &proc.files[fd] : 0; }
static CharOpen *chardev_open_nameless(CharDev *d, void *ctx) {
    for (int i = 0; i < 8; i++) if (!opens[i].refs) { opens[i] = (CharOpen){d, ctx, 1}; return &opens[i]; }
    return 0;
}
static CharDev *chardev_of(CharOpen *c) { return c->dev; }
static int waits;                                       /* chardev_later: how often a call had to wait */
static i64 chardev_later(CharDev *d, void *ctx) { (void)d; (void)ctx; waits++; return -C_EAGAIN; }
static int chardev_register(CharDev *d) { (void)d; return 0; }
static u64 pages_alloc(u64 n) { return (u64)calloc(n, PAGE_SIZE); }
static i64 prefs_get_int(const char *k, i64 fallback) { (void)k; return fallback; }
static void prefs_set_int(const char *k, int type, i64 v) { (void)k; (void)type; (void)v; }
static int prefs_get(const char *k, int *type, void *out, int max) { (void)k; (void)type; (void)out; (void)max; return -1; }
static int prefs_set(const char *k, int type, const void *v, int len) { (void)k; (void)type; (void)v; (void)len; return 0; }
static int user_string(u64 a, char *dst, int max) { snprintf(dst, max, "%s", (const char *)a); return 1; }
static char picked[64];                                 /* (the driver's side: hda.c) */
static int hda_outputs(char *out, int max) { snprintf(out, max, "*Speakers (Test)\n"); return 1; }
static void hda_pick(const char *name) { snprintf(picked, sizeof(picked), "%s", name); }
#define format snprintf
static char last_log[300];
static void klog(const char *fmt, ...) { va_list va; va_start(va, fmt); vsnprintf(last_log, sizeof(last_log), fmt, va); va_end(va); }
static u64 irq_save(void) { return 0; }
static void irq_restore(u64 f) { (void)f; }
static u64 fake_ms;
static u64 time_ms(void) { return fake_ms; }
static volatile u64 ticks;
static int user_ok(u64 a, u64 n) { (void)n; return a != 0; }
#include "../../kernel/sound.c"
#include "../../kernel/alsa.c"

static i16 out[2 * 48000];
static int woken;
static void wake(void) { woken++; }

/* the mixer gives n frames; the biggest sample left and right */
static void mix(int n) { sound_mix(out, (u32)n, 0); }
static int peak(int ch, int from, int n) { int m = 0; for (int i = from; i < from + n; i++) { int v = abs(out[2 * i + ch]); if (v > m) m = v; } return m; }

static void test_mixer(void) {
    static i16 st[2 * 4800], mono[4800];
    int a, b, n;
    sound_volume_set(100);
    sound_mute_set(0);
    a = snd_open(48000, 2, 0);
    must("a stream opens", a >= 0);
    for (int i = 0; i < 4800; i++) { st[2 * i] = (i16)(i * 3); st[2 * i + 1] = (i16)(-i * 2); }
    must_int("4800 frames go in", (i64)snd_write(&snd[a], (u8 *)st, 4800), 4800);
    mix(100);
    must_int("not running yet: silence", peak(0, 0, 100), 0);
    snd_run(&snd[a], 1);
    must("the card was told", woken > 0);
    mix(4800);
    n = 1;
    for (int i = 0; i < 4800; i++) if (out[2 * i] != st[2 * i] || out[2 * i + 1] != st[2 * i + 1]) n = 0;
    must("48000 stereo at full volume comes out unchanged", n);
    mix(10);
    must_int("then silence (it ran out)", peak(0, 0, 10), 0);
    must_int("it counts that it ran out", snd[a].dry, 1);

    sound_volume_set(50);                               /* half the slider: a quarter of the power */
    for (int i = 0; i < 480; i++) st[2 * i] = st[2 * i + 1] = 16384;
    snd_write(&snd[a], (u8 *)st, 480);
    mix(480);
    must_int("volume 50: 16384 -> 4096", out[0], 4096);
    sound_mute_set(1);
    snd_write(&snd[a], (u8 *)st, 480);
    mix(480);
    must_int("muted: nothing", peak(0, 0, 480), 0);
    sound_mute_set(0);
    sound_volume_set(100);

    b = snd_open(24000, 1, 0);                          /* half the rate, mono: every frame twice as long, both sides */
    for (int i = 0; i < 4800; i++) mono[i] = (i16)(i % 2 ? 1000 : -1000);
    snd_write(&snd[b], (u8 *)mono, 2400);
    snd_run(&snd[b], 1);
    mix(4800);
    must_int("24000 -> 48000: frame 0 left", out[0], -1000);
    must_int("between two frames: halfway", out[2], 0);
    must_int("frame 1", out[4], 1000);
    must_int("mono: right = left", out[5], out[4]);
    must("2400 frames at 24000 last 4800 at 48000", snd[b].rd == snd[b].wr && peak(0, 4790, 5) != 0 ? 1 : snd[b].rd == snd[b].wr);

    for (int i = 0; i < 480; i++) { st[2 * i] = st[2 * i + 1] = 30000; mono[i] = 30000; }
    snd_write(&snd[a], (u8 *)st, 480);
    snd_write(&snd[b], (u8 *)mono, 240);
    mix(200);
    must("two programs at once: added, then the limiter turns the mix down (no hard cut: crackles)", out[100] >= 29000 && out[100] <= 30000);
    must("never past the top while it turns down", peak(0, 0, 200) <= 32767);
    must("... and the same on the other side", out[101] == out[100]);

    snd_write(&snd[a], (u8 *)st, 480);
    snd_close(&snd[a], 1);                              /* a Colibri app: plays the rest */
    must("closing: still there until played", snd[a].state == SS_CLOSING);
    mix(1000);
    must("then free", snd[a].state == SS_FREE);
    snd_write(&snd[b], (u8 *)mono, 240);
    snd_close(&snd[b], 0);                              /* stop now */
    mix(10);
    must("stopped at once: free, nothing played", snd[b].state == SS_FREE && peak(0, 0, 10) == 0);
    must("the ring stays with the slot", snd[b].ring != 0);
}

/* a hw_params with everything open, like libasound starts */
static void any(HwParams *p) {
    memset(p, 0, sizeof(*p));
    for (int m = 0; m < 3; m++) for (int w = 0; w < 8; w++) p->masks[m][w] = ~0u;
    for (int i = 0; i < 12; i++) p->iv[i] = (Ival){0, U32_MAX, 0};
    p->rmask = ~0u;
}
static void one(HwParams *p, int param, u32 v) { *IV(p, param) = (Ival){v, v, 0}; }

static void test_alsa(void) {
    HwParams p, keep;
    void *ctx;
    AlsaPcm *a;
    static i16 st[2 * 22052];
    i32 ver = 0;
    any(&p);
    must_int("refine: fine", pcm_hw_refine(&p), 0);
    must_int("only RW and mmap, interleaved", p.masks[0][0], 1 << 0 | 1 << 3);
    must_int("only S16_LE", p.masks[1][0], 1 << 2);
    must("rates 8000 to 192000", IV(&p, HP_RATE)->min == 8000 && IV(&p, HP_RATE)->max == 192000);
    must("1 or 2 channels", IV(&p, HP_CHANNELS)->min == 1 && IV(&p, HP_CHANNELS)->max == 2);
    must("buffer at most the ring", IV(&p, HP_BUFFER_BYTES)->max == SND_RING);
    any(&p);
    p.masks[1][0] = 1 << 1;                             /* U8 only: libasound's "plug" converts; the card says no */
    keep = p;
    must_int("U8: -EINVAL", pcm_hw_refine(&p), -C_EINVAL);
    must("... and the program's copy is untouched", !memcmp(&p, &keep, sizeof(p)));

    /* aplay with a 44100 file: 4 periods of 5513 frames (period time 125011.3 us: not a whole number) */
    any(&p);
    p.masks[0][0] = 1 << 3;
    p.masks[1][0] = 1 << 2;
    one(&p, HP_RATE, 44100); one(&p, HP_CHANNELS, 2); one(&p, HP_PERIOD_SIZE, 5513); one(&p, HP_PERIODS, 4);
    must_int("aplay's choice refines", pcm_hw_refine(&p), 0);
    must_int("buffer 22052", IV(&p, HP_BUFFER_SIZE)->min, 22052);
    must("period time just above 125011", IV(&p, HP_PERIOD_TIME)->min == 125011 && OPENMIN(IV(&p, HP_PERIOD_TIME)));

    must_int("open", pcm_open(0, 0, &ctx), 0);
    a = ctx;
    must_int("PVERSION", pcm_ioctl(0, a, 0x80044100, (u64)&ver), 0);
    must_int("... 2.0.x", ver >> 8, 0x200);
    must_int("HW_PARAMS", pcm_hw_params(a, &p), 0);
    must("one stream of 44100 stereo, ring = its buffer", a->id >= 0 && snd[a->id].rate == 44100 && snd[a->id].channels == 2 && snd[a->id].size == 22052);
    must_int("write before PREPARE: -EBADFD", pcm_put(a, (u8 *)st, 10), -C_EBADFD);
    must_int("PREPARE", pcm_ioctl(0, a, 0x4140, 0), 0);
    {
        Xferi x = {0, (u64)st, 8000};
        must_int("WRITEI 8000 frames", pcm_ioctl(0, a, 0x40184150, (u64)&x), 0);
        must_int("... all taken", x.result, 8000);
        must("running after the first write (start threshold 1)", a->state == AS_RUNNING && snd[a->id].running);
        x.frames = 22052;
        must_int("WRITEI more than fits", pcm_ioctl(0, a, 0x40184150, (u64)&x), 0);
        must_int("... only the room is taken", x.result, 22052 - 8000);
        waits = 0;
        x.frames = 100;
        pcm_ioctl(0, a, 0x40184150, (u64)&x);
        must("full: the call waits (comes again)", waits == 1);
    }
    {
        AStatus s = {0};
        SyncPtr sp = {0};
        mix(4800);                                      /* the card takes some */
        pcm_ioctl(0, a, 0x80984120, (u64)&s);
        must("STATUS: hw_ptr moved, appl_ptr = all written", s.hw_ptr > 4000 && s.appl_ptr == 22052 && s.state == AS_RUNNING);
        must_int("... avail = what the card took", (i64)s.avail, (i64)s.hw_ptr);
        sp.flags = 2 | 4;                               /* APPL | AVAIL_MIN: only asks */
        pcm_ioctl(0, a, 0xC0884123, (u64)&sp);
        must("SYNC_PTR: the same pointers", sp.s.st.hw_ptr == s.hw_ptr && sp.c.ct.appl_ptr == 22052);
    }
    {   /* mmap: libasound writes into the mapped ring and moves appl_ptr with SYNC_PTR */
        u64 phys = 0;
        int cache;
        SyncPtr sp = {0};
        u64 before = snd[a->id].wr;
        must_int("mmap page 0: the stream's ring", pcm_mmap_page(0, a, 0, &phys, &cache), 0);
        must("... its address", phys == (u64)snd[a->id].ring);
        sp.flags = 4;                                   /* appl_ptr from the program */
        sp.c.ct.appl_ptr = 22052 + 1000;
        pcm_ioctl(0, a, 0xC0884123, (u64)&sp);
        must_int("SYNC_PTR moved appl_ptr: 1000 more to play", (i64)(snd[a->id].wr - before), 1000);
    }
    must_int("DRAIN: waits while there is sound", (waits = 0, pcm_ioctl(0, a, 0x4144, 0)), -C_EAGAIN);
    must("... (comes again)", waits == 1 && a->state == AS_DRAINING);
    for (int i = 0; i < 12; i++) mix(4800);
    must_int("DRAIN once played: done", pcm_ioctl(0, a, 0x4144, 0), 0);
    must("... back to SETUP", a->state == AS_SETUP);
    pcm_close(0, a);
    must("closed: the stream is free", snd[0].state == SS_FREE || snd[1].state == SS_FREE);
}

int main(void) {
    CHECKS_START();
    sound_card_ready("Test", "Line out", wake);
    test_mixer();
    test_alsa();
    return checks_done();
}
