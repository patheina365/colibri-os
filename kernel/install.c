/* Colibri OS -- putting Colibri on a built-in drive (SSD or hard disk).

   The setup asks (only when Colibri was started from a USB stick). The choices
   come from here, made from the drive's parts (GPT):
     linux    the Linux parts (data, swap and their own start part) become Colibri
     windows  the Windows parts (start part, reserved, data, recovery) become Colibri
     free     a piece of the drive that is in no part: as much as the slider says
     empty    a drive with no parts at all: a new table, then as much as the slider says
     colibri  a Colibri put there before (its part, named "Colibri"): made new, fresh as from the stick
   Every other part stays exactly as it is: while installing, Colibri may write only
   the two copies of the part table and its own new part (drive_allow, disk.c).

   The work is done in steps the setup calls one after the other, so it can show
   where it is: 1 the part table, 2 a fresh FAT32, 3 copy Colibri, 4 a note on the
   stick for the PC's boot menu (boot.c does that at the next start from the stick). */

enum { IN_LINUX, IN_WINDOWS, IN_FREE, IN_EMPTY, IN_COLIBRI };
static const char *const in_kinds[] = {"linux", "windows", "free", "empty", "colibri"};

typedef struct {
    int kind, drive;
    u64 first, last;            /* blocks it may use (the slider takes from first on) */
    u32 remove;                 /* bit i: entry i of the table goes */
    char what[200];             /* the parts in it, for the setup to show */
} InOption;

#define IN_MAX 8
static InOption in_opts[IN_MAX];
static int in_n;
static struct { int drive, slot; u64 first, last; u8 guid[16]; int kind; } in_new;   /* the part being made */
static char in_error[120];

static const u8 *in_type(const char *text) { static u8 g[16]; guid_bytes(text, g); return g; }
#define T_EFI     "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"
#define T_MSR     "E3C9E316-0B5C-4DB8-817D-F92DF00215AE"
#define T_WINDATA "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"
#define T_WINREC  "DE94BBA4-06D1-4D40-A16A-BFD50179D6AC"
#define T_LINUX   "0FC63DAF-8483-4772-8E79-3D69D8477DE4"
#define T_SWAP    "0657FD6D-A4AB-43C4-84E5-0933C84B4F4F"
#define T_LVM     "E6D6D379-F507-44C2-A23C-238F2A3DF928"

/* --- The part table: Gpt / gpt_load in disk.c (the one reader) -------------------- */
static GptEntry *in_buf;        /* this file's own table buffer (GPT_TABLE_MAX entries) */
static int gpt_is(const Gpt *g, u32 i, const char *type) { return gpt_used(g, i) && !memcmp(g->ents[i].type, in_type(type), 16); }

/* "5-7: EFI system 976 MB, Linux data 283.5 GB, Linux swap 15.4 GB" */
static void in_describe(Gpt *g, u32 set, char *out, int max) {
    int n = 0;
    for (u32 i = 0; i < g->head.count && i < 32; i++) {
        if (!(set & 1u << i)) continue;
        char sz[24];
        const char *t = part_type(g->ents[i].type);
        char kind[24];
        int k = 0;
        while (t[k] && t[k] != '(' && k < 23) { kind[k] = t[k]; k++; }   /* "EFI system (start files)" -> "EFI system" */
        while (k && kind[k - 1] == ' ') k--;
        kind[k] = 0;
        size_text(sz, sizeof(sz), (g->ents[i].last - g->ents[i].first + 1) * g->block);
        n = text_add(out, max, n, "%sPart %u (%s, %s)", n ? ", " : "", i + 1, kind, sz);
    }
}

/* the parts of the given kinds as one block: no other part may sit in between. An EFI
   start part right next to it belongs to it: for Windows the drive's first one (its
   own), for Linux any other one (Linux brings its own, after Windows). */
static int in_group(Gpt *g, const char *const *types, int take_first_efi, u32 *set, u64 *lo, u64 *hi) {
    int first_efi = -1;
    *set = 0; *lo = ~0ull; *hi = 0;
    for (u32 i = 0; i < g->head.count && i < 32; i++) {
        if (gpt_is(g, i, T_EFI) && (first_efi < 0 || g->ents[i].first < g->ents[first_efi].first)) first_efi = (int)i;
        for (int t = 0; types[t]; t++)
            if (gpt_is(g, i, types[t])) {
                *set |= 1u << i;
                if (g->ents[i].first < *lo) *lo = g->ents[i].first;
                if (g->ents[i].last > *hi) *hi = g->ents[i].last;
            }
    }
    if (!*set) return 0;
    for (u32 i = 0; i < g->head.count && i < 32; i++) {             /* an EFI part right before or after */
        if (!gpt_is(g, i, T_EFI) || (*set & 1u << i) || ((int)i == first_efi) != take_first_efi) continue;
        u64 f = g->ents[i].first, l = g->ents[i].last, a = l < *lo ? l : *hi, b = l < *lo ? *lo : f;
        int between = 0;
        for (u32 k = 0; k < g->head.count && k < 32; k++)
            if (k != i && gpt_used(g, k) && !(*set & 1u << k) && g->ents[k].first > a && g->ents[k].first < b) between = 1;
        if (!between) {
            *set |= 1u << i;
            if (f < *lo) *lo = f;
            if (l > *hi) *hi = l;
        }
    }
    for (u32 k = 0; k < g->head.count; k++)                         /* nothing else inside */
        if (gpt_used(g, k) && !(k < 32 && (*set & 1u << k)) && g->ents[k].last >= *lo && g->ents[k].first <= *hi) return 0;
    for (u32 k = 32; k < g->head.count; k++) if (gpt_used(g, k)) return 0;   /* parts past 32: not handled */
    return 1;
}

