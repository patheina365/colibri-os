/* Colibri OS -- the updater: a newer Colibri from a USB stick.

   Every Colibri carries a list of its own files, /system/release.txt (written by
   build.py): the version, then for each file its checksum, size, a mark and its path.
   Two ways lead here:
     - Colibri runs from the SSD and a stick with a newer Colibri is plugged in:
       the SSD is updated
     - Colibri runs from a stick and the SSD has an older one: the same
   So there is always one volume it comes "from" and one it goes "to".

   Only the files in the list are touched. Accounts, documents, settings and installed
   apps are in no list, so they stay.

   In this order, so that nothing can break on the way:
     1. compare: which files are different? Read those from the stick into memory and
        check each one. Anything wrong -> stop, nothing has been changed.
     2. write them. Each file is switched over in one go (fat.c), the kernel last:
        after a power cut the PC still starts, and the update can simply run again.
     3. files the new version no longer has go away, the new list is written, restart.
   The files in memory stay as they are: the running Colibri is the old one to the end. */

#define RELEASE_FILE "COLIBRI/SYSTEM/release.txt"
#define KERNEL_FILE  "EFI/BOOT/BOOTX64.EFI"
#define APPS_DIR     "COLIBRI/APPS/"
#define PACKAGES_DIR "COLIBRI/DESKTOP/"

/* the marks in the list */
enum { REL_MUST = '-',          /* has to be on the stick */
       REL_MAYBE = '?',         /* may be missing there (Nvidia's firmware is not in the download): then the old one stays */
       REL_ONCE = '1' };        /* the user may have changed it: only written when it is missing */

#define UP_MAX 512              /* files in a list; build.py (build_release_list) stops at the same limits */
typedef struct {
    u32 crc, size;
    char mark, path[123];
    u8 *data;                   /* the new content, when it has to be written */
} UpFile;
typedef struct { char version[24]; UpFile *file; int count; } Release;

static Release up_new, up_old;  /* what is on the stick / where it goes to */
static Volume up_from, up_to;
static char up_error[120];

static int up_fail(const char *f, ...) {
    va_list va;
    char log[sizeof(up_error)];
    va_start(va, f);
    vformat(log, sizeof(log), f, va);
    va_end(va);
    va_start(va, f);
    vformat(up_error, sizeof(up_error), tr(f), va);     /* for the person: in the system language */
    va_end(va);
    klog("Update: %s", log);
    return -1;
}

static const char *up_name(const char *path) {       /* for messages: the file without its folders */
    const char *name = path;
    for (; *path; path++) if (*path == '/') name = path + 1;
    return name;
}

/* --- The list ------------------------------------------------------------------- */
static const char *up_number(const char *p, u32 base, u32 *out) {
    for (*out = 0; ; p++) {
        u32 v = *p >= '0' && *p <= '9' ? (u32)(*p - '0') : *p >= 'a' && *p <= 'f' ? (u32)(*p - 'a' + 10) : 99;
        if (v >= base) return *p == ' ' ? p + 1 : p;
        *out = *out * base + v;
    }
}

/* only Colibri's own places: never anything of a user */
static int release_path_ok(const char *path) {
    for (const char *p = path; *p; p++) if (p[0] == '.' && p[1] == '.') return 0;
    return path_starts(path, "EFI/BOOT/") || path_starts(path, APPS_DIR) || path_starts(path, PACKAGES_DIR) ||
           path_starts(path, "COLIBRI/SYSTEM/") || path_starts(path, "COLIBRI/DRIVERS/");
}

