/* Colibri SDK -- archives: what is in a ZIP file, and taking one file out of it.
   For Preview (the contents of a ZIP, 3MF models, Word and Excel files: ZIPs inside) and for unpacking.

   Everything a ZIP says about itself is checked before it is used: where its parts are, how big
   they are and how many. A file comes out only whole and with the right checksum. The ZIP is read
   from memory or straight from its file (then only the parts that are needed). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <dirent.h>
#include "colibri.h"

#define MOST_ENTRIES 1000000

typedef struct { uint64_t at, packed, size; uint32_t crc; uint16_t method, flags; char *name; int folder, link; } Entry;
struct CZip {
    const unsigned char *data;          /* in memory, or ... */
    int fd;                             /* ... read from the file (-1: in memory) */
    uint64_t n;
    int count;
    Entry *e;
    char *names;
};

static int get(const CZip *z, uint64_t at, void *buf, size_t len) {      /* 0 = it is all there */
    if (at > z->n || len > z->n - at) return -1;
    if (z->fd < 0) { memcpy(buf, z->data + at, len); return 0; }
    if (lseek(z->fd, (off_t)at, SEEK_SET) < 0) return -1;
    for (size_t got = 0; got < len;) {
        ssize_t r = read(z->fd, (char *)buf + got, len - got);
        if (r <= 0) return -1;
        got += (size_t)r;
    }
    return 0;
}
static unsigned u16(const unsigned char *p) { return p[0] | p[1] << 8; }
static uint32_t u32(const unsigned char *p) { return (uint32_t)u16(p) | (uint32_t)u16(p + 2) << 16; }
static uint64_t u64(const unsigned char *p) { return (uint64_t)u32(p) | (uint64_t)u32(p + 4) << 32; }

/* the old DOS letters (names without the UTF-8 mark) -> UTF-8 */
static const unsigned short cp437[128] = {
    0xC7, 0xFC, 0xE9, 0xE2, 0xE4, 0xE0, 0xE5, 0xE7, 0xEA, 0xEB, 0xE8, 0xEF, 0xEE, 0xEC, 0xC4, 0xC5, 0xC9, 0xE6, 0xC6, 0xF4, 0xF6, 0xF2, 0xFB, 0xF9,
    0xFF, 0xD6, 0xDC, 0xA2, 0xA3, 0xA5, 0x20A7, 0x192, 0xE1, 0xED, 0xF3, 0xFA, 0xF1, 0xD1, 0xAA, 0xBA, 0xBF, 0x2310, 0xAC, 0xBD, 0xBC, 0xA1, 0xAB, 0xBB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510, 0x2514, 0x2534,
    0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567, 0x2568, 0x2564, 0x2565, 0x2559,
    0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580, 0x3B1, 0xDF, 0x393, 0x3C0, 0x3A3, 0x3C3, 0xB5,
    0x3C4, 0x3A6, 0x398, 0x3A9, 0x3B4, 0x221E, 0x3C6, 0x3B5, 0x2229, 0x2261, 0xB1, 0x2265, 0x2264, 0x2320, 0x2321, 0xF7, 0x2248, 0xB0, 0x2219, 0xB7,
    0x221A, 0x207F, 0xB2, 0x25A0, 0xA0};

