/* Colibri OS -- saving to the stick (FAT32).

   At start all files are copied from \COLIBRI on the stick into memory
   (boot.c, files.c). Programs change them there. This file writes every
   change back to the stick, a moment later, through our own USB driver:

     - only a stick that has a COLIBRI folder at the top is ever written to
     - only things inside that COLIBRI folder are touched
     - long file names (like Windows and macOS write them) are understood

   A FAT32 stick in short: the disk is cut into "clusters" (a few KB each).
   A big table (the FAT) says for every cluster which cluster comes next in
   the same file. Folders are files full of 32-byte entries: name, first
   cluster, size. */
#include "kernel.h"
#include "fat_name.h"

/* An open FAT32 part. Normally the one Colibri saves to ("home"); the installer and the
   updater open a second one for a while: vol_use() puts one aside and takes the other. */
typedef struct {
    int disk;                          /* the drive (disk.c list), -1 = none */
    u64 part, blocks;                  /* where the part begins (block), how big it is */
    u32 bps, spc, cluster_bytes;       /* bytes per sector, sectors per cluster */
    u32 fat_start, fat_size, nfats, data_start, clusters, root_cluster, fsinfo;
    u32 base;                          /* first cluster of the folder all paths start in (\COLIBRI) */
    u32 free_hint;
    u32 free_count;                    /* free clusters as FSInfo says (0xFFFFFFFF = unknown) */
    int free_changed;
} Volume;
static Volume vol = {.disk = -1, .free_hint = 2, .free_count = 0xFFFFFFFF};
static u8 *sector_buf;                 /* one page for small jobs */

/* --- Blocks ----------------------------------------------------------------- */
static int rd(u64 sector, u32 count, void *buf) { return drive_read(vol.disk, vol.part + sector, count, buf); }
static int wr(u64 sector, u32 count, const void *buf) { return drive_write(vol.disk, vol.part + sector, count, buf); }
static u64 cluster_sector(u32 c) { return vol.data_start + (u64)(c - 2) * vol.spc; }

/* --- The table (FAT), with a 32 KB window kept in memory ------------------------ */
#define WIN_SECTORS 64
static u8 *win;
static u32 win_first = 0xFFFFFFFF;
static int win_dirty;

static int win_flush(void) {
    if (!win_dirty) return 0;
    for (u32 f = 0; f < vol.nfats; f++) {               /* every copy of the table */
        u32 n = WIN_SECTORS;
        if (win_first + n > vol.fat_size) n = vol.fat_size - win_first;
        if (wr(vol.fat_start + f * vol.fat_size + win_first, n, win) < 0) return -1;
    }
    win_dirty = 0;
    return 0;
}

static u32 *fat_entry(u32 c) {
    u32 sector = c * 4 / vol.bps, first = sector - sector % WIN_SECTORS;
    if (first != win_first) {
        u32 n = WIN_SECTORS;
        if (win_flush() < 0) return 0;
        if (first + n > vol.fat_size) n = vol.fat_size - first;
        if (rd(vol.fat_start + first, n, win) < 0) { win_first = 0xFFFFFFFF; return 0; }
        win_first = first;
    }
    return (u32 *)(win + (u64)(sector - first) * vol.bps + (c * 4) % vol.bps);
}

static u32 fat_get(u32 c) {
    u32 *e = c >= 2 && c < vol.clusters + 2 ? fat_entry(c) : 0;
    return e ? *e & 0x0FFFFFFF : 0x0FFFFFFF;
}

static void fat_set(u32 c, u32 v) {
    u32 *e = c >= 2 && c < vol.clusters + 2 ? fat_entry(c) : 0;
    if (!e) return;
    *e = (*e & 0xF0000000) | (v & 0x0FFFFFFF);
    win_dirty = 1;
}

static int is_end(u32 c) { return c < 2 || c >= 0x0FFFFFF8; }

static void chain_free(u32 c) {
    for (int guard = 0; !is_end(c) && guard < 4000000; guard++) {
        u32 next = fat_get(c);
        fat_set(c, 0);
        if (c < vol.free_hint) vol.free_hint = c;
        if (vol.free_count != 0xFFFFFFFF) { vol.free_count++; vol.free_changed = 1; }
        c = next;
    }
}

/* keep the free-space note in the FSInfo sector right (other systems trust it) */
static int fsinfo_ok(void) {
    const FsInfo *fi = (const FsInfo *)sector_buf;
    return vol.fsinfo && vol.fsinfo < 0xFFFF && rd(vol.fsinfo, 1, sector_buf) == 0 && !memcmp(fi->lead, "RRaA", 4) &&
           !memcmp(fi->sig, "rrAa", 4);
}
static void fsinfo_save(void) {
    if (!vol.free_changed || !fsinfo_ok()) return;
    ((FsInfo *)sector_buf)->free_count = vol.free_count;
    ((FsInfo *)sector_buf)->next_free = vol.free_hint;
    if (wr(vol.fsinfo, 1, sector_buf) == 0) vol.free_changed = 0;
}

static u32 cluster_alloc(u32 after) {
    for (u32 i = 0; i < vol.clusters; i++) {
        u32 c = vol.free_hint + i;
        if (c >= vol.clusters + 2) c -= vol.clusters;
        if (fat_get(c) == 0) {
            fat_set(c, 0x0FFFFFFF);
            if (after) fat_set(after, c);
            vol.free_hint = c + 1 >= vol.clusters + 2 ? 2 : c + 1;
            if (vol.free_count != 0xFFFFFFFF && vol.free_count) { vol.free_count--; vol.free_changed = 1; }
            return c;
        }
    }
    klog("Stick: full");
    return 0;
}

/* --- Folders --------------------------------------------------------------------- */
typedef struct {
    u32 first;                         /* first cluster */
    u32 list[512];                     /* its clusters */
    int count;
    u8 *buf;                           /* all entries */
    u64 bytes;
} Dir;

static void dir_free(Dir *d) { if (d->buf) pages_free((u64)d->buf, (d->bytes + PAGE_SIZE - 1) / PAGE_SIZE); d->buf = 0; }

static int dir_load(Dir *d, u32 first) {
    u32 c = first;
    memset(d, 0, sizeof(*d));
    d->first = first;
    while (!is_end(c) && d->count < 512) { d->list[d->count++] = c; c = fat_get(c); }
    d->bytes = (u64)d->count * vol.cluster_bytes;
    d->buf = (u8 *)pages_alloc((d->bytes + PAGE_SIZE - 1) / PAGE_SIZE);
    if (!d->buf) return -1;
    for (int i = 0; i < d->count; i++)
        if (rd(cluster_sector(d->list[i]), vol.spc, d->buf + (u64)i * vol.cluster_bytes) < 0) { dir_free(d); return -1; }
    return 0;
}

static int dir_count(const Dir *d) { return (int)(d->bytes / sizeof(DirEntry)); }
static DirEntry *dir_entry(const Dir *d, int i) { return (DirEntry *)d->buf + i; }
static u32 entry_cluster(const DirEntry *e) { return (u32)e->cluster_high << 16 | e->cluster_low; }

static int dir_save(Dir *d, int from, int to) {      /* write the clusters holding these entries */
    int per = (int)(vol.cluster_bytes / sizeof(DirEntry));
    for (int i = from / per; i <= to / per; i++)
        if (wr(cluster_sector(d->list[i]), vol.spc, d->buf + (u64)i * vol.cluster_bytes) < 0) return -1;
    return 0;
}

/* the folder needs more room: one more cluster, empty */
static int dir_grow(Dir *d) {
    u32 c;
    u8 *nb;
    if (d->count >= 512) return -1;
    c = cluster_alloc(d->list[d->count - 1]);
    if (!c) return -1;
    nb = (u8 *)pages_alloc((d->bytes + vol.cluster_bytes + PAGE_SIZE - 1) / PAGE_SIZE);
    if (!nb) return -1;
    memcpy(nb, d->buf, d->bytes);
    memset(nb + d->bytes, 0, vol.cluster_bytes);
    dir_free(d);
    d->buf = nb;
    d->list[d->count++] = c;
    d->bytes += vol.cluster_bytes;
    return wr(cluster_sector(c), vol.spc, d->buf + d->bytes - vol.cluster_bytes);
}

