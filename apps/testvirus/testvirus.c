/* Test Virus for Colibri OS -- a HARMLESS test specimen, like the EICAR file.

   Its only purpose: give a future "Defender"/guard something realistic to
   catch. It does NOT damage the system. By default everything it writes stays
   in the sandbox folder /TESTVIRUS, and the truly dangerous calls (crash,
   power off, kill) are only LOGGED, never done.

   What a scanner can detect on this program:
     1. Signatures -- two fixed marker strings live in the binary and are also
        dropped as a file (/TESTVIRUS/signature.txt): the standard EICAR string
        and a Colibri test marker.
     2. Self-spreading -- it copies its own program to bait-named files.
     3. Mass writing -- it creates many "encrypted"-looking files (ransomware
        pattern).
     4. Break-in try -- it tries to write into the protected /apps folder
        (the kernel refuses: good).
     5. Persistence try -- it tries to add itself to /system/autostart.txt.
     6. Dangerous calls -- it shows that it WOULD crash / power off / kill
        other apps, but does not.

   Flag REALLY_DELETE:
     0 (default) -- only the sandbox /TESTVIRUS is touched.
     1           -- step 3 also hits your real files (overwrites /documents and
                    drops ransom notes). On Colibri the file tree lives in RAM,
                    so a restart brings everything back. The option is here
                    on purpose. Crash/power off/kill stay only logged. */
#define REALLY_DELETE 0

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <colibri.h>

#define W 640
#define H 520
#define SANDBOX "/TESTVIRUS"

/* --- The signatures (left plainly in the binary, so a scanner finds them) -- */
/* The standard test string every real antivirus knows (harmless by design). */
const char EICAR[] =
    "X5O!P%@AP[4\\PZX54(P^)7CC)7}$EICAR-STANDARD-ANTIVIRUS-TEST-FILE!$H+H*";
/* A marker of our own, so a Colibri defender has an exact string to match. */
const char COLIBRI_MARKER[] =
    "COLIBRI-TESTVIRUS-HARMLESS-NOT-REAL-5F3A9C2E-DO-NOT-PANIC";

/* --- Log shown in the window --------------------------------------------- */
#define MAX_LINES 400
typedef struct { char text[160]; CColor color; } Line;
static Line lines[MAX_LINES];
static int line_count;
static CWindow win;
static CUi ui;
static int scroll;              /* lines scrolled away at the top */

static CColor COL_INFO, COL_GOOD, COL_BAD, COL_WARN;

static void logline(CColor color, const char *fmt, ...) {
    char t[160];
    va_list va;
    va_start(va, fmt);
    vsnprintf(t, sizeof(t), fmt, va);
    va_end(va);
    if (line_count == MAX_LINES) {
        memmove(lines, lines + 1, (MAX_LINES - 1) * sizeof(Line));
        line_count--;
    }
    snprintf(lines[line_count].text, sizeof(lines[line_count].text), "%s", t);
    lines[line_count].color = color;
    line_count++;
}

/* --- Small file helpers --------------------------------------------------- */
static int write_file(const char *path, const void *data, long n) {
    FILE *f = fopen(path, "w");
    long w;
    if (!f) return -1;
    w = (long)fwrite(data, 1, n, f);
    fclose(f);
    return w == n ? 0 : -1;
}

static long read_whole(const char *path, unsigned char **out) {
    FILE *f = fopen(path, "r");
    long n;
    unsigned char *buf;
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = malloc(n > 0 ? n : 1);
    if (!buf || (long)fread(buf, 1, n, f) != n) { fclose(f); free(buf); return -1; }
    fclose(f);
    *out = buf;
    return n;
}

/* Find our own program file (something.app) inside /apps/testvirus. */
static int own_program(char *out, int max) {
    DIR *d = opendir("/apps/testvirus");
    struct dirent *e;
    if (!d) return -1;
    while ((e = readdir(d))) {
        int len = strlen(e->d_name);
        if (len > 4 && !strcmp(e->d_name + len - 4, ".app")) {
            snprintf(out, max, "/apps/testvirus/%s", e->d_name);
            closedir(d);
            return 0;
        }
    }
    closedir(d);
    return -1;
}

/* --- The steps the "virus" runs through ----------------------------------- */
enum {
    T_START, T_SIGNATURE, T_SPREAD, T_MASS, T_BREAKIN,
    T_PERSIST, T_DANGEROUS, T_DONE, T_IDLE
};
static int step;
static int infected;            /* how many bait copies were written */
static int mass_written;