static CZip *open_(CZip *z, char *why, int max) {
    unsigned char *tail = malloc(65557 + 131072), *raw = tail + 65557, *t, rec[46];       /* (raw: a name and its extra, 2 x 64 KB at most) */
    size_t tn = z->n < 65557 ? (size_t)z->n : 65557;
    uint64_t dir, dir_size, entries, at, names = 0;
    const char *problem = "This is not a ZIP file (or it is cut off).";
    long end = -1;
    z->e = 0; z->names = 0;
    if (!tail) { problem = "There is not enough memory for this ZIP."; goto bad; }
    if (tn < 22 || get(z, z->n - tn, tail, tn)) goto bad;
    for (long i = (long)tn - 22; i >= 0; i--) if (u32(tail + i) == 0x06054b50) { end = i; break; }
    if (end < 0) goto bad;
    t = tail + end;
    entries = u16(t + 10); dir_size = u32(t + 12); dir = u32(t + 16);
    if ((entries == 0xFFFF || dir == 0xFFFFFFFFu || dir_size == 0xFFFFFFFFu) && end >= 20 && u32(t - 20) == 0x07064b50) {   /* ZIP64 */
        unsigned char z64[56];
        if (get(z, u64(t - 12), z64, 56) || u32(z64) != 0x06064b50) goto bad;
        entries = u64(z64 + 32); dir_size = u64(z64 + 40); dir = u64(z64 + 48);
    }
    if (u16(t + 4) || u16(t + 6)) { problem = "This ZIP is one part of several; Colibri can only read whole ones."; goto bad; }
    if (entries > MOST_ENTRIES || dir > z->n || dir_size > z->n - dir || entries * 46 > dir_size) goto bad;
    z->e = calloc(entries ? (size_t)entries : 1, sizeof(Entry));
    if (!z->e) { problem = "There is not enough memory for this ZIP."; goto bad; }
    /* twice through the directory: first the size of all names, then the names */
    for (int pass = 0; pass < 2; pass++) {
        char *o = z->names;
        at = dir;
        for (uint64_t i = 0; i < entries; i++) {
            Entry *e = &z->e[i];
            unsigned nl, xl, cl;
            if (get(z, at, rec, 46) || u32(rec) != 0x02014b50) goto bad;
            nl = u16(rec + 28); xl = u16(rec + 30); cl = u16(rec + 32);
            if (at + 46 + nl + xl + cl > dir + dir_size) goto bad;
            if (!pass) { names += (uint64_t)nl * 3 + 1; at += 46 + nl + xl + cl; continue; }
            e->flags = (uint16_t)u16(rec + 8); e->method = (uint16_t)u16(rec + 10); e->crc = u32(rec + 16);
            e->packed = u32(rec + 20); e->size = u32(rec + 24); e->at = u32(rec + 42);
            e->link = rec[5] == 3 && (u32(rec + 38) >> 16 & 0170000) == 0120000;      /* (made on Unix: a link) */
            {
                unsigned char *x;
                if (get(z, at + 46, raw, nl + xl)) goto bad;
                for (x = raw + nl; x + 4 <= raw + nl + xl; x += 4 + u16(x + 2)) {     /* ZIP64: the big numbers come here */
                    if (u16(x) == 0x0001) {
                        unsigned char *v = x + 4, *ve = x + 4 + u16(x + 2);
                        if (ve > raw + nl + xl) break;
                        if (e->size == 0xFFFFFFFFu && v + 8 <= ve) { e->size = u64(v); v += 8; }
                        if (e->packed == 0xFFFFFFFFu && v + 8 <= ve) { e->packed = u64(v); v += 8; }
                        if (e->at == 0xFFFFFFFFu && v + 8 <= ve) e->at = u64(v);
                    }
                }
                e->name = o;
                for (unsigned k = 0; k < nl; k++) {
                    unsigned c = raw[k];
                    if (c >= 0x80 && !(e->flags & 0x800)) o += c_utf8_encode(o, cp437[c - 128]);
                    else *o++ = c ? (char)c : '_';
                }
                *o++ = 0;
                e->folder = nl && (e->name[nl - 1] == '/' || e->name[strlen(e->name) - 1] == '\\');
            }
            at += 46 + nl + xl + cl;
        }
        if (!pass && !(z->names = malloc(names ? (size_t)names : 1))) { problem = "There is not enough memory for this ZIP."; goto bad; }
    }
    z->count = (int)entries;
    free(tail);
    return z;
bad:
    free(tail);
    if (why && max > 0) snprintf(why, (size_t)max, "%s", problem);
    if (z->fd >= 0) close(z->fd);
    free(z->e); free(z->names); free(z);
    return 0;
}

CZip *c_zip_open(const unsigned char *data, size_t n, char *why, int max) {
    CZip *z = calloc(1, sizeof(CZip));
    if (!z) return 0;
    z->data = data; z->n = n; z->fd = -1;
    return open_(z, why, max);
}

