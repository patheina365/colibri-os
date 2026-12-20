/* sound -- the sound: how loud, mute, a test, a WAV file
     sound                 the card, what it plays on, the volume
     sound 40              the volume (0-100), for every program
     sound up / down       10 louder / quieter
     sound mute / unmute
     sound test            two short notes
     sound play FILE.wav   a WAV file (PCM, 8 or 16 bits, mono or stereo, any rate) */
#include "common.h"
#include <strings.h>

static void status(void) {
    CSoundInfo i;
    if (c_audio_info(&i) < 0) { out(COL_ERROR, "sound: the system does not answer"); return; }
    if (i.state == C_SOUND_WORKS) out(COL_GREEN, "%s: %s", i.card, c_tr(i.output));
    else if (i.state == C_SOUND_WAIT) out(COL_YELLOW, "%s", c_tr("The sound driver is starting ..."));
    else out(COL_ERROR, "%s", i.why[0] ? c_tr(i.why) : c_tr("No sound card"));
    if (i.muted) out(COL_YELLOW, c_tr("Volume %d %% (muted)"), i.volume);
    else out(COL_TEXT, c_tr("Volume %d %%"), i.volume);
    if (i.playing) out(COL_DIM, c_tr("%d program(s) playing"), i.playing);
}

static unsigned rd16(const unsigned char *p) { return p[0] | p[1] << 8; }
static unsigned rd32(const unsigned char *p) { return rd16(p) | rd16(p + 2) << 16; }

static int play(const char *path) {
    static unsigned char head[12], ch[8];
    static short out_buf[2 * 4096];
    unsigned char fmt[16];
    unsigned rate = 0, chans = 0, bits = 0, got_fmt = 0, size;
    int fd = open(path, O_RDONLY), h;
    if (fd < 0) { fail_missing(path); return 1; }
    if (read(fd, head, 12) != 12 || memcmp(head, "RIFF", 4) || memcmp(head + 8, "WAVE", 4)) { fail("%s: %s", path, c_tr("not a WAV file")); close(fd); return 1; }
    for (;;) {                                          /* the chunks: "fmt " says how, "data" is the sound */
        if (read(fd, ch, 8) != 8) { fail("%s: %s", path, c_tr("no sound in the file")); close(fd); return 1; }
        size = rd32(ch + 4);
        if (!memcmp(ch, "fmt ", 4) && size >= 16) {
            if (read(fd, fmt, 16) != 16) break;
            if (rd16(fmt) != 1) { fail("%s: %s", path, c_tr("only plain PCM WAV files")); close(fd); return 1; }
            chans = rd16(fmt + 2); rate = rd32(fmt + 4); bits = rd16(fmt + 14); got_fmt = 1;
            lseek(fd, (long)(size - 16 + (size & 1)), SEEK_CUR);
        } else if (!memcmp(ch, "data", 4)) break;
        else lseek(fd, (long)(size + (size & 1)), SEEK_CUR);
    }
    if (!got_fmt || (bits != 8 && bits != 16) || chans < 1 || chans > 2) { fail("%s: %s", path, c_tr("only 8 or 16 bits, mono or stereo")); close(fd); return 1; }
    h = c_audio_open((int)rate, (int)chans);
    if (h < 0) { fail("%s", why(h)); close(fd); return 1; }
    out(COL_DIM, c_tr("Playing %s (%u Hz, %u bits, %s)"), path, rate, bits, chans == 2 ? "stereo" : "mono");
    for (unsigned left = size; left;) {
        unsigned want = (unsigned)sizeof(out_buf) / (bits == 8 ? 2 : 1), n;
        long r;
        if (want > left) want = left;
        r = read(fd, out_buf, want);
        if (r <= 0) break;
        n = (unsigned)r;
        left -= n;
        if (bits == 8) {                                /* 8 bits are 0..255 around 128: to 16 */
            unsigned char *b = (unsigned char *)out_buf;
            for (int i = (int)n - 1; i >= 0; i--) out_buf[i] = (short)((b[i] - 128) << 8);
            n *= 2;
        }
        if (c_audio_write(h, out_buf, (int)(n / (2 * chans)), (int)chans) < 0) break;
    }
    c_audio_close(h);
    close(fd);
    return 0;
}

int main(int argc, char **argv) {
    const char *a = argc > 1 ? argv[1] : 0;
    cmd_start(argc, argv);
    if (!a) { status(); return out_failed; }
    if (!strcasecmp(a, "mute") || !strcasecmp(a, "off")) c_audio_mute(1);
    else if (!strcasecmp(a, "unmute") || !strcasecmp(a, "on")) c_audio_mute(0);
    else if (!strcasecmp(a, "up") || !strcasecmp(a, "down")) {
        int v = c_audio_volume() + (a[0] == 'u' || a[0] == 'U' ? 10 : -10);
        c_audio_set_volume(v < 0 ? 0 : v > 100 ? 100 : v);
        c_audio_mute(0);
    } else if (!strcasecmp(a, "test")) {
        int r = c_audio_test();
        if (r < 0) { fail("%s", why(r)); return 1; }
    } else if (!strcasecmp(a, "play")) {
        if (argc < 3) { fail("%s", c_tr("which file? e.g. sound play /Documents/ring.wav")); return 1; }
        return play(argv[2]);
    } else if (a[0] >= '0' && a[0] <= '9') {
        int v = atoi(a);
        if (v > 100) { out(COL_ERROR, "%s", c_tr("sound: a number from 0 to 100")); return 1; }
        c_audio_set_volume(v);
        if (v) c_audio_mute(0);
    } else {
        out(COL_ERROR, "%s", c_tr("sound [0-100 | up | down | mute | unmute | test | play FILE.wav]"));
        return 1;
    }
    status();
    return out_failed;
}
