/* Colibri OS -- resetting the PC ("factory reset").

   Everything of the users goes: all accounts and their files (/users),
   installed apps, settings, the password, saved WiFi networks, the log and
   the crash reports. Colibri itself stays: the kernel, the system programs,
   fonts, wallpapers and drivers. The system apps (Files, Terminal ...) are
   put back from the rescue copy, so they are as new. Then the PC restarts
   and the setup runs, like on the first day.

   Who may: the Settings (with the sudo password), and the emergency console
   -- there also when the PC is locked after too many wrong passwords and no
   tries are left: then a reset is the only way out (and it is safe, because
   everything of the old user is gone). */

/* The screen while erasing: Settings has just played its little show on a black
   screen, so the kernel's black work screen follows on without a jump. */
static void reset_screen(int permille, const char *text) {
    work_screen(permille, text, C_TEXT_KEEP_ON);
}
static void reset_saving(int done, int total) {          /* saving on the stick: 30 .. 100 % */
    reset_screen(300 + (total > 0 ? 690 * done / total : 690), "Erasing everything ...");   /* (100 % = done) */
}

/* how many things are in a folder (for the bar) */
static int reset_count(Node *dir) {
    int c = 0;
    for (Node *k = dir->child; k; k = k->next) c += 1 + (k->is_dir ? reset_count(k) : 0);
    return c;
}

/* empty a folder (the folder itself stays) */
static int rc_done, rc_total;
static void reset_empty(Node *dir) {
    while (dir->child) {
        Node *c = dir->child;
        if (c->is_dir) reset_empty(c);
        if (node_delete(c) < 0) break;              /* should not happen: stop instead of looping */
        rc_done++;
        reset_screen(rc_total ? 200 * rc_done / rc_total : 200, "Erasing everything ...");   /* 0 .. 20 % */
    }
}

/* The files that belong to the person, not to Colibri (the installer leaves them behind too) */
const char *const personal_files[] = {PREFS_FILE, PREFS_BACKUP, OLD_KEY_FILE, USERS_FILE, WIFI_FILE,
                                      LOG_FILE, BOOT_LOG_FILE, LOG_BEFORE_FILE, NV_REPORT_FILE, C_SSH_KEY_FILE, C_SSH_PRINT_FILE, C_SSH_LIST_FILE, 0};

void system_reset(void) {
    static const char *dirs[] = {"/documents", "/downloads", "/desktop", "/users", "/apps", "/system/crashes"};
    const char *const *files = personal_files;
    Node *n;
    klog("Reset: erasing everything of the user -- Colibri itself stays");
    compositor_hold(1);                             /* from now on the kernel draws the screen */
    process_kill_others();                          /* nobody uses what is erased now (open, mapped: the card's helper) */
    rc_done = rc_total = 0;
    for (unsigned i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++)
        if ((n = node_find(dirs[i])) && n->is_dir) rc_total += reset_count(n);
    reset_screen(0, "Erasing everything ...");
    for (unsigned i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++)
        if ((n = node_find(dirs[i])) && n->is_dir) reset_empty(n);
    for (unsigned i = 0; files[i]; i++)
        if ((n = node_find(files[i])) && !n->is_dir) node_delete(n);
    if ((n = node_find("/system/autostart.txt"))) { node_truncate(n, 0); files_changed(n); }
    prefs_reset();                                  /* the settings in memory too */
    reset_screen(220, "Erasing everything ...");
    fat_progress = reset_saving;
    r_restore(2);                                   /* the system apps as new (saves on the stick) */
    reset_screen(300, "Erasing everything ...");
    if (fat_on) fat_flush();
    klog("Reset: done -- restarting");
    if (fat_on) fat_flush();
    fat_progress = 0;
    reset_screen(1000, "Done -- restarting ...");
    delay_ms(1200);                                 /* a moment to see it is finished */
    reboot();
}