CZip *c_zip_open_file(const char *path, char *why, int max) {
    CZip *z = calloc(1, sizeof(CZip));
    off_t end;
    if (!z) return 0;
    z->fd = open(path, O_RDONLY);
    if (z->fd < 0 || (end = lseek(z->fd, 0, SEEK_END)) < 0) {
        if (why && max > 0) snprintf(why, (size_t)max, "The file cannot be read.");
        if (z->fd >= 0) close(z->fd);
        free(z);
        return 0;
    }
    z->n = (uint64_t)end;
    return open_(z, why, max);
}

void c_zip_close(CZip *z) {
    if (!z) return;
    if (z->fd >= 0) close(z->fd);
    free(z->e); free(z->names); free(z);
}

int c_zip_count(const CZip *z) { return z ? z->count : 0; }

int c_zip_entry(const CZip *z, int i, CZipEntry *out) {
    const Entry *e;
    if (!z || i < 0 || i >= z->count) return -1;
    e = &z->e[i];
    out->name = e->name;
    out->size = e->size;
    out->packed = e->packed;
    out->folder = e->folder;
    out->link = e->link;
    out->locked = (e->flags & 1) != 0;
    out->readable = !out->locked && (e->method == 0 || e->method == 8);
    return 0;
}

int c_zip_find(const CZip *z, const char *name) {
    if (!z) return -1;
    while (*name == '/') name++;
    for (int i = 0; i < z->count; i++) if (!strcmp(z->e[i].name, name)) return i;
    for (int i = 0; i < z->count; i++) if (!strcasecmp(z->e[i].name, name)) return i;      /* (made on Windows: big and small letters mixed) */
    return -1;
}

unsigned char *c_zip_read(const CZip *z, int i, size_t most, size_t *n, char *why, int max) {
    const Entry *e;
    unsigned char head[30], *packed = 0, *out = 0;
    const char *problem = "This part of the ZIP is damaged.";
    uint64_t at;
    if (!z || i < 0 || i >= z->count) return 0;
    e = &z->e[i];
    if (e->flags & 1) { problem = "This part of the ZIP is locked with a password."; goto bad; }
    if (e->method != 0 && e->method != 8) { problem = "This part of the ZIP is packed in a way Colibri does not know yet."; goto bad; }
    if (e->size > most || e->size > ((uint64_t)1 << 40)) { problem = "This part of the ZIP is too big."; goto bad; }
    if (get(z, e->at, head, 30) || u32(head) != 0x04034b50) goto bad;
    at = e->at + 30 + u16(head + 26) + u16(head + 28);
    if (at > z->n || e->packed > z->n - at || (e->method == 0 && e->packed != e->size)) goto bad;
    if (!(packed = malloc(e->packed ? (size_t)e->packed : 1)) || get(z, at, packed, (size_t)e->packed)) { problem = "There is not enough memory for it."; goto bad; }
    if (e->method == 0 || !e->size) { out = packed; packed = 0; *n = (size_t)e->size; }
    else {
        size_t got = 0;
        out = c_inflate_most(packed, (size_t)e->packed, &got, (size_t)e->size);
        if (!out || got != e->size) goto bad;
        *n = got;
    }
    free(packed);
    packed = 0;
    if (c_crc32(out, *n) != e->crc) { problem = "This part of the ZIP is damaged (its checksum is wrong)."; free(out); out = 0; goto bad; }
    return out;
bad:
    free(packed);
    free(out);
    if (why && max > 0) snprintf(why, (size_t)max, "%s", problem);
    return 0;
}

/* --- Any archive: ZIP, TAR, TAR packed with gzip, a single gzip file -------------------------------------- */
#define MOST_TAR ((size_t)1 << 30)      /* a TAR is read whole (from the stick into memory anyway) */
typedef struct { char *name; uint64_t at, size; int folder, link; } TarEntry;
struct CArchive {
    CZip *zip;
    unsigned char *data;                /* TAR (unpacked from gzip if it was), or the one gzip file */
    size_t n;
    TarEntry *t;
    int count, single;                  /* single: a gzip file that is no TAR: one file */
    char kind[24], single_name[200];
};

