/* Terminal -- type commands. "help" shows the list.
   Most commands are programs of their own in /system/bin (ls, cat, rm, sudo
   ...): the Terminal starts them, shows what they write and hands them what
   you type (see "Commands as programs" below). The rest -- cd, history,
   export and the ones not moved yet -- are built in.
   Like on Linux: "ls > list.txt" writes the output into a file (>> appends),
   "ps | grep term" hands it to the next command, $NAME uses a variable,
   !! and !7 repeat old commands, Tab completes commands and names. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#include <time.h>
#include <dirent.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <colibri.h>

#define MARGIN 12
#define MAX_LINES 3000

static CWindow win;
static int cw, lh;

/* Colours (the terminal is always dark) */
#define COL_TEXT   C_RGB(228, 232, 240)
#define COL_DIM    C_RGB(140, 148, 164)
#define COL_ERROR  C_RGB(255, 110, 100)
#define COL_FOLDER C_RGB(110, 182, 255)
#define COL_GREEN  C_RGB(110, 220, 140)
#define COL_YELLOW C_RGB(250, 210, 110)

typedef struct { char *t; CColor color; } Line;
static Line lines[MAX_LINES];
static int count;
static int scroll;              /* lines scrolled up */

static char cwd[256] = "/";                 /* starts at the top: the whole PC */
static char input[512];
static int cursor;              /* byte in input */
#define HIST 100
static char history[HIST][512];
static int history_n, history_pos = -1;

/* sudo: asking for the password (the input is shown as dots) */
enum { PW_NONE, PW_ASK, PW_NEW, PW_REPEAT, PW_CONFIRM };   /* PW_CONFIRM: "really delete?" (input shown) */
static int pw_mode;
static char pw_first[130];
static char sudo_cmd[512];              /* what to do once the password is right */
static int in_sudo;                     /* the command running now came through sudo */
static char confirm_path[512];          /* a system folder/file to delete once the answer is y */

/* --- Output -------------------------------------------------------------- */
/* "cmd > file" and "cmd | next": the output is caught instead of shown
   (error messages still go to the screen) */
static char **cap;
static int cap_n, cap_max, capturing;
static char **pipe_in;                  /* what came through | for the next command */
static int pipe_n, have_pipe;

static void add_line(CColor color, const char *t) {
    if (capturing && color != COL_ERROR) {
        if (cap_n == cap_max) {
            cap_max = cap_max ? cap_max * 2 : 256;
            cap = realloc(cap, cap_max * sizeof(char *));
        }
        cap[cap_n++] = strdup(t);
        return;
    }
    if (count == MAX_LINES) {
        free(lines[0].t);
        memmove(lines, lines + 1, (MAX_LINES - 1) * sizeof(Line));
        count--;
    }
    lines[count].t = strdup(t);
    lines[count].color = color;
    count++;
}

static void out(CColor color, const char *fmt, ...) {
    char t[1024];
    va_list va;
    va_start(va, fmt);
    vsnprintf(t, sizeof(t), fmt, va);
    va_end(va);
    /* split into several lines */
    for (char *s = t, *e; ; s = e + 1) {
        e = strchr(s, '\n');
        if (e) *e = 0;
        add_line(color, s);
        if (!e) break;
    }
}

/* --- Paths --------------------------------------------------------------- */
/* resolve p relative to cwd, handling . and .. */
static void resolve(const char *p, char *z, int max) {
    char t[512], *parts[64], *s;
    int n = 0, k = 0;
    if (!p || !*p) p = ".";
    if (p[0] == '/') snprintf(t, sizeof(t), "%s", p);
    else if (p[0] == '~') snprintf(t, sizeof(t), "/documents%s", p + 1);
    else snprintf(t, sizeof(t), "%s/%s", cwd, p);
    for (s = strtok(t, "/"); s && n < 64; s = strtok(0, "/")) {
        if (!strcmp(s, ".")) continue;
        if (!strcmp(s, "..")) { if (n) n--; continue; }
        parts[n++] = s;
    }
    if (n == 0) { snprintf(z, max, "/"); return; }
    z[0] = 0;
    for (int i = 0; i < n && k < max - 2; i++) {
        k += snprintf(z + k, max - k, "/%s", parts[i]);
    }
}

static int is_dir(const char *p) { struct stat s; return stat(p, &s) == 0 && S_ISDIR(s.st_mode); }

/* --- Commands ------------------------------------------------------------ */
static int argc_; static char *argv_[32];

/* words of a command line (in place); "with spaces" is one word */
static int split_into(char *s, char **av, int max) {
    int n = 0;
    while (*s && n < max - 1) {
        while (*s == ' ') s++;
        if (!*s) break;
        if (*s == '"') {                            /* "with spaces" */
            av[n++] = ++s;
            while (*s && *s != '"') s++;
        } else {
            av[n++] = s;
            while (*s && *s != ' ') s++;
        }
        if (*s) *s++ = 0;
    }
    av[n] = 0;
    return n;
}
static void split(char *s) { argc_ = split_into(s, argv_, 32); }


/* the sensors (temperature ...) -- from the device manager */

/* brightness -> what it is; brightness 40 -> set it */

static void b_cd(void) {
    char p[512];
    resolve(argc_ > 1 ? argv_[1] : "/", p, sizeof(p));
    if (!is_dir(p) && argc_ > 1 && argv_[1][0] != '/' && argv_[1][0] != '.' && argv_[1][0] != '~') {
        char top[512];                            /* "cd apps" from anywhere: the folder at the top */
        snprintf(top, sizeof(top), "/%s", argv_[1]);
        resolve(top, top, sizeof(top));
        if (is_dir(top)) snprintf(p, sizeof(p), "%s", top);
    }
    if (!is_dir(p)) { out(COL_ERROR, "cd: %s: not a folder", argc_ > 1 ? argv_[1] : p); return; }
    snprintf(cwd, sizeof(cwd), "%s", p);
}


/* "taskbar.app" or "Taskbar" that is not there as written: the app folder
   "taskbar" -- but only in the folder meant (the current one), never anywhere else */

/* sudo rule: changing a part of the system needs sudo, everything else does not */


/* cp [-r] SOURCE DEST, mv SOURCE DEST (files and folders) */