/* name compare, case does not matter (like on the stick) */
static int same_name(const char *a, const char *b) {
    for (;; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
        if (!x) return 1;
    }
}

static u8 short_sum(const u8 *n) {
    u8 s = 0;
    for (int i = 0; i < 11; i++) s = (u8)(((s & 1) << 7) + (s >> 1) + n[i]);
    return s;
}

/* letter j (0 .. 12) of a piece of a long name */
static u16 long_get(const LongEntry *l, int j) { return j < 5 ? l->a[j] : j < 11 ? l->b[j - 5] : l->c[j - 11]; }
static void long_set(LongEntry *l, int j, u16 c) {
    if (j < 5) l->a[j] = c; else if (j < 11) l->b[j - 5] = c; else l->c[j - 11] = c;
}

typedef struct { int entry, first_slot; u32 cluster, size; int is_dir; } Found;

/* look for a name in a loaded folder */
static int dir_find(Dir *d, const char *name, Found *f) {
    u16 lfn[260];
    int lfn_ok = 0, lfn_start = -1;
    u8 lfn_sum = 0;
    for (int i = 0; i < dir_count(d); i++) {
        const DirEntry *e = dir_entry(d, i);
        char got[256];
        int k = 0;
        if (e->name[0] == ENTRY_END) break;
        if (e->name[0] == ENTRY_GONE) { lfn_ok = 0; continue; }
        if (e->attr == ATTR_LONG) {
            const LongEntry *l = (const LongEntry *)e;
            int ord = l->order & 0x1F;
            if (l->order & LONG_LAST) { memset(lfn, 0, sizeof(lfn)); lfn_ok = 1; lfn_start = i; lfn_sum = l->sum; }
            if (!lfn_ok || ord < 1 || ord > 20 || l->sum != lfn_sum) { lfn_ok = 0; continue; }
            for (int j = 0; j < 13; j++) lfn[(ord - 1) * 13 + j] = long_get(l, j);
            continue;
        }
        if (e->attr & ATTR_LABEL) { lfn_ok = 0; continue; }   /* the stick's name */
        if (lfn_ok && short_sum(e->name) == lfn_sum && (k = fat_name_utf8(got, sizeof(got), lfn, 260)) >= 0) {
        } else {                                        /* (no long name, or a broken one: the 8.3 name still finds it) */
            k = 0;
            lfn_ok = 0;
            const u8 *s = e->name;
            for (int j = 0; j < 8 && s[j] != ' '; j++) got[k++] = (char)s[j];
            if (s[8] != ' ') { got[k++] = '.'; for (int j = 8; j < 11 && s[j] != ' '; j++) got[k++] = (char)s[j]; }
            lfn_start = i;
        }
        got[k] = 0;
        if (!lfn_ok || short_sum(e->name) != lfn_sum) lfn_start = i;
        lfn_ok = 0;
        if (same_name(got, name)) {
            f->entry = i;
            f->first_slot = lfn_start;
            f->cluster = entry_cluster(e);
            f->size = e->size;
            f->is_dir = (e->attr & ATTR_FOLDER) != 0;
            return 1;
        }
    }
    return 0;
}

/* where the content begins, how big it is, changed now */
static void entry_set(DirEntry *e, u32 first, u32 size) {
    Time t;
    clock_read(&t);
    e->cluster_high = (u16)(first >> 16);
    e->cluster_low = (u16)first;
    e->size = size;
    e->date = e->read_date = (u16)(((t.year - 1980) << 9) | (t.month << 5) | t.day);
    e->time = (u16)((t.hour << 11) | (t.minute << 5) | (t.second / 2));
}
/* a whole new entry (name: 11 letters, filled up with spaces) */
static void entry_new(DirEntry *e, const void *name, u8 attr, u32 first, u32 size) {
    memset(e, 0, sizeof(*e));
    memcpy(e->name, name, sizeof(e->name));
    e->attr = attr;
    entry_set(e, first, size);
    e->made_date = e->date;
    e->made_time = e->time;
}

/* a short 8.3 name nobody in this folder uses yet, like NOTES~1.TXT */
static void make_short(Dir *d, const char *name, u8 *out) {
    const char *dot = 0;
    char base[8];
    int bn = 0;
    for (const char *p = name; *p; p++) if (*p == '.') dot = p;
    if (dot == name) dot = 0;
    for (const char *p = name; *p && p != dot && bn < 6; p++) {
        char c = *p;
        if (c >= 'a' && c <= 'z') c -= 32;
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_') base[bn++] = c;
    }
    if (!bn) base[bn++] = 'F';
    for (int num = 1; num < 1000000; num++) {
        char digits[8];
        int dn = 0, len, taken = 0;
        for (int v = num; v; v /= 10) digits[dn++] = (char)('0' + v % 10);
        memset(out, ' ', 11);
        len = bn;
        if (len + 1 + dn > 8) len = 8 - 1 - dn;
        memcpy(out, base, len);
        out[len] = '~';
        for (int j = 0; j < dn; j++) out[len + 1 + j] = (u8)digits[dn - 1 - j];
        if (dot) {
            int en = 0;
            for (const char *p = dot + 1; *p && en < 3; p++) {
                char c = *p;
                if (c >= 'a' && c <= 'z') c -= 32;
                if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) out[8 + en++] = (u8)c;
            }
        }
        for (int i = 0; i < dir_count(d); i++) {
            const DirEntry *e = dir_entry(d, i);
            if (e->name[0] == ENTRY_END) break;
            if (e->name[0] != ENTRY_GONE && e->attr != ATTR_LONG && !memcmp(e->name, out, 11)) { taken = 1; break; }
        }
        if (!taken) return;
    }
}

/* add a new entry (long name + short name); returns the short entry's index */
static int dir_add(Dir *d, const char *name, u8 attr, u32 cluster, u32 size) {
    u16 u[256];
    u8 sn[11];
    int len = fat_name_utf16(name, u, 255), parts = (len + 12) / 13, need = parts + 1, run = 0, at = -1;
    if (len <= 0) return -1;
    make_short(d, name, sn);
    for (;;) {
        run = 0;
        for (int i = 0; i < dir_count(d); i++) {
            u8 c = dir_entry(d, i)->name[0];
            if (c == ENTRY_END || c == ENTRY_GONE) { if (++run == need) { at = i - need + 1; break; } }
            else run = 0;
        }
        if (at >= 0) break;
        if (dir_grow(d) < 0) return -1;
    }
    for (int k = 0; k < parts; k++) {                 /* long name, last piece first */
        int ord = parts - k;
        LongEntry *l = (LongEntry *)dir_entry(d, at + k);
        memset(l, 0, sizeof(*l));
        l->order = (u8)(ord | (k == 0 ? LONG_LAST : 0));
        l->attr = ATTR_LONG;
        l->sum = short_sum(sn);
        for (int j = 0; j < 13; j++) {
            int ci = (ord - 1) * 13 + j;
            long_set(l, j, ci < len ? u[ci] : ci == len ? 0 : 0xFFFF);
        }
    }
    entry_new(dir_entry(d, at + parts), sn, attr, cluster, size);
    return dir_save(d, at, at + parts) < 0 ? -1 : at + parts;
}
/* walk a path inside \COLIBRI; create missing folders if asked */
static u32 dir_for(const char *path, int create, const char **last) {
    u32 cur = vol.base;
    char part_name[256];
    *last = 0;  /* on failure: null for I/O errors, empty for an absent parent */
    for (;;) {
        int n = 0;
        Dir d;
        Found f;
        while (*path == '/') path++;
        while (path[n] && path[n] != '/') n++;
        if (!path[n]) { *last = path; return cur; }     /* the last piece is the file */
        if (n > 255) return 0;
        memcpy(part_name, path, n);
        part_name[n] = 0;
        path += n;
        if (dir_load(&d, cur) < 0) return 0;
        if (dir_find(&d, part_name, &f)) {
            dir_free(&d);
            if (!f.is_dir) { *last = ""; return 0; }
            cur = f.cluster;
            continue;
        }
        if (!create) { dir_free(&d); *last = ""; return 0; }
        {   /* new folder: one empty cluster with "." and ".." */
            u32 c = cluster_alloc(0);
            u8 *z = sector_buf;
            DirEntry *dots = (DirEntry *)z;
            if (!c) { dir_free(&d); return 0; }
            memset(z, 0, PAGE_SIZE);
            for (u32 s = 1; s < vol.spc; s++) wr(cluster_sector(c) + s, 1, z);
            entry_new(&dots[0], ".          ", ATTR_FOLDER, c, 0);
            entry_new(&dots[1], "..         ", ATTR_FOLDER, cur == vol.root_cluster ? 0 : cur, 0);
            if (wr(cluster_sector(c), 1, z) < 0 || dir_add(&d, part_name, ATTR_FOLDER, c, 0) < 0) { dir_free(&d); return 0; }
            dir_free(&d);
            cur = c;
        }
    }
}

