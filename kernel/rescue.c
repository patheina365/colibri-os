/* Colibri OS -- the emergency console ("mini OS").

   A plain text console that lives in the kernel and needs nothing else:
   no programs, no windows, no interrupts. It opens
     - from the crash screen with F8
     - at any time by holding F8 for 5 seconds (when the desktop hangs)
   and lets you look at what happened (check, report, log), test the
   hardware (test ram|cpu|gpu), end a program, repair, or restart.

   Protection: opened without a crash it first asks for the sudo password.
   After a crash, looking is free; changing things (kill, restore,
   settings-reset, repair) needs the password. No password set: no asking. */
#include "kernel.h"

#define R_LINES 600
#define R_COLS 160
static char r_lines[R_LINES][R_COLS];
static int r_count;                 /* lines written so far (ring) */
static char r_input[100];
static int r_len;
static int r_scroll;                /* lines scrolled back (PageUp, wheel) */
static int r_cols = 96;             /* characters that fit in a line (measured while drawing) */
static char r_status[120];          /* a progress line under the output (tests) */
static int r_crashed_now;
static char r_hist[16][100];
static int r_hist_n, r_hist_pos = -1;

/* the password */
static int r_pw_mode;               /* 1 = the input is the password (shown as stars) */
static int r_reset_only;            /* locked, no tries left: only "reset" (and reboot) are allowed */
static char r_pending[100];         /* the command to run once the password is right ("" = open the console) */
static int r_unlocked;              /* the right password was given during this visit */

/* what crashed (set by panic.c) */
static char crash_reason[96], crash_culprit[32];
static u64 crash_rip;
static int crash_pid;

void rescue_crash_info(const char *reason, u64 rip, int culprit, const char *culprit_name) {
    format(crash_reason, sizeof(crash_reason), "%s", reason);
    format(crash_culprit, sizeof(crash_culprit), "%s", culprit_name);
    crash_rip = rip;
    crash_pid = culprit;
}

/* THE password check of the emergency console. Everything that asks for the
   password comes through here, so rules (e.g. a lockout after too many wrong
   tries) are added in this one place.
   1 = right, 0 = wrong, -1 = not tried: wait first,
   -2 = the PC is locked and the console's last tries are used up.
   After 10 wrong passwords (anywhere) the PC is locked; then only this
   console still takes the password, with 3 more tries (sudo.c). */
static int rescue_password_ok(const char *pw) {
    int r, before;
    ticks_update();                     /* interrupts are off here: bring the clock up to date */
    if (!sudo_locked_out()) {
        r = sudo_check(pw);
        if (r != -2) return r == 1 ? 1 : r < 0 ? -1 : 0;
    }
    before = sudo_rescue_tries_left();
    if (!before) return -2;
    r = sudo_rescue_check(pw);
    if (r == 0 && sudo_rescue_tries_left() == before) return -1;     /* too soon: not counted */
    return r == 1 ? 1 : r < 0 ? -2 : 0;
}

static void r_printf(const char *f, ...);

/* The line under a password question when the PC is locked */
static void r_lock_note(void) {
    int left;
    if (!sudo_locked_out()) return;
    left = sudo_rescue_tries_left();
    if (left) r_printf("  Locked after 10 wrong passwords -- %d %s left (only here in the emergency console).", left, left == 1 ? "try" : "tries");
    else r_printf("  Locked after 10 wrong passwords and no tries left -- only a reset of the PC helps (it wipes everything of yours).");
}

static int r_needs_password(void) { return !r_unlocked && sudo_has_password(); }

static void r_newline(void) { r_count++; r_lines[r_count % R_LINES][0] = 0; }

static void r_print(const char *s) {
    char *line = r_lines[r_count % R_LINES];
    int n = (int)strlen(line), cols = r_cols < R_COLS - 1 ? r_cols : R_COLS - 1;
    for (; *s; s++) {
        if (*s == '\n' || n >= cols) {
            r_newline();
            line = r_lines[r_count % R_LINES];
            n = 0;
            if (*s == '\n') continue;
        }
        line[n++] = *s;
        line[n] = 0;
    }
}

static void r_printf(const char *f, ...) {
    char buf[512];
    va_list va;
    va_start(va, f);
    vformat(buf, sizeof(buf), f, va);
    va_end(va);
    r_print(buf);
    r_newline();
}