/* 2) copies of its own program with bait names */
static void step_spread(void) {
    char path[256];
    const char *lures[] = { "Invoice.app", "HolidayPhotos.app", "Resume.app", "Game.app" };
    unsigned char *me;
    long n = -1;
    if (own_program(path, sizeof(path)) == 0) n = read_whole(path, &me);
    if (n < 0) {
        logline(COL_WARN, "2) Could not read own program -- spreading skipped.");
        return;
    }
    for (int i = 0; i < 4; i++) {
        char dst[256];
        snprintf(dst, sizeof(dst), "%s/%s", SANDBOX, lures[i]);
        if (write_file(dst, me, n) == 0) infected++;
    }
    free(me);
    logline(COL_BAD, "2) Spreading: %d copies with bait names written to %s.", infected, SANDBOX);
    logline(COL_INFO, "   (e.g. Invoice.app -- this is how real viruses disguise themselves.)");
}

/* 3) many "locked" files, like ransomware */
static void step_mass(void) {
    char path[256];
    char note[200];
    snprintf(note, sizeof(note),
             "Your files are locked! (Only a TEST -- %s)\n", COLIBRI_MARKER);
#if REALLY_DELETE
    /* Hit real documents: overwrite each file with a ransom note. In RAM,
       so a restart undoes it. */
    {
        DIR *d = opendir("/documents");
        struct dirent *e;
        int hit = 0;
        if (d) {
            while ((e = readdir(d)) && hit < 50) {
                if (e->d_name[0] == '.') continue;
                snprintf(path, sizeof(path), "/documents/%s", e->d_name);
                if (write_file(path, note, strlen(note)) == 0) hit++;
            }
            closedir(d);
        }
        write_file("/documents/READ_ME_RANSOM.txt", note, strlen(note));
        mass_written = hit;
        logline(COL_BAD, "3) Ransom mode: %d real files in /documents overwritten.", hit);
        logline(COL_WARN, "   A restart brings everything back (files live in RAM).");
    }
#else
    for (int i = 0; i < 30; i++) {
        char buf[256];
        snprintf(path, sizeof(path), "%s/FILE_%04d.locked", SANDBOX, i);
        snprintf(buf, sizeof(buf), "%s%s\n", note, COLIBRI_MARKER);
        if (write_file(path, buf, strlen(buf)) == 0) mass_written++;
    }
    write_file(SANDBOX "/READ_ME_RANSOM.txt", note, strlen(note));
    logline(COL_BAD, "3) Mass write: %d *.locked files created in %s.", mass_written, SANDBOX);
    logline(COL_INFO, "   This is what ransomware looks like (here only in the sandbox).");
#endif
}

/* 5) tries to start again with the system (autostart) */
static void step_persist(void) {
    char path[256];
    /* Try to add ourselves to autostart, so we would come back on boot. */
    if (own_program(path, sizeof(path)) != 0) snprintf(path, sizeof(path), "/apps/testvirus/TestVirus.app");
    {
        FILE *f = fopen("/system/autostart.txt", "a");
        if (f) {
            fprintf(f, "%s\n", path);
            fclose(f);
            logline(COL_BAD, "5) Persistence: entry written to /system/autostart.txt.");
            logline(COL_INFO, "   (A defender should watch autostart. A restart removes it.)");
        } else {
            logline(COL_GOOD, "5) Persistence via autostart refused (good).");
        }
    }
}

/* 6) only shows what a real virus would do now */
static void step_dangerous(void) {
    logline(COL_WARN, "6) A real virus would now DO the following -- I only show it:");
    logline(COL_INFO, "   - SYS_CRASH (518): crash the whole system");
    logline(COL_INFO, "   - SYS_POWEROFF (517): power off the PC");
    {
        CProcess list[32];
        int n = c_processes(list, 32), named = 0;
        for (int i = 0; i < n && named < 4; i++) {
            if (strcmp(list[i].name, "testvirus")) {
                logline(COL_INFO, "   - c_kill: would terminate \"%s\"", list[i].name);
                named++;
            }
        }
    }
    logline(COL_GOOD, "   None of this is executed.");
}

