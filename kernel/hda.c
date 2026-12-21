/* Colibri OS -- HD Audio: the sound chip of almost every PC (Intel High Definition Audio).

   Two parts work together: the controller in the PC (Intel, AMD, Nvidia ... all
   the same registers) and a codec on its link (e.g. Realtek ALC897), which turns
   numbers into sound for the speakers and the headphone jack. The codec is a
   small graph of "widgets": a converter (DAC) -> mixers / selectors -> a pin (the
   jack). The driver asks the codec for its graph, finds the way from a converter
   to each speaker, headphone and line-out pin, and switches that way on.

   Playing: one ring of 8 pieces in memory that the controller plays round and
   round (48000 frames a second, 16-bit stereo). The worker stays about 60 ms
   ahead of the controller's position and fills the ring from the mixer
   (sound.c). When nothing plays for a while it stops the ring and sleeps until
   a program plays again.

   The worker runs like the other drivers (module.c): on a core of its own,
   without the kernel lock, with the safety net (a crash stops only the sound)
   and the shared hang watchdog (no sign for HD_HANG_MS: stopped, the rest of
   Colibri goes on). No interrupts: the worker looks at the position itself.

   Several controllers (the board's and the graphics card's for HDMI): at the start
   all of them are looked through and every output is noted (hda_outputs: Settings >
   Sound, "sound outputs"). The one the person picked plays ("sound.output"); without
   a pick: USB audio first, then a speaker, headphone or line-out pin, then HDMI. A new pick takes effect at once (hd_repick: the ring stops, the
   other controller or pin starts). */
#include "kernel.h"

#define HD_MAX         4
#define HD_STACK_PAGES 16
#define HD_HANG_MS     10000
#define HD_PIECES      8                        /* the ring: 8 pieces of 4 KB */
#define HD_FRAMES      (HD_PIECES * PAGE_SIZE / 4)
#define HD_LEAD        2880                     /* frames kept ahead of the controller: 60 ms */
#define HD_NODES       128
#define HD_OUTS        4
#define HD_TAG         1                        /* the stream's number on the link */

/* registers */
#define GCAP 0x00
#define GCTL 0x08
#define STATESTS 0x0E
#define CORBLBASE 0x40
#define CORBUBASE 0x44
#define CORBWP 0x48
#define CORBRP 0x4A
#define CORBCTL 0x4C
#define CORBSIZE 0x4E
#define RIRBLBASE 0x50
#define RIRBUBASE 0x54
#define RIRBWP 0x58
#define RINTCNT 0x5A
#define RIRBCTL 0x5C
#define RIRBSTS 0x5D
#define RIRBSIZE 0x5E
#define ICOI 0x60
#define ICII 0x64
#define ICIS 0x68
/* a stream's registers (from its start) */
#define SD_CTL 0x00
#define SD_STS 0x03
#define SD_LPIB 0x04
#define SD_CBL 0x08
#define SD_LVI 0x0C
#define SD_FMT 0x12
#define SD_BDPL 0x18
#define SD_BDPU 0x1C
#define HD_FORMAT 0x0011                        /* PCM, 48000, 16 bits, 2 channels */

/* the controllers found at the start (hardware.c) */
static struct { u8 bus, dev, fn; u16 vendor, device; int state; } hd_ctl[HD_MAX];
enum { HDC_FOUND, HDC_PLAYS, HDC_UNUSED, HDC_FAILED };
static int hd_n;

/* the one at work */
static volatile u8 *hd_regs;
static volatile u8 *hd_sd;
static u32 *hd_corb;
static volatile u64 *hd_rirb;
static u32 hd_cmds, hd_rp;                      /* entries in CORB/RIRB; where RIRB was read up to */
static int hd_immediate;                        /* 1 = the single-command registers instead of the rings */
static u32 *hd_bdl;
static i16 *hd_buf;
static int hd_cad, hd_afg;
static ModuleRun hd_run;
static struct Thread *hd_worker;
static u8 *hd_stack;
static char hd_why[96];
static int hd_failed;

typedef struct { u32 caps, pincaps, config; u8 type, nconn, conn[16]; } HdNode;
static HdNode hd_node[HD_NODES];
static int hd_first, hd_count;
typedef struct { u8 pin, kind, len, path[6], sel[6]; } HdOut;   /* kind: 0 line out, 1 speaker, 2 headphones, 3 digital */
static HdOut hd_out[HD_OUTS];
static int hd_outs, hd_hp_now = -1;