static void b_help(void) {
    int all = argc_ > 1 && !strcmp(argv_[1], "all");
    out(COL_YELLOW, "The most important commands:");
    out(COL_TEXT, "  ls / cd / pwd         look around and change folders (cd .. = back)");
    out(COL_TEXT, "  cat file              show what is in a file");
    out(COL_TEXT, "  bytes file            the raw bytes of a file, in hex (bytes file 4096 all)");
    out(COL_TEXT, "  mkdir / touch / rm    create a folder / a file, delete");
    out(COL_TEXT, "  cp / mv a b           copy / move (cp -r for folders)");
    out(COL_TEXT, "  find name             find files and folders, e.g. find \"*.txt\"");
    out(COL_TEXT, "  grep text file        lines that contain the text (grep -r: all files here)");
    out(COL_TEXT, "  start app             start an app, e.g. start calculator");
    out(COL_TEXT, "  ps / top / kill       programs: list / live / end one");
    out(COL_TEXT, "  df / free             free space on the stick / free memory");
    out(COL_TEXT, "  ip / ping google.com  internet: is it connected? does a computer answer?");
    out(COL_TEXT, "  sudo ip dns 1.1.1.1   find names with that name server (ip dns auto: the router's)");
    out(COL_TEXT, "  nettest               how fast router and internet answer, how much is lost");
    out(COL_TEXT, "  clear                 empty the screen");
    out(COL_YELLOW, "With the password (sudo):");
    out(COL_TEXT, "  sudo shutdown -r +10  restart in 10 min (-h = off, -c = cancel)");
    out(COL_TEXT, "  passwd                your password (sudo passwd NAME: someone else's)");
    out(COL_TEXT, "  sudo useradd NAME     a new user (--sudo: may use sudo too)");
    out(COL_TEXT, "  sudo usermod NAME +sudo   rights: +sudo -sudo +login -login");
    out(COL_TEXT, "  sudo userdel NAME     remove a user (--keep-files)");
    if (!all) { out(COL_DIM, "Everything else: help all     Tips: \xe2\x86\x91/\xe2\x86\x93 old commands, Tab completes, cmd > file, cmd | grep x"); return; }
    out(COL_YELLOW, "Files and text:");
    out(COL_TEXT, "  echo text > file      write text to a file (>> appends)");
    out(COL_TEXT, "  any command > file    its output into a file, e.g. ps > programs.txt");
    out(COL_TEXT, "  a | b                 hand a's output to b, e.g. ps | grep term, ls | sort -r");
    out(COL_TEXT, "  head / tail file      the first / last 10 lines (-n 20 for 20)");
    out(COL_TEXT, "  wc file               count lines, words and bytes");
    out(COL_TEXT, "  unzip [-l] archive    unpack a ZIP or TAR next to it (-l: list)");
    out(COL_TEXT, "  sort [-r] [-n] file   lines in order (-r backwards, -n by number)");
    out(COL_TEXT, "  grep -i -n -v -c      any case / line numbers / the other lines / count");
    out(COL_TEXT, "  find folder -name x   search in a folder (* and ? are wildcards, -type f or d)");
    out(COL_TEXT, "  du [folder]           how much space each part of a folder takes");
    out(COL_TEXT, "  tree [folder]         everything in a folder, as a tree");
    out(COL_YELLOW, "System:");
    out(COL_TEXT, "  info / uname [-a]     about this PC / the system's name");
    out(COL_TEXT, "  date / uptime         date and time / how long Colibri runs");
    out(COL_TEXT, "  whoami / users        your name / everyone on this PC");
    out(COL_TEXT, "  env / export X=y / unset X   variables ($X uses one, e.g. echo $HOME)");
    out(COL_TEXT, "  history               old commands (!! repeats the last, !7 number 7)");
    out(COL_TEXT, "  hardware              every device in the PC and its driver");
    out(COL_TEXT, "  sensors, battery      temperature and battery");
    out(COL_TEXT, "  brightness <5-100>    how bright the screen is");
    out(COL_TEXT, "  sound [0-100|mute|test]  the volume, mute, a test sound (sound play x.wav)");
    out(COL_TEXT, "  gpu                   the graphics cards in this PC");
    out(COL_TEXT, "  disks / disk 0        SSDs, hard disks, sticks: parts and free space / one in detail");
    out(COL_TEXT, "  sudo disk 0 dump 0    one block of a drive as hex (only looks)");
    out(COL_TEXT, "  cores                 the processor's cores and who runs where");
    out(COL_TEXT, "  gamemode              is game mode (Win+G) on?  sudo gamemode off");
    out(COL_TEXT, "  sudo cores on|off     use several cores (from the next start)");
    out(COL_TEXT, "  runtimes              installed runtimes (Java, Linux base ...); find/need \"java 8\"");
    out(COL_TEXT, "  update / sudo update  a newer Colibri on a USB stick? / install it");
    out(COL_TEXT, "  sudo reset-pc         erase everything and start like a new PC");
    out(COL_TEXT, "  accent colour         accent colour, e.g. accent red or accent #FF8800");
    out(COL_TEXT, "  language / keyboard   the system language / the keyboard layout (de, us)");
    out(COL_TEXT, "  timezone [city]       the time zone, e.g. timezone Tokyo (timezone list: all)");
    out(COL_TEXT, "  apps                  the installed apps: version and size");
    out(COL_TEXT, "  glass [on|off]        the glass look");
    out(COL_TEXT, "  settings [get|set|delete] [key] [value]   the settings store");
    out(COL_YELLOW, "Network:");
    out(COL_TEXT, "  wifi scan / wifi connect NAME   WiFi: find networks, join one");
    out(COL_TEXT, "  ssh user@address      sign in to another computer (ssh alone: the saved ones, and how)");
    out(COL_TEXT, "  scp file name:        copy a file there; scp name:file copies one here");
    out(COL_TEXT, "  remote                let other computers sign in here: on, off, code, remove");
    out(COL_TEXT, "  nslookup name         the address behind a name");
    out(COL_TEXT, "  traceroute name       every router on the way there");
    out(COL_TEXT, "  curl https://...      fetch a web page as text (-O saves it)");
    out(COL_YELLOW, "With the password:");
    out(COL_TEXT, "  sudo reboot / sudo poweroff   restart / switch off right now");
    out(COL_TEXT, "  sudo shutdown 22:30   switch off at that time");
    out(COL_TEXT, "  sudo rm app           delete an app of Colibri (F8 + restore brings it back)");
    out(COL_TEXT, "  sudo glass on         glass look even on a PC too slow for it");
    out(COL_TEXT, "  sudo gpu nvidia       test the Nvidia driver (stage 1)");
    out(COL_YELLOW, "Testing the crash protection (sudo crash ...):");
    out(COL_TEXT, "  sudo crash kernel     a real crash in the kernel (white bird)");
    out(COL_TEXT, "  sudo crash hang       the kernel freezes: the watchdog notices in 30 s");
    out(COL_TEXT, "  sudo crash mce        pretend the processor cache broke (coloured bird)");
    out(COL_TEXT, "  sudo crash ram        pretend a memory chip broke (coloured bird)");
    out(COL_TEXT, "  sudo crash gpu        pretend the graphics card vanished (Colibri goes on)");
    out(COL_TEXT, "  sudo crash corrected  pretend the processor fixed an error itself (a warning)");
    out(COL_TEXT, "  sudo crash nmi        pretend the mainboard sent an emergency signal");
    out(COL_TEXT, "  hollywood             look very busy (any key stops it)");
}

static void draw_now(void);
/* --- Network ------------------------------------------------------------- */
/* traceroute name: every router on the way there (pings that may only go 1, 2, 3 ... steps) */
/* cores: which core does what; sudo cores on|off */

/* gamemode: is game mode on, and for which game? sudo gamemode off */

/* reset-pc: like Settings > General > Reset This PC (needs sudo and typing RESET) */

/* update: a newer Colibri from a USB stick (like Settings > General > Update) */

/* runtimes: what programs written for Java, Linux ... can run on */

/* curl https://example.com/      fetch a page (http or https) and show it as text
   curl -o name https://host/file save it into a file (also programs, pictures, ...) */


/* --- Text tools: grep, head, tail, wc, sort -------------------------------- */
/* a file as lines; 0 = fine */
/* what a filter works on: the files named from argv_[first] on, or what came through | */

/* * and ? as wildcards; case does not matter */
/* with * or ?: the whole name must fit; without: the name contains it */


/* --- find: look for files and folders by name ------------------------------ */

/* --- Space and memory: du, df, free, uptime -------------------------------- */


/* --- Who and what: whoami, uname, env, export ------------------------------ */
static void user_name(char *out, int max) {
    if (c_whoami(out, max) != 0 || !out[0]) snprintf(out, max, "colibri");
}

#define MAX_VARS 32
static struct { char name[32], value[200]; } vars[MAX_VARS];
static int var_n;
/* a variable's value: one set with export, or one of the built-in ones */
static const char *var_get(const char *n) {
    static char t[256];
    for (int i = 0; i < var_n; i++) if (!strcmp(vars[i].name, n)) return vars[i].value;
    if (!strcmp(n, "PWD")) return cwd;
    if (!strcmp(n, "HOME")) return "/documents";
    if (!strcmp(n, "USER")) { user_name(t, sizeof(t)); return t; }
    if (!strcmp(n, "SHELL")) return "/apps/terminal";
    if (!strcmp(n, "PATH")) return "/system/bin";
    if (!strcmp(n, "OS")) return "Colibri";
    if (!strcmp(n, "VERSION")) { CSysInfo i; c_sysinfo(&i); snprintf(t, sizeof(t), "%s", i.version); return t; }
    return 0;
}
static void b_env(void) {
    static const char *builtin[] = {"HOME", "OS", "PATH", "PWD", "SHELL", "USER", "VERSION"};
    for (int i = 0; i < 7; i++) {
        int own = 0;
        for (int k = 0; k < var_n; k++) if (!strcmp(vars[k].name, builtin[i])) own = 1;
        if (!own) out(COL_TEXT, "%s=%s", builtin[i], var_get(builtin[i]));
    }
    for (int i = 0; i < var_n; i++) out(COL_TEXT, "%s=%s", vars[i].name, vars[i].value);
}
static void b_export(int unset) {
    for (int a = 1; a < argc_; a++) {
        char name[32];
        const char *eq = strchr(argv_[a], '='), *val = eq ? eq + 1 : "";
        int l = eq ? (int)(eq - argv_[a]) : (int)strlen(argv_[a]), i;
        if (l <= 0 || l >= 32) { out(COL_ERROR, "%s: NAME=value, e.g. export GREETING=hello", argv_[0]); continue; }
        memcpy(name, argv_[a], l);
        name[l] = 0;
        for (i = 0; i < var_n && strcmp(vars[i].name, name); i++) ;
        if (unset) {
            if (i < var_n) { vars[i] = vars[var_n - 1]; var_n--; }
            continue;
        }
        if (!eq) continue;
        if (i == var_n) { if (var_n == MAX_VARS) { out(COL_ERROR, "export: too many variables"); return; } var_n++; }
        snprintf(vars[i].name, sizeof(vars[i].name), "%s", name);
        snprintf(vars[i].value, sizeof(vars[i].value), "%s", val);
    }
    if (argc_ < 2) b_env();
}

