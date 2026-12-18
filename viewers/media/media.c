/* Viewer for sound and films: what they are (the file reader looks into them: "info") -- Colibri cannot
   play them yet. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <colibri.h>

static struct { char title[128], artist[128], album[128], year[16], codec[48], codec2[48], kind[24]; double seconds; int width, height, rate, channels, bits, kbits, tracks; } mi;
static int film;
static char name[200];

static void length(char *t, int max, double s) {
    long v = (long)(s + 0.5);
    if (v >= 3600) snprintf(t, (size_t)max, "%ld:%02ld:%02ld", v / 3600, v / 60 % 60, v % 60);
    else snprintf(t, (size_t)max, "%ld:%02ld", v / 60, v % 60);
}

static int open_(const char *path, int w, int h, CViewInfo *info) {
    const CFileType *t = c_file_type(path);
    char why[200] = "", len[32], v[160], *facts;
    CRead *r = c_read_open(path, 0);
    size_t n;
    int k = 0;
    (void)w; (void)h;
    film = t && t->group == C_TYPE_FILM;
    snprintf(name, sizeof(name), "%s", c_path_name(path));
    facts = c_read_ask(r, "info", &n, why, sizeof(why));
    c_read_close(r);
    if (!facts) { snprintf(info->why, sizeof(info->why), "%s", why); return -1; }
    if (!c_read_fact(facts, "media", mi.kind, sizeof(mi.kind))) {
        if (!c_read_fact(facts, "note", info->why, sizeof(info->why))) snprintf(info->why, sizeof(info->why), "This file cannot be read.");
        free(facts);
        return -1;
    }
    c_read_fact(facts, "title", mi.title, sizeof(mi.title));
    c_read_fact(facts, "artist", mi.artist, sizeof(mi.artist));
    c_read_fact(facts, "album", mi.album, sizeof(mi.album));
    c_read_fact(facts, "year", mi.year, sizeof(mi.year));
    c_read_fact(facts, "codec", mi.codec, sizeof(mi.codec));
    c_read_fact(facts, "picturecodec", mi.codec2, sizeof(mi.codec2));
    mi.seconds = c_read_fact(facts, "seconds", v, sizeof(v)) ? atof(v) : 0;
#define NUM(f, key) mi.f = c_read_fact(facts, key, v, sizeof(v)) ? atoi(v) : 0
    NUM(width, "width"); NUM(height, "height"); NUM(rate, "rate"); NUM(channels, "channels"); NUM(bits, "bits"); NUM(kbits, "kbits"); NUM(tracks, "tracks");
#undef NUM
    free(facts);
    if (mi.width && mi.height) film = 1;
    length(len, sizeof(len), mi.seconds);
    snprintf(info->kind, sizeof(info->kind), "%s%s%s", t ? t->name : "Sound", mi.seconds > 0 ? ", " : "", mi.seconds > 0 ? len : "");
#define FACT(...) do { if (k < (int)sizeof(info->facts)) k += snprintf(info->facts + k, sizeof(info->facts) - (size_t)k, __VA_ARGS__); } while (0)
    if (mi.title[0]) FACT("Title\t%s\n", mi.title);
    if (mi.artist[0]) FACT("Artist\t%s\n", mi.artist);
    if (mi.album[0]) FACT("Album\t%s\n", mi.album);
    if (mi.year[0]) FACT("Year\t%s\n", mi.year);
    if (mi.seconds > 0) FACT("Length\t%s\n", len);
    if (mi.width) FACT("Picture\t%d x %d%s%s\n", mi.width, mi.height, mi.codec2[0] ? ", " : "", mi.codec2);
    if (mi.codec[0]) FACT("Sound\t%s\n", mi.codec);
    if (mi.rate) FACT("Rate\t%.1f kHz\n", mi.rate / 1000.0);
    if (mi.channels) FACT("Channels\t%s\n", mi.channels == 1 ? "1 (mono)" : mi.channels == 2 ? "2 (stereo)" : "several");
    if (mi.bits) FACT("Bits\t%d\n", mi.bits);
    if (mi.kbits) FACT("Bit rate\t%d kbit/s\n", mi.kbits);
    if (!strcmp(mi.kind, "MIDI")) FACT("Tracks\t%d\n", mi.tracks);
    snprintf(info->why, sizeof(info->why), "Colibri cannot play %s yet.", film ? "films" : "sound");
    return 0;
}

static void draw(CWindow *c, CUi *ui) {
    int cx = c->w / 2, cy = c->h / 2 - 40, y;
    char t[300], len[32];
    (void)ui;
    c_fill(c, 0, 0, c->w, c->h, c_theme.dark ? C_RGB(24, 26, 33) : C_RGB(240, 242, 246));
    c_round_rect(c, cx - 70, cy - 70, 140, 140, 28, film ? C_RGB(70, 90, 200) : C_RGB(230, 70, 110));
    if (film) {                                                 /* a strip of film */
        c_round_rect(c, cx - 40, cy - 30, 80, 60, 6, C_RGB(255, 255, 255));
        for (int i = 0; i < 4; i++) { c_fill(c, cx - 36 + i * 20, cy - 26, 10, 8, C_RGB(70, 90, 200)); c_fill(c, cx - 36 + i * 20, cy + 18, 10, 8, C_RGB(70, 90, 200)); }
    } else {                                                    /* a note */
        c_circle(c, cx - 14, cy + 22, 16, C_RGB(255, 255, 255));
        c_fill(c, cx, cy - 36, 7, 58, C_RGB(255, 255, 255));
        c_fill(c, cx, cy - 36, 28, 8, C_RGB(255, 255, 255));
    }
    y = cy + 96;
    snprintf(t, sizeof(t), "%s", mi.title[0] ? mi.title : name);
    c_text(c, cx - c_text_width(t, C_FONT_LARGE) / 2, y, t, C_FONT_LARGE, c_theme.text);
    y += c_font_height(C_FONT_LARGE) + 6;
    length(len, sizeof(len), mi.seconds);
    snprintf(t, sizeof(t), "%s%s%s", mi.artist, mi.artist[0] && mi.seconds > 0 ? "  \xC2\xB7  " : "", mi.seconds > 0 ? len : "");
    c_text(c, cx - c_text_width(t, C_FONT_NORMAL) / 2, y, t, C_FONT_NORMAL, c_theme.text_dim);
}

int main(int argc, char **argv) {
    static const CViewer v = {0, open_, draw, 0, 0, 0, 0};
    return c_viewer_main(&v, argc, argv);
}