static void r_draw(int crashed) {
    int lh = font_height(FONT_MONO) + 5, top = 86, x = 40;
    int rows, first, last, i, cw;
    char prompt[140];
    gfx_pixel_begin();
    cw = text_width("M", FONT_MONO);
    if (cw > 0) r_cols = (screen_w - 2 * x) / cw;
    rows = (screen_h - top - 30) / lh - (r_status[0] ? 1 : 0);
    gfx_clip(0, 0, 0, 0);
    gfx_fill(0, 0, screen_w, screen_h, RGB(0, 0, 0));
    gfx_text(x, 26, "Colibri emergency console", FONT_LARGE, RGB(255, 255, 255));
    gfx_text(x + text_width("Colibri emergency console", FONT_LARGE) + 10, 33, VERSION, FONT_NORMAL, RGB(110, 110, 110));
    gfx_text(x + text_width("Colibri emergency console", FONT_LARGE) + 10 + text_width(VERSION, FONT_NORMAL) + 18, 33,
             r_pw_mode && !r_pending[0] ? "locked  -  type the sudo password  -  Esc goes back"
             : crashed ? "after a crash  -  type help  -  PageUp scrolls" : "type help  -  Esc goes back  -  PageUp scrolls",
             FONT_NORMAL, RGB(140, 140, 140));
    gfx_fill(x, 70, screen_w - 2 * x, 1, RGB(60, 60, 60));
    /* the last lines that fit (or older ones when scrolled back), then the input line */
    last = r_count - r_scroll;
    first = last - (rows - 1);
    if (first < 0) first = 0;
    if (first < r_count - R_LINES + 1) first = r_count - R_LINES + 1;
    for (i = first; i < last; i++, top += lh)
        gfx_text(x, top, r_lines[i % R_LINES], FONT_MONO, RGB(215, 215, 215));
    if (r_status[0]) { gfx_text(x, top, r_status, FONT_MONO, RGB(255, 210, 110)); top += lh; }
    if (r_pw_mode) {
        char stars[100];
        int k;
        for (k = 0; k < r_len && k < 60; k++) stars[k] = '*';
        stars[k] = 0;
        format(prompt, sizeof(prompt), "password> %s_", stars);
    } else format(prompt, sizeof(prompt), "rescue> %s_", r_input);
    gfx_text(x, top, prompt, FONT_MONO, r_scroll ? RGB(120, 120, 120) : RGB(255, 255, 255));
    gfx_pixel_end();
    cursor_set(-100, -100);
    gfx_invalidate_all();
    gfx_present();
}

static int r_word(const char *s, const char *w) {
    int n = (int)strlen(w);
    return !memcmp(s, w, n) && (s[n] == 0 || s[n] == ' ');
}

static const char *r_arg(const char *cmd) {          /* what comes after the command word */
    while (*cmd && *cmd != ' ') cmd++;
    while (*cmd == ' ') cmd++;
    return cmd;
}

/* for the self-tests (guard.c) */
static void r_say(const char *line) { r_printf("%s", line); }
static int r_busy(int percent) {
    InputEvent e;
    int stop = 0;
    format(r_status, sizeof(r_status), "  ... %d%%   (Esc stops)", percent);
    r_draw(r_crashed_now);
    input_poll_hardware();
    while (input_poll(&e)) if (e.type == IN_KEY && e.key == K_ESC) stop = 1;
    return stop;
}

/* restore: bring back the system apps from the rescue copy on the stick
   (\EFI\BOOT\RESCUE.PAK, made by build.py). Missing or changed files are
   written again; everything else stays as it is. */
/* mode 0: only count what is missing or broken; 1: repair and tell;
   2: repair quietly (after "repair" of a crash). Returns the number of files. */