/* every output of every controller, noted at the start (hd_survey) */
#define HD_CHOICES 16
typedef struct { char name[64]; u8 ctl, pin, kind; } HdChoice;
static HdChoice hd_choice[HD_CHOICES];
static int hd_choice_n, hd_surveying, hd_playing = -1;
static char hd_pick[64];                                /* the picked one's name ("" = by itself), sound.c keeps it */
static volatile int hd_repick;

static u8 rd8(u32 r) { return hd_regs[r]; }
static u16 rd16(u32 r) { return *(volatile u16 *)(hd_regs + r); }
static u32 rd32(u32 r) { return *(volatile u32 *)(hd_regs + r); }
static void wr8(u32 r, u8 v) { hd_regs[r] = v; }
static void wr16(u32 r, u16 v) { *(volatile u16 *)(hd_regs + r) = v; }
static void wr32(u32 r, u32 v) { *(volatile u32 *)(hd_regs + r) = v; }
/* (the controller may not look into the processor's caches: everything it reads goes to memory first) */
static void hd_flush(const void *p, u64 n) {
    for (u64 a = (u64)p & ~63ull; a < (u64)p + n; a += 64) __asm__ volatile("clflush (%0)" :: "r"(a) : "memory");
    __asm__ volatile("mfence" ::: "memory");
}
/* wait until (reg & mask) == want, at most ms; 1 = it came */
static int hd_until(u32 reg, int size, u32 mask, u32 want, u64 ms) {
    u64 end = module_time_ns() + ms * 1000000;
    do {
        u32 v = size == 1 ? rd8(reg) : size == 2 ? rd16(reg) : rd32(reg);
        if ((v & mask) == want) return 1;
        __asm__ volatile("pause");
    } while (module_time_ns() < end);
    return 0;
}
static void hd_say(const char *fmt, u64 a, u64 b) {
    u64 f = irq_save();
    klog(fmt, a, b);
    irq_restore(f);
}

/* --- Talking to the codec: a command, its answer -------------------------------------- */
static int hd_send(u32 v, u32 *answer) {
    if (hd_immediate) {
        if (!hd_until(ICIS, 2, 1, 0, 10)) return -1;
        wr16(ICIS, 2);                                  /* (the old answer away) */
        wr32(ICOI, v);
        wr16(ICIS, 1);
        if (!hd_until(ICIS, 2, 3, 2, 50)) return -1;
        *answer = rd32(ICII);
        return 0;
    }
    {
        u32 wp = (rd16(CORBWP) + 1) % hd_cmds;
        u64 end = module_time_ns() + 100000000ull;
        hd_corb[wp] = v;
        hd_flush(&hd_corb[wp], 4);
        wr16(CORBWP, (u16)wp);
        for (;;) {
            while ((rd16(RIRBWP) & 0xFF) != hd_rp) {
                u64 e;
                hd_rp = (hd_rp + 1) % hd_cmds;
                hd_flush((const void *)&hd_rirb[hd_rp], 8);
                e = hd_rirb[hd_rp];
                wr8(RIRBSTS, 5);                        /* (seen: some chips stop answering until it is cleared) */
                if (e & (1ull << 36)) continue;         /* the codec says something by itself (a jack): not the answer */
                *answer = (u32)e;
                return 0;
            }
            if (module_time_ns() > end) return -1;
            __asm__ volatile("pause");
        }
    }
}
/* verb: 12 bits with 8 bits of payload, or 4 bits (2, 3: format, amplifier) with 16 */
static int hd_silent;                           /* commands in a row without an answer: the codec is not there */
static u32 hd_verb(int nid, u32 verb, u32 payload) {
    u32 v = (u32)hd_cad << 28 | (u32)nid << 20 | (verb > 0xF ? verb << 8 | (payload & 0xFF) : verb << 16 | (payload & 0xFFFF)), a = 0;
    if (hd_silent >= 3 || hd_send(v, &a) < 0) {
        if (hd_silent++ < 3) hd_say("Sound: the codec did not answer (command %x)", v, 0);
        return 0xFFFFFFFF;
    }
    hd_silent = 0;
    module_alive();                                     /* (it answered: the driver is not stuck) */
    return a;
}
static u32 hd_param(int nid, int p) { return hd_verb(nid, 0xF00, (u32)p); }

