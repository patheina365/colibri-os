/* Colibri OS -- the settings store.

   Every setting of the system and of every program lives here, as a typed
   entry ("system.dark" = on/off, "system.accent" = a colour,
   "texteditor.font_size" = a number ...). On the stick it is kept as a
   binary file, like the Windows registry or a macOS .plist:

     /system/settings.db    the settings
     /system/settings.bak   the same once more (a safety copy)

   Both carry a checksum and a counter. When loading, the newest copy whose
   checksum is right wins -- so a stick pulled out while saving, or a broken
   file, never loses everything.

   Programs reach it with c_pref_* (SDK). A key without a dot belongs to the
   program itself: "font_size" in the text editor means "texteditor.font_size".
   Changing another program's (or the system's) keys needs sudo. */
#include "kernel.h"

#define PREFS_MAX 256
#define PREF_VALUE_MAX 200

typedef struct {
    char key[48];
    u8 type;                           /* C_PREF_* */
    u16 len;
    u8 value[PREF_VALUE_MAX];          /* numbers: 8 bytes, little end first */
} Pref;

static Pref prefs[PREFS_MAX];
static int pref_count;
static u32 pref_generation;

static Pref *pref_find(const char *key) {
    for (int i = 0; i < pref_count; i++) if (!strcmp(prefs[i].key, key)) return &prefs[i];
    return 0;
}

/* --- File format -------------------------------------------------------------
   header (24 bytes): "CLBPREFS", u32 version 1, u32 counter, u32 entry bytes, u32 crc32
   then per entry: u8 key length, key, u8 type, u16 value length, value */
#define HEADER 24

static int parse(const u8 *d, u64 size, Pref *out, int *count, u32 *gen) {
    u32 bytes, n = 0;
    u64 i = HEADER;
    if (size < HEADER || memcmp(d, "CLBPREFS", 8) || *(u32 *)(d + 8) != 1) return 0;
    bytes = *(u32 *)(d + 16);
    if (HEADER + (u64)bytes > size || crc32(d + HEADER, bytes) != *(u32 *)(d + 20)) return 0;
    while (i < HEADER + (u64)bytes && n < PREFS_MAX) {
        int kl = d[i], vl;
        if (kl == 0 || kl > 47 || i + 1 + kl + 3 > HEADER + (u64)bytes) return 0;
        memset(&out[n], 0, sizeof(Pref));
        memcpy(out[n].key, d + i + 1, kl);
        i += 1 + kl;
        out[n].type = d[i];
        vl = d[i + 1] | d[i + 2] << 8;
        i += 3;
        if (vl > PREF_VALUE_MAX || i + vl > HEADER + (u64)bytes) return 0;
        memcpy(out[n].value, d + i, vl);
        out[n].len = (u16)vl;
        i += vl;
        n++;
    }
    *count = (int)n;
    *gen = *(u32 *)(d + 12);
    return 1;
}

static void save(void) {
    static u8 buf[HEADER + PREFS_MAX * (1 + 48 + 3 + PREF_VALUE_MAX)];
    u64 i = HEADER;
    const char *files[2] = {PREFS_BACKUP, PREFS_FILE};
    for (int k = 0; k < pref_count; k++) {
        int kl = (int)strlen(prefs[k].key);
        if (!memcmp(prefs[k].key, "now.", 4)) continue;   /* "now.": only until the next start (progress, ...) */
        buf[i] = (u8)kl;
        memcpy(buf + i + 1, prefs[k].key, kl);
        i += 1 + kl;
        buf[i] = prefs[k].type;
        buf[i + 1] = (u8)prefs[k].len;
        buf[i + 2] = (u8)(prefs[k].len >> 8);
        i += 3;
        memcpy(buf + i, prefs[k].value, prefs[k].len);
        i += prefs[k].len;
    }
    memcpy(buf, "CLBPREFS", 8);
    *(u32 *)(buf + 8) = 1;
    *(u32 *)(buf + 12) = ++pref_generation;
    *(u32 *)(buf + 16) = (u32)(i - HEADER);
    *(u32 *)(buf + 20) = crc32(buf + HEADER, i - HEADER);
    /* the backup first: it is saved to the stick before the main file
       (folders are saved in name order), so one of the two is always whole */
    for (int f = 0; f < 2; f++) node_put(files[f], buf, i);
}

/* --- For the kernel ------------------------------------------------------------- */
int prefs_get(const char *key, int *type, void *out, int max) {
    Pref *p = pref_find(key);
    int n;
    if (!p) return -C_ENOENT;
    n = p->len < max ? p->len : max;
    memcpy(out, p->value, n);
    if (p->type == C_PREF_TEXT && max > 0) ((char *)out)[n < max ? n : max - 1] = 0;
    if (type) *type = p->type;
    return n;
}

i64 prefs_get_int(const char *key, i64 fallback) {
    i64 v = 0;
    int t;
    if (prefs_get(key, &t, &v, 8) != 8 || t == C_PREF_TEXT) return fallback;
    return v;
}