static int r_restore(int mode) {
    const u8 *p = boot_info.rescue, *end = p + boot_info.rescue_size;
    u32 count, i, fixed = 0, same = 0;
    char last_app[64] = "";
    if (!p || boot_info.rescue_size < 12 || memcmp(p, "CLBRESC1", 8)) {
        if (mode == 1) r_printf("  No rescue copy on this stick (\\EFI\\BOOT\\RESCUE.PAK) -- copy Colibri onto the stick again.");
        return -1;
    }
    count = *(const u32 *)(p + 8);
    p += 12;
    for (i = 0; i < count && p + 2 <= end; i++) {
        char path[160];
        u16 plen = *(const u16 *)p;
        u32 size;
        Node *n;
        int k;
        p += 2;
        if (plen >= sizeof(path) || p + plen + 4 > end) break;
        memcpy(path, p, plen);
        path[plen] = 0;
        p += plen;
        size = *(const u32 *)p;
        p += 4;
        if (p + size > end) break;
        n = node_find(path);
        if (n && !n->is_dir && n->size == size && !memcmp(n->data, p, size)) { same++; p += size; continue; }
        if (mode == 0) { fixed++; p += size; continue; }
        if (node_put(path, p, size) < 0) { if (mode == 1) r_printf("  could not write %s", path); p += size; continue; }
        p += size;
        fixed++;
        for (k = !memcmp(path, "/system/core/", 13) ? 13 : !memcmp(path, "/system/bin/", 12) ? 11 : 6; path[k] && path[k] != '/' && k < 63; k++) ;   /* /apps/<name>/..., /system/core/<name>/... or /system/bin (all commands as one) */
        if (memcmp(last_app, path, k) || last_app[k]) {
            memcpy(last_app, path, k);
            last_app[k] = 0;
            if (mode == 1) r_printf("  repaired %s", last_app);
            else if (mode == 2) klog("Repair: %s was broken or missing -- put back", last_app);
        }
    }
    if (mode == 0) return (int)fixed;
    if (mode == 2) {
        if (fixed && fat_on) fat_flush();
        return (int)fixed;
    }
    if (!fixed) r_printf("  All %u files of the system apps are fine -- nothing to repair.", same);
    else {
        r_printf("  %u files written back (%u were fine). Saving on the %s ...", fixed, same, ON_DRIVE("stick", "SSD"));
        if (fat_on) r_printf(fat_flush() == 0 ? "  Saved. Taskbar and desktop start again by themselves (exit)." : "  Saving FAILED -- see log");
        else r_printf("  No drive to save to: only until the next start.");
    }
    return (int)fixed;
}

static void r_ls(const char *path) {
    Node *n = node_find(*path ? path : "/"), *c;
    if (!n) { r_printf("Not found: %s", path); return; }
    if (!n->is_dir) { r_printf("%s  %lu bytes", n->name, n->size); return; }
    for (c = n->child; c; c = c->next) {
        if (c->is_dir) r_printf("  %s/", c->name);
        else r_printf("  %-40s %lu bytes", c->name, c->size);
    }
}

static void r_cat(const char *path) {
    Node *n = node_find(path);
    u64 i = 0;
    int lines = 0;
    if (!*path) { r_printf("Which file? e.g. cat /system/log.txt"); return; }
    if (!n) { r_printf("Not found: %s", path); return; }
    if (n->is_dir) { r_printf("%s is a folder (files %s lists it)", path, path); return; }
    if (n->lazy) { r_printf("%s is still only on the %s (%lu bytes): not read here", path, ON_DRIVE("stick", "SSD"), n->size); return; }
    for (u64 k = 0; k < n->size && k < 4096; k++)
        if (n->data[k] == 0) { r_printf("  %s is not text (%lu bytes)", path, n->size); return; }
    while (i < n->size && lines < 400) {
        char line[R_COLS];
        int k = 0;
        while (i < n->size && n->data[i] != '\n' && k < R_COLS - 2) {
            char c = (char)n->data[i++];
            line[k++] = c == '\t' ? ' ' : c == '\r' ? ' ' : c;
        }
        line[k] = 0;
        if (i < n->size && n->data[i] == '\n') i++;
        r_printf("%s", line);
        lines++;
    }
    if (i < n->size) r_printf("  ... (only the first 400 lines)");
}

static void r_report(int crashed) {
    int len;
    const char *t = guard_report(&len), *end;
    if (!t) {
        r_printf("  No crash since the start. Saved reports of earlier crashes: files /system/crashes");
        return;
    }
    for (end = t + len; t < end;) {
        char line[R_COLS];
        int k = 0;
        while (t < end && *t != '\n' && k < R_COLS - 2) line[k++] = *t++;
        line[k] = 0;
        if (t < end && *t == '\n') t++;
        r_printf("%s", line);
    }
    r_printf("  (PageUp / PageDown or the mouse wheel scroll back.)");
    if (crashed) r_printf("  Enter on the crash screen saves this report as /system/crashes/%s", guard_report_name());
}