/* --- The controller ------------------------------------------------------------------ */
static const char *hd_reset(void) {
    wr8(CORBCTL, 0);
    wr8(RIRBCTL, 0);
    wr32(GCTL, rd32(GCTL) & ~1u);
    if (!hd_until(GCTL, 4, 1, 0, 100)) return "the sound chip does not reset";
    worker_sleep(1);
    wr32(GCTL, rd32(GCTL) | 1);
    if (!hd_until(GCTL, 4, 1, 1, 100)) return "the sound chip does not come out of reset";
    worker_sleep(20);                                   /* (the codecs say they are there) */
    if (!rd16(STATESTS)) worker_sleep(80);
    return rd16(STATESTS) ? 0 : "no codec on the sound chip";
}
static int hd_ring_size(u32 reg) {                      /* the biggest the ring may be: entries */
    u8 cap = rd8(reg) >> 4;
    int code = cap & 4 ? 2 : cap & 2 ? 1 : 0;
    wr8(reg, (u8)((rd8(reg) & ~3) | code));
    return code == 2 ? 256 : code == 1 ? 16 : 2;
}
static void hd_rings(u64 page) {
    hd_corb = (u32 *)page;
    hd_rirb = (volatile u64 *)(page + 2048);
    hd_cmds = (u32)hd_ring_size(CORBSIZE);
    hd_ring_size(RIRBSIZE);
    wr32(CORBLBASE, (u32)page); wr32(CORBUBASE, (u32)(page >> 32));
    wr16(CORBRP, 0x8000);                               /* read pointer back to 0 */
    hd_until(CORBRP, 2, 0x8000, 0x8000, 10);
    wr16(CORBRP, 0);
    hd_until(CORBRP, 2, 0x8000, 0, 10);
    wr16(CORBWP, 0);
    wr32(RIRBLBASE, (u32)(page + 2048)); wr32(RIRBUBASE, (u32)((page + 2048) >> 32));
    wr16(RIRBWP, 0x8000);
    wr16(RINTCNT, 0xFF);
    wr8(RIRBSTS, 5);
    hd_rp = 0;
    wr8(RIRBCTL, 2);                                    /* answers: DMA on, no interrupt */
    wr8(CORBCTL, 2);
}

/* --- The codec's graph: from each speaker / headphone / line-out pin to a converter ---- */
static HdNode *hd_get(int nid) { return nid >= hd_first && nid < hd_first + hd_count ? &hd_node[nid - hd_first] : 0; }

static void hd_conns(int nid, HdNode *n) {
    u32 len = hd_param(nid, 0x0E), longform = len & 0x80, k = 0;
    int prev = -1;
    len &= 0x7F;
    for (u32 i = 0; i < len && n->nconn < 16; i++) {
        u32 e, per = longform ? 2 : 4;
        int id, range;
        if (i % per == 0) k = hd_verb(nid, 0xF02, i);
        e = longform ? (k >> (16 * (i % 2))) & 0xFFFF : (k >> (8 * (i % 4))) & 0xFF;
        range = longform ? (e & 0x8000) != 0 : (e & 0x80) != 0;
        id = (int)(e & (longform ? 0x7FFF : 0x7F));
        if (range && prev >= 0) for (int r = prev + 1; r <= id && n->nconn < 16; r++) n->conn[n->nconn++] = (u8)r;
        else n->conn[n->nconn++] = (u8)id;
        prev = id;
    }
}
static int hd_path(HdOut *o, int nid, int depth) {
    HdNode *n = hd_get(nid);
    if (!n || depth >= 6) return 0;
    o->path[depth] = (u8)nid;
    if (n->type == 0) { o->len = (u8)(depth + 1); return 1; }        /* a converter (DAC): the way is found */
    if (n->type != 4 && n->type != 2 && n->type != 3) return 0;      /* only through pins, mixers and selectors */
    for (int i = 0; i < n->nconn; i++)
        if (hd_path(o, n->conn[i], depth + 1)) { o->sel[depth] = (u8)i; return 1; }
    return 0;
}
/* read the codec at hd_cad; the outputs found -> hd_out. digital: 1 = also HDMI / DisplayPort */
static int hd_codec(int digital) {
    u32 sub = hd_param(0, 0x04);
    hd_afg = 0;
    for (u32 fg = (sub >> 16) & 0xFF, end = fg + (sub & 0xFF); fg < end; fg++)
        if ((hd_param((int)fg, 0x05) & 0xFF) == 1) { hd_afg = (int)fg; break; }
    if (!hd_afg) return 0;
    hd_verb(hd_afg, 0x705, 0);                          /* power on */
    sub = hd_param(hd_afg, 0x04);
    if (hd_silent) return 0;
    hd_first = (sub >> 16) & 0xFF;
    hd_count = (int)(sub & 0xFF) > HD_NODES ? HD_NODES : (int)(sub & 0xFF);
    hd_outs = 0;
    for (int i = 0; i < hd_count; i++) {
        HdNode *n = &hd_node[i];
        int nid = hd_first + i;
        memset(n, 0, sizeof(*n));
        n->caps = hd_param(nid, 0x09);
        n->type = (u8)((n->caps >> 20) & 0xF);
        if (n->type == 4) { n->pincaps = hd_param(nid, 0x0C); n->config = hd_verb(nid, 0xF1C, 0); }
        if (n->caps & (1u << 8)) hd_conns(nid, n);
    }
    for (int i = 0; i < hd_count && hd_outs < HD_OUTS; i++) {
        HdNode *n = &hd_node[i];
        u32 dev = (n->config >> 20) & 0xF;
        int kind;
        if (n->type != 4 || !(n->pincaps & (1u << 4)) || (n->config >> 30) == 1) continue;   /* no output, or not connected */
        if (dev <= 2) kind = (int)dev;
        else if ((dev == 4 || dev == 5) && digital) kind = 3;
        else continue;
        memset(&hd_out[hd_outs], 0, sizeof(HdOut));
        hd_out[hd_outs].pin = (u8)(hd_first + i);
        hd_out[hd_outs].kind = (u8)kind;
        if (hd_path(&hd_out[hd_outs], hd_first + i, 0)) hd_outs++;
    }
    return hd_outs;
}