/* the list of the open volume; 0 = none, or it is not complete */
static int release_load(Release *r) {
    static const char head[] = "Colibri OS ";
    u64 size;
    u8 *text = read_file(RELEASE_FILE, &size);
    int n = 0, whole = 0;
    r->version[0] = 0;
    r->count = 0;
    if (!text) return 0;
    if (!r->file) r->file = (UpFile *)pages_alloc(file_pages(UP_MAX * sizeof(UpFile)));
    if (r->file && size > sizeof(head) && text[size - 1] == '\n' && !memcmp(text, head, sizeof(head) - 1)) {
        const char *p = (const char *)text + sizeof(head) - 1;
        while (*p != '\n' && n < (int)sizeof(r->version) - 1) r->version[n++] = *p++;
        r->version[n] = 0;
        while (*p++ != '\n') ;
        while (p < (const char *)text + size) {                            /* (the last line ends with \n: checked above) */
            UpFile *f = &r->file[r->count];
            u32 lines;
            if (!memcmp(p, "end ", 4)) { up_number(p + 4, 10, &lines); whole = (int)lines == r->count; break; }
            if (r->count >= UP_MAX) break;
            memset(f, 0, sizeof(*f));
            p = up_number(up_number(p, 16, &f->crc), 10, &f->size);
            f->mark = *p;
            while (*p != ' ' && *p != '\n') p++;
            if (*p == ' ') p++;
            for (n = 0; *p != '\n' && n < (int)sizeof(f->path) - 1; ) f->path[n++] = *p++;
            while (*p++ != '\n') ;
            if (!release_path_ok(f->path)) break;
            r->count++;
        }
    }
    pages_free((u64)text, file_pages(size));
    if (!whole) {
        klog("Update: the list on drive %d is %s after %d files -- not used", vol.disk, r->count >= UP_MAX ? "too long" : "not complete", r->count);
        r->count = 0;
        r->version[0] = 0;
    }
    return whole;
}

static const UpFile *release_find(const Release *r, const char *path) {
    for (int i = 0; i < r->count; i++) if (same_name(r->file[i].path, path)) return &r->file[i];
    return 0;
}

static int release_same(const Release *a, const Release *b) {
    if (a->count != b->count || strcmp(a->version, b->version)) return 0;
    for (int i = 0; i < a->count; i++)
        if (a->file[i].crc != b->file[i].crc || a->file[i].size != b->file[i].size || strcmp(a->file[i].path, b->file[i].path)) return 0;
    return 1;
}

/* "0.4.10.0" is newer than "0.4.9.9"; no version at all is older than any: < 0, 0, > 0 */
static int version_compare(const char *a, const char *b) {
    for (int i = 0; i < 4; i++) {
        u32 x = 0, y = 0;
        while (*a >= '0' && *a <= '9') x = x * 10 + (u32)(*a++ - '0');
        while (*b >= '0' && *b <= '9') y = y * 10 + (u32)(*b++ - '0');
        if (x != y) return x < y ? -1 : 1;
        if (*a == '.') a++;
        if (*b == '.') b++;
    }
    return 0;
}

/* --- Is there something newer? -------------------------------------------------- */

/* up_from / up_new against up_to / up_old: fill in the answer */
static int up_judge(CUpdate *u, const char *running) {
    Volume keep = vol_use(up_to);
    int known = release_load(&up_old), cmp;
    format(u->old_version, sizeof(u->old_version), "%s", known ? up_old.version : running);   /* no list: from before there were updates */
    vol_use(keep);
    format(u->new_version, sizeof(u->new_version), "%s", up_new.version);
    format(u->drive, sizeof(u->drive), "%s", drive_get(up_to.disk)->name);
    cmp = version_compare(up_new.version, u->old_version);
    /* the same version, but the lists differ: an update that was interrupted, or another build */
    u->state = cmp > 0 || (!cmp && known && !release_same(&up_new, &up_old)) ? C_UPDATE_READY : C_UPDATE_NOT_NEWER;
    return u->state == C_UPDATE_READY;
}