static uint64_t octal(const unsigned char *p, int len) {   /* TAR numbers: octal text, or (big ones) binary with the top bit */
    uint64_t v = 0;
    if (p[0] & 0x80) { for (int i = 1; i < len; i++) v = v << 8 | p[i]; return v; }
    for (int i = 0; i < len && (p[i] == ' ' || p[i] == '0' || (p[i] >= '1' && p[i] <= '7')); i++) if (p[i] != ' ') v = v * 8 + (uint64_t)(p[i] - '0');
    return v;
}

static int tar_read(CArchive *a, char *why, int max) {
    size_t at = 0;
    int cap = 0;
    char long_name[1024] = "";
    while (at + 512 <= a->n) {
        const unsigned char *h = a->data + at;
        unsigned sum = 0, want;
        uint64_t size;
        char name[1024];
        int type;
        if (!h[0]) break;                                   /* the end: blocks of zeros */
        for (int i = 0; i < 512; i++) sum += i >= 148 && i < 156 ? ' ' : h[i];
        want = (unsigned)octal(h + 148, 8);
        if (sum != want) { if (why) snprintf(why, (size_t)max, "The TAR file is damaged (a checksum is wrong)."); return -1; }
        size = octal(h + 124, 12);
        type = h[156];
        if (size > a->n - at - 512) { if (why) snprintf(why, (size_t)max, "The TAR file is cut off."); return -1; }
        if (long_name[0]) snprintf(name, sizeof(name), "%s", long_name);
        else if (!memcmp(h + 257, "ustar", 5) && h[345]) snprintf(name, sizeof(name), "%.155s/%.100s", (const char *)h + 345, (const char *)h);
        else snprintf(name, sizeof(name), "%.100s", (const char *)h);
        long_name[0] = 0;
        if (type == 'L') {                                  /* GNU: the next one's long name */
            size_t l = size < sizeof(long_name) - 1 ? (size_t)size : sizeof(long_name) - 1;
            memcpy(long_name, h + 512, l); long_name[l] = 0;
        } else if (type == 'x') {                           /* pax: "len path=name\n" ... */
            const char *p = (const char *)h + 512, *e = p + size;
            while (p < e) {
                const char *sp = memchr(p, ' ', (size_t)(e - p)), *nl;
                long len = strtol(p, 0, 10);
                if (!sp || len <= 0 || len > e - p) break;
                nl = p + len;
                if (nl - sp > 6 && !memcmp(sp + 1, "path=", 5)) { size_t l = (size_t)(nl - sp - 7); if (l > sizeof(long_name) - 1) l = sizeof(long_name) - 1; memcpy(long_name, sp + 6, l); long_name[l] = 0; }
                p = nl;
            }
        } else if (type == '0' || type == 0 || type == '7' || type == '5' || type == '1' || type == '2') {
            TarEntry *t;
            if (a->count >= MOST_ENTRIES) { if (why) snprintf(why, (size_t)max, "The archive has too many files."); return -1; }
            if (a->count == cap) {
                TarEntry *q = realloc(a->t, (size_t)(cap = cap ? cap * 2 : 256) * sizeof(TarEntry));
                if (!q) { if (why) snprintf(why, (size_t)max, "There is not enough memory for it."); return -1; }
                a->t = q;
            }
            t = &a->t[a->count];
            if (!(t->name = strdup(name))) { if (why) snprintf(why, (size_t)max, "There is not enough memory for it."); return -1; }
            a->count++;
            t->at = at + 512;
            t->folder = type == '5' || (name[0] && name[strlen(name) - 1] == '/');
            t->link = type == '1' || type == '2';
            t->size = t->folder || t->link ? 0 : size;
        }                                                   /* (others: devices, 'g' ...: passed over) */
        at += 512 + (size_t)((size + 511) & ~(uint64_t)511);
    }
    return 0;
}