static void hd_amp(int nid, HdNode *n, int input, int index, int on) {
    u32 caps = n->caps, amp;
    if (!(caps & (input ? 2u : 4u))) return;
    amp = hd_param(caps & 8 ? nid : hd_afg, input ? 0x0D : 0x12);
    hd_verb(nid, 0x3, (input ? 0x4000u : 0x8000u) | 0x3000u | (u32)index << 8 | (on ? (amp & 0x7F) : 0x80));
}
static void hd_pin_on(HdOut *o, int on) {
    HdNode *n = hd_get(o->pin);
    hd_verb(o->pin, 0x707, on ? (o->kind == 2 ? 0xC0u : 0x40u) : 0);
    if (on && n && (n->pincaps & (1u << 16))) hd_verb(o->pin, 0x70C, 2);   /* the amplifier chip (EAPD) */
}
static void hd_switch_on(HdOut *o) {
    for (int k = 0; k < o->len; k++) {
        int nid = o->path[k];
        HdNode *n = hd_get(nid);
        if (n->caps & (1u << 10)) hd_verb(nid, 0x705, 0);                   /* power */
        if (n->type == 0) {
            hd_verb(nid, 0x706, HD_TAG << 4);
            hd_verb(nid, 0x2, HD_FORMAT);
            if (o->kind == 3) hd_verb(nid, 0x72D, 1);                       /* (HDMI: 2 channels) */
        }
        hd_amp(nid, n, 0, 0, 1);
        if (k + 1 < o->len) {                                               /* the way on to the next one */
            if (n->type == 2) for (int i = 0; i < n->nconn; i++) hd_amp(nid, n, 1, i, i == o->sel[k]);
            else { if (n->nconn > 1) hd_verb(nid, 0x701, o->sel[k]); hd_amp(nid, n, 1, o->sel[k], 1); }
        }
    }
    hd_pin_on(o, 1);
}
static const char *hd_kind_name(int kind) {
    static const char *names[] = {"Line out", "Speakers", "Headphones", "HDMI / DisplayPort"};
    return names[kind];
}
/* headphones plugged in: the speakers go quiet (and back). Called now and then. */
static void hd_jacks(void) {
    int hp = 0, spk = 0, any_hp = 0;
    for (int i = 0; i < hd_outs; i++) {
        HdNode *n = hd_get(hd_out[i].pin);
        if (hd_out[i].kind == 1) spk = 1;
        if (hd_out[i].kind == 2 && (n->pincaps & 4)) { any_hp = 1; if (hd_verb(hd_out[i].pin, 0xF09, 0) & 0x80000000u) hp = 1; }
    }
    if (!spk || !any_hp || hp == hd_hp_now) return;
    hd_hp_now = hp;
    for (int i = 0; i < hd_outs; i++) if (hd_out[i].kind == 1) hd_pin_on(&hd_out[i], !hp);
    {
        u64 f = irq_save();
        sound_card_output(hd_kind_name(hp ? 2 : 1));
        klog("Sound: %s", hp ? "headphones plugged in, speakers off" : "headphones out, speakers on");
        irq_restore(f);
    }
}

