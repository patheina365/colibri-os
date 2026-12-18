/* Colibri's file reader -- what is in a sound or film file, read from its head (nothing is played: Colibri has
   no sound driver and no video decoder yet): length, kind of sound or picture, size, title, artist.
   WAV, MP3 (ID3), FLAC, Ogg (Vorbis, Opus), MPEG-4 (.m4a .mp4 .mov), Matroska / WebM, AVI, MIDI.
   Every number of the file is checked against what was read; a broken file gives fewer facts. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include "colibri.h"
#include "reader.h"

typedef struct { const unsigned char *d; size_t n; } Mem;
static unsigned be16(const unsigned char *p) { return (unsigned)p[0] << 8 | p[1]; }
static uint32_t be32(const unsigned char *p) { return (uint32_t)be16(p) << 16 | be16(p + 2); }
static uint64_t be64(const unsigned char *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
static unsigned le16(const unsigned char *p) { return p[0] | (unsigned)p[1] << 8; }
static uint32_t le32(const unsigned char *p) { return le16(p) | (uint32_t)le16(p + 2) << 16; }
static uint64_t le64(const unsigned char *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }

static int fd_get(int fd, uint64_t at, void *buf, size_t n) {     /* how many bytes there are */
    size_t got = 0;
    if (lseek(fd, (off_t)at, SEEK_SET) < 0) return 0;
    while (got < n) { ssize_t r = read(fd, (char *)buf + got, n - got); if (r <= 0) break; got += (size_t)r; }
    return (int)got;
}

/* text of a tag: Latin 1, UTF-16 (with or without its mark) or UTF-8 -> out */
static void tag_text(int enc, const unsigned char *s, size_t n, char *out, int max) {
    int k = 0, big = enc == 2;
    if (max <= 0) return;
    if (enc == 1 && n >= 2) { big = s[0] == 0xFE; s += 2; n -= 2; }
    for (size_t i = 0; i < n && k < max - 5;) {
        int c;
        if (enc == 1 || enc == 2) { if (i + 1 >= n) break; c = big ? s[i] << 8 | s[i + 1] : s[i] | s[i + 1] << 8; i += 2; if (c >= 0xD800 && c < 0xE000) c = 0xFFFD; }
        else if (enc == 3) { int l = c_utf8_next((const char *)s, (int)n, (int)i) - (int)i; if (l <= 0) break; if (k + l > max - 1) break; memcpy(out + k, s + i, (size_t)l); k += l; i += (size_t)l; continue; }
        else c = s[i++];
        if (!c) break;
        k += c_utf8_encode(out + k, c < 32 ? ' ' : c);
    }
    out[k] = 0;
    while (k && out[k - 1] == ' ') out[--k] = 0;
}
static void comment(CMediaInfo *m, const char *s, size_t n) {    /* "TITLE=..." of Vorbis and FLAC */
    char key[16];
    size_t e = 0;
    while (e < n && e < 15 && s[e] != '=') { key[e] = (char)(s[e] >= 'a' && s[e] <= 'z' ? s[e] - 32 : s[e]); e++; }
    key[e] = 0;
    if (e >= n || s[e] != '=') return;
    s += e + 1; n -= e + 1;
    if (!strcmp(key, "TITLE")) tag_text(3, (const unsigned char *)s, n, m->title, sizeof(m->title));
    else if (!strcmp(key, "ARTIST")) tag_text(3, (const unsigned char *)s, n, m->artist, sizeof(m->artist));
    else if (!strcmp(key, "ALBUM")) tag_text(3, (const unsigned char *)s, n, m->album, sizeof(m->album));
    else if (!strcmp(key, "DATE")) tag_text(3, (const unsigned char *)s, n < 4 ? n : 4, m->year, sizeof(m->year));
}
static void comments(CMediaInfo *m, const unsigned char *p, size_t n) {   /* vendor, count, entries (little endian lengths) */
    size_t at;
    uint32_t count;
    if (n < 8 || le32(p) > n - 8) return;
    at = 4 + le32(p);
    if (at + 4 > n) return;
    count = le32(p + at);
    at += 4;
    for (uint32_t i = 0; i < count && i < 1000 && at + 4 <= n; i++) {
        uint32_t l = le32(p + at);
        if (l > n - at - 4) break;
        comment(m, (const char *)p + at + 4, l);
        at += 4 + l;
    }
}