/* --- Writing one file ---------------------------------------------------------------
   Safe against a power cut: the new content goes into free clusters first. Only when it
   is completely on the drive, the file's entry is switched over to it, and only then the
   old clusters are given back. At any moment the file is either the old or the new one. */

/* data into a new chain of clusters, written in runs of neighbours.
   0 = ok (*first: where it begins), -1 = writing failed, -2 = no room */
static int chain_write(const u8 *data, u64 size, u32 *first) {
    u32 count = (u32)((size + vol.cluster_bytes - 1) / vol.cluster_bytes), *list, list_pages;
    int r = -1;
    *first = 0;
    if (!count) return 0;
    list_pages = (count * 4 + PAGE_SIZE - 1) / PAGE_SIZE;
    list = (u32 *)pages_alloc(list_pages);
    if (!list) return -1;
    for (u32 i = 0; i < count; i++) {
        list[i] = cluster_alloc(i ? list[i - 1] : 0);
        if (!list[i]) { count = i; r = -2; goto fail; }
    }
    for (u32 i = 0, run; i < count; i += run) {
        u64 off = (u64)i * vol.cluster_bytes, bytes;
        guard_pet();                                  /* big files take long: that is not a freeze */
        for (run = 1; i + run < count && list[i + run] == list[i] + run && run < 8; ) run++;
        bytes = (u64)run * vol.cluster_bytes;
        if (off + bytes <= size) {
            if (wr(cluster_sector(list[i]), run * vol.spc, data + off) < 0) goto fail;
        } else {                                      /* the last piece: fill up with zeros */
            u64 have = size - off, pages = (bytes + PAGE_SIZE - 1) / PAGE_SIZE;
            u8 *tmp = (u8 *)pages_alloc(pages);
            int bad;
            if (!tmp) goto fail;
            memset(tmp, 0, bytes);
            memcpy(tmp, data + off, have);
            bad = wr(cluster_sector(list[i]), run * vol.spc, tmp) < 0;
            pages_free((u64)tmp, pages);
            if (bad) goto fail;
        }
    }
    *first = list[0];
    pages_free((u64)list, list_pages);
    return 0;
fail:
    if (count) chain_free(list[0]);
    pages_free((u64)list, list_pages);
    return r;
}

/* an existing file's entry switched over to other content */
static int entry_switch(Dir *d, int entry, u32 first, u32 size) {
    entry_set(dir_entry(d, entry), first, size);
    dir_entry(d, entry)->attr |= ATTR_CHANGED;
    return dir_save(d, entry, entry);
}

/* a notice from the saving worker (it has no lock: fat_service shows it) */
static const char *volatile fat_note;

static int write_file(const char *path, const u8 *data, u64 size) {
    const char *name;
    u32 dirc, first = 0;
    Dir d;
    Found f;
    int r = -1, there, w;
    if (size > 0xFFFFFFFFull) return -1;
    dirc = dir_for(path, 1, &name);
    if (!dirc || !*name) return -1;
    if (dir_load(&d, dirc) < 0) return -1;
    there = dir_find(&d, name, &f);
    if (there && f.is_dir) goto out;
    /* Even on a full disk the current entry must stay intact until the
       entire replacement is safe. The saving worker retries on failure. */
    w = chain_write(data, size, &first);
    if (w == -2 && there && f.cluster) {
        /* Old and new do not both fit: the only way left is the old one, freed first (the entry
           shows an empty file meanwhile -- a power cut right now loses it, so it is said). */
        static int told;
        klog("Stick: %s -- no room for the old and the new copy together: the old one goes first", path);
        if (!told) { told = 1; fat_note = ON_DRIVE("The stick is almost full: files are saved without a spare copy. Make some room.", "The SSD is almost full: files are saved without a spare copy. Make some room."); }
        if (entry_switch(&d, f.entry, 0, 0) < 0 || win_flush() < 0 || drive_flush(vol.disk) < 0) { r = -1; goto out; }
        chain_free(f.cluster);
        f.cluster = 0;
        if (win_flush() < 0) { r = -1; goto out; }
        w = chain_write(data, size, &first);
    }
    if (w == -2) {
        static int told_full;
        klog("Stick: no room to save %s (%lu bytes)", path, size);
        if (!told_full) { told_full = 1; fat_note = ON_DRIVE("The stick is full: some files could not be saved. Make some room.", "The SSD is full: some files could not be saved. Make some room."); }
    }
    if (w < 0) goto out;
    if (win_flush() < 0 || drive_flush(vol.disk) < 0) goto undo;    /* the new content is safe ... */
    if (there) {
        if (entry_switch(&d, f.entry, first, (u32)size) < 0) goto undo;     /* ... now the entry points to it */
    } else if (dir_add(&d, name, ATTR_CHANGED, first, (u32)size) < 0) goto undo;
    r = win_flush();
    if (there && f.cluster) {
        if (drive_flush(vol.disk) < 0) r = -1;
        else chain_free(f.cluster);                   /* the old content goes */
        if (win_flush() < 0) r = -1;
    }
    goto out;
undo:
    if (first) chain_free(first);
out:
    dir_free(&d);
    return r;
}

/* --- Reading one file (the updater and the files left out at the start; the rest is in memory) --- */

/* a whole file into fresh pages (file_pages(size) of them); 0 = not there or not readable */
static u64 file_pages(u64 size) { return size ? (size + PAGE_SIZE - 1) / PAGE_SIZE : 1; }
static const char *stick_path(const char *path);
static int find_path(const char *path, Found *f) {
    const char *name;
    u32 dirc;
    path = stick_path(path);                          /* (moved, but not saved yet: still at its old place) */
    dirc = dir_for(path, 0, &name);
    Dir d;
    int there;
    if (!dirc || !*name || dir_load(&d, dirc) < 0) return 0;
    there = dir_find(&d, name, f);
    dir_free(&d);
    return there;
}
/* A whole file into fresh memory: area 0 = pages in one piece (the updater), 1 = the files' area
   (memory.c: a file's content, its pages anywhere). 0 = not there or not readable */
static u8 *read_file_to(const char *path, u64 *size, int area) {
    Found f;
    u8 *data;
    u32 c, count, i = 0;
    u64 have, need;
    if (!find_path(path, &f) || f.is_dir) return 0;
    count = (u32)(((u64)f.size + vol.cluster_bytes - 1) / vol.cluster_bytes);
    have = file_pages((u64)count * vol.cluster_bytes);   /* whole clusters are read */
    need = file_pages(f.size);
    data = area ? fa_alloc(have, running_program()) : (u8 *)pages_alloc(have);
    if (!data) return 0;
    for (c = f.cluster; i < count && !is_end(c); ) {
        u32 run = 1, next;
        guard_pet();
        while ((next = fat_get(c + run - 1)) == c + run && run < 8 && i + run < count) run++;
        if (rd(cluster_sector(c), run * vol.spc, data + (u64)i * vol.cluster_bytes) < 0) break;
        i += run;
        c = next;
    }
    if (i < count) { if (area) fa_free(data, 0, have); else pages_free((u64)data, have); return 0; }
    if (have > need) {                                    /* give back the pages behind the end of the file */
        if (area) fa_free(data, need, have - need);
        else pages_free((u64)data + need * PAGE_SIZE, have - need);
    }
    if (f.size & 0xFFF) memset(data + f.size, 0, PAGE_SIZE - (f.size & 0xFFF));   /* nothing old behind the end */
    *size = f.size;
    return data;
}
static u8 *read_file(const char *path, u64 *size) { return read_file_to(path, size, 0); }

