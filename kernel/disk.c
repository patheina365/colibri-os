/* Colibri OS -- every drive in one list: USB sticks, NVMe SSDs, SATA disks.
   Each driver adds its drives with drive_add(); everything else (the "disks"
   command, later the installer) reads them through here and never asks which
   driver is behind one. Shows the parts (GPT or the old MBR), what is in them
   and the free space between them. Only reads. */

#define MAX_DRIVES 16
static Drive drives[MAX_DRIVES];
static int drives_n;
static u8 disk_sec[4096] __attribute__((aligned(4096)));

/* Some makers give only an order number: "CT2000T500SSD8" -> "Crucial T500",
   "CT1000P3PSSD8" -> "Crucial P3 Plus" */
static void drive_nice_name(char *name, int max) {
    char model[16];
    int i = 2, n = 0;
    if (name[0] != 'C' || name[1] != 'T' || name[2] < '0' || name[2] > '9') return;
    while (name[i] >= '0' && name[i] <= '9') i++;                  /* the size in GB */
    while (name[i] && memcmp(name + i, "SSD", 3) && n < 15) model[n++] = name[i++];
    model[n] = 0;
    if (n < 2 || memcmp(name + i, "SSD", 3)) return;
    int plus = model[n - 1] == 'P' && model[n - 2] >= '0' && model[n - 2] <= '9';
    if (plus) model[n - 1] = 0;
    format(name, max, "Crucial %s%s", model, plus ? " Plus" : "");
}

/* A stick that comes back gets its old number again: Colibri goes on saving to it */
int drive_add(const Drive *d) {
    int i = 0;
    while (i < drives_n && !(drives[i].gone && !strcmp(drives[i].name, d->name) && drives[i].blocks == d->blocks)) i++;
    if (i == MAX_DRIVES) return -1;
    drives[i] = *d;
    drive_nice_name(drives[i].name, sizeof(drives[i].name));
    klog("Drive %d: %s %s, %lu MB", i, d->kind, drives[i].name, (d->blocks * d->block) >> 20);
    if (i == drives_n) drives_n++;
    return i;
}
/* pulled out: its number stays, nothing can be read or written there any more */
void drive_gone(const char *kind, int unit) {
    for (int i = 0; i < drives_n; i++) if (!strcmp(drives[i].kind, kind) && drives[i].unit == unit) drives[i].gone = 1;
}
int drive_count(void) { return drives_n; }
const Drive *drive_get(int i) { return i >= 0 && i < drives_n && !drives[i].gone ? &drives[i] : 0; }

int drive_read(int i, u64 lba, u32 count, void *buf) {
    const Drive *d = drive_get(i);
    if (!d || !count || lba >= d->blocks || count > d->blocks - lba) return -1;
    return d->read(d->unit, lba, count, buf);
}

/* Writing: a built-in drive (SSD, hard disk) is only written inside the ranges
   allowed here -- Colibri's own part. Windows' parts can not be hit, not even by
   a mistake elsewhere in Colibri. A USB stick may be written everywhere. */
int drive_write(int i, u64 lba, u32 count, const void *buf) {
    const Drive *d = drive_get(i);
    if (!d || !d->write || !count || lba >= d->blocks || count > d->blocks - lba) return -1;
    if (!d->write_all) {
        int ok = 0;
        for (int k = 0; k < d->allow_n && !ok; k++)
            ok = lba >= d->allow_first[k] && lba + count - 1 <= d->allow_last[k];
        if (!ok) {
            klog("Drive %d: refused to write blocks %lu..%lu -- not Colibri's part", i, lba, lba + count - 1);
            return -1;
        }
    }
    return d->write(d->unit, lba, count, buf);
}

int drive_flush(int i) {
    const Drive *d = drive_get(i);
    return d && d->flush ? d->flush(d->unit) : 0;
}

void drive_allow(int i, u64 first, u64 last) {
    Drive *d = i >= 0 && i < drives_n ? &drives[i] : 0;
    if (!d || d->allow_n >= 4 || first > last || last >= d->blocks) return;
    d->allow_first[d->allow_n] = first;
    d->allow_last[d->allow_n] = last;
    d->allow_n++;
}

