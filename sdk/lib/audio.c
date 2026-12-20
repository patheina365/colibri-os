/* Sound for Colibri apps (kernel/sound.c).

   A stream: c_audio_open(rate, channels), then c_audio_write the samples (16-bit,
   left/right after each other with 2 channels). Writing waits while the stream is
   full, so a program can simply write as it makes the sound. c_audio_close plays
   what is left and frees it. Every program's sound is mixed with all others; the
   volume is the same for all (c_audio_volume, Settings, the bar at the top).

     int h = c_audio_open(48000, 2);
     c_audio_write(h, samples, frames);
     c_audio_close(h); */
#include <colibri.h>
#include <unistd.h>
#include <math.h>

int c_audio_open(int rate, int channels) { return (int)c_syscall(SYS_SOUND, C_SOUND_OPEN, rate, channels, 0, 0); }
int c_audio_info(CSoundInfo *info) { return (int)c_syscall(SYS_SOUND, C_SOUND_INFO, (long)info, 0, 0, 0); }
int c_audio_outputs(char *text, int max) { return (int)c_syscall(SYS_SOUND, C_SOUND_OUTPUTS, (long)text, max, 0, 0); }
int c_audio_pick(const char *name) { return (int)c_syscall(SYS_SOUND, C_SOUND_PICK, (long)(name ? name : ""), 0, 0, 0); }
int c_audio_picked(char *name, int max) { return (int)c_syscall(SYS_SOUND, C_SOUND_PICKED, (long)name, max, 0, 0); }
int c_audio_room(int h) { return (int)c_syscall(SYS_SOUND, C_SOUND_ROOM, h, 0, 0, 0); }
int c_audio_waiting(int h) { return (int)c_syscall(SYS_SOUND, C_SOUND_WAITING, h, 0, 0, 0); }
int c_audio_pause(int h, int pause) { return (int)c_syscall(SYS_SOUND, C_SOUND_PAUSE, h, pause, 0, 0); }
int c_audio_stop(int h) { return (int)c_syscall(SYS_SOUND, C_SOUND_STOP, h, 0, 0, 0); }
void c_audio_close(int h) { if (h >= 0) close(h); }

int c_audio_write(int h, const short *samples, int frames, int channels) {
    const char *p = (const char *)samples;
    long left = (long)frames * channels * 2;
    while (left > 0) {
        long n = write(h, p, (size_t)left);
        if (n <= 0) return -1;
        p += n;
        left -= n;
    }
    return frames;
}

int c_audio_volume(void) { return c_setting(SET_VOLUME); }
void c_audio_set_volume(int percent) { c_setting_set(SET_VOLUME, percent); }
int c_audio_muted(void) { return c_setting(SET_MUTE); }
void c_audio_mute(int on) { c_setting_set(SET_MUTE, on); }

/* notes: pairs of (Hz, ms); 0 Hz = a pause. Soft at the start and the end of each note (no click). */
int c_audio_notes(const int *notes, int count) {
    static short buf[2 * 4800];
    int h = c_audio_open(48000, 2);
    if (h < 0) return h;
    for (int k = 0; k < count; k++) {
        int hz = notes[2 * k], frames = notes[2 * k + 1] * 48, fade = frames < 960 ? frames / 4 : 240;
        double phase = 0, step = 2 * 3.14159265358979 * hz / 48000.0;
        for (int at = 0; at < frames;) {
            int n = frames - at > 4800 ? 4800 : frames - at;
            for (int i = 0; i < n; i++, at++) {
                double amp = 0.3 * (at < fade ? (double)at / fade : at > frames - fade ? (double)(frames - at) / fade : 1.0);
                short v = hz ? (short)(sin(phase) * amp * 32767) : 0;
                buf[2 * i] = buf[2 * i + 1] = v;
                phase += step;
            }
            if (c_audio_write(h, buf, n, 2) < 0) { c_audio_close(h); return -1; }
        }
    }
    c_audio_close(h);
    return 0;
}
int c_audio_tone(int hz, int ms) { int n[2] = {hz, ms}; return c_audio_notes(n, 1); }
/* the test sound of Settings and "sound test": two notes going up */
int c_audio_test(void) { static const int n[] = {660, 180, 0, 40, 880, 260}; return c_audio_notes(n, 3); }