int prefs_set(const char *key, int type, const void *value, int len) {
    Pref *p = pref_find(key);
    int kl = (int)strlen(key);
    if (kl == 0 || kl > 47 || len < 0 || len > PREF_VALUE_MAX) return -C_EINVAL;
    if (type == 0) {                                   /* delete */
        if (!p) return 0;
        *p = prefs[--pref_count];
        save();
        return 0;
    }
    if (type < C_PREF_BOOL || type > C_PREF_TEXT) return -C_EINVAL;
    if (type != C_PREF_TEXT) len = 8;
    if (!p) {
        if (pref_count >= PREFS_MAX) return -C_ENOSPC;
        p = &prefs[pref_count++];
        memset(p, 0, sizeof(*p));
        memcpy(p->key, key, kl);
    } else if (p->type == type && p->len == len && !memcmp(p->value, value, len)) return 0;   /* unchanged */
    p->type = (u8)type;
    p->len = (u16)len;
    memcpy(p->value, value, len);
    if (!memcmp(key, "now.", 4)) return 0;             /* (not kept: nothing to save) */
    save();
    return 0;
}

void prefs_set_int(const char *key, int type, i64 value) { prefs_set(key, type, &value, 8); }

int prefs_entry(int index, char *key, int *type) {
    if (index < 0 || index >= pref_count) return -C_ENOENT;
    memcpy(key, prefs[index].key, 48);
    *type = prefs[index].type;
    return 0;
}

/* all settings whose key begins with prefix go (a deleted user's choices) */
void prefs_forget(const char *prefix) {
    int n = (int)strlen(prefix), gone = 0;
    for (int i = 0; i < pref_count;)
        if (!memcmp(prefs[i].key, prefix, n)) { prefs[i] = prefs[--pref_count]; gone = 1; }
        else i++;
    if (gone) save();
}

void prefs_reset(void) {
    pref_count = 0;
    save();
    klog("Settings: back to the start values");
}

/* --- Local time ------------------------------------------------------------ */
static i64 days_from_civil(int y, int m, int d) {
    if (m <= 2) { y--; m += 12; }
    return 365 * (i64)y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + d - 719469;
}

i64 time_seconds(const Time *t) {
    return days_from_civil(t->year, t->month, t->day) * 86400 + t->hour * 3600 + t->minute * 60 + t->second;
}

void seconds_time(i64 s, Time *t) {
    i64 z = (s >= 0 ? s : s - 86399) / 86400, era, yy;
    u64 doe, yoe, doy, mp;
    i64 rest = s - z * 86400;
    t->hour = (int)(rest / 3600); t->minute = (int)(rest / 60 % 60); t->second = (int)(rest % 60);
    z += 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = (u64)(z - era * 146097);
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    yy = (i64)yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    t->day = (int)(doy - (153 * mp + 2) / 5 + 1);
    t->month = (int)(mp < 10 ? mp + 3 : mp - 9);
    t->year = (int)(yy + (t->month <= 2));
}

int weekday(const Time *t) { return (int)((days_from_civil(t->year, t->month, t->day) % 7 + 11) % 7); }

static int sunday_of(int y, int m, int nth) {   /* nth Sunday (1, 2) or the last one (0) */
    Time t = {y, m, 1, 0, 0, 0};
    int first = 1 + (7 - weekday(&t)) % 7, d;
    if (nth) return first + 7 * (nth - 1);
    for (d = first; d + 7 <= (m == 3 || m == 10 ? 31 : 30); d += 7) ;
    return d;
}

static int summer_time(int rule, i64 utc, i64 offset) {
    Time t, a = {0, 0, 0, 0, 0, 0}, b = a;
    seconds_time(utc, &t);
    if (rule == 1) {                            /* Europe: last Sunday of March 01:00 UTC .. last Sunday of October */
        a.year = b.year = t.year; a.month = 3; b.month = 10; a.hour = b.hour = 1;
        a.day = sunday_of(t.year, 3, 0); b.day = sunday_of(t.year, 10, 0);
        return utc >= time_seconds(&a) && utc < time_seconds(&b);
    }
    if (rule == 2) {                            /* USA: 2nd Sunday of March 2:00 .. 1st Sunday of November 2:00 (local) */
        a.year = b.year = t.year; a.month = 3; b.month = 11; a.hour = 2; b.hour = 1;
        a.day = sunday_of(t.year, 3, 2); b.day = sunday_of(t.year, 11, 1);
        return utc + offset >= time_seconds(&a) && utc + offset < time_seconds(&b);
    }
    return 0;
}

void clock_read(Time *t) {
    i64 s, off;
    rtc_read(t);
    if (!prefs_get_int("system.clock_utc", 0)) return;      /* the PC clock shows local time already (like Windows) */
    s = time_seconds(t) + prefs_get_int("system.clock_fix", 0);   /* how far the PC clock is off (set by the setup: internet time or your answer) */
    off = prefs_get_int("system.tz_minutes", 0) * 60;
    if (summer_time((int)prefs_get_int("system.tz_dst", 0), s, off)) off += 3600;
    seconds_time(s + off, t);
}