static u64 align_up(u64 lba, u32 block) { u64 a = (1 << 20) / block; return (lba + a - 1) / a * a; }

static void in_add(int kind, int drive, u64 first, u64 last, u32 remove, const char *what) {
    if (in_n >= IN_MAX || last <= first) return;
    InOption *o = &in_opts[in_n++];
    o->kind = kind; o->drive = drive; o->first = first; o->last = last; o->remove = remove;
    format(o->what, sizeof(o->what), "%s", what);
}

static void in_scan(void) {
    static const char *const linux_t[] = {T_LINUX, T_SWAP, T_LVM, 0};
    static const char *const win_t[] = {T_MSR, T_WINDATA, T_WINREC, 0};
    in_n = 0;
    if (!in_buf) in_buf = (GptEntry *)pages_alloc(GPT_TABLE_MAX * sizeof(GptEntry) / PAGE_SIZE);
    for (int d = 0; d < drive_count(); d++) {
        const Drive *dr = drive_get(d);
        Gpt g;
        u32 set;
        u64 lo, hi;
        char what[200];
        if (!dr || dr->write_all || !dr->write) continue;              /* sticks are not choices; read-only drives neither */
        if (gpt_load(d, &g, in_buf)) {
            for (u32 i = 0; i < g.head.count && i < 32; i++) {     /* a Colibri from before: exactly its own part */
                static const char nm[] = "Colibri";
                int k = 0;
                if (!gpt_is(&g, i, T_EFI)) continue;
                while (nm[k] && g.ents[i].name[k] == (u16)nm[k]) k++;
                if (nm[k] || g.ents[i].name[k]) continue;
                in_describe(&g, 1u << i, what, sizeof(what));
                in_add(IN_COLIBRI, d, g.ents[i].first, g.ents[i].last, 1u << i, what);
            }
            if (in_group(&g, linux_t, 0, &set, &lo, &hi)) { in_describe(&g, set, what, sizeof(what)); in_add(IN_LINUX, d, lo, hi, set, what); }
            if (in_group(&g, win_t, 1, &set, &lo, &hi)) {
                int has_data = 0;
                for (u32 i = 0; i < 32; i++) if ((set & 1u << i) && gpt_is(&g, i, T_WINDATA)) has_data = 1;
                if (has_data) { in_describe(&g, set, what, sizeof(what)); in_add(IN_WINDOWS, d, lo, hi, set, what); }
            }
            DiskRange r[32];
            int nr = 0;
            for (u32 i = 0; i < g.head.count && nr < 32; i++)
                if (gpt_used(&g, i)) { r[nr].first = g.ents[i].first; r[nr].last = g.ents[i].last; nr++; }
            u64 total, big, best_lo = 0, best_hi = 0;             /* the biggest free piece */
            disk_free(r, nr, g.head.first_usable, g.head.last_usable, &total, &big);
            if (big) {
                u64 at = g.head.first_usable;
                for (;;) {                                          /* find where that piece is */
                    u64 next = g.head.last_usable + 1;
                    int inside = 0;
                    for (int k = 0; k < nr; k++) {
                        if (r[k].first <= at && r[k].last >= at) { at = r[k].last + 1; inside = 1; break; }
                        if (r[k].first > at && r[k].first < next) next = r[k].first;
                    }
                    if (inside) continue;
                    if (at > g.head.last_usable) break;
                    if (next - at > best_hi - best_lo) { best_lo = at; best_hi = next; }
                    at = next;
                }
                best_lo = align_up(best_lo, g.block);
                if (best_hi > best_lo && (best_hi - best_lo) * g.block >= (2ull << 30)) {
                    size_text(what, sizeof(what), (best_hi - best_lo) * g.block);
                    in_add(IN_FREE, d, best_lo, best_hi - 1, 0, what);
                }
            }
        } else {
            if (drive_read(d, 0, 1, disk_sec)) continue;
            int empty = 1;
            for (u32 i = 0; i < 512; i++) if (disk_sec[i]) empty = 0;
            if (empty && dr->blocks * dr->block >= (4ull << 30)) {
                u32 tb = 16384 / dr->block;
                size_text(what, sizeof(what), dr->blocks * dr->block);
                in_add(IN_EMPTY, d, align_up(2 + tb, dr->block), dr->blocks - 2 - tb, 0, what);
            }
        }
    }
}