/* --- Playing --------------------------------------------------------------------------- */
static void hd_wake(void) { if (hd_worker) worker_wake(hd_worker); }
static u32 hd_pos(void) { return (*(volatile u32 *)(hd_sd + SD_LPIB) / 4) % HD_FRAMES; }
static void hd_dma(int on) {
    u8 c = hd_sd[SD_CTL];
    hd_sd[SD_CTL] = on ? c | 2 : c & ~2;
    if (!on) for (int i = 0; i < 1000 && (hd_sd[SD_CTL] & 2); i++) __asm__ volatile("pause");
}
static void hd_fill(u32 at, u32 frames, u32 lead) {
    while (frames) {
        u32 n = HD_FRAMES - at < frames ? HD_FRAMES - at : frames;
        sound_mix(hd_buf + 2 * at, n, lead);
        hd_flush(hd_buf + 2 * at, n * 4);
        at = (at + n) % HD_FRAMES;
        frames -= n;
    }
}
static void hd_play(void) {
    u32 last = 0, wpos = 0, lead = 0;
    u64 quiet_since = 0, last_round = 0, next_jack = 0;
    int on = 0;
    for (;;) {
        u64 now = time_ms();
        int busy;
        module_alive();
        if (hd_repick) return;                                  /* another output was picked */
        if (now >= next_jack) { hd_jacks(); next_jack = now + 500; }
        busy = sound_busy();
        if (!on && busy) {                                      /* something to play: the ring starts */
            memset(hd_buf, 0, HD_FRAMES * 4);
            last = wpos = hd_pos();
            hd_fill(wpos, HD_LEAD, HD_LEAD);
            wpos = (wpos + HD_LEAD) % HD_FRAMES;
            lead = HD_LEAD;
            hd_flush(hd_buf, HD_FRAMES * 4);
            hd_dma(1);
            on = 1;
            quiet_since = 0;
            last_round = now;
        } else if (on) {
            u32 pos = hd_pos(), gone = (pos + HD_FRAMES - last) % HD_FRAMES;
            last = pos;
            if (now - last_round > 120 || gone >= lead) { lead = 0; wpos = pos; }    /* (late: start again where it plays) */
            else lead -= gone;
            if (lead < HD_LEAD) {
                hd_fill(wpos, HD_LEAD - lead, HD_LEAD);
                wpos = (wpos + HD_LEAD - lead) % HD_FRAMES;
                lead = HD_LEAD;
            }
            last_round = now;
            if (busy) quiet_since = 0;
            else if (!quiet_since) quiet_since = now;
            else if (now - quiet_since > 3000) { hd_dma(0); on = 0; }   /* quiet for a while: the ring rests */
        }
        if (on) worker_sleep(5);
        else module_rest(hd_outs > 1 ? 500 : 0);                  /* (until a program plays; jacks twice a second) */
    }
}

static void hd_fail(const char *why) {
    format(hd_why, sizeof(hd_why), "%s", why);
    hd_failed = 1;
}

