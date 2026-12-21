/* Playback formats shared by the xHCI driver and the host tests.
   Type I PCM, one transaction per interval. Ignore capture interfaces. */
#pragma once
typedef struct {
    int iface, alt, protocol, terminal, control, clock, rate_control;
    int channels, bytes, bits, rate;
    int addr, mps, interval, feedback, fb_mps, fb_interval;
} UaFormat;

static unsigned ua_le(const u8 *p, int n) {
    unsigned v = 0;
    for (int i = 0; i < n; i++) v |= (unsigned)p[i] << (8 * i);
    return v;
}

static int ua_rate(const u8 *p, int len, unsigned rate) {
    int count = p[7];
    if (!count) return len >= 14 && ua_le(p + 8, 3) <= rate && rate <= ua_le(p + 11, 3);
    if (len < 8 + count * 3) return 0;
    for (int i = 0; i < count; i++) if (ua_le(p + 8 + i * 3, 3) == rate) return 1;
    return 0;
}

/* Return the best usable alternate setting. UAC2 clocks are checked on
   the device before playback. Prefer 48 kHz stereo in the mixer's format. */
static int ua_find(const u8 *cfg, int len, int speed, UaFormat *best) {
    int score = 0, control = -1, ac = 0;
    u8 clocks[256] = {0}, sources[256] = {0};
    if (speed != 1 && speed != 3) return 0;           /* full / high speed */
    for (int i = 0; i < len; ) {
        const u8 *p = cfg + i;
        int n = p[0];
        if (n < 2 || n > len - i) return 0;
        i += n;
        if (p[1] == 0x24 && ac && n >= 4) {
            if (p[2] == 2 && n >= 17) clocks[p[3]] = p[7];   /* USB input terminal -> clock */
            if (p[2] == 10 && n >= 8) sources[p[3]] = 1;
        }
        if (p[1] != 4) continue;
        ac = n >= 9 && p[5] == 1 && p[6] == 1 && p[7] == 0x20;
        if (ac) control = p[2];
        if (n < 9 || !p[3] || p[5] != 1 || p[6] != 2 || (p[7] && p[7] != 0x20)) continue;
        UaFormat a = {.iface=p[2], .alt=p[3], .protocol=p[7], .control=control};
        int pcm = 0, async = 0, data_ep = 0;
        while (i < len) {
            p = cfg + i;
            n = p[0];
            if (n < 2 || n > len - i) return 0;
            if (p[1] == 4) break;
            i += n;
            if (p[1] == 0x24 && n >= 4 && p[2] == 1) {
                a.terminal = p[3];
                if (!a.protocol) pcm = n >= 7 && ua_le(p + 5, 2) == 1;
                else if (n >= 16) {
                    pcm = p[5] == 1 && (p[6] & 1);
                    a.channels = p[10];
                    a.clock = clocks[a.terminal];
                }
            } else if (p[1] == 0x24 && n >= 6 && p[2] == 2 && p[3] == 1) {
                if (a.protocol) { a.bytes = p[4]; a.bits = p[5]; }
                else if (n >= 8) {
                    a.channels = p[4]; a.bytes = p[5]; a.bits = p[6];
                    a.rate = ua_rate(p, n, 48000) ? 48000 : ua_rate(p, n, 44100) ? 44100 : 0;
                }
            } else if (p[1] == 5 && n >= 7) {
                data_ep = 0;
                int mps = (int)ua_le(p + 4, 2), interval = p[6] - 1 + (speed == 1 ? 3 : 0);
                if ((p[3] & 3) != 1 || !(p[2] & 15) || (p[2] & 0x70) || !p[6] || mps > 1024) continue;
                if (!(p[2] & 0x80) && !(p[3] & 0x30) && interval <= 3) {
                    a.addr = p[2]; a.mps = mps; a.interval = interval;
                    async = (p[3] & 12) == 4;
                    data_ep = 1;
                } else if ((p[2] & 0x80) && (mps == 3 || mps == 4) && interval <= 15) {
                    a.feedback = p[2]; a.fb_mps = mps; a.fb_interval = interval;
                }
            } else if (p[1] == 0x25 && data_ep && n >= 4 && p[2] == 1 && !a.protocol)
                a.rate_control = p[3] & 1;
        }
        if (!pcm || !a.addr || (a.channels != 1 && a.channels != 2) ||
            a.bytes < 2 || a.bytes > 4 || a.bits < 16 || a.bits > a.bytes * 8) continue;
        if (a.protocol ? control < 0 || !a.clock || !sources[a.clock] : !a.rate) continue;
        if (async && !a.feedback) continue;    /* implicit feedback requires a capture stream */
        if (!async) a.feedback = 0;
        int hz = 8000 >> a.interval;
        if (a.mps < (((a.rate ? a.rate : 48000) + hz - 1) / hz) * a.channels * a.bytes) continue;
        int rank = 1 + (a.rate != 44100) * 4 + (a.channels == 2) * 2 + (a.bytes == 2);
        if (rank > score) { *best = a; score = rank; }
    }
    return score;
}

/* Convert 48 kHz signed stereo to one USB interval. PCM is left justified
   in 16, 24 or 32 bit subslots. A fractional phase carries across packets. */
static int ua_pack(const UaFormat *a, u8 *out, const i16 *in, int frames, unsigned *phase) {
    int n = 0;
    for (int i = 0; i < frames; i++) {
        unsigned at = *phase / a->rate;
        for (int c = 0; c < a->channels; c++) {
            int v = in[2 * at + c];
            if (a->channels == 1) v = (v + in[2 * at + 1]) / 2;
            for (int j = 2; j < a->bytes; j++) out[n++] = 0;
            out[n++] = (u8)v;
            out[n++] = (u8)((unsigned)v >> 8);
        }
        *phase += 48000;
    }
    *phase %= a->rate;
    return n;
}