/* --- Step 1: the part table ------------------------------------------------------- */
static void in_fail(const char *why) { format(in_error, sizeof(in_error), "%s", tr(why)); klog("Install: %s", why); }

static void gpt_fix_crc(GptHeader *h, const GptEntry *ents) {
    h->table_crc = crc32(ents, (u64)h->count * sizeof(GptEntry));
    h->header_crc = 0;
    h->header_crc = crc32(h, h->header_size);
}

/* both copies of the table: the primary at the start, the backup at the drive's end */
static int gpt_write(Gpt *g) {
    static u8 blk[4096] __attribute__((aligned(4096)));
    GptHeader *h = (GptHeader *)blk;
    u64 backup_table = g->head.alt_lba - g->table_blocks;      /* where a new backup table goes */
    if (drive_read(g->drive, g->head.alt_lba, 1, blk) == 0 && !memcmp(h->sig, "EFI PART", 8) &&
        h->table_lba > g->head.last_usable && h->table_lba + g->table_blocks <= g->head.alt_lba)
        backup_table = h->table_lba;                            /* keep the old backup's place */
    else klog("Install: no backup table found -- making it new");
    memset(blk, 0, sizeof(blk));                                /* the primary */
    *h = g->head;
    gpt_fix_crc(h, g->ents);
    if (drive_write(g->drive, h->table_lba, g->table_blocks, g->ents) || drive_write(g->drive, 1, 1, blk)) return -1;
    h->my_lba = g->head.alt_lba;                                /* the backup: same, mirrored */
    h->alt_lba = 1;
    h->table_lba = backup_table;
    gpt_fix_crc(h, g->ents);
    if (drive_write(g->drive, backup_table, g->table_blocks, g->ents) || drive_write(g->drive, h->my_lba, 1, blk)) return -1;
    return drive_flush(g->drive);
}

/* a brand-new table on an empty drive: protective MBR, header, 128 entries, backup */
static int gpt_new(int drive, Gpt *g) {
    const Drive *d = drive_get(drive);
    static u8 mbr[4096] __attribute__((aligned(4096)));
    memset(g, 0, sizeof(*g));
    g->drive = drive; g->block = d->block;
    g->table_blocks = 128 * sizeof(GptEntry) / d->block;
    g->ents = in_buf;
    memset(g->ents, 0, 128 * sizeof(GptEntry));
    GptHeader *h = &g->head;
    memcpy(h->sig, "EFI PART", 8);
    h->revision = 0x00010000; h->header_size = sizeof(GptHeader);
    h->my_lba = 1; h->alt_lba = d->blocks - 1;
    h->table_lba = 2; h->count = 128; h->entry_size = sizeof(GptEntry);
    h->first_usable = 2 + g->table_blocks; h->last_usable = d->blocks - 2 - g->table_blocks;
    random_bytes(h->disk_guid, 16);
    memset(mbr, 0, sizeof(mbr));                               /* one MBR part over everything: "GPT here" */
    MbrPart *p = (MbrPart *)(mbr + MBR_PARTS);
    p->type = 0xEE; p->first = 1;
    p->count = d->blocks - 1 > 0xFFFFFFFFull ? 0xFFFFFFFF : (u32)(d->blocks - 1);
    mbr[510] = 0x55; mbr[511] = 0xAA;
    return drive_write(drive, 0, 1, mbr);
}