/* one controller: 1 = it plays now, 0 = nothing to play on it */
static int hd_try(int c, int digital, int pin) {
    u64 bar = pci_bar(hd_ctl[c].bus, hd_ctl[c].dev, hd_ctl[c].fn, 0), page;
    u16 gcap, states;
    const char *err;
    char name[64];
    if (!bar) { hd_ctl[c].state = HDC_FAILED; return 0; }
    {
        u64 f = irq_save();
        pci_allow_dma(hd_ctl[c].bus, hd_ctl[c].dev, hd_ctl[c].fn);
        if (hd_ctl[c].vendor == PCI_VENDOR_INTEL) {             /* (traffic class 0, as the chip wants it) */
            u32 v = pci_read(hd_ctl[c].bus, hd_ctl[c].dev, hd_ctl[c].fn, 0x44);
            pci_write(hd_ctl[c].bus, hd_ctl[c].dev, hd_ctl[c].fn, 0x44, v & ~7u);
        }
        map_range(bar, 0x4000, 2);
        smp_tlb_flush(0, 0, 0);
        static u64 ring_page;                           /* (once: a new pick starts a controller again) */
        if (!ring_page) ring_page = page_alloc();
        page = ring_page;
        irq_restore(f);
    }
    if (!page) { hd_fail("not enough memory for the sound driver"); return 0; }
    memset((void *)page, 0, PAGE_SIZE);
    hd_regs = (volatile u8 *)bar;
    gcap = rd16(GCAP);
    if ((err = hd_reset())) { hd_say("Sound: %s (controller %d)", (u64)err, (u64)c); hd_ctl[c].state = HDC_FAILED; return 0; }
    states = rd16(STATESTS);
    hd_immediate = 0;
    hd_rings(page);
    for (int cad = 0; cad < 15; cad++) {
        u32 id;
        if (!(states & (1u << cad))) continue;
        hd_cad = cad;
        hd_silent = 0;
        id = hd_param(0, 0);
        if (id == 0xFFFFFFFF && !hd_immediate) {                /* the rings do not answer: the single-command way */
            wr8(CORBCTL, 0); wr8(RIRBCTL, 0);
            hd_immediate = 1;
            hd_silent = 0;
            id = hd_param(0, 0);
        }
        if (id == 0xFFFFFFFF) continue;
        hd_say("Sound: codec %x on controller %d", id, (u64)c);
        if (!hd_codec(digital)) continue;
        {                                                       /* a name people know: "Realtek ALC897" */
            const char *v = hw_vendor(id >> 16);
            if ((id >> 16) == 0x10EC) format(name, sizeof(name), "Realtek ALC%x", id & 0xFFFF);
            else if (*v) format(name, sizeof(name), "%s %04x", v, id & 0xFFFF);
            else format(name, sizeof(name), "HD Audio %08x", id);
        }
        if (hd_surveying) {                                     /* only noting what there is */
            for (int i = 0; i < hd_outs && hd_choice_n < HD_CHOICES; i++) {
                HdChoice *ch = &hd_choice[hd_choice_n++];
                format(ch->name, sizeof(ch->name), "%s (%s)", hd_kind_name(hd_out[i].kind), name);
                for (int k = 0; k < hd_choice_n - 1; k++)       /* (two of a kind on one chip: numbered) */
                    if (!strcmp(hd_choice[k].name, ch->name)) { format(ch->name, sizeof(ch->name), "%s %d (%s)", hd_kind_name(hd_out[i].kind), hd_choice_n, name); break; }
                ch->ctl = (u8)c; ch->pin = hd_out[i].pin; ch->kind = hd_out[i].kind;
            }
            continue;
        }
        if (pin) {                                              /* the picked one alone */
            int k = 0;
            for (int i = 0; i < hd_outs; i++) if (hd_out[i].pin == pin) hd_out[k++] = hd_out[i];
            hd_outs = k;
            if (!k) continue;
        }
        /* the ring the controller plays: 8 pieces, no interrupts (the worker looks itself) */
        {
            u64 f = irq_save();
            if (!hd_bdl) hd_bdl = (u32 *)page_alloc();
            if (!hd_buf) hd_buf = (i16 *)pages_alloc(HD_PIECES);
            irq_restore(f);
        }
        if (!hd_bdl || !hd_buf) { hd_fail("not enough memory for the sound driver"); return 0; }
        if (!(gcap & 1) && (((u64)hd_buf + HD_PIECES * PAGE_SIZE) >> 32 || (u64)hd_bdl >> 32)) {
            hd_fail("the sound chip cannot reach this memory"); return 0;
        }
        memset(hd_bdl, 0, PAGE_SIZE);
        memset(hd_buf, 0, HD_PIECES * PAGE_SIZE);
        for (int i = 0; i < HD_PIECES; i++) {
            u64 a = (u64)hd_buf + (u64)i * PAGE_SIZE;
            hd_bdl[4 * i] = (u32)a; hd_bdl[4 * i + 1] = (u32)(a >> 32); hd_bdl[4 * i + 2] = PAGE_SIZE; hd_bdl[4 * i + 3] = 0;
        }
        hd_flush(hd_bdl, PAGE_SIZE);
        hd_flush(hd_buf, HD_PIECES * PAGE_SIZE);
        hd_sd = hd_regs + 0x80 + ((gcap >> 8) & 0xF) * 0x20;    /* the first output stream (after the input ones) */
        hd_sd[SD_CTL] = 1;
        for (int i = 0; i < 1000 && !(hd_sd[SD_CTL] & 1); i++) __asm__ volatile("pause");
        hd_sd[SD_CTL] = 0;
        for (int i = 0; i < 1000 && (hd_sd[SD_CTL] & 1); i++) __asm__ volatile("pause");
        *(volatile u32 *)(hd_sd + SD_CBL) = HD_PIECES * PAGE_SIZE;
        *(volatile u16 *)(hd_sd + SD_LVI) = HD_PIECES - 1;
        *(volatile u16 *)(hd_sd + SD_FMT) = HD_FORMAT;
        *(volatile u32 *)(hd_sd + SD_BDPL) = (u32)(u64)hd_bdl;
        *(volatile u32 *)(hd_sd + SD_BDPU) = (u32)((u64)hd_bdl >> 32);
        hd_sd[SD_CTL + 2] = HD_TAG << 4;
        hd_sd[SD_STS] = 0x1C;
        for (int i = 0; i < hd_outs; i++) hd_switch_on(&hd_out[i]);
        {
            u64 f = irq_save();
            int best = 0;
            for (int i = 0; i < hd_outs; i++) if (hd_out[i].kind == 1 || (hd_out[i].kind == 2 && hd_out[best].kind != 1)) best = i;
            hd_ctl[c].state = HDC_PLAYS;
            sound_card_ready(name, hd_kind_name(hd_out[best].kind), hd_wake);
            for (int i = 0; i < hd_outs; i++) klog("Sound: %s on pin %x, through %d parts", hd_kind_name(hd_out[i].kind), hd_out[i].pin, hd_out[i].len);
            irq_restore(f);
        }
        return 1;
    }
    wr8(CORBCTL, 0); wr8(RIRBCTL, 0);
    hd_ctl[c].state = HDC_UNUSED;
    return 0;
}

