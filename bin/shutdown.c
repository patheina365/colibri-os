/* shutdown, poweroff, reboot, crash -- switch off or restart (now or later), and the crash tests.
   All of them need sudo. (They were part of the Terminal; now programs of their own, so they work over SSH too) */
#include "common.h"
#include <time.h>
#include <ctype.h>

static void b_shutdown(char *args) {
    int mode = 1, seconds = -1, cancel = 0;
    char *t = strtok(args, " ");                     /* "shutdown" itself */
    while ((t = strtok(0, " "))) {
        if (!strcmp(t, "-r") || !strcmp(t, "--reboot")) mode = 2;
        else if (!strcmp(t, "-h") || !strcmp(t, "-P") || !strcmp(t, "--poweroff") || !strcmp(t, "-H")) mode = 1;
        else if (!strcmp(t, "-c") || !strcmp(t, "--cancel")) cancel = 1;
        else if (!strcmp(t, "now")) seconds = 0;
        else if (t[0] == '+' && isdigit((unsigned char)t[1])) seconds = atoi(t + 1) * 60;
        else if (isdigit((unsigned char)t[0]) && strchr(t, ':')) {
            int h = atoi(t), m = atoi(strchr(t, ':') + 1);
            time_t now = time(0);
            struct tm *tm = localtime(&now);
            int diff = (h * 60 + m) * 60 - (tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec);
            if (h > 23 || m > 59) { out(COL_ERROR, "shutdown: %s is not a time", t); return; }
            if (diff <= 0) diff += 24 * 3600;
            seconds = diff;
        } else { out(COL_ERROR, "shutdown: what is %s? e.g. sudo shutdown -r +10", t); return; }
    }
    if (cancel) {
        if (c_power_later(0, 0) < 0) out(COL_TEXT, "Nothing was planned.");
        else out(COL_GREEN, "Cancelled.");
        return;
    }
    if (seconds < 0) seconds = 0;                    /* without a time: right away (Linux waits a minute) */
    if (seconds == 0) {
        out(COL_DIM, mode == 2 ? "Restarting ..." : "Switching off ...");
        fflush(stdout);
        if (mode == 2) c_reboot(); else c_power_off();
        out(COL_ERROR, "sudo: not allowed");
        return;
    }
    if (c_power_later(mode, seconds) < 0) { out(COL_ERROR, "shutdown: not allowed"); return; }
    if (seconds < 120) out(COL_GREEN, "%s in %d seconds.", mode == 2 ? "Restart" : "Shutdown", seconds);
    else out(COL_GREEN, "%s in %d minutes.  Cancel: sudo shutdown -c", mode == 2 ? "Restart" : "Shutdown", (seconds + 30) / 60);
}

int main(int argc, char **argv) {
    char line[256] = "shutdown";
    cmd_start(argc, argv);
    if (!have_sudo()) { out(COL_ERROR, "%s needs the password: sudo %s", prog, prog); return 1; }
    if (!strcmp(prog, "poweroff")) {
        out(COL_DIM, "Switching off ...");
        if (c_power_off() < 0) out(COL_ERROR, "poweroff: not allowed");
    } else if (!strcmp(prog, "reboot")) {
        c_reboot();                                     /* does not come back when it may */
        out(COL_ERROR, "reboot: not allowed");
    } else if (!strcmp(prog, "crash")) {
            static const char *kinds[] = {"kernel", "hang", "mce", "ram", "gpu", "corrected", "nmi", "lock"};
            static const char *says[] = {
                "Crashing the kernel on purpose ...",
                "The kernel stops answering now. In about 30 seconds the watchdog shows \"Colibri froze\".",
                "Pretending the processor's cache broke (machine check) ...",
                "Pretending a memory chip broke ...",
                "Pretending the graphics card vanished: Colibri goes on, saves a report and beeps.",
                "Pretending the processor fixed a memory error by itself: a warning comes within 10 seconds.",
                "Pretending the mainboard sent an emergency signal (NMI) ...",
                "A system call hangs now, holding the kernel. In about 30 seconds the watchdog shows \"Colibri froze\"."};
            const char *k = argc > 1 ? argv[1] : "";
            int kind = -1;
            while (*k == ' ') k++;
            if (!*k) kind = 0;
            for (int i = 0; i < 8; i++) if (!strcmp(k, kinds[i])) kind = i;
            if (kind < 0) { out(COL_ERROR, "sudo crash: kernel | hang | mce | ram | gpu | corrected | nmi | lock"); return 1; }
            out(kind == 4 || kind == 5 ? COL_YELLOW : COL_ERROR, "%s", says[kind]);
            fflush(stdout);
            if (c_crash_test(kind) < 0) out(COL_ERROR, "sudo crash: not allowed");
    } else {
        for (int i = 1; i < argc; i++) { strncat(line, " ", sizeof(line) - strlen(line) - 1); strncat(line, argv[i], sizeof(line) - strlen(line) - 1); }
        b_shutdown(line);
    }
    return out_failed;
}