/* --- MP3 --------------------------------------------------------------------------------------------- */
static void id3(CMediaInfo *m, const unsigned char *d, size_t n) {
    int ver = d[3];
    size_t size = (size_t)(d[6] & 127) << 21 | (size_t)(d[7] & 127) << 14 | (size_t)(d[8] & 127) << 7 | (d[9] & 127), at = 10;
    if (size > n - 10) size = n - 10;
    while (at + 10 <= size + 10) {
        const unsigned char *f = d + at;
        size_t fs = ver >= 4 ? (size_t)(f[4] & 127) << 21 | (size_t)(f[5] & 127) << 14 | (size_t)(f[6] & 127) << 7 | (f[7] & 127) : be32(f + 4);
        if (!f[0] || fs > size + 10 - at - 10) break;
        if (fs > 1) {
            char *to = !memcmp(f, "TIT2", 4) ? m->title : !memcmp(f, "TPE1", 4) ? m->artist : !memcmp(f, "TALB", 4) ? m->album : !memcmp(f, "TYER", 4) || !memcmp(f, "TDRC", 4) ? m->year : 0;
            if (to) tag_text(f[10], f + 11, fs - 1, to, to == m->year ? (int)sizeof(m->year) : (int)sizeof(m->title));
            if (to == m->year && strlen(m->year) > 4) m->year[4] = 0;
        }
        at += 10 + fs;
    }
}
static void mp3(CMediaInfo *m, int fd, const unsigned char *d, size_t n, uint64_t size) {
    static const int rates[3][4] = {{44100, 48000, 32000, 0}, {22050, 24000, 16000, 0}, {11025, 12000, 8000, 0}};
    static const short kbit[2][16] = {{0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0}, {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0}};
    size_t at = 0, tag = 0;
    unsigned char t[128];
    if (n >= 10 && !memcmp(d, "ID3", 3)) { id3(m, d, n); tag = at = 10 + ((size_t)(d[6] & 127) << 21 | (size_t)(d[7] & 127) << 14 | (size_t)(d[8] & 127) << 7 | (d[9] & 127)); }
    while (at + 4 <= n && !(d[at] == 0xFF && (d[at + 1] & 0xE0) == 0xE0 && (d[at + 1] & 6) == 2)) at++;     /* the first frame (layer III) */
    if (at + 4 <= n) {
        int v = (d[at + 1] >> 3) & 3, ver = v == 3 ? 0 : v == 2 ? 1 : 2, br = kbit[ver > 0][d[at + 2] >> 4], rate = rates[ver][(d[at + 2] >> 2) & 3];
        int mono = (d[at + 3] >> 6) == 3, side = ver ? (mono ? 9 : 17) : (mono ? 17 : 32);
        snprintf(m->codec, sizeof(m->codec), "MP3");
        m->rate = rate; m->channels = mono ? 1 : 2; m->kbits = br;
        if (at + 4 + side + 16 <= n && (!memcmp(d + at + 4 + side, "Xing", 4) || !memcmp(d + at + 4 + side, "Info", 4)) && (d[at + 4 + side + 7] & 1) && rate)
            m->seconds = (double)be32(d + at + 4 + side + 8) * (ver ? 576 : 1152) / rate;      /* frames, from the Xing head */
        else if (br) m->seconds = (double)(size - at) * 8 / (br * 1000.0);
    }
    (void)tag;
    if (!m->title[0] && size > 128 && fd_get(fd, size - 128, t, 128) == 128 && !memcmp(t, "TAG", 3)) {     /* ID3 version 1, at the end */
        tag_text(0, t + 3, 30, m->title, sizeof(m->title));
        tag_text(0, t + 33, 30, m->artist, sizeof(m->artist));
        tag_text(0, t + 63, 30, m->album, sizeof(m->album));
        tag_text(0, t + 93, 4, m->year, sizeof(m->year));
    }
}