/* only between fat_take() and fat_give() */
static int up_look(CUpdate *u) {
    memset(u, 0, sizeof(*u));
    u->state = C_UPDATE_NO_STICK;
    if (!fat_on || !drive_get(vol.disk)) return 0;
    u->from_stick = drive_get(vol.disk)->write_all;
    format(u->old_version, sizeof(u->old_version), "%s", VERSION);
    for (int nth = 0; nth < 4 && usb_disk_find(nth) >= 0; nth++) ;        /* new sticks join the drive list */

    up_to = vol;                                       /* a stick with a newer one, for the Colibri running here */
    up_to.base = vol.root_cluster;
    for (int d = 0; d < drive_count(); d++) {
        if (d == vol.disk || !drive_get(d) || !drive_get(d)->write_all || !vol_find(d, &up_from)) continue;
        Volume keep = vol_use(up_from);
        int ok = release_load(&up_new);
        vol_use(keep);
        if (ok && up_judge(u, VERSION)) return 1;
    }
    if (!u->from_stick) return 0;

    up_from = vol;                                     /* Colibri runs from a stick: is there an older one in the PC? */
    up_from.base = vol.root_cluster;
    Volume keep = vol_use(up_from);
    int ok = release_load(&up_new);
    vol_use(keep);
    for (int d = 0; ok && d < drive_count(); d++)
        if (drive_get(d) && !drive_get(d)->write_all && drive_get(d)->write && vol_find(d, &up_to) && up_judge(u, "")) {
            u->inside = 1;
            return 1;
        }
    return 0;
}

int update_look(CUpdate *u) {
    if (!fat_take()) return -C_EAGAIN;
    up_look(u);
    fat_give();
    return 0;
}

/* --- The update ------------------------------------------------------------------- */
static void up_screen(int permille, const char *text) {
    work_screen(permille, text, C_TEXT_KEEP_ON);
}

/* is this file on the open volume, with exactly this content? */
static int up_is_there(const UpFile *f) {
    Found at;
    u64 size;
    u8 *data;
    int same;
    if (!find_path(f->path, &at) || at.is_dir || at.size != f->size || !(data = read_file(f->path, &size))) return 0;
    same = crc32(data, size) == f->crc;
    pages_free((u64)data, file_pages(size));
    return same;
}

/* Does the target (open) need this file? */
static int up_needed(const UpFile *f) {
    const UpFile *before = release_find(&up_old, f->path);
    Found at;
    if (f->mark == REL_ONCE && find_path(f->path, &at)) return 0;
    /* app packages are moved to the user's own desktop: only a new one is put there again */
    if (before && before->crc == f->crc && path_starts(f->path, PACKAGES_DIR)) return 0;
    if (before && path_starts(f->path, APPS_DIR)) {     /* a system app the user has thrown away stays away */
        char app[sizeof(f->path)];
        int n = (int)sizeof(APPS_DIR) - 1;
        format(app, sizeof(app), "%s", f->path);
        while (app[n] && app[n] != '/') n++;
        app[n] = 0;
        if (!find_path(app, &at)) return 0;
    }
    return !up_is_there(f);
}

/* write one file and read it back; a second try when that went wrong */
static int up_put(const char *path, const u8 *data, u32 size, u32 crc) {
    UpFile f = {.crc = crc, .size = size};
    format(f.path, sizeof(f.path), "%s", path);
    for (int t = 0; t < 2; t++)
        if (write_file(path, data, size) == 0 && up_is_there(&f)) return 0;
    return up_fail("%s could not be written", up_name(path));
}