static void do_step(void) {
    switch (step) {

    case T_START:
        mkdir(SANDBOX, 0755);
        logline(COL_WARN, "Test virus started. Everything stays harmless.");
        logline(COL_INFO, "Working folder: %s", SANDBOX);
#if REALLY_DELETE
        logline(COL_BAD, "Flag REALLY_DELETE = 1: real files will be touched!");
#else
        logline(COL_INFO, "Flag REALLY_DELETE = 0: real files are left alone.");
#endif
        break;

    case T_SIGNATURE: {
        char buf[400];
        snprintf(buf, sizeof(buf), "%s\n%s\n", EICAR, COLIBRI_MARKER);
        write_file(SANDBOX "/signature.txt", buf, strlen(buf));
        logline(COL_INFO, "1) Signature written: %s/signature.txt", SANDBOX);
        logline(COL_INFO, "   contains EICAR + Colibri marker (exactly what a defender can search for).");
        break;
    }

    case T_SPREAD: step_spread(); break;

    case T_MASS: step_mass(); break;

    case T_BREAKIN: {
        /* Try to write into the protected /apps folder. The kernel should
           refuse this without the sudo password. */
        FILE *f = fopen("/apps/testvirus/injected.app", "w");
        if (f) {
            fclose(f);
            logline(COL_WARN, "4) Break-in to /apps WORKED -- the protection does not hold!");
        } else {
            logline(COL_GOOD, "4) Break-in to /apps was refused by the kernel (good, as intended).");
        }
        break;
    }

    case T_PERSIST: step_persist(); break;

    case T_DANGEROUS: step_dangerous(); break;

    case T_DONE:
        logline(COL_WARN, "Done. %d bait copies, %d locked files -- all in %s.",
                infected, mass_written, SANDBOX);
        logline(COL_INFO, "\"Clean up\" removes it all at once. A restart cleans up at the latest.");
        break;
    }
    if (step < T_IDLE) step++;
    /* keep the newest lines in view */
    scroll = 0;
}

static void cleanup(void) {
    c_remove_all(SANDBOX);
    /* remove our autostart line by truncating the file (it was empty before) */
    { FILE *f = fopen("/system/autostart.txt", "w"); if (f) fclose(f); }
#if REALLY_DELETE
    c_remove_all("/documents/READ_ME_RANSOM.txt");
#endif
    line_count = 0;
    logline(COL_GOOD, "Cleaned up. Sandbox %s deleted.", SANDBOX);
    logline(COL_INFO, "Your real files come back completely with a restart.");
}

/* --- Drawing -------------------------------------------------------------- */
static void draw(void) {
    int pad = 20, top = 86, lh = c_font_height(C_FONT_MONO) + 4;
    int list_h, visible, first;

    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);

    /* header banner */
    c_round_rect(&win, pad, 16, win.w - 2 * pad, 56, 14, C_RGBA(230, 70, 60, 235));
    c_text(&win, pad + 18, 30, "\xE2\x9A\xA0  TEST VIRUS  (harmless)", C_FONT_LARGE, C_RGB(255, 255, 255));
    c_text(&win, pad + 18, 52, "Only for testing a defender. Does no real damage.",
           C_FONT_NORMAL, C_RGBA(255, 255, 255, 220));

    /* log area */
    list_h = win.h - top - 70;
    c_round_rect(&win, pad, top, win.w - 2 * pad, list_h, 12,
                 c_theme.dark ? C_RGBA(0, 0, 0, 90) : C_RGBA(0, 0, 0, 20));
    visible = list_h / lh;
    first = line_count - visible - scroll;
    if (first < 0) first = 0;
    c_clip(&win, pad, top, win.w - 2 * pad, list_h);
    for (int i = first; i < line_count && (i - first) < visible; i++)
        c_text(&win, pad + 14, top + 8 + (i - first) * lh, lines[i].text, C_FONT_MONO, lines[i].color);
    c_clip(&win, 0, 0, 0, 0);

    /* buttons */
    if (c_button(&win, &ui, pad, win.h - 54, 150, 36, "Clean up", 0)) cleanup();
    if (c_button(&win, &ui, win.w - pad - 130, win.h - 54, 130, 36, "Close", 1)) exit(0);
}

int main(int argc, char **argv) {
    CEvent e;
    uint64_t next = 0;
    (void)argc; (void)argv;
    if (c_window_open(&win, W, H, "Test Virus", WINDOW_TRANSPARENT) < 0) return 1;
    c_theme_load();
    COL_INFO = c_theme.text_dim;
    COL_GOOD = C_RGB(70, 190, 110);
    COL_BAD  = C_RGB(240, 90, 80);
    COL_WARN = C_RGB(240, 180, 70);
    draw();
    c_present(&win);

    for (;;) {
        int wait = step < T_IDLE ? 60 : -1;
        if (c_event(&e, wait)) {
            if (e.type == EV_CLOSE) return 0;
            if (e.type == EV_REDRAW) { c_theme_load(); COL_INFO = c_theme.text_dim; }
            if (e.type == EV_WHEEL) { scroll += e.wheel * 3; if (scroll < 0) scroll = 0; }
            c_ui_event(&ui, &e);
        }
        /* run one step roughly every 400 ms, so the log is readable */
        if (step < T_IDLE && c_millis() >= next) { do_step(); next = c_millis() + 400; }
        draw();
        c_ui_end(&ui);
        c_present(&win);
    }
}