static void b_history(void) {
    int first = history_n > HIST ? history_n - HIST : 0;
    for (int i = first; i < history_n; i++) out(COL_TEXT, "%5d  %s", i + 1, history[i % HIST]);
    if (!capturing) out(COL_DIM, "!! repeats the last one, !7 number 7");
}

/* --- top: the programs, live ------------------------------------------------ */
static int top_on, top_first;
static unsigned long long top_next, top_prev_ms;
static int top_prev_pid[64], top_prev_n;
static unsigned long long top_prev_cpu[64];
static void top_step(void) {
    CProcess l[64];
    CSysInfo si;
    int n = c_processes(l, 64), order[64];
    unsigned long long now = c_millis(), dt = now - top_prev_ms, s, pct[64];
    char g[32];
    if (!capturing) while (count > top_first) free(lines[--count].t);
    c_sysinfo(&si);
    s = si.uptime_ms / 1000;
    for (int i = 0; i < n; i++) {
        pct[i] = 0;
        order[i] = i;
        for (int k = 0; k < top_prev_n; k++)
            if (top_prev_pid[k] == l[i].pid && dt && l[i].cpu_ms >= top_prev_cpu[k]) pct[i] = (l[i].cpu_ms - top_prev_cpu[k]) * 100 / dt;
    }
    for (int i = 0; i < n; i++)                                 /* busiest first */
        for (int k = i + 1; k < n; k++)
            if (pct[order[k]] > pct[order[i]] || (pct[order[k]] == pct[order[i]] && l[order[k]].memory > l[order[i]].memory)) {
                int t = order[i]; order[i] = order[k]; order[k] = t;
            }
    out(COL_YELLOW, "top -- %d programs, memory %llu MB free of %llu MB, up %llu:%02llu:%02llu%s", n, si.mem_free >> 20,
        si.mem_total >> 20, s / 3600, s / 60 % 60, s % 60, capturing ? "" : "   (any key stops)");
    out(COL_DIM, " PID   CPU   MEMORY     TIME      NAME");
    for (int j = 0; j < n; j++) {
        int i = order[j];
        c_size_text(g, sizeof(g), (unsigned long long)l[i].memory);
        out(pct[i] >= 50 ? COL_YELLOW : COL_TEXT, "%4d  %3llu%%  %9s  %6llu s  %s", l[i].pid, pct[i] > 100 ? 100 : pct[i], g, l[i].cpu_ms / 1000, l[i].name);
    }
    for (int i = 0; i < n; i++) { top_prev_pid[i] = l[i].pid; top_prev_cpu[i] = l[i].cpu_ms; }
    top_prev_n = n;
    top_prev_ms = now;
}
static void b_top(void) {
    if (capturing) { top_step(); return; }                     /* top > file: one picture */
    if (count > MAX_LINES - 200) { for (int i = 0; i < count; i++) free(lines[i].t); count = 0; }
    top_first = count;
    top_on = 1;
    top_prev_n = 0;
    top_prev_ms = c_millis();
    top_step();
    top_next = c_millis() + 1000;
}


/* --- hollywood: look very busy, like in the films (any key stops it) ------ */
static int hollywood;
static unsigned hw_seed;
static unsigned hw_rand(void) { hw_seed = hw_seed * 1103515245u + 12345u; return hw_seed >> 8; }
static void hollywood_step(void) {
    static const char *jobs[] = {
        "decrypting firewall layer", "bypassing proxy", "uploading payload chunk", "tracing satellite uplink",
        "compiling kernel module", "brute-forcing RSA key", "rerouting power grid sector", "scanning port",
        "injecting shellcode into", "downloading mainframe index", "spoofing MAC address", "cracking hash",
    };
    static const char *code[] = {
        "for (int i = 0; i < n; i++) key[i] ^= mask[i % 16];", "if (packet->ttl == 0) return DROP;",
        "while (!handshake_ok()) retry(++attempt);", "memcpy(buf + off, payload, CHUNK);",
        "struct node *n = hash_lookup(table, addr);", "assert(checksum(frame) == frame->crc);",
        "sock = connect(\"10.66.0.1\", 1337);", "uplink->freq = 2.4e9 * drift(t);",
    };
    static const char *targets[] = {"NORAD", "pentagon.gov", "orbital-7", "mainframe", "swissbank", "area51-db"};
    for (int k = 0; k < 2; k++) {
        unsigned r = hw_rand(), kind = r % 10;
        char t[200];
        if (kind < 3) {                                      /* hex dump */
            int o = snprintf(t, sizeof(t), "%08x  ", hw_rand());
            for (int i = 0; i < 16; i++) o += snprintf(t + o, sizeof(t) - o, "%02x ", hw_rand() & 255);
            out(C_RGB(80, 200, 120), "%s", t);
        } else if (kind < 6) {
            out(COL_GREEN, "[%5u.%03u] %s %s ... %s", (unsigned)(c_millis() / 1000), (unsigned)(c_millis() % 1000),
                jobs[hw_rand() % 12], targets[hw_rand() % 6], hw_rand() % 7 ? "ok" : "RETRY");
        } else if (kind < 8) {
            out(C_RGB(120, 180, 255), "    %s", code[hw_rand() % 8]);
        } else if (kind == 8) {                              /* progress bar */
            int p = hw_rand() % 101, o = 0;
            o += snprintf(t + o, sizeof(t) - o, "[");
            for (int i = 0; i < 30; i++) o += snprintf(t + o, sizeof(t) - o, "%s", i < p * 30 / 100 ? "#" : ".");
            snprintf(t + o, sizeof(t) - o, "] %3d%%  %s", p, targets[hw_rand() % 6]);
            out(COL_YELLOW, "%s", t);
        } else {
            if (hw_rand() % 4 == 0) out(COL_ERROR, ">>> ACCESS GRANTED <<<");
            else out(COL_DIM, "%u.%u.%u.%u -> %u.%u.%u.%u  %u packets", hw_rand() % 256, hw_rand() % 256, hw_rand() % 256,
                     hw_rand() % 256, hw_rand() % 256, hw_rand() % 256, hw_rand() % 256, hw_rand() % 256, hw_rand() % 9000);
        }
    }
}

/* --- settings: look at and change the settings store (like "defaults" on a Mac) --- */


static void draw_now(void);

/* text from the system: one output line per line */

/* WiFi: wifi = status, wifi scan, wifi connect NAME (asks the password), wifi off */

/* graphics cards; "sudo gpu nvidia" lets the Nvidia driver recognise the card, "... start" also
   starts it, "... screens" also lists the screens on it (only reads). The driver works on its
   own beside everything else; its report comes in line by line, the Terminal stays usable. */

/* drives: SSDs, hard disks, USB sticks -- with their parts and free space.
   disks = all of them, disk 1 = one in detail, sudo disk 1 dump 0 = one block as hex */

/* glass look: on/off, and the speed test's verdict.
   A PC too slow for glass only gets it with "sudo glass on". */

static void run(char *line);
static void run_line(char *line);
static void draw(void);
static void draw_now(void) { draw(); c_present(&win); }

/* runs a command that needs sudo -- only called once the password was right */
/* sudo shutdown [-r|-h] [now|+minutes|hh:mm]   sudo shutdown -c (cancel) */

static void sudo_run(char *what) {           /* (commands of /system/bin go through bin/sudo: see sudo_program) */
    while (*what == ' ') what++;
    if (*what) {
        in_sudo = 1;
        run_line(what);                  /* the shell's own (cd ...) work without sudo anyway */
        in_sudo = 0;
    }
}