/* the controller that played: quiet, its pins off, its rings stopped (before another one or pin starts) */
static void hd_stop(void) {
    if (!hd_regs) return;
    if (hd_sd) hd_dma(0);
    for (int i = 0; i < hd_outs; i++) hd_pin_on(&hd_out[i], 0);
    wr8(CORBCTL, 0); wr8(RIRBCTL, 0);
    for (int c = 0; c < hd_n; c++) if (hd_ctl[c].state == HDC_PLAYS) hd_ctl[c].state = HDC_UNUSED;
}

/* Only this worker reads the mixer. USB slots can be reused after a
   disconnect, so never retain a DMA pointer across a sleep. */
static int ua_playing = -1;
static void ua_changed(void) {
    /* Plugging in a second device need not interrupt an explicit choice. */
    if (hd_playing >= 0 && !strcmp(hd_pick, hd_choice[hd_playing].name)) return;
    if (ua_playing >= 0 && devs[ua_playing].audio.ready &&
        !strcmp(hd_pick, devs[ua_playing].audio.name)) return;
    hd_repick = 1;
    hd_wake();
}

static int ua_play_selected(void) {
    u64 f = irq_save();
    int pick = -1;
    for (int i = 0; i < MAX_DEV; i++) if (devs[i].audio.ready) {
        if (pick < 0) pick = i;
        if (!strcmp(hd_pick, devs[i].audio.name)) { pick = i; break; }
    }
    for (int i = 0; i < hd_choice_n; i++)
        if (!strcmp(hd_pick, hd_choice[i].name) && hd_ctl[hd_choice[i].ctl].state != HDC_FAILED) pick = -1;
    if (pick < 0) { irq_restore(f); return 0; }
    ua_playing = pick;
    sound_card_ready("USB Audio", devs[pick].audio.name, hd_wake);
    irq_restore(f);
    for (;;) {
        int active = 1;
        module_alive();
        f = irq_save();
        if (hd_repick || !devs[pick].audio.ready) {
            ua_playing = -1;
            irq_restore(f);
            return 1;
        }
        if (usb_try()) {
            active = ua_pump(&devs[pick]);
            usb_give();
        }
        irq_restore(f);
        if (!hd_repick) module_rest(active ? 2 : 100);
    }
}

static void hd_main(void) {
    hd_surveying = 1;                                           /* every output of every controller, once */
    for (int c = 0; c < hd_n; c++) if (hd_ctl[c].state != HDC_FAILED) hd_try(c, 1, 0);
    hd_surveying = 0;
    for (int i = 0; i < hd_choice_n; i++) {
        u64 f = irq_save();
        klog("Sound: output %s", hd_choice[i].name);
        irq_restore(f);
    }
    for (;;) {
        int played = 0;
        hd_repick = 0;
        hd_playing = -1;
        if (ua_play_selected()) continue;
        for (int i = 0; i < hd_choice_n && !played; i++)        /* the picked one */
            if (hd_pick[0] && !strcmp(hd_choice[i].name, hd_pick) && hd_ctl[hd_choice[i].ctl].state != HDC_FAILED &&
                hd_try(hd_choice[i].ctl, 1, hd_choice[i].pin)) { hd_playing = i; played = 1; }
        for (int digital = 0; digital < 2 && !played; digital++)   /* by itself: speakers and jacks first, HDMI only if nothing else */
            for (int c = 0; c < hd_n && !played; c++)
                if (hd_ctl[c].state != HDC_FAILED && hd_try(c, digital, 0)) played = 1;
        if (!played) {
            u64 f = irq_save();
            sound_card_gone(hd_failed ? hd_why : "No audio output found.");
            if (!hd_n) sound_card_none(0, "No audio output found.");
            irq_restore(f);
            while (!hd_repick) module_rest(500);                 /* a USB device can still arrive */
            continue;
        }
        if (hd_playing < 0)                                     /* (by itself: which of the list it is) */
            for (int i = 0; i < hd_choice_n; i++) if (hd_regs && hd_choice[i].pin == hd_out[0].pin && hd_ctl[hd_choice[i].ctl].state == HDC_PLAYS) hd_playing = i;
        hd_play();                                              /* (returns for a new pick) */
        hd_stop();
    }
}