static int up_files(void) {
    u64 need = 0, t0 = time_ms(), list_size = 0;
    int todo = 0, at = 0, kernel = -1;
    u8 *list;
    vol_use(up_to);                                    /* 1: what is different? */
    for (int i = 0; i < up_new.count; i++) {
        UpFile *f = &up_new.file[i];
        up_screen(250 * i / up_new.count, "Comparing ...");
        f->data = 0;
        if (!up_needed(f)) f->mark = 0;                /* (0 = nothing to do) */
        else { need += f->size / vol.cluster_bytes + 1; todo++; }
    }
    if (!vol_has_room(need + 16)) return up_fail("There is not enough room on %s", drive_get(vol.disk)->name);

    vol_use(up_from);                                  /* read it from the stick and check it */
    for (int i = 0; i < up_new.count; i++) {
        UpFile *f = &up_new.file[i];
        u64 size = 0;
        Found there;
        if (!f->mark) continue;
        up_screen(250 + 350 * at++ / todo, "Reading the new version ...");
        if (f->mark == REL_MAYBE && !find_path(f->path, &there)) { f->mark = 0; continue; }
        f->data = read_file(f->path, &size);
        if (!f->data) return up_fail("%s could not be read from the stick", up_name(f->path));
        if (size != f->size || crc32(f->data, size) != f->crc) { f->size = (u32)size; return up_fail("%s is damaged on the stick", up_name(f->path)); }
        if (same_name(f->path, KERNEL_FILE)) kernel = i;
    }
    list = read_file(RELEASE_FILE, &list_size);
    if (!list) return up_fail("The list of files could not be read from the stick");

    vol_use(up_to);                                    /* 2: write it, the kernel last */
    klog("Update: %d of %d files are new", todo, up_new.count);
    at = 0;
    for (int i = 0; i <= up_new.count; i++) {
        int nr = i < up_new.count ? i : kernel;
        if (i == kernel || nr < 0 || !up_new.file[nr].mark) continue;
        UpFile *f = &up_new.file[nr];
        up_screen(600 + 380 * at++ / (todo + 1), "Updating Colibri ...");
        if (up_put(f->path, f->data, f->size, f->crc) < 0) goto bad;
    }
    for (int i = 0; i < up_old.count; i++)             /* 3: what the new version no longer has */
        if (!release_find(&up_new, up_old.file[i].path) && delete_path(up_old.file[i].path) < 0) goto bad;
    if (up_put(RELEASE_FILE, list, (u32)list_size, crc32(list, list_size)) < 0) goto bad;
    win_flush();
    vol.free_changed = 1;
    fsinfo_save();
    if (drive_flush(vol.disk) < 0) { up_fail("%s does not answer", drive_get(vol.disk)->name); goto bad; }
    pages_free((u64)list, file_pages(list_size));
    klog("Update: done in %lu ms", time_ms() - t0);
    return 0;
bad:
    pages_free((u64)list, file_pages(list_size));
    return -1;
}

/* SYS_UPDATE: does not come back when it worked (the PC restarts); else < 0, and u says why */
int update_run(CUpdate *u) {
    Volume home;
    int r;
    up_error[0] = 0;
    if (fat_flush() < 0) { format(u->error, sizeof(u->error), "%s", tr("Your changes could not be saved first")); return -C_EIO; }
    if (!fat_take()) return -C_EAGAIN;
    if (!up_look(u)) { fat_give(); return -C_ENOENT; }
    klog("Update: %s -> %s on drive %d (%s)", u->old_version[0] ? u->old_version : "?", u->new_version, up_to.disk, u->drive);
    compositor_hold(1);
    home = vol;
    if (u->inside) {                                   /* the SSD is not ours yet: writing only in Colibri's part */
        drive_allow_reset(up_to.disk);
        drive_allow(up_to.disk, up_to.part, up_to.part + up_to.blocks - 1);
    }
    r = up_files();
    if (r == 0) {
        up_screen(1000, "Done -- restarting ...");
        delay_ms(1500);
        reboot();
    }
    for (int i = 0; i < up_new.count; i++)
        if (up_new.file[i].data) pages_free((u64)up_new.file[i].data, file_pages(up_new.file[i].size));
    if (u->inside) drive_allow_reset(up_to.disk);
    else if (vol.disk == home.disk && vol.part == home.part) {          /* what was used and given back so far */
        home.free_hint = vol.free_hint; home.free_count = vol.free_count; home.free_changed = vol.free_changed;
    }
    vol_use(home);
    fat_give();
    compositor_hold(0);
    format(u->error, sizeof(u->error), "%s", up_error);
    return -C_EIO;
}

/* from the kernel loop: a stick was plugged in -- does it bring a newer Colibri? */
void update_service(void) {
    static int seen;
    static u64 at;
    static CUpdate u;
    char t[120];
    if (usb_sticks_seen != seen) { seen = usb_sticks_seen; at = time_ms() + 1500; }
    if (!at || time_ms() < at || time_ms() < 10000 || screen_locked()) return;
    if (!prefs_get_int("system.setup_done", 0)) return;                  /* the setup has its own page for it */
    if (update_look(&u) < 0) return;                   /* (a moment later again) */
    at = 0;
    if (u.state != C_UPDATE_READY) return;
    klog("Update: %s is ready for %s", u.new_version, u.drive);
    format(t, sizeof(t), tr("Colibri %s is here. Update in Settings > General."), u.new_version);
    toast(t);
}