/* is there room for this many more clusters? (counted in the table itself, not the note about it) */
static int vol_has_room(u64 need) {
    for (u32 c = 2; c < vol.clusters + 2 && need; c++) {
        if (!(c & 0xFFFF)) guard_pet();
        if (fat_get(c) == 0) need--;
    }
    return !need;
}

static void free_tree(u32 c, int depth) {            /* a folder and everything in it */
    Dir d;
    if (depth < 8 && dir_load(&d, c) == 0) {
        for (int i = 0; i < dir_count(&d); i++) {
            const DirEntry *e = dir_entry(&d, i);
            if (e->name[0] == ENTRY_END) break;
            if (e->name[0] == ENTRY_GONE || e->name[0] == '.' || (e->attr & ATTR_LABEL)) continue;   /* (long names have that bit, too) */
            if (e->attr & ATTR_FOLDER) free_tree(entry_cluster(e), depth + 1); else chain_free(entry_cluster(e));
        }
        dir_free(&d);
    }
    chain_free(c);
}

static int delete_path(const char *path) {
    const char *name;
    u32 dirc = dir_for(path, 0, &name);
    Dir d;
    Found f;
    int r = 0;
    if (!dirc) return name ? 0 : -1;
    if (!*name) return 0;
    if (dir_load(&d, dirc) < 0) return -1;
    if (dir_find(&d, name, &f)) {
        for (int i = f.first_slot; i <= f.entry; i++) dir_entry(&d, i)->name[0] = ENTRY_GONE;
        r |= dir_save(&d, f.first_slot, f.entry);
        /* Never release clusters while the directory may still point to them. */
        if (r < 0 || drive_flush(vol.disk) < 0) { dir_free(&d); return -1; }
        if (f.is_dir) free_tree(f.cluster, 0); else chain_free(f.cluster);
        r |= win_flush();
    }
    dir_free(&d);
    return r;
}

/* --- Finding our stick ----------------------------------------------------------------- */
static int fat_looked;                 /* tell why only on the first look */
#define why(...) do { if (!fat_looked) klog(__VA_ARGS__); } while (0)
static int vol_open(u64 start) {       /* read the FAT32 numbers of the part at start */
    const Fat32Boot *f = (const Fat32Boot *)sector_buf;
    vol.part = start;
    if (rd(0, 1, sector_buf) < 0) { why("Stick: sector %lu can not be read", start); return 0; }
    if (sector_buf[510] != 0x55 || sector_buf[511] != 0xAA) return 0;
    if (f->fat_size16 != 0 || f->root_entries != 0) return 0;      /* not FAT32 */
    vol.bps = f->bytes_per_block;
    vol.spc = f->blocks_per_cluster;
    if (vol.bps != drive_get(vol.disk)->block || !vol.spc || (vol.spc & (vol.spc - 1))) { if (start) why("Stick: odd sizes (%u / %u)", vol.bps, vol.spc); return 0; }
    vol.fat_start = f->reserved_blocks;
    vol.nfats = f->fats;
    vol.fat_size = f->fat_size;
    vol.root_cluster = f->root_cluster;
    vol.fsinfo = f->fsinfo_block;
    vol.data_start = vol.fat_start + vol.nfats * vol.fat_size;
    vol.clusters = (f->blocks - vol.data_start) / vol.spc;
    vol.cluster_bytes = vol.bps * vol.spc;
    if (!vol.nfats || !vol.fat_size || vol.cluster_bytes > 64 * 1024 || vol.clusters < 65525 / 16) { why("Stick: odd FAT32 numbers"); return 0; }
    vol.blocks = f->blocks;
    win_first = 0xFFFFFFFF;
    win_dirty = 0;
    vol.free_hint = 2;
    vol.free_count = 0xFFFFFFFF;
    vol.free_changed = 0;
    if (fsinfo_ok()) {
        const FsInfo *fi = (const FsInfo *)sector_buf;
        if (fi->free_count <= vol.clusters) vol.free_count = fi->free_count;
        if (fi->next_free >= 2 && fi->next_free < vol.clusters + 2) vol.free_hint = fi->next_free;
    }
    return 1;
}

static int try_volume(u64 start) {
    Dir d;
    Found f;
    if (!vol_open(start)) return 0;
    if (dir_load(&d, vol.root_cluster) < 0) { why("Stick: top folder can not be read"); return 0; }
    if (!dir_find(&d, "colibri", &f) || !f.is_dir) { why("Stick: no COLIBRI folder at sector %lu", start); dir_free(&d); return 0; }
    dir_free(&d);
    vol.base = f.cluster;
    return 1;
}

/* Only the part Colibri was started from (its first block, and on GPT its id): with
   Colibri on the SSD and a stick plugged in, each saves to its own place */
static u64 want_start;
static const u8 *want_guid;
static int wanted(u64 first, const u8 *guid) {
    static const u8 zero[16];
    if (!want_start) return 1;
    if (first != want_start) return 0;
    return !guid || !want_guid || !memcmp(want_guid, zero, 16) || !memcmp(guid, want_guid, 16);
}

/* the Colibri part on drive vol.disk; 1 = open */
static int find_volume(void) {
    u8 *b = sector_buf;
    vol.part = 0;
    vol.bps = drive_get(vol.disk)->block;            /* reading the part table needs it before any part is open */
    if (!want_start && try_volume(0)) return 1;       /* no partition table */
    vol.part = 0;
    if (rd(0, 1, b) < 0 || b[510] != 0x55 || b[511] != 0xAA) return 0;
    MbrPart mbr[4];
    memcpy(mbr, b + MBR_PARTS, sizeof(mbr));
    if (mbr[0].type == 0xEE) {                        /* GPT: read by disk.c's gpt_load */
        static GptEntry *table;
        Gpt g;
        if (!table) table = (GptEntry *)pages_alloc(GPT_TABLE_MAX * sizeof(GptEntry) / PAGE_SIZE);
        if (!gpt_load(vol.disk, &g, table)) { why("Stick: its GPT part table is damaged"); return 0; }
        for (u32 i = 0; i < g.head.count; i++)
            if (gpt_used(&g, i) && wanted(g.ents[i].first, g.ents[i].id) && try_volume(g.ents[i].first)) return 1;
        return 0;
    }
    for (int i = 0; i < 4; i++) if (mbr[i].first && wanted(mbr[i].first, 0) && try_volume(mbr[i].first)) return 1;
    return 0;
}

/* --- What has to be saved --------------------------------------------------------------- */
#define GONE_FIRST 64
static char gone_first[GONE_FIRST][256];     /* (a path, as long as a Linux path may be here) */
static char (*gone)[256] = gone_first;       /* grows when full (gone_cap) */
static int gone_count, gone_cap = GONE_FIRST;
static volatile int changes;
static u64 last_change;
int fat_on;

static int node_path(Node *n, char *out, int max) {
    int len;
    if (!n->parent) { out[0] = 0; return 0; }
    len = node_path(n->parent, out, max);
    if (len >= max) return max;
    return len + format(out + len, max - len, "/%s", n->name);
}
int fat_node_path(Node *n, char *out, int max) { return node_path(n, out, max); }

/* /tmp lives in memory only: never saved, empty at every start (Linux programs put their scratch there) */
static int in_tmp(Node *n) {
    while (n && n->parent && n->parent->parent) n = n->parent;
    return n && n->parent && !strcmp(n->name, "tmp");
}
static int fat_round;                   /* a round of saving runs right now (flush_changed) */
void fat_changed(Node *n) {
    if (!fat_on || in_tmp(n)) return;
    n->dirty = fat_round ? 3 : 1;          /* changed while a round saves: in the next round (else a file a program writes */
    changes = 1;                            /* all the time would keep one round going for ever) */
    last_change = time_ms();
}

static int fat_take(void);
static int fat_take_wait(void);
static void fat_give(void);

/* --- Moved files ---------------------------------------------------------------------------
   A file still on the stick (not read at the start, or read piece by piece) moves without its content
   being read: at the next save only its entry moves to the new folder and name (move_path); until then
   it is read from its old place (stick_path). A 2 GB film moves at once, with no memory needed. */