CArchive *c_archive_open(const char *path, char *why, int max) {
    CArchive *a = calloc(1, sizeof(CArchive));
    unsigned char head[4] = {0};
    int fd;
    if (!a) return 0;
    fd = open(path, O_RDONLY);
    if (fd < 0 || read(fd, head, 4) < 2) { if (fd >= 0) close(fd); free(a); if (why) snprintf(why, (size_t)max, "The file cannot be read."); return 0; }
    close(fd);
    if (head[0] == 'P' && head[1] == 'K') {
        if (!(a->zip = c_zip_open_file(path, why, max))) { free(a); return 0; }
        a->count = c_zip_count(a->zip);
        snprintf(a->kind, sizeof(a->kind), "ZIP");
        return a;
    }
    {
        size_t n;
        unsigned char *d = c_file_load(path, MOST_TAR, &n, 0);
        if (!d) { free(a); if (why) snprintf(why, (size_t)max, "The archive is too big for the memory."); return 0; }
        if (n >= 2 && d[0] == 0x1F && d[1] == 0x8B) {
            size_t m = 0;
            unsigned char *u = c_inflate_gzip(d, n, &m);
            free(d);
            if (!u) { free(a); if (why) snprintf(why, (size_t)max, "The gzip file is damaged."); return 0; }
            d = u; n = m;
            snprintf(a->kind, sizeof(a->kind), "GZIP");
        }
        a->data = d; a->n = n;
        if (n >= 262 && !memcmp(d + 257, "ustar", 5)) snprintf(a->kind, sizeof(a->kind), a->kind[0] ? "TAR (gzip)" : "TAR");
        else if (a->kind[0]) {                              /* one gzip file, no TAR in it */
            const char *e = c_path_name(path);
            size_t l = strlen(e);
            a->single = 1;
            snprintf(a->single_name, sizeof(a->single_name), "%.*s", (int)(l > 3 && !strcasecmp(e + l - 3, ".gz") ? l - 3 : l), e);
            if (l > 4 && !strcasecmp(e + l - 4, ".tgz")) snprintf(a->single_name, sizeof(a->single_name), "%.*s.tar", (int)(l - 4), e);
            a->count = 1;
            return a;
        } else if (!(n >= 512 && octal(d + 148, 8))) { c_archive_close(a); if (why) snprintf(why, (size_t)max, "This is no archive Colibri knows."); return 0; }
        else snprintf(a->kind, sizeof(a->kind), "TAR");     /* (an old TAR without "ustar") */
        if (tar_read(a, why, max) < 0) { c_archive_close(a); return 0; }
    }
    return a;
}

void c_archive_close(CArchive *a) {
    if (!a) return;
    c_zip_close(a->zip);
    for (int i = 0; i < a->count && a->t; i++) free(a->t[i].name);
    free(a->t);
    free(a->data);
    free(a);
}

int c_archive_count(const CArchive *a) { return a ? a->count : 0; }
const char *c_archive_kind(const CArchive *a) { return a ? a->kind : ""; }

int c_archive_entry(const CArchive *a, int i, CArchiveEntry *e) {
    memset(e, 0, sizeof(*e));
    if (!a || i < 0 || i >= a->count) return -1;
    if (a->zip) {
        CZipEntry z;
        c_zip_entry(a->zip, i, &z);
        e->name = z.name; e->size = z.size; e->folder = z.folder; e->link = z.link; e->locked = z.locked; e->readable = z.readable;
    } else if (a->single) { e->name = a->single_name; e->size = a->n; e->readable = 1; }
    else { e->name = a->t[i].name; e->size = a->t[i].size; e->folder = a->t[i].folder; e->link = a->t[i].link; e->readable = !e->link; }
    return 0;
}

unsigned char *c_archive_read(const CArchive *a, int i, size_t most, size_t *n, char *why, int max) {
    const unsigned char *src;
    size_t len;
    unsigned char *out;
    if (!a || i < 0 || i >= a->count) return 0;
    if (a->zip) return c_zip_read(a->zip, i, most, n, why, max);
    if (a->single) { src = a->data; len = a->n; }
    else { if (a->t[i].folder || a->t[i].link) return 0; src = a->data + a->t[i].at; len = (size_t)a->t[i].size; }
    if (len > most) { if (why) snprintf(why, (size_t)max, "This part of the archive is too big."); return 0; }
    if (!(out = malloc(len ? len : 1))) { if (why) snprintf(why, (size_t)max, "There is not enough memory for it."); return 0; }
    memcpy(out, src, len);
    *n = len;
    return out;
}

/* --- Unpacking ---------------------------------------------------------------------------------------- */
/* A name out of an archive as a safe path inside the new folder: "a/b.txt". 0 = dangerous (.. or from the
   top of the disk): then nothing at all is unpacked. Letters a FAT stick cannot keep become _ */