void drive_allow_reset(int i) {
    if (i >= 0 && i < drives_n) drives[i].allow_n = 0;
}

/* GUIDs as text -> the bytes as they lie on the disk (first three parts little-endian) */
static void guid_bytes(const char *t, u8 *out) {
    static const int order[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
    u8 raw[16];
    int n = 0;
    for (; *t && n < 16; t++) {
        if (*t == '-') continue;
        int hi = *t <= '9' ? *t - '0' : (*t | 32) - 'a' + 10;
        t++;
        int lo = *t <= '9' ? *t - '0' : (*t | 32) - 'a' + 10;
        raw[n++] = (u8)(hi << 4 | lo);
    }
    for (int i = 0; i < 16; i++) out[i] = raw[order[i]];
}

static const struct { const char *guid, *name; } part_types[] = {
    {"C12A7328-F81F-11D2-BA4B-00A0C93EC93B", "EFI system (start files)"},
    {"E3C9E316-0B5C-4DB8-817D-F92DF00215AE", "Microsoft reserved"},
    {"EBD0A0A2-B9E5-4433-87C0-68B6B72699C7", "Windows data"},
    {"DE94BBA4-06D1-4D40-A16A-BFD50179D6AC", "Windows recovery"},
    {"5808C8AA-7E8F-42E0-85D2-E1E90434CFB3", "Windows LDM (dynamic disk)"},
    {"0FC63DAF-8483-4772-8E79-3D69D8477DE4", "Linux data"},
    {"0657FD6D-A4AB-43C4-84E5-0933C84B4F4F", "Linux swap"},
    {"E6D6D379-F507-44C2-A23C-238F2A3DF928", "Linux LVM"},
    {"7C3457EF-0000-11AA-AA11-00306543ECAC", "Apple APFS"},
    {"48465300-0000-11AA-AA11-00306543ECAC", "Apple HFS+"},
    {"21686148-6449-6E6F-744E-656564454649", "BIOS boot"},
};

static const char *part_type(const u8 *guid) {
    u8 g[16];
    for (u32 i = 0; i < sizeof(part_types) / sizeof(part_types[0]); i++) {
        guid_bytes(part_types[i].guid, g);
        if (!memcmp(g, guid, 16)) return part_types[i].name;
    }
    return "other";
}

/* What file system starts at this block? Looks at its first block only. */
static const char *part_fs(int drive, u64 lba) {
    if (drive_read(drive, lba, 1, disk_sec)) return "unreadable";
    if (!memcmp(disk_sec + 3, "NTFS    ", 8)) return "NTFS";
    if (!memcmp(disk_sec + 3, "-FVE-FS-", 8)) return "BitLocker (locked)";
    if (!memcmp(disk_sec + 3, "EXFAT   ", 8)) return "exFAT";
    if (!memcmp(disk_sec + 82, "FAT32   ", 8)) return "FAT32";
    if (!memcmp(disk_sec + 54, "FAT1", 4)) return "FAT";
    if (!memcmp(disk_sec + 32, "NXSB", 4)) return "APFS";
    if (drive_get(drive)->block <= 1024 && !drive_read(drive, lba + 1024 / drive_get(drive)->block, 1, disk_sec) &&
        disk_sec[(1024 % drive_get(drive)->block) + 56] == 0x53 && disk_sec[(1024 % drive_get(drive)->block) + 57] == 0xEF) return "ext4";
    return "";
}

typedef struct { u64 first, last; } DiskRange;

/* the free space between the parts: total, and the biggest single gap */
static void disk_free(DiskRange *p, int n, u64 lo, u64 hi, u64 *total, u64 *big) {
    for (int i = 1; i < n; i++)                         /* sort by start */
        for (int j = i; j > 0 && p[j].first < p[j - 1].first; j--) { DiskRange t = p[j]; p[j] = p[j - 1]; p[j - 1] = t; }
    *total = *big = 0;
    u64 at = lo;
    for (int i = 0; i <= n; i++) {
        u64 end = i < n ? p[i].first : hi + 1;
        if (end > at) {
            u64 gap = end - at;
            if (gap >= 2048) { *total += gap; if (gap > *big) *big = gap; }   /* under 1 MB is only alignment */
        }
        if (i < n && p[i].last + 1 > at) at = p[i].last + 1;
    }
}

/* The one GPT reader: header + all entries, both checksums checked */
int gpt_load(int drive, Gpt *g, GptEntry *table) {
    const Drive *d = drive_get(drive);
    if (!d || !table || d->block > 4096) return 0;
    if (drive_read(drive, 1, 1, disk_sec)) return 0;
    memcpy(&g->head, disk_sec, sizeof(GptHeader));
    if (memcmp(g->head.sig, "EFI PART", 8) || g->head.header_size < sizeof(GptHeader) || g->head.header_size > d->block) return 0;
    ((GptHeader *)disk_sec)->header_crc = 0;
    if (crc32(disk_sec, g->head.header_size) != g->head.header_crc) return 0;
    if (g->head.entry_size != sizeof(GptEntry) || g->head.count > GPT_TABLE_MAX ||
        g->head.alt_lba >= d->blocks || g->head.last_usable >= d->blocks) return 0;
    g->drive = drive;
    g->block = d->block;
    g->table_blocks = (g->head.count * (u32)sizeof(GptEntry) + g->block - 1) / g->block;
    g->ents = table;
    if (drive_read(drive, g->head.table_lba, g->table_blocks, g->ents)) return 0;
    return crc32(g->ents, (u64)g->head.count * sizeof(GptEntry)) == g->head.table_crc;
}

int gpt_used(const Gpt *g, u32 i) {
    static const u8 zero[16];
    return i < g->head.count && memcmp(g->ents[i].type, zero, 16) != 0;
}

static int disk_parts(int drive, char *out, int max, int n) {
    const Drive *d = drive_get(drive);
    DiskRange r[64];
    int nr = 0;
    char sz[24];
    u64 lo, hi, total, big;
    static GptEntry *table;
    Gpt g;
    if (!table) table = (GptEntry *)pages_alloc(GPT_TABLE_MAX * sizeof(GptEntry) / PAGE_SIZE);
    if (gpt_load(drive, &g, table)) {
        lo = g.head.first_usable; hi = g.head.last_usable;
        n = text_add(out, max, n, "  Parts (GPT):\n");
        for (u32 i = 0; i < g.head.count; i++) {
            if (!gpt_used(&g, i)) continue;
            const GptEntry *e = &g.ents[i];
            char label[17];
            int k = 0;
            for (int c = 0; c < 16 && e->name[c]; c++)      /* the name is UTF-16: plain letters, at most 16 */
                label[k++] = e->name[c] < 128 ? (char)e->name[c] : '?';
            label[k] = 0;
            if (nr < 64) { r[nr].first = e->first; r[nr].last = e->last; nr++; }
            size_text(sz, sizeof(sz), (e->last - e->first + 1) * d->block);
            n = text_add(out, max, n, "   %2u  %-24s %9s  %-18s %s\n", i + 1, part_type(e->type), sz, part_fs(drive, e->first), label);
        }
    } else {
        if (drive_read(drive, 0, 1, disk_sec)) return n;
        if (disk_sec[510] != 0x55 || disk_sec[511] != 0xAA) return text_add(out, max, n, "  No parts (empty or unknown)\n");
        MbrPart mbr[4];
        memcpy(mbr, disk_sec + MBR_PARTS, sizeof(mbr));
        if (mbr[0].type == 0xEE) return text_add(out, max, n, "  GPT, but its checksums are wrong (damaged?) -- not shown\n");
        lo = 1; hi = d->blocks - 1;
        n = text_add(out, max, n, "  Parts (old MBR):\n");
        for (int i = 0; i < 4; i++) {
            const MbrPart *e = &mbr[i];
            u32 start = e->first, size = e->count;
            u8 type = e->type;
            if (!type || !size) continue;
            r[nr].first = start; r[nr].last = (u64)start + size - 1; nr++;
            size_text(sz, sizeof(sz), (u64)size * d->block);
            n = text_add(out, max, n, "   %2d  type %02x %-18s %10s  %s\n", i + 1, type,
                         type == 0x07 ? "(NTFS/exFAT)" : type == 0x0C || type == 0x0B ? "(FAT32)" : type == 0x83 ? "(Linux)" : type == 0x05 || type == 0x0F ? "(more parts)" : "",
                         sz, part_fs(drive, start));
        }
    }
    disk_free(r, nr, lo, hi, &total, &big);
    size_text(sz, sizeof(sz), total * d->block);
    n = text_add(out, max, n, "  Free (not in any part): %s", sz);
    if (total && big != total) { size_text(sz, sizeof(sz), big * d->block); n = text_add(out, max, n, ", biggest piece %s", sz); }
    return text_add(out, max, n, "\n");
}

static int disk_line(int i, char *out, int max, int n) {
    const Drive *d = drive_get(i);
    char sz[24];
    u64 bytes = d->blocks * d->block;
    size_text(sz, sizeof(sz), bytes);
    n = text_add(out, max, n, "Drive %d: %s -- %s, %s", i, d->kind, d->name, sz);
    if (bytes >= 10000000000ull) n = text_add(out, max, n, " (%lu GB on the box)", (bytes + 500000000) / 1000000000);
    if (d->block != 512) n = text_add(out, max, n, ", %u-byte blocks", d->block);
    return text_add(out, max, n, "%s\n", d->write_all ? "" : d->allow_n ? ", Colibri writes only in its own part" : ", only read");
}

static int disk_dump(int i, u64 lba, char *out, int max) {
    const Drive *d = drive_get(i);
    int n = 0;
    if (lba >= d->blocks) return format(out, max, "Drive %d has only %lu blocks (0 .. %lu).\n", i, d->blocks, d->blocks - 1);
    if (drive_read(i, lba, 1, disk_sec)) return format(out, max, "Could not read block %lu.\n", lba);
    n = text_add(out, max, n, "Drive %d, block %lu (first 512 bytes):\n", i, lba);
    for (int row = 0; row < 32; row++) {
        n = text_add(out, max, n, "%03x ", row * 16);
        for (int c = 0; c < 16; c++) n = text_add(out, max, n, "%02x%s", disk_sec[row * 16 + c], c == 7 ? "  " : " ");
        n = text_add(out, max, n, " ");
        for (int c = 0; c < 16; c++) { u8 ch = disk_sec[row * 16 + c]; n = text_add(out, max, n, "%c", ch >= 32 && ch < 127 ? ch : '.'); }
        n = text_add(out, max, n, "\n");
    }
    return n;
}

/* SYS_DISKS: what 0 = all drives with their parts, 1 = one drive in detail,
   2 = one block as hex (sudo: it can hold private data) */
int disks_syscall(int what, int drive, u64 lba, char *out, int max, int sudo) {
    int n = 0;
    if (what == 0) {
        if (!drives_n) return format(out, max, "No drives found.\n");
        for (int i = 0; i < drives_n; i++) {
            if (!drive_get(i)) continue;
            n = disk_line(i, out, max, n);
            n = disk_parts(i, out, max, n);
            n = text_add(out, max, n, "\n");
        }
        return text_add(out, max, n, "On built-in drives Colibri writes only into its own part.\n");
    }
    if (what == 3) return fat_save_text(out, max);          /* how saving to the stick goes */
    if (!drive_get(drive)) return format(out, max, "There is no drive %d (see: disks).\n", drive);
    if (what == 1) {
        n = disk_line(drive, out, max, 0);
        if (drives[drive].info) n += drives[drive].info(drives[drive].unit, out + n, max - n);
        return disk_parts(drive, out, max, n);
    }
    if (what == 2) {
        if (!sudo) return format(out, max, "Showing raw blocks needs sudo (they can hold private data).\n");
        return disk_dump(drive, lba, out, max);
    }
    return format(out, max, "disks: unknown request\n");
}