static void sudo_start(const char *what) {
    int r;
    snprintf(sudo_cmd, sizeof(sudo_cmd), "%s", what);
    if (!*what) { out(COL_TEXT, "sudo: what? e.g. sudo poweroff"); return; }
    r = c_sudo(0, 0);
    if (r != 0 && r != 1 && c_sudo_ticket(0) == 0) r = 0;        /* this window said the password in the last 5 minutes */
    if (r == 0) { sudo_run(sudo_cmd); return; }
    if (r == 1) {
        out(COL_YELLOW, "There is no sudo password yet. Choose one (at least 4 characters).");
        pw_mode = PW_NEW;
        return;
    }
    pw_mode = PW_ASK;
}

/* Enter pressed while asking for a password */
static void password_entered(char *pw) {
    int r, mode = pw_mode;
    pw_mode = PW_NONE;
    if (mode == PW_CONFIRM) {
        if ((pw[0] == 'y' || pw[0] == 'Y' || pw[0] == 'j' || pw[0] == 'J') && (!pw[1] || !strcasecmp(pw, "yes") || !strcasecmp(pw, "ja"))) {
            out(COL_TEXT, "Sure? (y/n): %s", pw);
            if (c_remove_all(confirm_path) < 0)
                out(COL_ERROR, errno == EBUSY ? "rm: %s is open -- close it first, or use sudo"
                                              : "rm: %s could not be deleted (password time over? use sudo again)", confirm_path);
            else out(COL_GREEN, "Deleted %s.", confirm_path);
        } else out(COL_TEXT, "Nothing deleted.");
        confirm_path[0] = 0;
        return;
    }
    if (mode == PW_ASK) {
        r = c_sudo_ticket(pw);                                    /* also counts for sudo programs in this window */
        if (r == 0) sudo_run(sudo_cmd);
        else out(COL_ERROR, "sudo: %s", c_sudo_text(r));
    } else if (mode == PW_NEW) {
        if (strlen(pw) < 4) { out(COL_ERROR, "Too short -- at least 4 characters."); pw_mode = PW_NEW; return; }
        snprintf(pw_first, sizeof(pw_first), "%s", pw);
        pw_mode = PW_REPEAT;
    } else if (mode == PW_REPEAT) {
        if (strcmp(pw, pw_first)) { out(COL_ERROR, "The two passwords differ -- nothing changed."); }
        else if (c_sudo(0, pw) == 0) {
            out(COL_GREEN, "Password saved.");
            if (sudo_cmd[0]) sudo_run(sudo_cmd);
        } else out(COL_ERROR, "sudo: could not set the password");
        memset(pw_first, 0, sizeof(pw_first));
    }
    memset(pw, 0, strlen(pw));
}


/* --- Commands as programs (/system/bin) ------------------------------------
   A command found in /system/bin runs as its own program. The Terminal makes
   three pipes for it: what you type goes into the first (its stdin), what it
   writes comes out of the second (stdout) and the third (stderr, shown red).
   The pipes are marked as a terminal, so the program can ask the window's
   width and switch the echo off (sudo's password). While it runs, the
   Terminal keeps drawing, shows its output as it comes, and Ctrl+C ends it.
   "a | b | c" of programs only: real pipes from one program to the next. */
static const char *shell_only[] = {"cd", "exit", "clear", "cls", "history", "export", "set", "unset", "env",
                                   "printenv", "help", "?", 0};
static int last_status;                 /* how the last command ended (0 = fine) */