#define MOVES_MAX 64
static struct { char from[256], to[256]; } moves[MOVES_MAX];
static int moves_n;
/* The moves are kept in the order they were made and done in that order (merging them lost files:
   "mv A t; mv B A; mv t B" became A->B before B->A, and B's content was freed). Where a file is on
   the stick now: follow its moves back, newest first. */
static const char *stick_path(const char *path) {     /* (with the lock or in a save) */
    for (int i = moves_n - 1; i >= 0; i--) if (!strcmp(moves[i].to, path)) path = moves[i].from;
    return path;
}
/* May n move this way now? (else the caller reads it and saves it anew, as with any file) */
int fat_move_room(Node *n) { return fat_on && moves_n < MOVES_MAX && !in_tmp(n); }
/* n is at its new place now; from: where it was. 0 = noted */
int fat_moved(Node *n, const char *from) {
    char to[256];
    u64 f;
    int i;
    if (!fat_on || in_tmp(n)) return -1;
    node_path(n, to, sizeof(to));
    f = irq_save();
    for (i = 0; i < gone_count; i++)                  /* it replaces a file there: move_path takes that one away */
        if (!strcmp(gone[i], to)) { memmove(gone[i], gone[i + 1], (u64)(gone_count - i - 1) * sizeof(gone[0])); gone_count--; i--; }
    if (moves_n >= MOVES_MAX) { irq_restore(f); return -1; }
    format(moves[moves_n].from, sizeof(moves[0].from), "%s", from);
    format(moves[moves_n].to, sizeof(moves[0].to), "%s", to);
    moves_n++;
    changes = 1;
    last_change = time_ms();
    irq_restore(f);
    return 0;
}
/* On the stick: the entry of from goes to to (the clusters stay where they are). Never on the stick: nothing to do */
static int move_path(const char *from, const char *to) {
    const char *fname, *tname;
    u32 fd = dir_for(from, 0, &fname), td;
    Dir a, b;
    Found f, t;
    int r = 0;
    if (!fd) return fname ? 0 : -1;
    if (!*fname) return 0;
    if (!(td = dir_for(to, 1, &tname)) || !*tname) return -1;
    if (dir_load(&a, fd) < 0) return -1;
    if (!dir_find(&a, fname, &f) || f.is_dir) { dir_free(&a); return 0; }
    Dir *dst = td == fd ? &a : &b;
    if (dst == &b && dir_load(&b, td) < 0) { dir_free(&a); return -1; }
    /* Switch an existing destination in place, without a gap where neither
       version is there. After a retry, both entries may already share a chain. */
    int replace = dir_find(dst, tname, &t) && !(dst == &a && t.entry == f.entry);
    if (replace && t.is_dir) {
        /* A folder there on the stick was deleted before the file moved in (the deletes come after the
           moves in a save): it goes now, then the move again. */
        if (dst == &b) dir_free(&b);
        dir_free(&a);
        static int again;
        if (again || delete_path(to) < 0 || win_flush() < 0) return -1;
        again = 1;
        r = move_path(from, to);
        again = 0;
        return r;
    }
    if (replace) {
        if (t.is_dir || entry_switch(dst, t.entry, f.cluster, f.size) < 0) r = -1;
    } else if (dir_add(dst, tname, ATTR_CHANGED, f.cluster, f.size) < 0) r = -1;
    if (!r && (win_flush() < 0 || drive_flush(vol.disk) < 0)) r = -1;
    if (!r) {
        if (replace && t.cluster != f.cluster) chain_free(t.cluster);
        for (int k = f.first_slot; k <= f.entry; k++) dir_entry(&a, k)->name[0] = ENTRY_GONE;
        r = dir_save(&a, f.first_slot, f.entry);
    }
    if (dst == &b) dir_free(&b);
    dir_free(&a);
    r |= win_flush();
    return r;
}

/* Something was deleted: remember it until the next save. Deleting a folder on the
   stick takes all inside it along, so what is inside need not be remembered too. When
   the list is full (a reset deletes hundreds of files), it gets twice the room --
   nothing may be forgotten: a forgotten users.key brought the old account back after
   a reset. Without memory for more room, it is deleted on the stick right now, if
   the stick is free this moment (waiting for the saving worker here, in the middle of
   deleting, would not be safe: see devlock_take). 0 = remembered or done; -1 = neither:
   the caller should not delete it (files.c), else it comes back at the next start. */
int fat_deleted(Node *n) {
    char p[256];
    u64 f;
    int len, r = 0;
    if (!fat_on || in_tmp(n)) return 0;
    node_path(n, p, sizeof(p));
    f = irq_save();
    /* (moved, not saved yet: the moves stay, and it is deleted at this place after them -- the deletes
       come after the moves in a save) */
    len = (int)strlen(p);
    for (int i = 0; i < gone_count; i++)                   /* inside this folder: covered */
        if (!memcmp(gone[i], p, len) && gone[i][len] == '/') {
            memmove(gone[i], gone[i + 1], (u64)(gone_count - i - 1) * sizeof(gone[0]));
            gone_count--;
            i--;
        }
    if (gone_count >= gone_cap) {
        int cap = gone_cap * 2;
        char (*more)[256] = (char (*)[256])pages_alloc((u64)cap * 256 / PAGE_SIZE);
        if (more) {
            memcpy(more, gone, (u64)gone_count * 256);
            if (gone != gone_first) pages_free((u64)gone, (u64)gone_cap * 256 / PAGE_SIZE);
            gone = more;
            gone_cap = cap;
        }
    }
    if (gone_count < gone_cap) {
        memcpy(gone[gone_count++], p, sizeof(p));
        last_change = time_ms();
    } else if (fat_take()) {                               /* no room: on the stick at once */
        kernel_lock_keep(1);                               /* (the caller holds the Node: see devlock_take) */
        if (delete_path(p) < 0 || win_flush() < 0) r = -1;
        kernel_lock_keep(0);
        fat_give();
    } else r = -1;
    changes = 1;                                           /* (a save also empties the list: room again) */
    if (r < 0) {
        klog("Stick: no memory to remember that %s was deleted, and the stick is busy", p);
        toast(tr(ON_DRIVE("Not enough memory to delete this on the stick now. Try again in a moment.", "Not enough memory to delete this on the SSD now. Try again in a moment.")));
    }
    irq_restore(f);
    return r;
}

/* Who wants to see how far saving is (the "Reset This PC" bar): done of total steps.
   Only for saving with the kernel lock (the reset saves that way, at once). */
static void (*fat_progress)(int done, int total);
static int fp_done, fp_total;
static void fp_step(void) { if (fat_progress && !irq_enabled()) fat_progress(++fp_done, fp_total); }
static int count_dirty(Node *n) {
    int c = 0;
    for (Node *k = n->child; k; k = k->next) c += (k->dirty != 0) + (k->is_dir ? count_dirty(k) : 0);
    return c;
}

/* (with the lock) the next changed file or folder, depth first: a folder before what is in it.
   dirty: 1 = changed, 2 = could not be saved in this round, 3 = changed again during this round */
static Node *next_dirty(Node *n) {
    for (Node *k = n->child; k; k = k->next) {
        if (k->dirty == 1) return k;
        if (k->is_dir) { Node *d = next_dirty(k); if (d) return d; }
    }
    return 0;
}
/* (with the lock) what could not be saved this time (2) or changed during it (3) is "changed" for the next round */
static void dirty_again(Node *n) {
    for (Node *k = n->child; k; k = k->next) {
        if (k->dirty == 2 || k->dirty == 3) k->dirty = 1;
        if (k->is_dir) dirty_again(k);
    }
}

/* A copy of the file's contents, in pieces of 256 KB with the kernel lock: a big file
   at once would hold it for long (a 4 MB copy took 0.1 s in the emulator). A
   program that writes meanwhile marks the file changed again, so a copy taken
   halfway through a change is replaced next time. 0 = deleted or resized meanwhile. */
static int snapshot(const char *path, u8 *copy, u64 size) {
    for (u64 at = 0; at < size; at += 256 * 1024) {
        u64 n = size - at < 256 * 1024 ? size - at : 256 * 1024, f = irq_save();
        Node *k = node_find(path);
        int ok = k && !k->is_dir && !k->lazy && !k->paged && k->size == size;   /* (still on the stick: no content here to copy) */
        if (ok) memcpy(copy + at, k->data + at, n);
        irq_restore(f);
        if (!ok) return 0;
    }
    return 1;
}