static int safe_name(const char *in, char *out, int max) {
    int k = 0, depth = 0;
    if (in[0] == '/' || in[0] == '\\' || (in[0] && in[1] == ':')) return 0;
    while (*in) {
        char part[256];
        int p = 0;
        while (*in == '/' || *in == '\\') in++;
        while (*in && *in != '/' && *in != '\\') { if (p < 200) part[p++] = *in; in++; }
        part[p] = 0;
        if (!strcmp(part, "..")) return 0;
        if (!strcmp(part, ".")) continue;
        while (p && (part[p - 1] == ' ' || part[p - 1] == '.')) part[--p] = 0;     /* (FAT, Windows: no dot or space at the end) */
        if (!p) continue;
        for (int i = 0; i < p; i++) if ((unsigned char)part[i] < 32 || strchr("<>:\"|?*", part[i])) part[i] = '_';
        if (++depth > 64 || k + p + 2 > max) return 0;
        k += snprintf(out + k, (size_t)(max - k), "%s%s", k ? "/" : "", part);
    }
    out[k] = 0;
    return 1;
}

/* hidden folders of an unpacking that was ended halfway (power gone, the program ended): ".unpacking <pid> ..." of
   programs that run no more are taken away */
static void sweep(const char *folder) {
    static CProcess list[64];
    int n = c_processes(list, 64);                          /* (64 at most: then some may be missing -- nothing is taken away) */
    DIR *d = opendir(folder);
    struct dirent *de;
    while (d && (de = readdir(d))) {
        int pid, alive = 0;
        char p[700];
        if (strncmp(de->d_name, ".unpacking ", 11) || sscanf(de->d_name + 11, "%d", &pid) != 1 || pid == (int)getpid()) continue;
        for (int i = 0; i < n; i++) alive |= list[i].pid == pid;
        if (alive || n <= 0 || n >= 64) continue;
        snprintf(p, sizeof(p), "%s/%s", folder, de->d_name);
        c_remove_all(p);
    }
    if (d) closedir(d);
}