static int find_command(const char *name, char *path, int max) {
    struct stat st;
    if (!name || !*name) return 0;
    for (int i = 0; shell_only[i]; i++) if (!strcmp(name, shell_only[i])) return 0;
    if (!strchr(name, '/')) return c_find_command(name, path, max);    /* /system/bin, the runtimes (the SDK's) */
    resolve(name, path, max);
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

/* "sudo X ..." where X is a program: sudo is a program then, too */
static int sudo_program(const char *line) {
    char word[64], p[300];
    int k = 0;
    while (*line == ' ') line++;
    if (strncmp(line, "sudo ", 5)) return 0;
    line += 5;
    while (*line == ' ') line++;
    while (line[k] && line[k] != ' ' && k < 63) { word[k] = line[k]; k++; }
    word[k] = 0;
    return !strcmp(word, "-k") || find_command(word, p, sizeof(p));
}

static int job_pids[6], job_n, job_in = -1, job_out = -1, job_err = -1, job_running, job_keyboard, job_echo = 1;
static char job_part[2][1024];          /* a line not finished yet: [0] stdout, [1] stderr (e.g. "Password: ") */
static int job_plen[2], job_cr[2];
static CTerm *screen;                   /* the program wants every key (ssh, nano over there): the whole window is its screen */
static int job_skip_nl[2];              /* after a hidden password: the program's own "\n" is not a new line */
static char *job_feed;                  /* bytes for stdin from a built-in command before it ("history | grep x") */
static int job_feed_len, job_feed_pos;
static void draw(void);
static void key(int t, int mods);

/* a prompt without its colour codes */
static void plain(const char *t, char *out, int max) {
    int k = 0;
    while (*t && k < max - 1) {
        if (*t == 27) {
            if (*++t == '[') for (t++; *t && (*t < 0x40 || *t > 0x7e); t++) ;
            if (*t) t++;
        } else out[k++] = *t++;
    }
    out[k] = 0;
}

/* one finished line from the program: colours from "\033[..m" codes */
static void job_line(const char *t, int is_err) {
    char clean[1024];
    CColor color = is_err ? COL_ERROR : COL_TEXT;
    int k = 0, colored = 0;
    for (const char *c = t; *c && k < (int)sizeof(clean) - 1; c++) {
        if (*c == 27 && c[1] == '[') {                  /* ESC [ numbers letter */
            int code = 0, any = 0;
            c += 2;
            while (*c && !((*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z'))) {
                if (*c >= '0' && *c <= '9') { code = code * 10 + (*c - '0'); any = 1; }
                else if (*c == ';') { code = 0; }
                c++;
            }
            if (*c == 'm' && any && !colored) {
                CColor m = code == 31 || code == 91 ? COL_ERROR : code == 32 || code == 92 ? COL_GREEN
                         : code == 33 || code == 93 ? COL_YELLOW : code == 34 || code == 36 || code == 94 || code == 96 ? COL_FOLDER
                         : code == 90 || code == 2 ? COL_DIM : 0;
                if (m) { color = m; colored = 1; }
            }
            if (!*c) break;
            continue;
        }
        if (*c == '\t') { do clean[k++] = ' '; while (k % 8 && k < (int)sizeof(clean) - 1); continue; }
        if ((unsigned char)*c < 32) continue;
        clean[k++] = *c;
    }
    clean[k] = 0;
    add_line(color, clean);
}

static void job_bytes(const char *b, int n, int is_err) {
    char *part = job_part[is_err];
    int *pl = &job_plen[is_err];
    for (int i = 0; i < n; i++) {
        if (b[i] == '\r') { job_cr[is_err] = 1; continue; }
        if (job_cr[is_err]) { job_cr[is_err] = 0; if (b[i] != '\n') *pl = 0; }      /* ("\\r12 %": the line begins again) */
        if (job_skip_nl[is_err]) { job_skip_nl[is_err] = 0; if (b[i] == '\n' && !*pl) continue; }
        if (b[i] == '\n' || *pl >= (int)sizeof(job_part[0]) - 1) {
            part[*pl] = 0;
            job_line(part, is_err);
            *pl = 0;
            if (b[i] == '\n') continue;
        }
        part[(*pl)++] = b[i];
    }
    part[*pl] = 0;
}

static void job_winsize(void) {
    struct winsize w;
    if (screen) c_term_resize(screen, (win.w - 2 * MARGIN) / cw, (win.h - 2 * MARGIN) / lh);
    w.ws_row = (unsigned short)((win.h - 2 * MARGIN) / lh);
    w.ws_col = (unsigned short)((win.w - 2 * MARGIN) / cw);
    w.ws_xpixel = w.ws_ypixel = 0;
    if (job_in >= 0 && job_keyboard) ioctl(job_in, TIOCSWINSZ, &w);
    if (job_out >= 0) ioctl(job_out, TIOCSWINSZ, &w);
    if (job_err >= 0) ioctl(job_err, TIOCSWINSZ, &w);
}

static void job_stop(void) {
    for (int i = 0; i < job_n; i++) if (job_pids[i] > 0) c_kill(job_pids[i]);
}

/* its screen begins or is over: then what it showed stays, like any other output */
static void job_screen(int on) {
    if (on && !screen) screen = c_term_new((win.w - 2 * MARGIN) / cw, (win.h - 2 * MARGIN) / lh);
    else if (!on && screen) {
        char t[1024];
        int n = c_term_lines(screen);
        for (int i = 0; i < n; i++) { c_term_line(screen, i, t, sizeof(t)); add_line(COL_TEXT, t); }
        c_term_free(screen);
        screen = 0;
        scroll = 0;
    }
}

/* a key while a command runs: Enter hands the typed line to it */
static void job_key(int t, int mods) {
    if ((mods & MOD_CTRL) && (t == 'c' || t == 'C')) {
        job_stop();
        add_line(COL_DIM, "^C");
        return;
    }
    if ((mods & MOD_CTRL) && (t == 'd' || t == 'D')) {            /* the end of what you type */
        if (job_in >= 0 && job_keyboard) { close(job_in); job_in = -1; }
        return;
    }
    if (t == K_ENTER) {
        char shown[1200];
        int is_err = job_plen[1] > 0;
        plain(job_part[is_err], shown, sizeof(shown) - sizeof(input));
        if (job_echo) strcat(shown, input);
        add_line(COL_TEXT, shown);
        job_plen[is_err] = 0;
        job_part[is_err][0] = 0;
        if (!job_echo) job_skip_nl[0] = job_skip_nl[1] = 1;    /* the program ends the hidden line itself*/
        if (job_in >= 0 && job_keyboard) {
            write(job_in, input, strlen(input));
            write(job_in, "\n", 1);
        }
        memset(input, 0, sizeof(input));
        cursor = 0;
        return;
    }
    if (t == K_TAB || t == K_UP || t == K_DOWN) return;          /* no completion / history inside a program */
    key(t, mods);
}

/* job_run, step 1: find the n programs, make their pipes and start them. 0 = they run, -1 = they could not */
static int job_merge[6];                               /* "2>&1" in that part of the line: its errors go where its output goes */

static int job_start(char ***avs, int *acs, int n, int out_file) {
    int in_p[2], out_p[2] = {-1, -1}, err_p[2], mid[6][2], tty_out = !capturing && out_file < 0;
    char paths[6][300];
    job_n = 0;
    job_keyboard = !have_pipe;
    for (int i = 0; i < n; i++)
        if (!find_command(avs[i][0], paths[i], sizeof(paths[i]))) { add_line(COL_ERROR, "a command is missing"); last_status = 127; return -1; }
    if (pipe(in_p) < 0 || pipe(err_p) < 0 || (out_file < 0 && pipe(out_p) < 0)) { add_line(COL_ERROR, "no pipe left -- close some programs"); return -1; }
    if (job_keyboard) ioctl(in_p[1], TIOC_COLIBRI_TTY, 0);
    ioctl(err_p[0], TIOC_COLIBRI_TTY, 0);
    if (tty_out) ioctl(out_p[0], TIOC_COLIBRI_TTY, 0);
    for (int i = 0; i < n - 1; i++) if (pipe(mid[i]) < 0) { add_line(COL_ERROR, "no pipe left"); return -1; }
    job_in = in_p[1];
    job_out = out_p[0];
    job_err = err_p[0];
    job_winsize();
    for (int i = 0; i < n; i++) {
        CSpawn sp;
        memset(&sp, 0, sizeof(sp));
        sp.path = paths[i];
        sp.argv = (const char *const *)avs[i];
        sp.argc = acs[i];
        sp.fd_in = i == 0 ? in_p[0] : mid[i - 1][0];
        sp.fd_out = i == n - 1 ? (out_file >= 0 ? out_file : out_p[1]) : mid[i][1];
        sp.fd_err = job_merge[i] ? sp.fd_out : err_p[1];
        sp.cwd = cwd;
        job_pids[i] = c_spawn_ex(&sp);
        if (job_pids[i] < 0) { out(COL_ERROR, "%s: could not start", avs[i][0]); job_pids[i] = 0; }
        job_n++;
    }
    /* the program's ends are theirs now: the Terminal keeps only its own */
    close(in_p[0]);
    close(err_p[1]);
    if (out_p[1] >= 0) close(out_p[1]);
    for (int i = 0; i < n - 1; i++) { close(mid[i][0]); close(mid[i][1]); }
    fcntl(job_in, F_SETFL, O_NONBLOCK);
    fcntl(job_err, F_SETFL, O_NONBLOCK);
    if (job_out >= 0) fcntl(job_out, F_SETFL, O_NONBLOCK);
    if (have_pipe) {                                    /* what the built-in command before wrote */
        int len = 0;
        for (int i = 0; i < pipe_n; i++) len += (int)strlen(pipe_in[i]) + 1;
        job_feed = malloc(len + 1);
        job_feed_len = job_feed_pos = 0;
        for (int i = 0; i < pipe_n && job_feed; i++) job_feed_len += sprintf(job_feed + job_feed_len, "%s\n", pipe_in[i]);
    }
    return 0;
}

/* what they wrote (output, then errors). 1 = there was something */
static int job_read(void) {
    char buf[4096];
    int busy = 0, n2;
    for (int k = 0; k < 2; k++) {
        int *fd = k ? &job_err : &job_out;
        if (*fd < 0) continue;
        n2 = (int)read(*fd, buf, sizeof(buf));
        if (n2 > 0 && job_keyboard && job_in >= 0) job_screen(c_term_raw(job_in));      /* (asked after reading: it switched before it wrote) */
        if (n2 > 0) { if (screen) c_term_feed(screen, buf, n2); else job_bytes(buf, n2, k); busy = 1; }
        else if (n2 == 0) { close(*fd); *fd = -1; }
    }
    return busy;
}

/* hand over the lines from before (the built-in command's output). 1 = some went */
static int job_feed_step(void) {
    int n2, busy = 0;
    if (!job_feed || job_in < 0) return 0;
    if (job_feed_pos < job_feed_len) {
        n2 = (int)write(job_in, job_feed + job_feed_pos, job_feed_len - job_feed_pos);
        if (n2 > 0) { job_feed_pos += n2; busy = 1; }
        else if (errno != EAGAIN) job_feed_pos = job_feed_len;
    }
    if (job_feed_pos >= job_feed_len) { free(job_feed); job_feed = 0; close(job_in); job_in = -1; }
    return busy;
}

/* who has ended (the last one's status is the line's). -> how many still run */
static int job_reap(void) {
    int alive = 0;
    for (int i = 0; i < job_n; i++) {
        int st;
        if (job_pids[i] <= 0) continue;
        if (waitpid(job_pids[i], &st, WNOHANG) == job_pids[i]) {
            if (i == job_n - 1) last_status = WEXITSTATUS(st);
            job_pids[i] = 0;
        } else alive++;
    }
    return alive;
}

/* typing goes to it: does it show what is typed, does it want a whole screen? 1 = keys went to it */
static int job_term_step(void) {
    char buf[4096];
    struct termios t;
    int n2;
    job_echo = tcgetattr(job_in, &t) < 0 || (t.c_lflag & ECHO);
    job_screen(c_term_raw(job_in));
    if (screen && (n2 = c_term_take(screen, buf, sizeof(buf))) > 0) { write(job_in, buf, n2); return 1; }
    return 0;
}

/* the window's events while it runs (busy: do not wait for them) */
static void job_events(int busy) {
    CEvent e;
    while (c_event(&e, busy ? 0 : 15)) {
        if (e.type == EV_CLOSE) { job_stop(); exit(0); }
        if (e.type == EV_RESIZE) { c_window_resize(&win, e.x, e.y); job_winsize(); }
        busy = 1;
        if (screen) { c_term_event(screen, &e, MARGIN, MARGIN); continue; }
        if (e.type == EV_KEY) job_key(e.key, e.mods);
        if (e.type == EV_WHEEL) scroll += e.wheel * 3;
    }
}

/* Run n programs connected by pipes; out_file >= 0: the last one writes there.
   Comes back when all have ended. */
static void job_run(char ***avs, int *acs, int n, int out_file) {
    if (job_start(avs, acs, n, out_file) < 0) return;
    job_running = 1;
    job_plen[0] = job_plen[1] = 0;
    job_skip_nl[0] = job_skip_nl[1] = 0;
    job_part[0][0] = job_part[1][0] = 0;
    for (;;) {
        int busy = job_read(), alive;
        if (job_feed_step()) busy = 1;
        alive = job_reap();
        if (!alive && job_out < 0 && job_err < 0) break;
        if (!alive && !busy) {                          /* all ended: take what is left, then stop */
            if (job_out >= 0) { close(job_out); job_out = -1; }
            if (job_err >= 0) { close(job_err); job_err = -1; }
            break;
        }
        if (job_in >= 0 && job_keyboard && job_term_step()) busy = 1;
        job_events(busy);
        draw();
        c_present(&win);
    }
    job_screen(0);
    for (int k = 0; k < 2; k++) if (job_plen[k]) { job_part[k][job_plen[k]] = 0; job_line(job_part[k], k); job_plen[k] = 0; }
    if (job_in >= 0) { close(job_in); job_in = -1; }
    if (job_feed) { free(job_feed); job_feed = 0; }
    job_running = 0;
    job_echo = 1;                                       /* typed ahead while it ran: stays for the next command */
}

/* one program (one stage of a line with built-in commands in it) */
static void job_one(void) {
    char **avs[1] = {argv_};
    int acs[1] = {argc_};
    job_run(avs, acs, 1, -1);
}

/* a whole line of programs: "ls -l | grep txt | sort > list.txt" */
static void job_line_of(char **stages, int ns, const char *redir, int append) {
    static char words[6][1024];
    char *av[6][33], **avs[6];
    int acs[6], fd = -1;
    for (int i = 0; i < ns; i++) {
        snprintf(words[i], sizeof(words[i]), "%s", stages[i]);
        acs[i] = split_into(words[i], av[i], 33);
        avs[i] = av[i];
    }
    if (redir) {
        char f[512];
        resolve(redir, f, sizeof(f));
        if (is_dir(f)) { out(COL_ERROR, "%s is a folder -- give a file name, e.g. %s/list.txt", redir, redir); return; }
        fd = open(f, O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC));
        if (fd < 0) { out(COL_ERROR, errno == EPERM ? "%s is part of the system -- use sudo" : "cannot write %s", f); return; }
    }
    job_run(avs, acs, ns, fd);
    if (fd >= 0) close(fd);
}

/* every stage of "a | b | c" is a program */
static int all_programs(char **stages, int ns) {
    for (int i = 0; i < ns; i++) {
        char w[64], p[300];
        const char *s = stages[i];
        int k = 0;
        while (*s == ' ') s++;
        if (!strncmp(s, "sudo ", 5)) { if (!sudo_program(s)) return 0; continue; }
        while (s[k] && s[k] != ' ' && k < 63) { w[k] = s[k]; k++; }
        w[k] = 0;
        if (!find_command(w, p, sizeof(p))) return 0;
    }
    return 1;
}

static void run(char *line) {
    char copy[512], *raw;
    while (*line == ' ') line++;
    if (!*line) return;
    snprintf(copy, sizeof(copy), "%s", line);
    split(line);
    if (!argc_) return;
    raw = copy + strlen(argv_[0]);
    while (*raw == ' ') raw++;
    {
        char p[300];
        if (strcmp(argv_[0], "sudo") ? find_command(argv_[0], p, sizeof(p)) : sudo_program(copy)) { job_one(); return; }
    }
    if (!strcmp(argv_[0], "cd")) b_cd();
    else if (!strcmp(argv_[0], "history")) b_history();
    else if (!strcmp(argv_[0], "env") || !strcmp(argv_[0], "printenv")) b_env();
    else if (!strcmp(argv_[0], "export") || !strcmp(argv_[0], "set")) b_export(0);
    else if (!strcmp(argv_[0], "unset")) b_export(1);
    else if (!strcmp(argv_[0], "top")) b_top();
    else if (!strcmp(argv_[0], "clear") || !strcmp(argv_[0], "cls")) {
        for (int i = 0; i < count; i++) free(lines[i].t);
        count = 0;
    } else if (!strcmp(argv_[0], "help") || !strcmp(argv_[0], "?")) b_help();
    else if (!strcmp(argv_[0], "exit")) exit(0);
    else if (!strcmp(argv_[0], "sudo")) sudo_start(raw);
    else if (!strcmp(argv_[0], "hollywood")) {
        hollywood = 1;
        hw_seed = (unsigned)c_millis();
        out(COL_GREEN, "hollywood: hacking ... (press any key to stop)");
    }
    else {
        /* an app name on its own? */
        char p[300], d[300];
        snprintf(d, sizeof(d), "/apps/%s", argv_[0]);
        if (c_app_program(d, p, sizeof(p))) { if (c_spawn(p) < 0) out(COL_ERROR, "%s could not be started", argv_[0]); }
        else out(COL_ERROR, "%s: unknown command (help lists them all)", argv_[0]);
    }
}

/* One line as typed: $variables, "a | b | c" and "> file" / ">> file" */
static void free_list(char **l, int n) { for (int i = 0; i < n; i++) free(l[i]); free(l); }

static void run_one(char *line);
/* "a ; b" and "a && b": one after the other (not inside "quotes", not after sudo) */
static void run_line(char *line) {
    char copy[1024], *p = copy, *part = copy;
    int quote = 0;
    snprintf(copy, sizeof(copy), "%s", line);
    while (*p == ' ') p++;
    if (!strncmp(p, "sudo", 4) && (p[4] == ' ' || !p[4]) && !sudo_program(p)) { run_one(p); return; }
    for (; *p; p++) {
        if (*p == '"') quote = !quote;
        else if (!quote && (*p == ';' || (p[0] == '&' && p[1] == '&'))) {
            int amp = *p == '&';
            *p = 0;
            run_one(part);
            if (amp && last_status) return;             /* a && b: b only if a went fine */
            if (amp) p++;
            part = p + 1;
        }
    }
    run_one(part);
}

/* $NAME and ${NAME}: line with the variables filled in, into buf */
static void expand_vars(const char *line, char *buf, int max) {
    const char *p;
    int k = 0;
    for (p = line; *p && k < max - 1; p++) {
        int brace = p[1] == '{';
        if (*p == '$' && (isalpha((unsigned char)p[1]) || p[1] == '_' || brace)) {
            char name[32];
            int n = 0;
            const char *q = p + 1 + brace, *v;
            while ((isalnum((unsigned char)*q) || *q == '_') && n < 31) name[n++] = *q++;
            name[n] = 0;
            if (brace && *q == '}') q++;
            v = var_get(name);
            if (v) for (; *v && k < max - 1; v++) buf[k++] = *v;
            p = q - 1;
        } else buf[k++] = *p;
    }
    buf[k] = 0;
}

/* a line with built-in commands in it: each stage runs on its own, what it wrote goes to the next
   one (and, with redir, into that file) */
static void run_captured(char **stages, int ns, const char *redir, int append) {
    for (int i = 0; i < ns; i++) {
        int catch_it = i < ns - 1 || redir;
        if (catch_it) { capturing = 1; cap_n = 0; }
        run(stages[i]);
        capturing = 0;
        free_list(pipe_in, pipe_n);
        pipe_in = 0;
        pipe_n = 0;
        have_pipe = 0;
        if (i < ns - 1) {                               /* hand it to the next one */
            pipe_in = cap; pipe_n = cap_n; have_pipe = 1;
            cap = 0; cap_n = cap_max = 0;
        }
    }
    if (redir) {
        char f[512];
        FILE *d;
        resolve(redir, f, sizeof(f));
        if (is_dir(f)) out(COL_ERROR, "%s is a folder -- give a file name, e.g. %s/list.txt", redir, redir);
        else if (c_is_system_path(f) && !in_sudo) out(COL_ERROR, "%s is part of the system -- use sudo", f);
        else if (!(d = fopen(f, append ? "a" : "w"))) out(COL_ERROR, "cannot write %s", redir);
        else {
            for (int i = 0; i < cap_n; i++) fprintf(d, "%s\n", cap[i]);
            fclose(d);
        }
    }
    free_list(cap, cap_n);
    cap = 0;
    cap_n = cap_max = 0;
}

static void run_one(char *line) {
    char buf[1024], *stages[6], *redir = 0, *p;
    int ns = 0, append = 0, quote = 0;
    expand_vars(line, buf, (int)sizeof(buf));
    p = buf;
    while (*p == ' ') p++;
    last_status = 0;
    if (!*p) return;
    if (!strncmp(p, "sudo", 4) && (p[4] == ' ' || !p[4]) && !sudo_program(p)) { run(p); return; }   /* built-in sudo runs the rest itself */
    /* split at | (not inside "quotes"), take out 2>&1, find > in the last part */
    stages[ns++] = p;
    for (char *c = p; *c; c++) {
        if (*c == '"') quote = !quote;
        else if (!quote && *c == '|' && ns < 6) { *c = 0; stages[ns++] = c + 1; }
    }
    for (int i = 0; i < 6; i++) job_merge[i] = 0;
    for (int i = 0; i < ns; i++) {
        quote = 0;
        for (char *c = stages[i]; *c; c++) {
            if (*c == '"') quote = !quote;
            else if (!quote && !strncmp(c, "2>&1", 4) && (c == stages[i] || c[-1] == ' ') && (!c[4] || c[4] == ' ')) {
                memset(c, ' ', 4);
                job_merge[i] = 1;
            }
        }
    }
    quote = 0;
    for (char *c = stages[ns - 1]; *c; c++) {
        if (*c == '"') quote = !quote;
        else if (!quote && *c == '>') {
            append = c[1] == '>';
            *c = 0;
            redir = c + 1 + append;
            while (*redir == ' ') redir++;
            for (char *e = redir + strlen(redir); e > redir && e[-1] == ' '; ) *--e = 0;
            if (*redir == '"') { redir++; if (strchr(redir, '"')) *strchr(redir, '"') = 0; }
            break;
        }
    }
    if (redir && !*redir) { out(COL_ERROR, "> where to? e.g. ls > list.txt"); return; }
    if (all_programs(stages, ns)) { job_line_of(stages, ns, redir, append); return; }
    if (ns == 1 && !redir) { run(stages[0]); return; }
    run_captured(stages, ns, redir, append);
}

/* !! = the last command, !7 = number 7 (history); 1 = it was one */
static int history_expand(char *s, int max) {
    int n;
    if (s[0] != '!' || !history_n) return 0;
    if (s[1] == '!' && !s[2]) n = history_n;
    else if (isdigit((unsigned char)s[1])) n = atoi(s + 1);
    else return 0;
    if (n < 1 || n > history_n || n <= history_n - HIST) { out(COL_ERROR, "%s: no such old command (history lists them)", s); s[0] = 0; return 1; }
    snprintf(s, max, "%s", history[(n - 1) % HIST]);
    return 1;
}

/* Tab: complete the command (first word) or a name from the folder.
   Several fit: complete what they share; a second Tab lists them. */
static const char *commands[] = {
    "accent", "apps", "battery", "brightness", "bytes", "cat", "cd", "clear", "cores", "cp", "gamemode", "curl", "date", "devices", "df", "disk", "disks", "du", "echo", "env", "exit", "export",
    "find", "free", "glass", "gpu", "grep", "hardware", "sensors", "head", "help", "history", "hollywood", "info", "ip", "keyboard", "kill", "language",
    "ls", "mkdir", "mv", "nettest", "nslookup", "open", "ping", "ps", "pwd", "reset-pc", "rm", "rmdir", "runtimes", "settings", "sort", "sound", "start", "sudo",
    "tail", "timezone", "top", "touch", "traceroute", "tree", "uname", "unset", "update", "unzip", "uptime", "version", "wc", "wget", "whoami", "wifi", 0};
static char cand[200][128];
static int cand_n;
static void cand_add(const char *name, const char *word, int wl) {
    if (cand_n >= 200 || strncasecmp(name, word, wl)) return;
    for (int i = 0; i < cand_n; i++) if (!strcmp(cand[i], name)) return;
    snprintf(cand[cand_n++], sizeof(cand[0]), "%s", name);
}
static void complete(void) {
    static char last_tab[512];
    char word[512], folder[512], p[512];
    const char *start, *cut;
    int wl, first_word, k, pos;
    DIR *d;
    struct dirent *e;
    if (cursor != (int)strlen(input)) return;
    start = strrchr(input, ' ');
    start = start ? start + 1 : input;
    first_word = start == input || !strcmp(input, "sudo ") || (!strncmp(input, "sudo ", 5) && !strchr(input + 5, ' '));
    snprintf(word, sizeof(word), "%s", start);
    cand_n = 0;
    if (first_word && !strchr(word, '/')) {                 /* a command, or an app's name */
        cut = word;
        wl = (int)strlen(cut);
        for (int i = 0; commands[i]; i++) cand_add(commands[i], cut, wl);
        if ((d = opendir("/system/bin"))) {                 /* the commands that are programs */
            while ((e = readdir(d))) if (e->d_name[0] != '.') cand_add(e->d_name, cut, wl);
            closedir(d);
        }
        if ((d = opendir("/apps"))) {
            while ((e = readdir(d))) if (e->d_name[0] != '.') cand_add(e->d_name, cut, wl);
            closedir(d);
        }
    } else {
        cut = strrchr(word, '/');
        if (cut) {
            int l = (int)(cut - word);
            snprintf(folder, sizeof(folder), "%.*s", l ? l : 1, word);
            cut++;
        } else { strcpy(folder, "."); cut = word; }
        resolve(folder, p, sizeof(p));
        wl = (int)strlen(cut);
        if (!(d = opendir(p))) return;
        while ((e = readdir(d))) {
            char n[300];
            if (e->d_name[0] == '.' && cut[0] != '.') continue;
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            snprintf(n, sizeof(n), "%s%s", e->d_name, e->d_type == DT_DIR ? "/" : "");
            cand_add(n, cut, wl);
        }
        closedir(d);
    }
    if (!cand_n) return;
    k = (int)strlen(cand[0]);                               /* what they all share */
    for (int i = 1; i < cand_n; i++) {
        int j = 0;
        while (j < k && tolower((unsigned char)cand[0][j]) == tolower((unsigned char)cand[i][j])) j++;
        k = j;
    }
    pos = (int)(start - input) + (int)(cut - word);
    if (k > wl || cand_n == 1) {
        char add[160];
        snprintf(add, sizeof(add), "%.*s%s", k, cand[0], cand_n == 1 && cand[0][k - 1] != '/' ? " " : "");
        snprintf(input + pos, sizeof(input) - pos, "%s", add);
        cursor = (int)strlen(input);
        last_tab[0] = 0;
        return;
    }
    if (strcmp(last_tab, input)) { snprintf(last_tab, sizeof(last_tab), "%s", input); return; }   /* the second Tab lists them */
    out(COL_GREEN, "%s $ %s", cwd, input);
    {
        char row[1024] = "";
        int cols = (win.w - 2 * MARGIN) / cw;
        qsort(cand, cand_n, sizeof(cand[0]), (int (*)(const void *, const void *))strcasecmp);
        for (int i = 0; i < cand_n; i++) {
            if (row[0] && (int)(strlen(row) + strlen(cand[i]) + 2) > cols) { out(COL_TEXT, "%s", row); row[0] = 0; }
            if (row[0]) strcat(row, "  ");
            strncat(row, cand[i], sizeof(row) - strlen(row) - 1);
        }
        if (row[0]) out(COL_TEXT, "%s", row);
    }
}

/* --- Drawing ------------------------------------------------------------- */
static int columns(void) { int s = (win.w - 2 * MARGIN) / cw; return s < 10 ? 10 : s; }

/* Draw part of a line starting at character a, at most n characters */
static void draw_part(int x, int y, const char *t, int a, int n, CColor color) {
    char buf[1024];
    int k = 0, i = 0;
    for (; *t && i < a + n; i++) {
        int l = c_utf8_next(t, -1, 0);
        if (i >= a && k + l < (int)sizeof(buf)) { memcpy(buf + k, t, l); k += l; }
        t += l;
    }
    buf[k] = 0;
    c_text(&win, x, y, buf, C_FONT_MONO, color);
}

static void draw(void) {
    int cols = columns(), rows = (win.h - 2 * MARGIN) / lh, i, y, total = 0;
    char prompt[300];
    CColor bg = c_theme.glass ? C_RGBA(12, 14, 20, 175) : C_RGB(22, 24, 30);
    int pl, el, input_rows;
    if (pw_mode == PW_ASK) snprintf(prompt, sizeof(prompt), "Password for sudo: ");
    else if (pw_mode == PW_NEW) snprintf(prompt, sizeof(prompt), "New password: ");
    else if (pw_mode == PW_REPEAT) snprintf(prompt, sizeof(prompt), "Repeat it: ");
    else if (pw_mode == PW_CONFIRM) snprintf(prompt, sizeof(prompt), "Sure? (y/n): ");
    else if (job_running) plain(job_part[job_plen[1] > 0], prompt, sizeof(prompt));   /* what the program asks */
    else snprintf(prompt, sizeof(prompt), "%s $ ", cwd);
    pl = c_utf8_count(prompt, -1);
    el = c_utf8_count(input, -1);
    input_rows = (pl + el) / cols + 1;

    c_clear(&win, bg);                                  /* (see-through: replace, or old letters shine through and fade) */
    if (screen) { c_term_draw(screen, &win, MARGIN, MARGIN, COL_TEXT, bg, 1); return; }

    /* bottom to top: first the input, then the output */
    for (i = 0; i < count; i++) { int n = c_utf8_count(lines[i].t, -1); total += n ? (n + cols - 1) / cols : 1; }
    if (scroll > total + input_rows - rows) scroll = total + input_rows - rows;
    if (scroll < 0) scroll = 0;

    y = MARGIN + (rows - input_rows) * lh + scroll * lh;
    if (total + input_rows < rows) y = MARGIN + total * lh;    /* start at the top while it fits */

    /* Input line */
    {
        char whole[1024];
        int pos = 0, mk = pl + c_utf8_count(input, -1) - c_utf8_count(input + cursor, -1);
        char shown[600];
        if ((pw_mode && pw_mode != PW_CONFIRM) || (job_running && !job_echo)) {   /* never show the password itself */
            int k = 0;
            for (int i = 0; input[i] && k < (int)sizeof(shown) - 4; i++)
                if (((unsigned char)input[i] & 0xC0) != 0x80) { memcpy(shown + k, "\xE2\x80\xA2", 3); k += 3; }
            shown[k] = 0;
        } else snprintf(shown, sizeof(shown), "%s", input);
        snprintf(whole, sizeof(whole), "%s%s", prompt, shown);
        for (int r = 0; r < input_rows; r++, pos += cols) {
            int ry = y + r * lh;
            if (ry > win.h) break;
            if (r == 0) {
                draw_part(MARGIN, ry, prompt, 0, cols, COL_GREEN);
                draw_part(MARGIN + pl * cw, ry, shown, 0, cols - pl, COL_TEXT);
            } else draw_part(MARGIN, ry, whole, pos, cols, COL_TEXT);
        }
        if ((c_millis() / 530) % 2 == 0)
            c_fill(&win, MARGIN + (mk % cols) * cw, y + (mk / cols) * lh + 1, 2, lh - 2, COL_TEXT);
    }

    /* Output above it */
    for (i = count - 1; i >= 0 && y > -lh; i--) {
        int n = c_utf8_count(lines[i].t, -1), r = n ? (n + cols - 1) / cols : 1;
        for (int k = r - 1; k >= 0; k--) {
            y -= lh;
            if (y < -lh || y > win.h) continue;
            draw_part(MARGIN, y, lines[i].t, k * cols, cols, lines[i].color);
        }
    }
}

static void key(int t, int mods) {
    int n = (int)strlen(input);
    if (mods & MOD_CTRL) {
        if (t == 'l' || t == 'L') { for (int i = 0; i < count; i++) free(lines[i].t); count = 0; }
        if (t == 'c' || t == 'C') { out(COL_TEXT, "%s $ %s^C", cwd, input); input[0] = 0; cursor = 0; }
        if (t == 'u' || t == 'U') { memmove(input, input + cursor, n - cursor + 1); cursor = 0; }
        return;
    }
    scroll = 0;
    switch (t) {
    case K_ENTER: {
        char command[512];
        if (pw_mode) {
            snprintf(command, sizeof(command), "%s", input);
            memset(input, 0, sizeof(input));
            cursor = 0;
            password_entered(command);
            break;
        }
        out(COL_GREEN, "%s $ %s", cwd, input);
        if (history_expand(input, sizeof(input)) && input[0]) out(COL_DIM, "%s", input);
        snprintf(command, sizeof(command), "%s", input);
        if (input[0] && (!history_n || strcmp(history[(history_n - 1) % HIST], input))) {
            strcpy(history[history_n % HIST], input);
            history_n++;
        }
        history_pos = -1;
        input[0] = 0;
        cursor = 0;
        run_line(command);
        break;
    }
    case K_BACKSPACE:
        if (cursor > 0) {
            int a = c_utf8_prev(input, cursor);
            memmove(input + a, input + cursor, n - cursor + 1);
            cursor = a;
        }
        break;
    case K_DELETE:
        if (cursor < n) {
            int b = c_utf8_next(input, n, cursor);
            memmove(input + cursor, input + b, n - b + 1);
        }
        break;
    case K_LEFT: cursor = c_utf8_prev(input, cursor); break;
    case K_RIGHT: cursor = c_utf8_next(input, n, cursor); break;
    case K_HOME: cursor = 0; break;
    case K_END: cursor = n; break;
    case K_UP: case K_DOWN: {
        int max = history_n < HIST ? history_n : HIST;
        if (!max) break;
        if (t == K_UP) history_pos = history_pos < 0 ? 0 : history_pos + 1 < max ? history_pos + 1 : history_pos;
        else history_pos = history_pos > 0 ? history_pos - 1 : -1;
        if (history_pos < 0) input[0] = 0;
        else strcpy(input, history[(history_n - 1 - history_pos) % HIST]);
        cursor = (int)strlen(input);
        break;
    }
    case K_TAB: complete(); break;
    case K_PAGE_UP: scroll += 10; break;
    case K_PAGE_DOWN: scroll -= 10; break;
    default:
        if (((t >= 32 && t < 0x100 && t != 127) || t >= 0x2000) && n < (int)sizeof(input) - 5) {
            char s[4];
            int l = c_utf8_encode(s, t);
            memmove(input + cursor + l, input + cursor, n - cursor + 1);
            memcpy(input + cursor, s, l);
            cursor += l;
        }
    }
}

/* the menu bar at the top */
static const CMenuItem menu_items[] = {
    {"Shell", "New Window", "", 1}, {"Shell", "-", "", 0}, {"Shell", "Clear", "Ctrl+L", 2}, {"Shell", "Help", "", 3},
};

int main(int argc, char **argv) {
    CEvent e;
    if (c_window_open(&win, 720, 440, "Terminal", WINDOW_TRANSPARENT | WINDOW_RESIZABLE) < 0) return 1;
    c_window_min_size(&win, 400, 220);
    c_menu_set(&win, menu_items, (int)(sizeof(menu_items) / sizeof(menu_items[0])));
    cw = c_text_width("M", C_FONT_MONO);
    lh = c_font_height(C_FONT_MONO) + 4;
    if (argc > 1 && is_dir(argv[1])) snprintf(cwd, sizeof(cwd), "%s", argv[1]);
    out(COL_FOLDER, "Colibri Terminal");
    out(COL_DIM, "Type “help” to see all commands.");
    out(COL_TEXT, "");
    draw();
    c_present(&win);
    for (;;) {
        if (c_event(&e, hollywood ? 70 : top_on ? 250 : 530)) {
            if (e.type == EV_CLOSE) return 0;
            if (e.type == EV_RESIZE) c_window_resize(&win, e.x, e.y);
            if (e.type == EV_KEY && hollywood) { hollywood = 0; out(COL_DIM, "hollywood: stopped"); scroll = 0; }
            else if (e.type == EV_KEY && top_on) { top_on = 0; scroll = 0; }
            else if (e.type == EV_KEY) key(e.key, e.mods);
            if (e.type == EV_WHEEL) scroll += e.wheel * 3;
            if (e.type == EV_DROP && !hollywood && !top_on) {   /* a file let go here: its path is typed (like on the Mac) */
                char names[C_DRAG_TEXT * 2];
                int n = pw_mode ? (c_drag_accept(0), 0) : c_drop_names(&e, names, sizeof(names));
                for (const char *c = names; n > 0 && *c; ) key(c_utf8_decode(&c), 0);
            }
            if (e.type == EV_MENU && !pw_mode) {
                if (e.x == 1) c_spawn_app("terminal", cwd);
                else if (e.x == 2) { for (int i = 0; i < count; i++) free(lines[i].t); count = 0; }
                else if (e.x == 3) { argv_[0] = "help"; argc_ = 1; b_help(); }
            }
        }
        if (hollywood) { hollywood_step(); scroll = 0; }
        if (top_on && c_millis() >= top_next) { top_step(); top_next = c_millis() + 1000; }
        draw();
        c_present(&win);
    }
}
