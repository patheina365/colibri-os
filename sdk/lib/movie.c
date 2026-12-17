/* Colibri OS SDK -- the pictures of c_video_frame as an .mp4 file (see colibri.h, "Video").
   It stays in memory until c_movie_end and is written in one go then: Colibri saves a file
   again as a whole whenever it changed, a growing film would never stop being written. */
#include <colibri.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define HEAD 32                 /* ftyp and the head of mdat */
typedef struct { uint32_t at, bytes; uint64_t time; int key; } Sample;
#define BLOCK (1 << 20)
struct CMovie {
    char path[512];
    uint8_t **block;            /* the film, BLOCK bytes each */
    int blocks;
    int w, h, n, max, bad;
    uint64_t pos, start;
    Sample *s;
    uint8_t sps[64], pps[32];
    int sps_n, pps_n;
};

typedef struct { uint8_t *b; size_t n, max; int bad; } Box;
static void raw(Box *o, const void *p, size_t n) {
    if (o->n + n > o->max) {
        size_t max = (o->n + n) * 2 + 1024;
        uint8_t *b = realloc(o->b, max);
        if (!b) { o->bad = 1; return; }
        o->b = b; o->max = max;
    }
    memcpy(o->b + o->n, p, n);
    o->n += n;
}
static void u32(Box *o, uint32_t v) { uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}; raw(o, b, 4); }
static void u16(Box *o, uint32_t v) { uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v}; raw(o, b, 2); }
static void none(Box *o, int n) { static const uint8_t z[80]; raw(o, z, (size_t)n); }
static size_t begin(Box *o, const char *name) { size_t at = o->n; u32(o, 0); raw(o, name, 4); return at; }
static void end(Box *o, size_t at) {
    uint32_t n = (uint32_t)(o->n - at);
    if (o->bad) return;
    o->b[at] = (uint8_t)(n >> 24); o->b[at + 1] = (uint8_t)(n >> 16); o->b[at + 2] = (uint8_t)(n >> 8); o->b[at + 3] = (uint8_t)n;
}
static void matrix(Box *o) { static const uint32_t m[9] = {0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000}; for (int i = 0; i < 9; i++) u32(o, m[i]); }

static int keep(CMovie *m, const uint8_t *d, size_t n) {
    while (n) {
        size_t at = (size_t)(m->pos - HEAD), in = at % BLOCK, k = BLOCK - in < n ? BLOCK - in : n;
        if (at / BLOCK == (size_t)m->blocks) {
            uint8_t **b = m->blocks % 256 ? m->block : realloc(m->block, (size_t)(m->blocks + 256) * sizeof(*b));
            if (!b) return 0;
            m->block = b;
            if (!(b[m->blocks] = malloc(BLOCK))) return 0;
            m->blocks++;
        }
        memcpy(m->block[at / BLOCK] + in, d, k);
        d += k; n -= k; m->pos += k;
    }
    return 1;
}

CMovie *c_movie_new(const char *path, int w, int h) {
    CMovie *m = calloc(1, sizeof(CMovie));
    if (!m) return 0;
    snprintf(m->path, sizeof(m->path), "%s", path);
    m->w = w; m->h = h;
    m->pos = HEAD;
    return m;
}

int c_movie_add(CMovie *m, const uint8_t *d, int bytes, int key, uint64_t time) {
    uint32_t total = 0, at = 0;
    int i = 0;
    if (m->bad) return m->bad;
    if (bytes <= 0) return 0;
    if (m->pos + (uint64_t)bytes > 0xF0000000u) return m->bad = -C_EINVAL;      /* (FAT32: at most 4 GB in a file) */
    if (m->n == m->max) {
        Sample *s = realloc(m->s, (size_t)(m->max + 4096) * sizeof(Sample));
        if (!s) return m->bad = -C_ENOMEM;
        m->s = s;
        m->max += 4096;
    }
    while (i + 4 < bytes) {                             /* units after 00 00 00 01 -> units after their length */
        int from = i + 4, to = from, kind = d[from] & 31, n;
        uint8_t len[4];
        while (to + 4 <= bytes && (d[to] || d[to + 1] || d[to + 2] || d[to + 3] != 1)) to++;
        if (to + 4 > bytes) to = bytes;
        n = to - from;
        if (kind == 7) { if (n <= (int)sizeof(m->sps) && !m->sps_n) { memcpy(m->sps, d + from, (size_t)n); m->sps_n = n; } }
        else if (kind == 8) { if (n <= (int)sizeof(m->pps) && !m->pps_n) { memcpy(m->pps, d + from, (size_t)n); m->pps_n = n; } }
        else {
            len[0] = (uint8_t)(n >> 24); len[1] = (uint8_t)(n >> 16); len[2] = (uint8_t)(n >> 8); len[3] = (uint8_t)n;
            if (!total) at = (uint32_t)m->pos;
            if (!keep(m, len, 4) || !keep(m, d + from, (size_t)n)) return m->bad = -C_ENOMEM;
            total += (uint32_t)n + 4;
        }
        i = to;
    }
    if (!m->n) m->start = time;
    m->s[m->n++] = (Sample){at, total, time - m->start, key};
    return 0;
}