/* Write every changed file and folder. Each one is picked and copied with the
   kernel lock -- programs may change or delete it meanwhile, so no pointer into
   the file tree is kept once the lock is given back. The writing itself (the
   slow part) has the lock only when the caller had it; the saving worker
   (fat_save_soon) writes without it. */
static int flush_changed(void) {
    int r = 0;
    u64 held_since = time_ms();
    {
        u64 f = irq_save();
        fat_round = 1;
        irq_restore(f);
    }
    for (;;) {
        char path[256];
        u8 *copy = 0;
        u64 size, pages = 0, f;
        int is_dir, ok = 1;
        Node *k;
        if (!irq_enabled()) guard_pet();                     /* (long legit work in the kernel loop) */
        f = irq_save();
        k = next_dirty(node_root());
        if (!k) { irq_restore(f); break; }
        fp_step();
        k->dirty = 0;                                   /* changed again from now on: saved next time */
        node_path(k, path, sizeof(path));
        is_dir = k->is_dir;
        size = k->size;
        if (!is_dir && size) {                          /* (from the files' area: its pages need not lie side by side --
                                                           a 16 MB file found no such piece once Firefox ran, and was
                                                           left as an empty file on the SSD) */
            pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
            copy = fa_alloc(pages, 0);
        }
        irq_restore(f);
        if (copy && !snapshot(path, copy, size)) {      /* deleted or changed in size meanwhile: next time */
            fa_free(copy, 0, pages);
            f = irq_save();
            if ((k = node_find(path)) != 0 && k->dirty == 1) k->dirty = 2;   /* (not again in this round) */
            irq_restore(f);
            continue;
        }
        if (is_dir) {
            char p2[260];
            const char *last;
            format(p2, sizeof(p2), "%s/x", path);
            ok = dir_for(p2, 1, &last) != 0;
        } else if (size && !copy) { ok = 0; klog("Stick: no memory to save %s now -- tries again", path); }
        else if (write_file(path, copy, size) < 0) { ok = 0; klog("Stick: could not save %s", path); }
        if (copy) fa_free(copy, 0, pages);
        if (!ok) {
            r = -1;
            f = irq_save();
            if ((k = node_find(path)) != 0 && !k->dirty) k->dirty = 2;   /* (still there, not changed again meanwhile) */
            irq_restore(f);
        }
        if (irq_enabled() && time_ms() - held_since > 50) {    /* (the saving worker) a long round -- after installing
                                                                   the runtimes: minutes -- lets programs read in between:
                                                                   who waits for the stick gets it for a moment */
            fat_give();
            worker_sleep(4);
            while (!fat_take_wait()) {}                    /* (it is ours again before going on: fat_flush gives it back) */
            held_since = time_ms();
        }
    }
    {
        u64 f = irq_save();
        fat_round = 0;
        dirty_again(node_root());
        irq_restore(f);
    }
    return r;
}

/* write everything that changed; 0 = all saved */
static DevLock fat_lock;                /* someone works on the stick's files right now: the others wait */
int fat_busy(void) { return fat_lock.held; }   /* (the emergency console waits until it is not) */
static int fat_take(void) { return devlock_try(&fat_lock); }
static int fat_take_wait(void) { return devlock_take(&fat_lock); }   /* (may wait for the saving worker) */
static void fat_give(void) { devlock_give(&fat_lock); }

/* How saving goes (Birdwatcher, "disks"): rounds, the last one's time and length */
static u64 save_rounds, save_last_at, save_last_ms, save_most_ms, save_failed;
int fat_save_text(char *out, int max) {
    u64 ago = save_last_at ? (time_ms() - save_last_at) / 1000 : 0;
    if (!fat_on) return format(out, max, "Saving: Colibri does not run from a drive it can save to.\n");
    if (!save_rounds) return format(out, max, "Saving: nothing changed yet.\n");
    return format(out, max, "Saving: %lu rounds; the last %lu s ago, it took %lu ms (longest %lu ms)%s\n",
                  save_rounds, ago, save_last_ms, save_most_ms, save_failed ? "; the last one failed, it tries again" : "");
}

/* Everything that changed onto the stick; 0 = all saved. Waits if the saving worker
   is busy right now, so whoever calls this knows: when it returns, it is on the stick. */
/* A move or delete that fails again and again (a broken folder on the stick, say) is given up after
   FAILS_MAX rounds -- else it would stop every later save for ever. */
#define FAILS_MAX 5
static int head_fails;

int fat_flush(void) {
    int r = 0;
    u64 t0 = time_ms(), f;
    if (!fat_on) return 0;
    if (!fat_take_wait()) { klog("Stick: busy -- not saved now"); return -1; }
    f = irq_save();
    if (!changes) { irq_restore(f); fat_give(); return 0; }
    changes = 0;
    if (fat_progress && !irq_enabled()) { fp_done = 0; fp_total = gone_count + count_dirty(node_root()); }
    irq_restore(f);
    for (;;) {                                          /* moves first, in order: a deleted folder must not take a file that moved out of it */
        char from[256], to[256];
        int ok;
        f = irq_save();
        if (!moves_n) { irq_restore(f); break; }
        memcpy(from, moves[0].from, sizeof(from));
        memcpy(to, moves[0].to, sizeof(to));
        irq_restore(f);
        ok = move_path(from, to) >= 0;
        if (!ok && ++head_fails < FAILS_MAX) { r = -1; klog("Stick: could not move %s -- tries again", from); break; }
        if (!ok) {                                      /* never works: it must not stop all saving for ever */
            klog("Stick: could not move %s to %s %d times -- given up", from, to, FAILS_MAX);
            fat_note = ON_DRIVE("A file could not be moved on the stick. Its old place is kept.", "A file could not be moved on the SSD. Its old place is kept.");
        }
        head_fails = 0;
        f = irq_save();
        if (moves_n && !strcmp(moves[0].from, from) && !strcmp(moves[0].to, to)) {   /* done: out of the list, the rest in order */
            moves_n--;
            if (moves_n) memmove(moves, moves + 1, (u64)moves_n * sizeof(moves[0]));
        }
        irq_restore(f);
    }
    while (!r) {
        char path[256];
        f = irq_save();
        if (!gone_count) { irq_restore(f); break; }
        memcpy(path, gone[0], sizeof(path));
        irq_restore(f);
        fp_step();
        /* Keep a failed delete queued. Do not write a newly created file
           at the same path until the old deletion has succeeded. */
        if (delete_path(path) < 0) {
            if (++head_fails < FAILS_MAX) { r = -1; break; }
            klog("Stick: could not delete %s %d times -- given up", path, FAILS_MAX);
            fat_note = ON_DRIVE("A file could not be deleted on the stick. It may come back after a restart.", "A file could not be deleted on the SSD. It may come back after a restart.");
        }
        head_fails = 0;
        f = irq_save();
        if (gone_count && !strcmp(gone[0], path)) {
            gone_count--;
            if (gone_count) memmove(gone, gone + 1, (u64)gone_count * sizeof(*gone));
        }
        irq_restore(f);
    }
    if (!r && flush_changed() < 0) r = -1;
    if (win_flush() < 0) r = -1;
    fsinfo_save();
    if (r < 0) changes = 1;                             /* (before the lock goes: whoever waits for it must see that not all is saved) */
    fat_give();
    klog("Stick: saved (%lu ms%s)", time_ms() - t0, irq_enabled() ? ", in the background" : "");
    f = irq_save();
    save_rounds++;
    save_last_at = time_ms();
    save_last_ms = save_last_at - t0;
    if (save_last_ms > save_most_ms) save_most_ms = save_last_ms;
    save_failed = r < 0;
    irq_restore(f);
    if (r < 0) klog("Stick: saving failed, will try again");
    return r;
}

/* --- The saving worker -----------------------------------------------------------
   Saving takes time: on a real stick half a second and more (every block waits for
   the stick). The kernel loop used to save itself, holding the kernel lock all
   along: the screen stood still and every other core too. Now a worker of its own
   saves (like the drivers' workers), without the lock: see flush_changed and
   usb.c's disk_locked. Who needs it saved at once (shutdown, accounts, reset)
   still calls fat_flush, which waits for the worker first. */