void prefs_load(void) {
    static Pref tmp[PREFS_MAX];
    const char *files[2] = {PREFS_FILE, PREFS_BACKUP};
    int best = -1;
    for (int f = 0; f < 2; f++) {
        Node *n = node_find(files[f]);
        int count;
        u32 gen;
        if (!n || !parse(n->data, n->size, tmp, &count, &gen)) {
            if (n) klog("Settings: %s is damaged", files[f]);
            continue;
        }
        if (best < 0 || gen > pref_generation) {
            memcpy(prefs, tmp, sizeof(Pref) * count);
            pref_count = count;
            pref_generation = gen;
            best = f;
        }
    }
    if (best >= 0) { klog("Settings: %d values (%s)", pref_count, best ? "from the safety copy" : "ok"); return; }
    {   /* older Colibri: a plain text file -- take its values over once */
        Node *t = node_find("/system/settings.txt");
        if (t) {
            for (u64 i = 0; i < t->size; i++) {
                if (i + 7 <= t->size && !memcmp(t->data + i, "glass=", 6)) prefs_set_int("system.glass", C_PREF_BOOL, t->data[i + 6] == '1');
                if (i + 6 <= t->size && !memcmp(t->data + i, "dark=", 5)) prefs_set_int("system.dark", C_PREF_BOOL, t->data[i + 5] == '1');
            }
            node_delete(t);
            klog("Settings: taken over from settings.txt");
        }
    }
}

/* --- For programs (syscalls) --------------------------------------------------------
   "name" -> "<program>.name"; a key with a dot is used as it is */
static void full_key(const char *proc, const char *key, char *out) {
    int dot = 0;
    for (const char *p = key; *p; p++) if (*p == '.') dot = 1;
    if (dot) format(out, 48, "%s", key);
    else format(out, 48, "%s.%s", proc, key);
}

static int own_key(const char *proc, const char *full) {
    int n = (int)strlen(proc);
    return !memcmp(full, proc, n) && full[n] == '.';
}

/* The time zone is everyone's to choose (Settings, "timezone"): no sudo, but only sensible values */
static int time_zone_key(const char *k, int type, const void *buf, int len) {
    i64 v = 0;
    if (!strcmp(k, "system.timezone") || !strcmp(k, "system.city")) return type == C_PREF_TEXT && len > 0 && len < 64;
    if (strcmp(k, "system.tz_minutes") && strcmp(k, "system.tz_dst")) return 0;
    if (type != C_PREF_INT || len <= 0) return 0;
    memcpy(&v, buf, len < 8 ? len : 8);
    return !strcmp(k, "system.tz_dst") ? v >= 0 && v <= 2 : v >= -720 && v <= 840;
}

i64 prefs_syscall_get(const char *proc, const char *key, void *buf, int max) {
    char k[48];
    int type, n;
    full_key(proc, key, k);
    n = prefs_get(k, &type, buf, max);
    return n < 0 ? n : type;
}

i64 prefs_syscall_set(const char *proc, int sudo, const char *key, int type, const void *buf, int len) {
    char k[48];
    full_key(proc, key, k);
    if (!own_key(proc, k) && !sudo && !time_zone_key(k, type, buf, len)) return -C_EPERM;
    if (!strcmp(k, "system.pw_fails") || !strcmp(k, "system.pw_rescue_fails") || !strcmp(k, "system.pw_wait_until"))
        return -C_EPERM;                                /* the wrong-password count: only the kernel (sudo.c) writes it */
    if (!memcmp(k, "system.", 7)) {                     /* the system's own: take effect at once */
        i64 v = 0;
        if (type == C_PREF_TEXT && (!strcmp(k, "system.glass") || !strcmp(k, "system.dark") || !strcmp(k, "system.accent")))
            return -C_EINVAL;                           /* these need on/off or a colour, not text */
        memcpy(&v, buf, len < 8 ? len : 8);
        if (!strcmp(k, "system.glass")) { setting_set(SET_GLASS, (int)v); return 0; }
        if (!strcmp(k, "system.glass_anyway")) {        /* sudo glass on / sudo glass auto */
            i64 r = prefs_set(k, C_PREF_BOOL, &v, 8);
            setting_set(SET_GLASS, v ? 1 : setting_get(SET_GLASS));   /* on: on; auto: off again if too slow */
            return r;
        }
        if (!strcmp(k, "system.dark")) { setting_set(SET_DARK, (int)v); return 0; }
        if (!strcmp(k, "system.accent")) { setting_set(SET_ACCENT, (int)v); return 0; }
        if (!strcmp(k, "system.wallpaper")) { setting_set(SET_WALLPAPER, (int)v); return 0; }
        if (!strcmp(k, "system.power_save")) { setting_set(SET_POWER_SAVE, (int)v); return 0; }
        if (!strcmp(k, "system.language")) {            /* the code ("de"): like SET_LANGUAGE */
            char code[8];
            int lang;
            if (type != C_PREF_TEXT || len <= 0 || len >= (int)sizeof(code)) return -C_EINVAL;
            memcpy(code, buf, len);
            code[len] = 0;
            if ((lang = lang_by_code(code)) < 0) return -C_EINVAL;
            setting_set(SET_LANGUAGE, lang);
            return 0;
        }
    }
    return prefs_set(k, type, buf, len);
}