static int in_partition(int option, u64 size_mb) {
    if (option < 0 || option >= in_n) { in_fail("unknown choice"); return -1; }
    InOption *o = &in_opts[option];
    const Drive *d = drive_get(o->drive);
    Gpt g;
    u64 first = align_up(o->first, d->block), last = o->last;
    if (o->kind == IN_FREE || o->kind == IN_EMPTY) {
        u64 want = size_mb * (1024 * 1024 / d->block);
        if (size_mb < 2048) { in_fail("at least 2 GB"); return -1; }
        if (want && first + want - 1 < last) last = first + want - 1;
    }
    /* the table areas at both ends may be written now -- nothing in between */
    drive_allow_reset(o->drive);
    if (o->kind == IN_EMPTY) {
        drive_allow(o->drive, 0, 2 + 16384 / d->block - 1);
        drive_allow(o->drive, d->blocks - 1 - 16384 / d->block, d->blocks - 1);
        if (gpt_new(o->drive, &g)) { in_fail("could not write the new part table"); return -1; }
    } else {
        if (!gpt_load(o->drive, &g, in_buf)) { in_fail("the part table could not be read again"); return -1; }
        drive_allow(o->drive, 0, g.head.first_usable - 1);
        drive_allow(o->drive, g.head.last_usable + 1, d->blocks - 1);
    }
    int slot = -1;
    for (u32 i = 0; i < g.head.count && i < 32; i++)
        if (o->remove & 1u << i) { memset(&g.ents[i], 0, sizeof(GptEntry)); if (slot < 0) slot = (int)i; }
    for (u32 i = 0; i < g.head.count && slot < 0; i++) if (!gpt_used(&g, i)) slot = (int)i;
    if (slot < 0) { in_fail("the part table is full"); return -1; }
    GptEntry *e = &g.ents[slot];
    memcpy(e->type, in_type(T_EFI), 16);                       /* a start part: the firmware looks there */
    random_bytes(e->id, 16);
    e->id[7] = (e->id[7] & 0x0F) | 0x40; e->id[8] = (e->id[8] & 0x3F) | 0x80;   /* a version-4 GUID */
    e->first = first; e->last = last; e->attrs = 0;
    static const char nm[] = "Colibri";
    for (int i = 0; nm[i]; i++) e->name[i] = (u16)nm[i];
    if (gpt_write(&g)) { in_fail("writing the part table failed"); drive_allow_reset(o->drive); return -1; }
    drive_allow_reset(o->drive);                               /* from now on: only the new part */
    drive_allow(o->drive, first, last);
    in_new.drive = o->drive; in_new.slot = slot; in_new.first = first; in_new.last = last; in_new.kind = o->kind;
    memcpy(in_new.guid, e->id, 16);
    char sz[24];
    size_text(sz, sizeof(sz), (last - first + 1) * d->block);
    klog("Install: part %d on drive %d is Colibri's now (%s, blocks %lu..%lu)", slot + 1, o->drive, sz, first, last);
    return 0;
}

/* --- Steps 2-4 -------------------------------------------------------------------- */
static int in_skip(const char *path) {                         /* what stays on the stick */
    if (!strcmp(path, "/users") || !strcmp(path, "/system/crashes") || !strcmp(path, BOOT_NOTE_FILE)) return 1;
    for (int i = 0; personal_files[i]; i++) if (!strcmp(path, personal_files[i])) return 1;
    return 0;
}

static int in_note(void) {                                     /* for boot.c at the next start from the stick */
    char t[160];
    int n = format(t, sizeof(t), "%d %lu %lu ", in_new.slot + 1, in_new.first, in_new.last - in_new.first + 1);
    for (int i = 0; i < 16; i++) n += format(t + n, sizeof(t) - n, "%02x", in_new.guid[i]);
    format(t + n, sizeof(t) - n, " %s\n", in_new.kind == IN_LINUX ? "ubuntu" : in_new.kind == IN_WINDOWS ? "Windows Boot Manager" : "");
    return node_put(BOOT_NOTE_FILE, t, strlen(t)) < 0 ? -1 : 0;
}

/* what: 0 = the choices as text, 1 = make the part, 2 = FAT32 on it, 3 = copy Colibri,
   4 = the boot menu note, 5 = what went wrong last */
int install_syscall(int what, int option, u64 size_mb, char *out, int max) {
    int n = 0;
    switch (what) {
    case C_INSTALL_LIST:
        in_scan();
        n = text_add(out, max, n, "start\t%s\n", start_info->boot_removable ? "stick" : "drive");
        for (int i = 0; i < in_n; i++) {
            const Drive *d = drive_get(in_opts[i].drive);
            n = text_add(out, max, n, "%d\t%s\t%d\t%lu\t%s\t%s\n", i, in_kinds[in_opts[i].kind], in_opts[i].drive,
                         (in_opts[i].last - in_opts[i].first + 1) * d->block / (1024 * 1024), d->name, in_opts[i].what);
        }
        return n;
    case C_INSTALL_PART: in_error[0] = 0; return in_partition(option, size_mb);
    case C_INSTALL_FORMAT:
        if (fat_format(in_new.drive, in_new.first, in_new.last - in_new.first + 1)) { in_fail("formatting failed"); return -1; }
        return 0;
    case C_INSTALL_COPY: {
        int r = fat_install_copy(in_new.drive, in_new.first, in_skip);
        if (r < 0) in_fail("copying Colibri failed");
        return r;
    }
    case C_INSTALL_BOOT_NOTE:
        if (in_note()) { in_fail("could not leave the note on the stick"); return -1; }
        if (fat_on) fat_flush();
        return 0;
    case C_INSTALL_ERROR: return text_add(out, max, 0, "%s", in_error);
    }
    return -1;
}