static struct Thread *fat_worker;
static volatile int fat_save_asked;
static void fat_work(void) {
    for (;;) {
        u64 f = irq_save();
        while (!fat_save_asked) worker_sleep(0);
        fat_save_asked = 0;
        irq_restore(f);
        fat_flush();
    }
}
/* (with the lock) save in the background, as soon as the worker gets to it */
static void fat_save_soon(void) {
    if (!fat_worker && !(fat_worker = worker_start("Saving files", fat_work))) { fat_flush(); return; }
    fat_save_asked = 1;
    worker_wake(fat_worker);
}

/* (anyone, with the lock) on the stick within seconds, without waiting for it: the saving worker does it.
   fat_flush waits -- with the kernel lock held that stops the whole PC while a big saving runs (after
   installing the runtimes: minutes) */
void fat_save_background(void) { if (fat_on) fat_save_soon(); }

/* The log as LOG_FILE on the stick: when something goes wrong on a real PC,
   plug the stick into another computer and read it there */
static void write_log(const char *file) {
    static char text[16384];
    static int kept;
    int len;
    if (!kept) {                                        /* the start before's log, before this start's replaces it
                                                           (the first write may come early: before waking the cores) */
        Node *old = node_find(LOG_FILE);
        kept = 1;
        if (old && !old->is_dir && old->size && node_ready(old)) node_put(LOG_BEFORE_FILE, old->data, old->size);
    }
    len = klog_read(text, sizeof(text));
    node_put(file, text, (u64)len);
}

/* right now, saved at once (before a risky step, e.g. waking the cores) */
void fat_save_log(void) {
    if (!fat_on) return;
    write_log(LOG_FILE);
    fat_flush();
}

/* from the kernel loop: after 20 seconds, then at most every 10 seconds when it grew
   (the normal saving takes it to the stick a second later). The first one is also
   kept as the start's log: the newest 16 KB soon no longer reach back to it. */
static void log_to_stick(void) {
    static u64 next = 20000, saved;
    if (time_ms() < next || klog_size() == saved) return;
    if (!saved) write_log(BOOT_LOG_FILE);
    next = time_ms() + 10000;                           /* (every 10 s: after a sudden restart little is missing) */
    saved = klog_size();
    write_log(LOG_FILE);
}

void fat_service(void) {
    if (fat_note) { toast(tr(fat_note)); fat_note = 0; }
    static u64 last_try, next_look = 2000;
    if (!fat_on && vol.disk < 0 && time_ms() > next_look && time_ms() < 30000) {   /* stick showed up late? */
        next_look = time_ms() + 2000;
        fat_init();
    }
    log_to_stick();
    if (!fat_on || !changes) return;
    if (time_ms() - last_change < 1000 || time_ms() - last_try < 3000) return;
    last_try = time_ms();
    fat_save_soon();
}

/* A whole file from the stick, waiting (at most 10 s) while the saving worker has it.
   Called with the kernel lock, the waiting gives it away (worker_sleep): pointers into
   the file tree looked up before may be stale afterwards (see devlock_take in smp.c). */
u8 *fat_read_file(const char *path, u64 *size) {
    u8 *data;
    for (int i = 0; !fat_on || !fat_take(); i++) {
        if (!fat_on || i >= 500) return 0;
        worker_sleep(20);
    }
    data = read_file_to(path, size, 1);
    fat_give();
    return data;
}

/* --- A big file piece by piece (files.c: read only where somebody reads) ------------------------- */
/* Take the stick: in a system call only if free now (*busy = 1: try again a moment later), never giving the
   kernel lock away; elsewhere it waits */
static int span_take(int *busy) {
    *busy = 0;
    if (!fat_on) return 0;
    if (running_program()) {
        if (!fat_take()) { *busy = 1; return 0; }
        kernel_lock_keep(1);
        return 1;
    }
    return fat_take_wait();
}
static void span_give(void) { if (running_program()) kernel_lock_keep(0); fat_give(); }

/* The clusters of a file, in order. -> a kmalloc'd list (*n of them), 0 = not there (or *busy) */
u32 *fat_chain(const char *path, u32 *n, int *busy) {
    Found f;
    u32 *chain = 0, count, c, i = 0;
    if (!span_take(busy)) return 0;
    if (find_path(path, &f) && !f.is_dir && f.size) {
        count = (u32)(((u64)f.size + vol.cluster_bytes - 1) / vol.cluster_bytes);
        if ((chain = kmalloc((u64)count * 4))) {
            for (c = f.cluster; i < count && !is_end(c); i++, c = fat_get(c)) chain[i] = c;
            if (i < count) { kfree(chain); chain = 0; }
            else *n = count;
        }
    }
    span_give();
    return chain;
}
/* len bytes of the file from pos (a whole number of sectors in: pos is a page's start) into dst, whose pages
   reach to the end of the last sector. 0 = fine, -1 = could not read (or *busy) */
int fat_read_span(const u32 *chain, u32 n, u64 pos, u64 len, u8 *dst, int *busy) {
    int r = 0;
    if (!span_take(busy)) return -1;
    while (len) {
        u32 ci = (u32)(pos / vol.cluster_bytes), off = (u32)(pos % vol.cluster_bytes), run = 1;
        u64 bytes;
        if (ci >= n) { r = -1; break; }
        while (ci + run < n && chain[ci + run] == chain[ci] + run && run < 64) run++;     /* clusters side by side: one read */
        bytes = (u64)run * vol.cluster_bytes - off;
        if (bytes > len) bytes = len;
        guard_pet();
        if (rd(cluster_sector(chain[ci]) + off / vol.bps, (u32)((bytes + vol.bps - 1) / vol.bps), dst) < 0) { r = -1; break; }
        dst += bytes; pos += bytes; len -= bytes;
    }
    span_give();
    return r;
}

/* The same, for a system call: it may not sleep here. *busy = 1: the stick is in use right now (the
   caller runs the call again a moment later). Never gives the kernel lock away: the caller's
   pointers into the file tree stay good (kernel_lock_keep; with the stick's lock taken first,
   the device is free anyway). */
u8 *fat_read_file_now(const char *path, u64 *size, int *busy) {
    u8 *data;
    *busy = 0;
    if (!fat_on) return 0;
    if (!fat_take()) { *busy = 1; return 0; }
    kernel_lock_keep(1);
    data = read_file_to(path, size, 1);
    kernel_lock_keep(0);
    fat_give();
    return data;
}

static int fat_mount(void) {
    for (int i = 0; i < drive_count(); i++) {
        if (!drive_get(i)) continue;
        vol.disk = i;
        if (!want_start && !drive_get(i)->write_all) continue;   /* without knowing the part: sticks only, as before */
        if (find_volume()) return 1;
    }
    return 0;
}

void fat_init(void) {
    if (!sector_buf) sector_buf = (u8 *)pages_alloc(1);
    if (!win) win = (u8 *)pages_alloc(WIN_SECTORS * 4096 / PAGE_SIZE);
    if (!sector_buf || !win) return;
    for (int nth = 0; nth < 4 && usb_disk_find(nth) >= 0; nth++) ;   /* sticks join the drive list */
    want_start = start_info->boot_start;
    want_guid = start_info->boot_guid;
    {
        int found = fat_mount();
        if (!found && want_start) {                   /* the part we came from is not there: try any stick */
            want_start = 0;
            found = fat_mount();
        }
        if (found) {
            fat_on = 1;
            fat_looked = 1;
            if (!drive_get(vol.disk)->write_all) {        /* an SSD: writing only inside this part */
                drive_allow_reset(vol.disk);
                drive_allow(vol.disk, vol.part, vol.part + vol.blocks - 1);
            }
            klog("%s: saving on (FAT32, %u byte clusters)", drive_get(vol.disk)->write_all ? "Stick" : drive_get(vol.disk)->kind, vol.cluster_bytes);
            return;
        }
    }
    vol.disk = -1;
    if (!fat_looked++) klog("Stick: no FAT32 stick with a COLIBRI folder -- changes stay in memory only");
}

/* --- A second volume beside the one Colibri saves to ------------------------------------
   Only between fat_take() and fat_give(). */
static Volume vol_use(Volume next) {              /* open this one; returns the one open so far */
    Volume old = vol;
    if (win_flush() < 0) klog("Drive %d: the file table could not be saved", vol.disk);
    win_first = 0xFFFFFFFF;
    win_dirty = 0;
    vol = next;
    return old;
}