/* --- MPEG-4 (.m4a .mp4 .mov): boxes in boxes -------------------------------------------------------------- */
static void mp4_box(CMediaInfo *m, const unsigned char *d, size_t n, int depth, uint32_t handler) {
    size_t at = 0;
    while (at + 8 <= n && depth < 12) {
        uint64_t size = be32(d + at);
        size_t head = 8;
        const unsigned char *b;
        if (size == 1 && at + 16 <= n) { size = be64(d + at + 8); head = 16; }
        if (size == 0) size = n - at;
        if (size < head || size > n - at) break;
        b = d + at + head;
        {
            size_t bn = (size_t)size - head;
            const unsigned char *t = d + at + 4;
            if (!memcmp(t, "moov", 4) || !memcmp(t, "mdia", 4) || !memcmp(t, "minf", 4) || !memcmp(t, "stbl", 4) || !memcmp(t, "udta", 4) || !memcmp(t, "ilst", 4)) mp4_box(m, b, bn, depth + 1, handler);
            else if (!memcmp(t, "trak", 4)) mp4_box(m, b, bn, depth + 1, 0);
            else if (!memcmp(t, "meta", 4) && bn > 4) mp4_box(m, b + 4, bn - 4, depth + 1, handler);
            else if (!memcmp(t, "mvhd", 4) && bn >= 32) {
                uint32_t scale = b[0] == 1 ? be32(b + 20) : be32(b + 12);
                uint64_t dur = b[0] == 1 ? be64(b + 24) : be32(b + 16);
                if (scale) m->seconds = (double)dur / scale;
            } else if (!memcmp(t, "tkhd", 4) && bn >= 84) {
                size_t o = b[0] == 1 ? 88 : 76;
                if (bn >= o + 8 && be32(b + o) >> 16 && !m->width) { m->width = (int)(be32(b + o) >> 16); m->height = (int)(be32(b + o + 4) >> 16); }
            } else if (!memcmp(t, "hdlr", 4) && bn >= 12) {
                handler = be32(b + 8);
                /* the rest of the track comes after its hdlr box: the caller goes on with it */
                mp4_box(m, d + at + (size_t)size, n - at - (size_t)size, depth + 1, handler);
                return;
            } else if (!memcmp(t, "stsd", 4) && bn >= 16) {
                const unsigned char *e = b + 8;                 /* the first entry: its size, its kind */
                char c[5] = {(char)e[4], (char)e[5], (char)e[6], (char)e[7], 0};
                if (handler == 0x76696465 && !m->codec2[0]) snprintf(m->codec2, sizeof(m->codec2), "%s", c);     /* "vide" */
                if (handler == 0x736F756E && !m->codec[0]) {                                                       /* "soun" */
                    snprintf(m->codec, sizeof(m->codec), "%s", c);
                    if (bn >= 8 + 36) { m->channels = (int)be16(e + 24); m->rate = (int)(be32(e + 32) >> 16); }
                }
            } else if ((t[0] == 0xA9 && (!memcmp(t + 1, "nam", 3) || !memcmp(t + 1, "ART", 3) || !memcmp(t + 1, "alb", 3) || !memcmp(t + 1, "day", 3))) && bn > 16 && !memcmp(b + 4, "data", 4)) {
                char *to = t[1] == 'n' ? m->title : t[1] == 'A' ? m->artist : t[1] == 'a' ? m->album : m->year;
                tag_text(3, b + 16, bn - 16 < be32(b) - 16 ? bn - 16 : be32(b) - 16, to, to == m->year ? (int)sizeof(m->year) : (int)sizeof(m->title));
                if (to == m->year && strlen(m->year) > 4) m->year[4] = 0;
            }
        }
        at += (size_t)size;
    }
}
static void mp4(CMediaInfo *m, int fd, uint64_t size) {
    uint64_t at = 0;
    unsigned char h[16];
    for (int i = 0; i < 1000 && at + 8 <= size; i++) {             /* the boxes on top: the one called moov */
        uint64_t s;
        if (fd_get(fd, at, h, 16) < 8) break;
        s = be32(h);
        if (s == 1) s = be64(h + 8);
        if (s == 0) s = size - at;
        if (s < 8 || s > size - at) break;
        if (!memcmp(h + 4, "moov", 4) && s < ((uint64_t)32 << 20)) {
            unsigned char *d = malloc((size_t)s);
            if (d && fd_get(fd, at, d, (size_t)s) == (int)s) mp4_box(m, d, (size_t)s, 0, 0);
            free(d);
            break;
        }
        at += s;
    }
}