static void r_disk(void) {
    CDiskInfo d;
    guard_disk_info(&d);
    if (!d.found) { r_printf("  No drive found: changes stay in memory only."); return; }
    r_printf("  %-10s found, blocks of %u bytes", ON_DRIVE("Stick:", "SSD:"), d.block);
    if (!d.saving) { r_printf("  Saving:    off (no FAT32 drive with a COLIBRI folder, or it is read-only)"); return; }
    if (d.free == ~0ull) r_printf("  Size:      %lu MB, free space unknown", d.total >> 20);
    else r_printf("  Size:      %lu MB, %lu MB free", d.total >> 20, d.free >> 20);
    r_printf("  Clusters:  %u KB", d.cluster >> 10);
    r_printf("  Saving:    on%s", d.unsaved ? " -- some changes are not saved yet (save writes them now)" : ", everything is saved");
}

static void r_time(void) {
    Time t, pc;
    u64 s = time_ms() / 1000;
    static const char *wd[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    clock_read(&t);
    rtc_read(&pc);
    r_printf("  Now:        %s, %04d-%02d-%02d  %02d:%02d:%02d", wd[weekday(&t) % 7], t.year, t.month, t.day, t.hour, t.minute, t.second);
    r_printf("  PC clock:   %04d-%02d-%02d  %02d:%02d:%02d (as stored on the mainboard)", pc.year, pc.month, pc.day, pc.hour, pc.minute, pc.second);
    r_printf("  Running:    %lu h %lu min %lu s since the start", s / 3600, s / 60 % 60, s % 60);
}

static void r_net(void) {
    CNetInfo n;
    static const char *st[] = {"no network card", "no cable", "getting an address ...", "connected"};
    net_info(&n);
    r_printf("  Network:    %s%s", n.state >= 0 && n.state < 4 ? st[n.state] : "?", n.wifi ? " (WiFi)" : "");
    if (n.card[0]) r_printf("  Card:       %s", n.card);
    if (n.state == 3) {
        r_printf("  Address:    %u.%u.%u.%u   router %u.%u.%u.%u   DNS %u.%u.%u.%u", n.ip >> 24, n.ip >> 16 & 255, n.ip >> 8 & 255, n.ip & 255,
                 n.gateway >> 24, n.gateway >> 16 & 255, n.gateway >> 8 & 255, n.gateway & 255, n.dns >> 24, n.dns >> 16 & 255, n.dns >> 8 & 255, n.dns & 255);
    }
    r_printf("  Packets:    %lu in, %lu out", n.rx, n.tx);
}

static void r_devices(void) {
    static CHwDevice d[64];
    static const char *state[] = {"", "runs", "partly", "ready", "PROBLEM", "blocked", "no driver", "-"};
    static const char *kinds[] = {"", "graphics", "network", "wifi", "usb", "input", "disk", "sound", "bluetooth", "camera", "other", "system"};
    int n = hardware_list(d, 64), hidden = 0;
    r_printf("  %-9s %-10s %-12s %-36s %s", "KIND", "STATE", "WHERE", "DEVICE", "DRIVER");
    for (int i = 0; i < n; i++) {
        if (d[i].kind == C_HW_SYSTEM) { hidden++; continue; }
        r_printf("  %-9s %-10s %-12s %-36s %s", d[i].kind > 0 && d[i].kind < 12 ? kinds[d[i].kind] : "?",
                 d[i].state > 0 && d[i].state < 8 ? state[d[i].state] : "?", d[i].where, d[i].name, d[i].driver);
    }
    if (hidden) r_printf("  (and %d mainboard parts that need no driver)", hidden);
}

/* commands that change the system: after a crash they need the password */
static int r_protected(const char *cmd) {
    return r_word(cmd, "kill") || r_word(cmd, "restore") || r_word(cmd, "settings-reset") || r_word(cmd, "repair") || r_word(cmd, "reset");
}

/* help [all]: the commands */
static void r_help(const char *cmd, int crashed) {
    int all = !strcmp(r_arg(cmd), "all");
    if (crashed) {
        r_printf("  check      what broke, and can it be repaired?");
        r_printf("  report     the whole crash report (where, registers, calls, log, ...)");
        r_printf("  repair     end the guilty program, put back broken system apps, go on");
    }
    r_printf("  test ram   test the working memory   (also: test cpu, test gpu)");
    r_printf("  log        the newest messages of the system");
    r_printf("  ps         running programs (and who started them)   kill <nr>  end one");
    r_printf("  users      who has an account, their rights, who is signed in");
    r_printf("  files [path] / cat <file>   look at files on the %s", ON_DRIVE("stick", "SSD"));
    r_printf("  restore    bring back deleted or broken system apps (taskbar, desktop, ...)");
    r_printf("  reboot     restart the PC");
    r_printf("  reset      erase everything of yours, like a new PC (asks first)");
    r_printf("  %s", crashed ? "exit       back to the crash screen" : "exit       back to the desktop (or Esc)");
    if (!all) { r_printf("  More: help all"); return; }
    r_printf("  disk       the %s: size, free space, saving", ON_DRIVE("stick", "SSD"));
    r_printf("  time       date, time and how long Colibri runs");
    r_printf("  net        the network");
    r_printf("  devices    every device in the PC and its driver");
    r_printf("  Restarts while starting? On another computer put an empty file");
    r_printf("  onecore.txt into \\COLIBRI\\SYSTEM on the stick: Colibri then uses one core.");
    r_printf("  mem        working memory");
    r_printf("  usb        what is plugged in");
    r_printf("  health     machine checks, bad memory pages, watchdog, crash vault");
    r_printf("  save       write all changes to the %s now", ON_DRIVE("stick", "SSD"));
    r_printf("  settings-reset   all settings back to their start values");
    r_printf("  clear      empty the screen");
    if (!crashed) r_printf("  crash      show the crash screen (test)");
    if (sudo_has_password()) r_printf("  (kill, restore, settings-reset, repair and reset need the sudo password after a crash)");
}

/* check (after a crash): what broke, and can it be repaired? */
static void r_check(void) {
    CProcess list[32];
    int n = process_list(list, 32), desk = 0, bar = 0, i;
    r_printf("  What happened:  %s", crash_reason);
    if (guard_hw_text()) r_printf("  Broken part:    %s", guard_hw_text());
    if (crash_rip) {
        char w[140];
        guard_where(crash_rip, w, sizeof(w));
        r_printf("  Where:          %s", w);
    }
    if (crash_pid) {
        r_printf("  Cause:          the kernel was working for \"%s\" (program %d) when it broke", crash_culprit, crash_pid);
        if (process_user(crash_pid) >= 0) r_printf("  Started by:     user %s", users_name(process_user(crash_pid)));
    }
    else if (guard_hw_reason())
        r_printf("  Cause:          a part of the PC itself (hardware)");
    else
        r_printf("  Cause:          a part of the kernel itself");
    for (i = 0; i < n; i++) {
        if (!strcmp(list[i].name, "desktop")) desk = 1;
        if (!strcmp(list[i].name, "taskbar")) bar = 1;
    }
    r_printf("  Memory:         %lu MB free of %lu MB", memory_free() >> 20, memory_total() >> 20);
    r_printf("  Desktop:        %s,  taskbar: %s", desk ? "ok" : "missing", bar ? "ok" : "missing");
    r_printf("  Programs:       %d running", n);
    {
        int bad = r_restore(0);
        if (bad < 0) r_printf("  System apps:    no rescue copy on the stick");
        else if (bad) r_printf("  System apps:    %d files missing or broken -- repair puts them back", bad);
        else r_printf("  System apps:    all fine");
    }
    if (crash_pid)
        r_printf("  Verdict:        repairable -- type repair (ends \"%s\", everything else goes on)", crash_culprit);
    else if (guard_hw_reason())
        r_printf("  Verdict:        not repairable here -- the hardware broke. reboot; if it happens again, test ram / test cpu");
    else
        r_printf("  Verdict:        not repairable here -- type reboot");
    r_printf("  More details:   report");
}

/* repair (after a crash): end the guilty program, put back broken system apps. 2 = repaired */
static int r_repair(void) {
    if (!crash_pid) { r_printf("This crash was inside the kernel itself (or the hardware): only reboot helps."); return 0; }
    r_printf("Ending \"%s\" and going back to the desktop ...", crash_culprit);
    {                                   /* and put back system apps that are missing or broken */
        int fixed = r_restore(2);
        if (fixed > 0) {
            char t[96];
            format(t, sizeof(t), tr("Repaired: %d system files were missing or broken and are back"), fixed);
            toast(t);
        } else toast(tr("Checked: all system apps are fine."));
    }
    return 2;
}

/* users: who has an account, their rights, who is signed in */
static void r_users(void) {
    if (!users_count()) { r_printf("  No accounts yet (the setup makes the first)."); return; }
    r_printf("  NAME                     SUDO  SIGN IN  PASSWORD");
    for (int i = 0; i < users_count(); i++)
        r_printf("  %-24s %-5s %-8s %s%s", users_name(i), (users_rights(i) & C_RIGHT_SUDO) ? "yes" : "no",
                 (users_rights(i) & C_RIGHT_LOGIN) ? "yes" : "off", users_has_pw(i) ? "yes" : "none",
                 i == users_current() ? "   <- signed in" : "");
}

/* test ram | cpu | gpu */
static void r_test(const char *cmd, int crashed) {
    const char *what = r_arg(cmd);
    r_crashed_now = crashed;
    if (strcmp(what, "ram") && strcmp(what, "cpu") && strcmp(what, "gpu")) { r_printf("  test ram | test cpu | test gpu"); return; }
    r_draw(crashed);
    guard_test(what, r_say, r_busy);
    r_status[0] = 0;
}

/* log: the newest messages of the system */
static void r_log(void) {
    static char buf[6000];
    char *p, *line;
    klog_read(buf, sizeof(buf));
    p = buf;
    while (*p && *p != '\n') p++;        /* the first line may be cut */
    if (*p) p++;
    for (line = p; *p; p++)
        if (*p == '\n') { *p = 0; r_printf("%s", line); line = p + 1; }
}

/* ps: running programs (and who started them) */
static void r_ps(void) {
    CProcess list[32];
    int n = process_list(list, 32), i;
    r_printf("  NR   STATE     MEMORY   USER         NAME");
    for (i = 0; i < n; i++)
        r_printf("  %-4d %-9s %4lu MB  %-12s %s", list[i].pid, list[i].state == 2 ? "waiting" : "running",
                 list[i].memory >> 20, process_user(list[i].pid) >= 0 ? users_name(process_user(list[i].pid)) : "-", list[i].name);
}

/* kill <nr> */
static void r_kill(const char *cmd) {
    int pid = 0;
    const char *p = r_arg(cmd);
    while (*p >= '0' && *p <= '9') pid = pid * 10 + (*p++ - '0');
    if (pid <= 0) r_printf("Which one? e.g. kill 3 (numbers: ps)");
    else { process_kill(pid, "ended in the emergency console"); r_printf("Program %d ended.", pid); }
}

/* usb: what is plugged in */
static void r_usb(void) {
    static char list[2048];
    char *p = list, *nl;
    if (!usb_list(list, sizeof(list))) r_printf("  nothing (or no USB chip of our own)");
    for (; *p; p = nl + 1) {
        nl = p;
        while (*nl && *nl != '\n') nl++;
        if (!*nl) { r_printf("  %s", p); break; }
        *nl = 0;
        r_printf("  %s", p);
    }
}

/* reset [everything]: erase everything of the user's (asks first) */
static void r_reset(const char *cmd, int crashed) {
    if (strcmp(r_arg(cmd), "everything")) {
        r_printf("  Reset the PC: erases EVERYTHING of yours -- files, installed apps, settings,");
        r_printf("  the password and saved WiFi networks. Colibri itself stays; then the setup runs.");
        r_printf("  This cannot be undone. To do it, type:  reset everything");
    } else {
        r_printf("  Erasing everything of yours ... the PC restarts by itself.");
        r_draw(crashed);
        system_reset();
    }
}

/* 1 = leave the console, 2 = repaired */
static int r_run(int crashed) {
    char *cmd = r_input;
    r_printf("rescue> %s", r_input);
    while (*cmd == ' ') cmd++;
    if (!*cmd) return 0;
    if (r_reset_only && !r_word(cmd, "reset") && !r_word(cmd, "reboot") && !r_word(cmd, "help")) {
        r_printf("  Locked: no password tries left. Only  reset  (erases everything of yours) or  reboot.");
        return 0;
    }
    if (r_protected(cmd) && r_needs_password() && !r_reset_only) {
        format(r_pending, sizeof(r_pending), "%s", cmd);
        r_pw_mode = 1;
        r_printf("  This changes the system: type the sudo password (Esc cancels).");
        r_lock_note();
        return 0;
    }
    if (r_word(cmd, "help")) {
        r_help(cmd, crashed);
    } else if (r_word(cmd, "check") && crashed) {
        r_check();
    } else if (r_word(cmd, "repair") && crashed) {
        return r_repair();
    } else if (r_word(cmd, "users")) {
        r_users();
    } else if (r_word(cmd, "report")) {
        r_report(crashed);
    } else if (r_word(cmd, "test")) {
        r_test(cmd, crashed);
    } else if (r_word(cmd, "log")) {
        r_log();
    } else if (r_word(cmd, "ps")) {
        r_ps();
    } else if (r_word(cmd, "kill")) {
        r_kill(cmd);
    } else if (r_word(cmd, "mem")) {
        r_printf("  %lu MB free of %lu MB", memory_free() >> 20, memory_total() >> 20);
    } else if (r_word(cmd, "ls") || r_word(cmd, "files")) {
        r_ls(r_arg(cmd));
    } else if (r_word(cmd, "cat")) {
        r_cat(r_arg(cmd));
    } else if (r_word(cmd, "disk")) {
        r_disk();
    } else if (r_word(cmd, "time") || r_word(cmd, "date")) {
        r_time();
    } else if (r_word(cmd, "net")) {
        r_net();
    } else if (r_word(cmd, "devices") || r_word(cmd, "hardware")) {
        r_devices();
    } else if (r_word(cmd, "health")) {
        guard_status(r_say);
    } else if (r_word(cmd, "clear")) {
        int i;
        for (i = 0; i < R_LINES; i++) r_lines[i][0] = 0;
        r_count = 0;
    } else if (r_word(cmd, "usb")) {
        r_usb();
    } else if (r_word(cmd, "settings-reset")) {
        prefs_reset();
        r_printf("  Settings are back to their start values (after the next start).");
    } else if (r_word(cmd, "restore")) {
        r_restore(1);
    } else if (r_word(cmd, "save")) {
        if (!fat_on) r_printf("  No drive to save to: changes only live in memory.");
        else r_printf(fat_flush() == 0 ? ON_DRIVE("  Everything is saved on the stick.", "  Everything is saved on the SSD.") : "  Saving FAILED -- see log");
    } else if (r_word(cmd, "reset")) {
        r_reset(cmd, crashed);
    } else if (r_word(cmd, "reboot")) {
        if (crashed) guard_report_save();   /* keep the crash report */
        else fat_flush();
        reboot();
    } else if (r_word(cmd, "crash") && !crashed) {
        panic("Crash test from the emergency console");
    } else if (r_word(cmd, "exit")) {
        return 1;
    } else {
        r_printf("Unknown: %s  (help lists everything)", cmd);
    }
    return 0;
}

/* Enter while the password is asked */
static int r_password(int crashed) {
    int ok;
    if (!r_len) return 0;
    ok = rescue_password_ok(r_input);
    memset(r_input, 0, sizeof(r_input));
    r_len = 0;
    if (ok != 1) {
        i64 w = sudo_locked_out() ? 0 : sudo_wait_seconds();
        if (ok == -2) {
            r_lock_note();
            r_pw_mode = 0; r_pending[0] = 0; r_reset_only = 1;
            r_printf("  Type  reset  to see what a reset does, or  reboot.");
        }
        else if (ok == -1 && w > 90) r_printf("  Too many wrong passwords -- wait %ld more minutes, then try again.", (w + 59) / 60);
        else if (ok == -1 && w > 0) r_printf("  Too many wrong passwords -- wait %ld more seconds, then try again.", w);
        else if (ok == -1) r_printf("  Not tried -- wait 2 seconds after a wrong password.");
        else if (sudo_locked_out()) { r_printf("  Wrong password."); r_lock_note(); }
        else r_printf("  Wrong password.");
        return 0;
    }
    r_unlocked = 1;
    r_pw_mode = 0;
    if (r_pending[0]) {                     /* the command that asked for it */
        format(r_input, sizeof(r_input), "%s", r_pending);
        r_pending[0] = 0;
        return r_run(crashed);
    }
    r_printf("  Password right. Type help to see what the console can do.");
    return 0;
}

static int rescue_busy(void) { return fat_busy() || usb_busy(); }   /* stick or USB work under way */

int rescue_console(int crashed) {
    InputEvent e;
    int dirty = 1, result = 1;
    u64 flags;
    if (!crashed && !gfx_screen_home(3000))             /* a picture that needs no driver (not after a crash: the */
        klog("Emergency console: the graphics driver did not give the screen back in time");   /* driver may be the cause) */
    flags = irq_save();                 /* (several cores: also takes the kernel lock) */
    if (!crashed) smp_standstill_begin(rescue_busy);    /* it owns the PC: nothing anyone holds can stop it (after a
                                                           crash the crash screen did that already) */
    klog(crashed ? "Emergency console opened (after a crash)" : "Emergency console opened (F8 held)");
    if (!r_count && !r_lines[0][0]) r_printf("Colibri emergency console. Type help to see what it can do.");
    r_len = 0;
    r_input[0] = 0;
    r_scroll = 0;
    r_status[0] = 0;
    r_unlocked = 0;
    r_pending[0] = 0;
    r_pw_mode = 0;
    r_reset_only = 0;
    if (sudo_locked_out() && !sudo_rescue_tries_left()) {
        r_reset_only = 1;
        r_lock_note();
        r_printf("  Type  reset  to see what a reset does, or  reboot.");
    } else if (!crashed && sudo_has_password()) {
        r_pw_mode = 1;
        r_printf("The emergency console can change everything: type the sudo password first (Esc goes back).");
        r_lock_note();
    }
    while (input_poll(&e)) ;                /* forget what was typed before */
    for (;;) {
        if (dirty) { r_draw(crashed); dirty = 0; }
        input_poll_hardware();
        while (input_poll(&e)) {
            if (e.type == IN_MOUSE) {
                if (e.wheel) { r_scroll -= e.wheel * 3; dirty = 1; }
                if (r_scroll < 0) r_scroll = 0;
                if (r_scroll > R_LINES - 10) r_scroll = R_LINES - 10;
                continue;
            }
            if (e.type != IN_KEY) continue;
            dirty = 1;
            if (e.key == K_PAGE_UP) { r_scroll += 15; if (r_scroll > R_LINES - 10) r_scroll = R_LINES - 10; continue; }
            if (e.key == K_PAGE_DOWN) { r_scroll -= 15; if (r_scroll < 0) r_scroll = 0; continue; }
            r_scroll = 0;
            if (e.key == K_ENTER) {
                int leave;
                if (r_pw_mode) leave = r_password(crashed);
                else {
                    if (r_len && (!r_hist_n || strcmp(r_hist[(r_hist_n - 1) % 16], r_input))) {
                        format(r_hist[r_hist_n % 16], sizeof(r_hist[0]), "%s", r_input);
                        r_hist_n++;
                    }
                    r_hist_pos = -1;
                    leave = r_run(crashed);
                }
                r_len = 0;
                r_input[0] = 0;
                if (leave) { result = leave; goto out; }
            } else if (e.key == K_ESC) {
                if (r_pw_mode && r_pending[0]) {        /* cancel the command that asked */
                    r_pw_mode = 0;
                    r_pending[0] = 0;
                    memset(r_input, 0, sizeof(r_input));
                    r_len = 0;
                    r_printf("  Cancelled.");
                } else if (!crashed) goto out;
            } else if (e.key == K_UP || e.key == K_DOWN) {
                int max = r_hist_n < 16 ? r_hist_n : 16;
                if (r_pw_mode || !max) continue;
                if (e.key == K_UP) r_hist_pos = r_hist_pos + 1 < max ? r_hist_pos + 1 : r_hist_pos;
                else r_hist_pos = r_hist_pos >= 0 ? r_hist_pos - 1 : -1;
                if (r_hist_pos < 0) r_input[0] = 0;
                else format(r_input, sizeof(r_input), "%s", r_hist[(r_hist_n - 1 - r_hist_pos) % 16]);
                r_len = (int)strlen(r_input);
            } else if (e.key == K_BACKSPACE) {
                if (r_len) r_input[--r_len] = 0;
            } else if (e.key >= 32 && e.key < 127 && r_len < (int)sizeof(r_input) - 1) {
                r_input[r_len++] = (char)e.key;
                r_input[r_len] = 0;
            }
        }
        for (int i = 0; i < 200; i++) io_wait();
    }
out:
    memset(r_input, 0, sizeof(r_input));
    r_unlocked = 0;
    r_pw_mode = 0;
    input_f8(0);
    klog("Emergency console closed");
    if (!crashed) smp_standstill_end();
    irq_restore(flags);
    return result;
}