/* the Colibri part on drive d (paths then start at its top folder, not in \COLIBRI); 0 = none */
static int vol_find(int d, Volume *out) {
    Volume keep = vol_use((Volume){.disk = d});
    int ok;
    want_start = 0;
    ok = find_volume();
    vol.base = vol.root_cluster;
    *out = vol;
    vol_use(keep);
    return ok;
}

/* --- Installing on an SSD (install.c) ---------------------------------------------------
   A new FAT32 part, laid out like the stick: \EFI\BOOT (start program + rescue copy) and
   \COLIBRI with everything Colibri itself is made of. The open stick is put aside for that
   time and comes back afterwards; nothing is saved to it meanwhile (fat_flush waits). */

/* zeros over blocks [first, first + count) of the open drive, relative to part */
static int zero_blocks(u64 first, u64 count) {
    static u8 *z;
    u32 per = 65536 / vol.bps;
    if (!z && !(z = (u8 *)pages_alloc(16))) return -1;
    memset(z, 0, 65536);
    while (count) {
        u32 n = count < per ? (u32)count : per;
        guard_pet();
        if (wr(first, n, z) < 0) return -1;
        first += n; count -= n;
    }
    return 0;
}

/* A fresh FAT32 file system on blocks [first, first + blocks) of drive d */
int fat_format(int d, u64 first, u64 blocks) {
    const Drive *dr = drive_get(d);
    u8 *b = sector_buf;
    if (!dr || !b) return -1;
    u32 bs = dr->block, reserved = 32, n_fats = 2;
    if (blocks > 0xFFFFFFFFull) blocks = 0xFFFFFFFFull;              /* FAT32 counts blocks in 32 bits */
    u64 bytes = blocks * bs;
    u32 cb = bytes >= (64ull << 30) ? 32768 : bytes >= (16ull << 30) ? 16384 : bytes >= (8ull << 30) ? 8192 : 4096;
    if (cb < bs) cb = bs;
    u32 sp = cb / bs;
    u64 per_fat_sector = (u64)(bs / 4) * sp + n_fats;
    u32 fsz = (u32)((blocks - reserved + per_fat_sector - 1) / per_fat_sector);
    u32 ncl = (u32)((blocks - reserved - (u64)n_fats * fsz) / sp);
    if (ncl < 65525) { klog("Install: the part is too small for FAT32"); return -1; }

    if (!fat_take_wait()) return -1;                       /* (the saving worker may be busy) */
    Volume keep = vol_use((Volume){.disk = d, .part = first, .bps = bs});
    int r = -1;
    klog("Install: FAT32 on drive %d at block %lu, %lu blocks, %u-byte clusters", d, first, blocks, cb);
    if (zero_blocks(0, reserved) < 0 || zero_blocks(reserved, (u64)n_fats * fsz) < 0 || zero_blocks(reserved + (u64)n_fats * fsz, sp) < 0) goto out;

    memset(b, 0, PAGE_SIZE);                                          /* the boot block */
    Fat32Boot *f = (Fat32Boot *)b;
    f->jump[0] = 0xEB; f->jump[1] = 0x58; f->jump[2] = 0x90;
    memcpy(f->oem, "COLIBRI ", 8);
    f->bytes_per_block = (u16)bs; f->blocks_per_cluster = (u8)sp; f->reserved_blocks = (u16)reserved; f->fats = (u8)n_fats;
    f->media = 0xF8; f->blocks_per_track = 63; f->heads = 255;
    f->hidden_blocks = (u32)first; f->blocks = (u32)blocks;
    f->fat_size = fsz; f->root_cluster = 2; f->fsinfo_block = 1; f->backup_block = 6;
    f->drive = 0x80; f->ext_sig = 0x29;
    random_bytes(&f->serial, 4);
    memcpy(f->label, "COLIBRI    ", 11);
    memcpy(f->fs_type, "FAT32   ", 8);
    b[510] = 0x55; b[511] = 0xAA;
    if (wr(0, 1, b) < 0 || wr(6, 1, b) < 0) goto out;
    memset(b, 0, PAGE_SIZE);                                          /* FSInfo: the free-space note */
    FsInfo *fi = (FsInfo *)b;
    memcpy(fi->lead, "RRaA", 4); memcpy(fi->sig, "rrAa", 4);
    fi->free_count = ncl - 1; fi->next_free = 3;
    fi->trail = 0xAA550000;
    if (wr(1, 1, b) < 0 || wr(7, 1, b) < 0) goto out;
    memset(b, 0, PAGE_SIZE);                                          /* the table: 0, 1 and the top folder taken */
    *(u32 *)b = 0x0FFFFFF8; *(u32 *)(b + 4) = 0x0FFFFFFF; *(u32 *)(b + 8) = 0x0FFFFFFF;
    for (u32 f = 0; f < n_fats; f++) if (wr(reserved + (u64)f * fsz, 1, b) < 0) goto out;
    r = drive_flush(d);
out:
    vol_use(keep);
    fat_give();
    return r;
}

/* A file still on the stick (lazy, files.c): read from the home volume, written to the open one.
   Its place on the stick is its place in the tree: renaming or changing it reads it first. */
static int copy_lazy(const char *path, Volume *home) {
    u64 size = 0;
    Volume target = vol_use(*home);
    u8 *data = read_file(path, &size);
    int r;
    *home = vol_use(target);
    r = data ? write_file(path, data, size) : -1;
    if (data) pages_free((u64)data, file_pages(size));
    return r;
}

/* every file of the tree n (path so far in path) to the open volume; home = the stick, for the
   files still on it. The tree as it is now: what was deleted, renamed or changed since the start
   is copied as it is now (the list of the start's files is old by then). */
static int copy_tree(Node *n, char *path, int len, int (*skip)(const char *path), int *done, Volume *home) {
    for (Node *k = n->child; k; k = k->next) {
        int l = len + format(path + len, 256 - len, "/%s", k->name);
        if (l >= 250 || skip(path)) { path[len] = 0; continue; }
        if (k->is_dir) {
            char p2[260];
            const char *last;
            format(p2, sizeof(p2), "%s/x", path);
            if (!dir_for(p2, 1, &last) || copy_tree(k, path, l, skip, done, home) < 0) return -1;
        } else if (k->lazy || k->paged ? copy_lazy(path, home) < 0 : write_file(path, k->data, k->size) < 0) {   /* (read piece by piece: unchanged, from the stick) */
            klog("Install: could not copy %s", path);
            return -1;
        }
        (*done)++;
        path[len] = 0;
    }
    return 0;
}

/* Colibri itself onto the fresh part [first ...] of drive d; skip = personal files that stay behind */
int fat_install_copy(int d, u64 first, int (*skip)(const char *path)) {
    int r = -1, files = 0, copied;
    const char *last;
    static char path[256];
    if (!fat_take_wait()) return -1;
    Volume keep = vol_use((Volume){.disk = d});                      /* the stick, put aside */
    if (!vol_open(first)) { klog("Install: the new part does not open"); goto back; }
    vol.base = vol.root_cluster;                                     /* first the top level: \EFI\BOOT */
    if (!start_info->loader || write_file("EFI/BOOT/BOOTX64.EFI", start_info->loader, start_info->loader_size) < 0) {
        klog("Install: the start program could not be written");
        goto back;
    }
    if (start_info->rescue && write_file("EFI/BOOT/RESCUE.PAK", start_info->rescue, start_info->rescue_size) < 0) goto back;
    vol.base = dir_for("COLIBRI/x", 1, &last);                       /* then \COLIBRI and everything in it */
    if (!vol.base) goto back;
    path[0] = 0;
    kernel_lock_keep(1);                                             /* (walking the tree: the lock stays, see smp.c) */
    copied = copy_tree(node_root(), path, 0, skip, &files, &keep);
    kernel_lock_keep(0);
    if (copied < 0) goto back;
    if (win_flush() < 0) goto back;
    vol.free_changed = 1;
    fsinfo_save();
    if (drive_flush(d) < 0) goto back;
    klog("Install: %d files and folders copied", files);
    r = files;
back:
    vol_use(keep);
    fat_give();
    return r;
}