/* --- Matroska / WebM: elements with numbers of their own length ----------------------------------------- */
static int ebml_num(const unsigned char *d, size_t n, size_t *at, uint64_t *v, int strip) {
    int len = 1;
    unsigned char first;
    if (*at >= n) return 0;
    first = d[*at];
    while (len <= 8 && !(first & (0x80 >> (len - 1)))) len++;
    if (len > 8 || *at + (size_t)len > n) return 0;
    *v = strip ? first & (0xFF >> len) : first;
    for (int i = 1; i < len; i++) *v = *v << 8 | d[*at + (size_t)i];
    *at += (size_t)len;
    return len;
}
static double ebml_float(const unsigned char *p, size_t n) {
    if (n == 4) { uint32_t u = be32(p); float f; memcpy(&f, &u, 4); return f; }
    if (n == 8) { uint64_t u = be64(p); double f; memcpy(&f, &u, 8); return f; }
    return 0;
}
static void mkv_walk(CMediaInfo *m, const unsigned char *d, size_t n, int depth, double *scale, double *duration, int *video) {
    size_t at = 0;
    while (at < n && depth < 8) {
        uint64_t id, len;
        if (!ebml_num(d, n, &at, &id, 0) || !ebml_num(d, n, &at, &len, 1)) return;
        if (len > n - at) len = n - at;                     /* (cut off, or "unknown": what is here) */
        {
            const unsigned char *p = d + at;
            size_t l = (size_t)len;
            uint64_t u = 0;
            for (size_t i = 0; i < l && i < 8; i++) u = u << 8 | p[i];
            switch (id) {
            case 0x18538067: case 0x1549A966: case 0x1654AE6B: case 0xAE: mkv_walk(m, p, l, depth + 1, scale, duration, video); break;   /* Segment, Info, Tracks, TrackEntry */
            case 0xE0: *video = 1; mkv_walk(m, p, l, depth + 1, scale, duration, video); *video = 0; break;
            case 0xE1: mkv_walk(m, p, l, depth + 1, scale, duration, video); break;
            case 0x2AD7B1: *scale = (double)u; break;
            case 0x4489: *duration = ebml_float(p, l); break;
            case 0x7BA9: tag_text(3, p, l, m->title, sizeof(m->title)); break;
            case 0xB0: if (*video && !m->width) m->width = (int)u; break;
            case 0xBA: if (*video && !m->height) m->height = (int)u; break;
            case 0xB5: if (!m->rate) m->rate = (int)ebml_float(p, l); break;
            case 0x9F: if (!m->channels) m->channels = (int)u; break;
            case 0x86: {
                char c[32];
                tag_text(3, p, l, c, sizeof(c));
                if (c[0] == 'V' && !m->codec2[0]) snprintf(m->codec2, sizeof(m->codec2), "%s", c + 2);
                else if (c[0] == 'A' && !m->codec[0]) snprintf(m->codec, sizeof(m->codec), "%s", c + 2);
                break;
            }
            case 0x1F43B675: return;                        /* the first cluster: the film itself begins, the head is over */
            }
        }
        at += (size_t)len;
    }
}