int c_unpack(const char *path, char *made, int made_max, char *why, int max, int (*step)(void *ctx, uint64_t done, uint64_t all), void *ctx) {
    char tmp_why[160], folder[512], base[256], tmp[700], target[700];
    const char *problem = 0;
    CArchive *a;
    uint64_t all = 0, done = 0;
    int count, links = 0, ok = 1, single;
    if (!why) { why = tmp_why; max = sizeof(tmp_why); }
    why[0] = 0;
    if (made && made_max > 0) made[0] = 0;
    if (!(a = c_archive_open(path, why, max))) return -1;
    count = c_archive_count(a);
    single = a->single;
    /* first everything is checked: names, locks, sizes; only then is anything written */
    for (int i = 0; i < count && !problem; i++) {
        CArchiveEntry e;
        char safe[600];
        c_archive_entry(a, i, &e);
        if (!safe_name(e.name, safe, sizeof(safe))) { snprintf(why, (size_t)max, "The archive has a dangerous name in it (\"%.60s\"): nothing was unpacked.", e.name); problem = why; }
        else if (e.locked) problem = "The archive is locked with a password; Colibri cannot unpack such archives yet.";
        else if (!e.folder && !e.link && !e.readable) problem = "The archive is packed in a way Colibri does not know yet.";
        else all += e.size;
    }
    if (!problem) {
        CSysInfo si;
        CDiskInfo di;
        uint64_t room = (uint64_t)1 << 40;
        if (c_sysinfo(&si) == 0 && si.mem_total) {          /* the files live in memory: some must stay free */
            uint64_t keep = si.mem_total / 8 > ((uint64_t)256 << 20) ? si.mem_total / 8 : ((uint64_t)256 << 20);
            room = si.mem_free > keep ? si.mem_free - keep : 0;
        }
        if (c_disk_info(&di) == 0 && di.found && di.saving && di.free != ~0ull && di.free < room) room = di.free;
        if (all > room) problem = "There is not enough room for what is in the archive.";
        else if (count > 100000) problem = "The archive has too many files.";
    }
    if (problem) { if (problem != why) snprintf(why, (size_t)max, "%s", problem); c_archive_close(a); return -1; }
    /* the name: "Photos.zip" -> "Photos"; a single gzip file: its own name */
    snprintf(base, sizeof(base), "%s", single ? a->single_name : c_path_name(path));
    if (!single) {
        static const char *const ends[] = {".tar.gz", ".tgz", ".tar", ".zip", ".gz"};
        size_t l = strlen(base);
        for (unsigned i = 0; i < sizeof(ends) / sizeof(ends[0]); i++) {
            size_t el = strlen(ends[i]);
            if (l > el && !strcasecmp(base + l - el, ends[i])) { base[l - el] = 0; break; }
        }
    }
    /* first into a hidden folder next to it (else in Documents); only when all is there, it gets its name */
    c_path_folder(path, folder, sizeof(folder));
    tmp[0] = 0;
    for (int place = 0; place < 2 && !tmp[0]; place++) {
        sweep(place ? "/documents" : folder);
        snprintf(tmp, sizeof(tmp), "%s/.unpacking %d %s", place ? "/documents" : folder, (int)getpid(), base);
        if (mkdir(tmp, 0755) == 0) { if (place) snprintf(folder, sizeof(folder), "/documents"); }
        else tmp[0] = 0;
    }
    if (!tmp[0]) { snprintf(why, (size_t)max, "Nothing can be written here."); c_archive_close(a); return -1; }
    for (int i = 0; i < count && ok; i++) {
        CArchiveEntry e;
        char safe[600], out[1400];
        unsigned char *d;
        size_t n;
        FILE *f;
        struct stat st;
        c_archive_entry(a, i, &e);
        safe_name(e.name, safe, sizeof(safe));
        if (e.link) { links++; continue; }                  /* (links are not made: they could point anywhere) */
        if (single) snprintf(out, sizeof(out), "%s/%s", tmp, base);
        else if (!safe[0]) continue;
        else snprintf(out, sizeof(out), "%s/%s", tmp, safe);
        if (strlen(out) > 600) { snprintf(why, (size_t)max, "A name in the archive is too long."); ok = 0; break; }
        if (c_make_folders(out) < 0) { snprintf(why, (size_t)max, "A folder could not be made (\"%.60s\").", safe); ok = 0; break; }
        if (e.folder) {
            if (stat(out, &st) < 0 && mkdir(out, 0755) < 0) { snprintf(why, (size_t)max, "A folder could not be made (\"%.60s\").", safe); ok = 0; }
            continue;
        }
        c_name_free(out, sizeof(out));                           /* (the same name twice in it: the second gets " 2") */
        if (a->zip) { if (!(d = c_archive_read(a, i, (size_t)1 << 31, &n, why, max))) { ok = 0; break; } }
        else { d = single ? a->data : a->data + a->t[i].at; n = single ? a->n : (size_t)a->t[i].size; }     /* (a TAR is in memory already: no copy) */
        f = fopen(out, "w");
        if (!f || fwrite(d, 1, n, f) != n) ok = 0;
        if (f && fclose(f) != 0) ok = 0;
        if (!ok) snprintf(why, (size_t)max, "\"%.60s\" could not be written (the stick may be full).", safe);
        if (a->zip) free(d);
        done += n;
        if (ok && step && !step(ctx, done, all)) { snprintf(why, (size_t)max, "Stopped: nothing was unpacked."); ok = 0; }
    }
    c_archive_close(a);
    if (ok) {
        char from[800];
        snprintf(from, sizeof(from), "%s/%s", tmp, base);
        snprintf(target, sizeof(target), "%s/%s", folder, base);
        c_name_free(target, sizeof(target));
        if (rename(single ? from : tmp, target) < 0) { snprintf(why, (size_t)max, "The unpacked files could not be put in place."); ok = 0; }
    }
    c_remove_all(tmp);                                      /* (on success: only the empty hidden folder of a gzip file) */
    if (!ok) return -1;
    if (made && made_max > 0) snprintf(made, (size_t)made_max, "%s", target);
    if (links) snprintf(why, (size_t)max, "%d link%s in the archive %s left out.", links, links == 1 ? "" : "s", links == 1 ? "was" : "were");
    return 0;
}