/* (sound.c, with the kernel lock) the outputs as text: per line '*' (plays) or ' ', then the name */
int hda_outputs(char *out, int max) {
    int n = 0, count = 0;
    out[0] = 0;
    for (int i = 0; i < MAX_DEV + hd_choice_n; i++) {
        int usb = i < MAX_DEV;
        if (usb && !devs[i].audio.ready) continue;
        const char *name = usb ? devs[i].audio.name : hd_choice[i - MAX_DEV].name;
        int playing = usb ? i == ua_playing : i - MAX_DEV == hd_playing;
        int l = (int)strlen(name);
        if (n + l + 3 > max) break;
        out[n++] = playing ? '*' : ' ';
        memcpy(out + n, name, (u64)l);
        n += l;
        out[n++] = '\n';
        out[n] = 0;
        count++;
    }
    return count;
}
/* (sound.c) a new pick ("" = by itself): the worker starts it at once */
void hda_pick(const char *name) {
    format(hd_pick, sizeof(hd_pick), "%s", name);
    hd_repick = 1;
    hd_wake();
}

static void hd_work(void) {
    if (!hd_stack) {
        u64 f = irq_save();
        hd_stack = (u8 *)pages_alloc(HD_STACK_PAGES);
        irq_restore(f);
    }
    if (!hd_stack) hd_fail("not enough memory for the sound driver");
    else if (module_run(&hd_run, hd_main, hd_stack, HD_STACK_PAGES) < 0) {
        u64 f = irq_save();
        klog("Sound: %s", hd_run.fault);
        irq_restore(f);
        hd_fail("the sound driver crashed");
    }
    {
        u64 f = irq_save();
        if (hd_failed) {
            for (int c = 0; c < hd_n; c++) if (hd_ctl[c].state == HDC_PLAYS) hd_ctl[c].state = HDC_FAILED;
            sound_card_gone(hd_why);
        }
        irq_restore(f);
    }
    for (;;) worker_sleep(0);
}

/* --- For the rest of Colibri ----------------------------------------------------------- */
/* (hardware.c, at the start) a controller: it is used when the kernel loop starts the sound */
int hda_add(int bus, int dev, int fn, u16 vendor, u16 device) {
    if (hd_n >= HD_MAX) return 0;
    hd_ctl[hd_n].bus = (u8)bus; hd_ctl[hd_n].dev = (u8)dev; hd_ctl[hd_n].fn = (u8)fn;
    hd_ctl[hd_n].vendor = vendor; hd_ctl[hd_n].device = device;
    hd_ctl[hd_n++].state = HDC_FOUND;
    return 0;                                                   /* ("starts later by itself") */
}
/* for the device list: C_HW_... and a word on it */
int hda_state(int bus, int dev, int fn, const char **driver) {
    for (int c = 0; c < hd_n; c++) {
        if (hd_ctl[c].bus != bus || hd_ctl[c].dev != dev || hd_ctl[c].fn != fn) continue;
        switch (hd_ctl[c].state) {
        case HDC_PLAYS: *driver = "Colibri HD Audio, plays"; return C_HW_WORKS;
        case HDC_UNUSED: *driver = "Colibri HD Audio: nothing to play on (another one plays)"; return C_HW_READY;
        case HDC_FAILED: *driver = "Colibri HD Audio: did not start (see the log)"; return C_HW_PROBLEM;
        }
        *driver = "Colibri HD Audio, starting";
        return C_HW_READY;
    }
    return -1;
}

/* (kernel loop) starts the worker a moment after the start; the watchdog */
void sound_service(void) {
    static int started;
    sound_keys_service();
    if (!started && ticks > 2500) {
        started = 1;
        sound_card_none(1, 0);
        {                                                       /* the output the person picked before */
            int type;
            if (prefs_get("sound.output", &type, hd_pick, sizeof(hd_pick)) < 0 || type != C_PREF_TEXT) hd_pick[0] = 0;
        }
        if (!(hd_worker = worker_start("Sound", hd_work))) sound_card_gone("Not enough room for the sound driver.");
        return;
    }
    if (hd_worker && module_hangs(&hd_run, hd_worker, HD_HANG_MS)) {     /* (the shared watchdog, module.c) */
        hd_worker = 0;
        for (int c = 0; c < hd_n; c++) if (hd_ctl[c].state == HDC_PLAYS) hd_ctl[c].state = HDC_FAILED;
        sound_card_gone("The sound driver got stuck and was stopped.");
        toast(tr("The sound driver got stuck and was stopped. Everything else keeps running."));
    }
}