/* --- All of them --------------------------------------------------------------------------------------- */
static void wav(CMediaInfo *m, const unsigned char *d, size_t n, uint64_t size) {
    uint32_t byte_rate = 0;
    snprintf(m->kind, sizeof(m->kind), "WAV");
    for (size_t at = 12; at + 8 <= n;) {
        uint32_t cs = le32(d + at + 4);
        if (!memcmp(d + at, "fmt ", 4) && cs >= 16 && at + 24 <= n) {
            unsigned fmt = le16(d + at + 8);
            m->channels = (int)le16(d + at + 10); m->rate = (int)le32(d + at + 12); byte_rate = le32(d + at + 16); m->bits = (int)le16(d + at + 22);
            snprintf(m->codec, sizeof(m->codec), "%s", fmt == 1 ? "PCM" : fmt == 3 ? "PCM (float)" : fmt == 0xFFFE ? "PCM (extensible)" : fmt == 0x55 ? "MP3" : "other");
        } else if (!memcmp(d + at, "data", 4) && byte_rate) { m->seconds = (double)(cs > size - at - 8 ? size - at - 8 : cs) / byte_rate; break; }
        if (cs > size) break;
        at += 8 + cs + (cs & 1);
    }
}

static void avi(CMediaInfo *m, const unsigned char *d, size_t n) {
    snprintf(m->kind, sizeof(m->kind), "AVI");
    for (size_t at = 12; at + 8 <= n; at++) {
        if (!memcmp(d + at, "avih", 4) && at + 8 + 40 <= n) {
            const unsigned char *h = d + at + 8;
            uint32_t us = le32(h), frames = le32(h + 16);
            m->width = (int)le32(h + 32); m->height = (int)le32(h + 36);
            m->seconds = (double)frames * us / 1e6;
        }
        if (!memcmp(d + at, "strh", 4) && at + 8 + 8 <= n) {
            char c[5] = {(char)d[at + 12], (char)d[at + 13], (char)d[at + 14], (char)d[at + 15], 0};
            if (!memcmp(d + at + 8, "vids", 4) && !m->codec2[0]) snprintf(m->codec2, sizeof(m->codec2), "%s", c);
        }
        if (!memcmp(d + at, "movi", 4)) break;
    }
}

static void flac(CMediaInfo *m, const unsigned char *d, size_t n) {
    snprintf(m->kind, sizeof(m->kind), "FLAC");
    snprintf(m->codec, sizeof(m->codec), "FLAC");
    for (size_t at = 4; at + 4 <= n;) {
        int type = d[at] & 127, last = d[at] & 128;
        size_t len = (size_t)d[at + 1] << 16 | (size_t)d[at + 2] << 8 | d[at + 3];
        const unsigned char *b = d + at + 4;
        if (len > n - at - 4) break;
        if (type == 0 && len >= 18) {
            uint64_t total = ((uint64_t)(b[13] & 15) << 32) | be32(b + 14);
            m->rate = (int)((uint32_t)b[10] << 12 | (uint32_t)b[11] << 4 | b[12] >> 4);
            m->channels = ((b[12] >> 1) & 7) + 1;
            m->bits = (((b[12] & 1) << 4) | (b[13] >> 4)) + 1;
            if (m->rate) m->seconds = (double)total / m->rate;
        } else if (type == 4) comments(m, b, len);
        at += 4 + len;
        if (last) break;
    }
}