int c_movie_end(CMovie *m, uint64_t time) {
    Box o = {0};
    size_t moov, trak, mdia, minf, stbl, b;
    uint32_t length = m->n ? (uint32_t)(time - m->start) : 0, keys = 0, size = 0, at = HEAD;
    uint8_t head[HEAD + 1] = {0, 0, 0, 24, 'f', 't', 'y', 'p', 'i', 's', 'o', 'm', 0, 0, 2, 0, 'i', 's', 'o', 'm', 'a', 'v', 'c', '1', 0, 0, 0, 0, 'm', 'd', 'a', 't'};
    FILE *f;
    int r;
    /* (a picture that did not fit any more is not in the list: the film ends with the last whole one) */
    if (m->n) size = m->s[m->n - 1].at + m->s[m->n - 1].bytes;
    for (int i = 0; i < 4; i++) head[24 + i] = (uint8_t)((size - 24) >> (24 - 8 * i));
    if (m->n && length <= m->s[m->n - 1].time) length = (uint32_t)m->s[m->n - 1].time + 40;
    for (int i = 0; i < m->n; i++) keys += m->s[i].key != 0;
    moov = begin(&o, "moov");
    b = begin(&o, "mvhd"); none(&o, 12); u32(&o, 1000); u32(&o, length); u32(&o, 0x10000); u16(&o, 0x100); none(&o, 10); matrix(&o); none(&o, 24); u32(&o, 2); end(&o, b);
    trak = begin(&o, "trak");
    b = begin(&o, "tkhd"); u32(&o, 3); none(&o, 8); u32(&o, 1); none(&o, 4); u32(&o, length); none(&o, 16); matrix(&o); u32(&o, (uint32_t)m->w << 16); u32(&o, (uint32_t)m->h << 16); end(&o, b);
    mdia = begin(&o, "mdia");
    b = begin(&o, "mdhd"); none(&o, 12); u32(&o, 1000); u32(&o, length); u16(&o, 0x55C4); u16(&o, 0); end(&o, b);
    b = begin(&o, "hdlr"); none(&o, 8); raw(&o, "vide", 4); none(&o, 12); raw(&o, "Video", 6); end(&o, b);
    minf = begin(&o, "minf");
    b = begin(&o, "vmhd"); u32(&o, 1); none(&o, 8); end(&o, b);
    { size_t dinf = begin(&o, "dinf"), dref = begin(&o, "dref"), url; u32(&o, 0); u32(&o, 1); url = begin(&o, "url "); u32(&o, 1); end(&o, url); end(&o, dref); end(&o, dinf); }
    stbl = begin(&o, "stbl");
    {   size_t stsd = begin(&o, "stsd"), avc1, avcc;
        uint8_t h[5] = {1, m->sps[1], m->sps[2], m->sps[3], 0xFF};
        u32(&o, 0); u32(&o, 1);
        avc1 = begin(&o, "avc1");
        none(&o, 6); u16(&o, 1); none(&o, 16); u16(&o, (uint32_t)m->w); u16(&o, (uint32_t)m->h); u32(&o, 0x480000); u32(&o, 0x480000); none(&o, 4); u16(&o, 1); none(&o, 32); u16(&o, 24); u16(&o, 0xFFFF);
        avcc = begin(&o, "avcC");
        raw(&o, h, 5); raw(&o, "\xE1", 1); u16(&o, (uint32_t)m->sps_n); raw(&o, m->sps, (size_t)m->sps_n); raw(&o, "\1", 1); u16(&o, (uint32_t)m->pps_n); raw(&o, m->pps, (size_t)m->pps_n);
        end(&o, avcc);
        {   size_t colr = begin(&o, "colr"); raw(&o, "nclx", 4); u16(&o, 1); u16(&o, 1); u16(&o, 1); none(&o, 1); end(&o, colr); }
        end(&o, avc1);
        end(&o, stsd);
    }
    b = begin(&o, "stts"); u32(&o, 0); u32(&o, (uint32_t)m->n);                   /* how long each one stays */
    for (int i = 0; i < m->n; i++) { u32(&o, 1); u32(&o, (uint32_t)((i + 1 < m->n ? m->s[i + 1].time : length) - m->s[i].time)); }
    end(&o, b);
    b = begin(&o, "stss"); u32(&o, 0); u32(&o, keys); for (int i = 0; i < m->n; i++) if (m->s[i].key) u32(&o, (uint32_t)i + 1); end(&o, b);
    b = begin(&o, "stsc"); u32(&o, 0); u32(&o, 1); u32(&o, 1); u32(&o, 1); u32(&o, 1); end(&o, b);
    b = begin(&o, "stsz"); u32(&o, 0); u32(&o, 0); u32(&o, (uint32_t)m->n); for (int i = 0; i < m->n; i++) u32(&o, m->s[i].bytes); end(&o, b);
    b = begin(&o, "stco"); u32(&o, 0); u32(&o, (uint32_t)m->n); for (int i = 0; i < m->n; i++) u32(&o, m->s[i].at); end(&o, b);
    end(&o, stbl); end(&o, minf); end(&o, mdia); end(&o, trak); end(&o, moov);
    r = m->n && !o.bad && (f = c_save_begin(m->path)) != 0;
    if (r) {
        ftruncate(fileno(f), (off_t)(size + o.n));      /* all its room at once */
        r = fwrite(head, 1, HEAD, f) == HEAD;
        for (int i = 0; i < m->blocks && r && at < size; i++) {
            size_t k = size - at < BLOCK ? size - at : BLOCK;
            r = fwrite(m->block[i], 1, k, f) == k;
            at += (uint32_t)k;
            free(m->block[i]);                          /* (the file is in memory, too) */
            m->block[i] = 0;
        }
        r = r && fwrite(o.b, 1, o.n, f) == o.n;
        if (c_save_end(f, m->path) != 0) r = 0;
        else if (!r) remove(m->path);                   /* no half film */
    }
    for (int i = 0; i < m->blocks; i++) free(m->block[i]);
    free(m->block);
    free(o.b);
    free(m->s);
    free(m);
    return r ? 0 : -1;
}