static void ogg(CMediaInfo *m, int fd, const unsigned char *d, size_t n, uint64_t size) {
    int opus = 0;
    snprintf(m->kind, sizeof(m->kind), "Ogg");
    for (size_t at = 0; at + 27 <= n && at < 200000;) {          /* the first pages: the heads */
        int segs = d[at + 26];
        size_t body = at + 27 + (size_t)segs, len = 0;
        if (body > n) break;
        for (int i = 0; i < segs; i++) len += d[at + 27 + (size_t)i];
        if (body + len > n) break;
        {
            const unsigned char *p = d + body;
            if (len >= 16 && !memcmp(p, "\001vorbis", 7)) { snprintf(m->codec, sizeof(m->codec), "Vorbis"); m->channels = p[11]; m->rate = (int)le32(p + 12); }
            else if (len >= 16 && !memcmp(p, "OpusHead", 8)) { snprintf(m->codec, sizeof(m->codec), "Opus"); m->channels = p[9]; m->rate = (int)le32(p + 12); opus = 1; }
            else if (len > 7 && !memcmp(p, "\003vorbis", 7)) comments(m, p + 7, len - 7);
            else if (len > 8 && !memcmp(p, "OpusTags", 8)) comments(m, p + 8, len - 8);
        }
        at = body + len;
    }
    {   /* how long: the place of the last page (its "granule"), from the end of the file */
        size_t tail = size < 65536 ? (size_t)size : 65536;
        unsigned char *t = malloc(tail);
        if (t && fd_get(fd, size - tail, t, tail) == (int)tail)
            for (size_t i = tail >= 14 ? tail - 14 : 0; i > 0; i--)
                if (!memcmp(t + i, "OggS", 4)) { uint64_t g = le64(t + i + 6); int r = opus ? 48000 : m->rate; if (r && g != ~0ull) m->seconds = (double)g / r; break; }
        free(t);
    }
}

int c_media_info(const char *path, CMediaInfo *m, char *why, int max) {
    int fd = open(path, O_RDONLY);
    off_t end;
    uint64_t size;
    size_t n;
    unsigned char *d;
    memset(m, 0, sizeof(*m));
    if (fd < 0 || (end = lseek(fd, 0, SEEK_END)) < 0) { if (fd >= 0) close(fd); if (why) snprintf(why, (size_t)max, "The file cannot be read."); return -1; }
    size = (uint64_t)end;
    n = size < (2u << 20) ? (size_t)size : (2u << 20);
    if (!(d = malloc(n + 1)) || (size_t)fd_get(fd, 0, d, n) != n) { free(d); close(fd); if (why) snprintf(why, (size_t)max, "The file cannot be read."); return -1; }
    if (n >= 12 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WAVE", 4)) wav(m, d, n, size);
    else if (n >= 12 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "AVI ", 4)) avi(m, d, n);
    else if (n >= 4 && !memcmp(d, "fLaC", 4)) flac(m, d, n);
    else if (n >= 4 && !memcmp(d, "OggS", 4)) ogg(m, fd, d, n, size);
    else if (n >= 14 && !memcmp(d, "MThd", 4)) {
        snprintf(m->kind, sizeof(m->kind), "MIDI");
        m->tracks = (int)be16(d + 10);
        m->format = (int)be16(d + 8);
    } else if (n >= 12 && !memcmp(d + 4, "ftyp", 4)) {
        snprintf(m->kind, sizeof(m->kind), "MPEG-4");
        mp4(m, fd, size);
    } else if (n >= 4 && be32(d) == 0x1A45DFA3) {
        double scale = 1000000, duration = 0;
        int video = 0;
        snprintf(m->kind, sizeof(m->kind), "Matroska");
        mkv_walk(m, d, n, 0, &scale, &duration, &video);
        if (duration > 0) m->seconds = duration * scale / 1e9;
    } else if ((n >= 3 && !memcmp(d, "ID3", 3)) || (n >= 2 && d[0] == 0xFF && (d[1] & 0xE0) == 0xE0)) {
        snprintf(m->kind, sizeof(m->kind), "MP3");
        mp3(m, fd, d, n, size);
    } else {
        free(d);
        close(fd);
        if (why) snprintf(why, (size_t)max, "Colibri does not know this kind of sound or film.");
        return -1;
    }
    if (!(m->seconds >= 0 && m->seconds < 1e9)) m->seconds = 0;
    if (m->rate < 0 || m->rate > 10000000) m->rate = 0;
    free(d);
    close(fd);
    return 0;
}
