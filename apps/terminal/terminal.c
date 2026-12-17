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
enum { PW_NONE, PW_ASK, PW_NEW, PW_REPEAT, PW_CONFIRM, PW_WIFI, PW_RESET };   /* PW_RESET: type RESET to erase the PC */   /* PW_WIFI: the WiFi password */      /* PW_CONFIRM: "really delete?" (input shown) */
static int pw_mode;
static char pw_first[130];
static char sudo_cmd[512];              /* what to do once the password is right */
static int in_sudo;                     /* the command running now came through sudo */
static char confirm_path[512];          /* a system folder/file to delete once the answer is y */
static char wifi_name[40];              /* the network "wifi connect" asks the password for */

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
static void show_sensors(void) {
    CHwSensor l[8];
    int n = c_sensors(l, 8);
    if (n <= 0) { out(COL_DIM, "No sensors known on this PC yet (temperature: AMD Ryzen and Intel Core)."); return; }
    out(COL_YELLOW, "%-12s %-10s %s", "sensor", "value", "device");
    for (int i = 0; i < n; i++) {
        char v[24];
        CColor col = COL_GREEN;
        if (l[i].kind == C_SENSOR_TEMP) {
            snprintf(v, sizeof(v), "%d.%d C", l[i].value / 10, l[i].value % 10);
            if (l[i].hot && l[i].value >= l[i].hot) col = COL_ERROR;
            else if (l[i].hot && l[i].value >= l[i].hot - 150) col = COL_YELLOW;
        } else if (l[i].kind == C_SENSOR_BATTERY) {
            CBattery b;
            char t[100];
            snprintf(v, sizeof(v), "%d %%", l[i].value);
            if (c_battery(&b) == 0) {
                c_battery_text(&b, t, sizeof(t));
                out(b.state == C_BATTERY_DISCHARGING && b.percent <= C_BATTERY_LOW ? COL_ERROR : col, "%-12s %-10s %s  (%s)", l[i].name, v, l[i].device, t);
                continue;
            }
        } else snprintf(v, sizeof(v), "%d rpm", l[i].value);
        out(col, "%-12s %-10s %s", l[i].name, v, l[i].device);
    }
}

/* brightness -> what it is; brightness 40 -> set it */
static void b_brightness(void) {
    if (argc_ > 1) {
        int p = atoi(argv_[1]);
        if (p < 1 || p > 100) { out(COL_ERROR, "brightness: a number from %d to 100", C_BRIGHTNESS_MIN); return; }
        c_setting_set(SET_BRIGHTNESS, p);
    }
    out(COL_GREEN, "%d %%%s", c_setting(SET_BRIGHTNESS), c_setting(SET_BRIGHTNESS_REAL) ? "" : "  (the picture is darkened, not the light itself)");
}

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



static int exists(const char *p) { struct stat s; return stat(p, &s) == 0; }

/* "taskbar.app" or "Taskbar" that is not there as written: the app folder
   "taskbar" -- but only in the folder meant (the current one), never anywhere else */

/* sudo rule: changing a part of the system needs sudo, everything else does not */
static int needs_sudo(const char *who, const char *p, const char *arg) {
    if (!c_is_system_path(p) || in_sudo) return 0;
    out(COL_ERROR, "%s: %s is part of the system -- use sudo %s %s", who, p, who, arg);
    return 1;
}



/* cp [-r] SOURCE DEST, mv SOURCE DEST (files and folders) */


static void b_ps(void) {
    CProcess l[64];
    int n = c_processes(l, 64);
    out(COL_DIM, " PID  STATE     MEMORY     TIME      NAME");
    for (int i = 0; i < n; i++) {
        char g[32];
        c_size_text(g, sizeof(g), (unsigned long long)l[i].memory);
        out(COL_TEXT, "%4d  %-8s  %9s  %6llu s  %s", l[i].pid, l[i].state == 2 ? "waiting" : "running", g,
            l[i].cpu_ms / 1000, l[i].name);
    }
}

static void b_start(void) {
    char p[512];
    int pid;
    if (argc_ < 2) { out(COL_ERROR, "start: which app? (e.g. start calculator)"); return; }
    if (!strchr(argv_[1], '/')) {
        char dir[300];
        snprintf(dir, sizeof(dir), "/apps/%s", argv_[1]);
        if (!c_app_program(dir, p, sizeof(p))) resolve(argv_[1], p, sizeof(p));   /* or a .app here */
    } else {
        resolve(argv_[1], p, sizeof(p));
        if (is_dir(p)) { char dir[512]; strcpy(dir, p); c_app_program(dir, p, sizeof(p)); }
    }
    if (argc_ > 2) {
        char d[512];
        resolve(argv_[2], d, sizeof(d));
        pid = c_spawn_with(p, d);
    } else pid = c_spawn(p);
    if (pid < 0) out(COL_ERROR, "start: could not start %s", argv_[1]);
    else out(COL_GREEN, "started (pid %d)", pid);
}

static void b_info(void) {
    CSysInfo i;
    unsigned long long s;
    c_sysinfo(&i);
    s = i.uptime_ms / 1000;
    out(COL_FOLDER, "Colibri OS %s", i.version);
    out(COL_TEXT, "Processor   %s", i.cpu);
    out(COL_TEXT, "Memory      %llu MB free of %llu MB", i.mem_free >> 20, i.mem_total >> 20);
    out(COL_TEXT, "Screen      %d × %d", i.screen_w, i.screen_h);
    out(COL_TEXT, "Uptime      %llu:%02llu:%02llu", s / 3600, s / 60 % 60, s % 60);
    out(COL_TEXT, "Processes   %d", i.processes);
}

static void b_help(void) {
    int all = argc_ > 1 && !strcmp(argv_[1], "all");
    out(COL_YELLOW, "The most important commands:");
    out(COL_TEXT, "  ls / cd / pwd         look around and change folders (cd .. = back)");
    out(COL_TEXT, "  cat file              show what is in a file");
    out(COL_TEXT, "  mkdir / touch / rm    create a folder / a file, delete");
    out(COL_TEXT, "  cp / mv a b           copy / move (cp -r for folders)");
    out(COL_TEXT, "  find name             find files and folders, e.g. find \"*.txt\"");
    out(COL_TEXT, "  grep text file        lines that contain the text (grep -r: all files here)");
    out(COL_TEXT, "  start app             start an app, e.g. start calculator");
    out(COL_TEXT, "  ps / top / kill       programs: list / live / end one");
    out(COL_TEXT, "  df / free             free space on the stick / free memory");
    out(COL_TEXT, "  ip / ping google.com  internet: is it connected? does a computer answer?");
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
    out(COL_TEXT, "  gpu                   the graphics cards in this PC");
    out(COL_TEXT, "  disks / disk 0        SSDs, hard disks, sticks: parts and free space / one in detail");
    out(COL_TEXT, "  sudo disk 0 dump 0    one block of a drive as hex (only looks)");
    out(COL_TEXT, "  cores                 the processor's cores and who runs where");
    out(COL_TEXT, "  gamemode              is game mode (Win+G) on?  sudo gamemode off");
    out(COL_TEXT, "  sudo cores on|off     use several cores (from the next start)");
    out(COL_TEXT, "  runtimes              installed runtimes (Java, Linux base ...)");
    out(COL_TEXT, "  update / sudo update  a newer Colibri on a USB stick? / install it");
    out(COL_TEXT, "  sudo reset-pc         erase everything and start like a new PC");
    out(COL_TEXT, "  accent colour         accent colour, e.g. accent red or accent #FF8800");
    out(COL_TEXT, "  glass [on|off]        the glass look");
    out(COL_TEXT, "  settings [get|set|delete] [key] [value]   the settings store");
    out(COL_YELLOW, "Network:");
    out(COL_TEXT, "  wifi scan / wifi connect NAME   WiFi: find networks, join one");
    out(COL_TEXT, "  ssh user@address      sign in to another computer (ssh alone: the saved ones, and how)");
    out(COL_TEXT, "  scp file name:        copy a file there; scp name:file copies one here");
    out(COL_TEXT, "  remote                let other computers sign in here: on, off, code, remove");
    out(COL_TEXT, "  nslookup name         the address behind a name");
    out(COL_TEXT, "  traceroute name       every router on the way there");
    out(COL_TEXT, "  curl http://...       fetch a web page as text (no https yet; -O saves it)");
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

/* --- accent: the accent colour (only here, not in the Settings app) --------- */
static const struct { const char *name; unsigned rgb; } colours[] = {
    {"teal", 0x2EC4B6}, {"blue", 0x0A84FF}, {"indigo", 0x5E5CE6}, {"purple", 0xBF5AF2}, {"pink", 0xFF375F},
    {"red", 0xFF3B30}, {"orange", 0xFF9F0A}, {"yellow", 0xFFCC00}, {"green", 0x30D158}, {"mint", 0x00C7BE},
    {"brown", 0xA2845E}, {"graphite", 0x8E8E93},
};
static void b_accent(void) {
    unsigned v = 0;
    int ok = 0, n = (int)(sizeof(colours) / sizeof(colours[0]));
    if (argc_ < 2) {
        unsigned cur = (unsigned)c_setting(SET_ACCENT) & 0xFFFFFF;
        const char *name = 0;
        for (int i = 0; i < n; i++) if (colours[i].rgb == cur) name = colours[i].name;
        out(COL_TEXT, "Accent colour: #%06X%s%s", cur, name ? "  " : "", name ? name : "");
        out(COL_DIM, "Change it: accent red  /  accent #FF8800");
        out(COL_DIM, "Names: teal blue indigo purple pink red orange yellow green mint brown graphite");
        return;
    }
    const char *a = argv_[1];
    for (int i = 0; i < n; i++) if (!strcasecmp(a, colours[i].name)) { v = colours[i].rgb; ok = 1; }
    if (!ok) {
        const char *h = a;
        int len;
        if (*h == '#') h++;
        else if (h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h += 2;
        len = (int)strlen(h);
        if (len == 3 || len == 6) {
            ok = 1;
            for (int i = 0; i < len; i++) if (!isxdigit((unsigned char)h[i])) ok = 0;
            if (ok) {
                v = (unsigned)strtoul(h, 0, 16);
                if (len == 3) v = ((v >> 8 & 15) * 0x110000) | ((v >> 4 & 15) * 0x1100) | ((v & 15) * 0x11);
            }
        }
    }
    if (!ok) { out(COL_ERROR, "accent: %s is not a colour (e.g. red or #FF8800)", a); return; }
    c_setting_set(SET_ACCENT, (int)v);
    out(COL_GREEN, "Accent colour is now #%06X.", v);
}

static void draw_now(void);
/* --- Network ------------------------------------------------------------- */
static void b_ip(void) {
    CNetInfo n;
    static const char *st[] = { "no network card with a driver", "no cable (or the other end is off)",
                                "asking the router for an address ...", "connected" };
    c_net_info(&n);
    out(COL_YELLOW, "Network: %s", st[n.state & 3]);
    if (!n.state) { out(COL_DIM, "(the setup and 'gpu' style details: see the kernel log)"); return; }
    out(COL_TEXT, "  card      %s", n.card);
    out(COL_TEXT, "  MAC       %02x:%02x:%02x:%02x:%02x:%02x", n.mac[0], n.mac[1], n.mac[2], n.mac[3], n.mac[4], n.mac[5]);
    if (n.state == 3) {
        out(COL_TEXT, "  address   %s", c_ip_text(n.ip));
        out(COL_TEXT, "  mask      %s", c_ip_text(n.mask));
        out(COL_TEXT, "  router    %s", c_ip_text(n.gateway));
        out(COL_TEXT, "  DNS       %s", c_ip_text(n.dns));
    }
    out(COL_DIM, "  packets   %llu in, %llu out", n.rx, n.tx);
}
static int net_resolve(const char *name, unsigned *ip) {
    int r = c_dns_lookup(name, ip, 5000);
    if (r == -C_ENETUNREACH) out(COL_ERROR, "no internet connection (ip shows why)");
    else if (r == -C_ENOENT) out(COL_ERROR, "%s: no such name", name);
    else if (r < 0) out(COL_ERROR, "%s: the name server did not answer", name);
    return r == 0;
}
static void b_ping(void) {
    unsigned ip;
    int ok = 0, total = 0, n = 4;
    if (argc_ < 2) { out(COL_ERROR, "ping: which computer? e.g. ping google.com"); return; }
    if (!net_resolve(argv_[1], &ip)) return;
    out(COL_TEXT, "PING %s (%s)", argv_[1], c_ip_text(ip));
    for (int i = 0; i < n; i++) {
        int ms;
        unsigned long long t0 = c_millis();
        draw_now();
        ms = c_ping(ip, 2000);
        if (ms >= 0) { out(COL_TEXT, "answer from %s: time %d ms", c_ip_text(ip), ms); ok++; total += ms; }
        else out(COL_ERROR, "no answer (seq %d)", i + 1);
        while (i < n - 1 && c_millis() - t0 < 1000) usleep(20000);
    }
    if (ok) out(COL_GREEN, "%d of %d answered, on average %d ms", ok, n, total / ok);
    else out(COL_ERROR, "no answers (some servers ignore ping)");
}
/* traceroute name: every router on the way there (pings that may only go 1, 2, 3 ... steps) */
/* cores: which core does what; sudo cores on|off */
static void b_cores(void) {
    static CCoreInfo ci;
    static CProcess list[64];
    int n, np;
    if (argc_ > 1) {
        int on = !strcmp(argv_[1], "on");
        if (!on && strcmp(argv_[1], "off")) { out(COL_ERROR, "cores: on or off? e.g. sudo cores off"); return; }
        if (!in_sudo) { out(COL_ERROR, "cores %s changes how Colibri starts -- use sudo cores %s", argv_[1], argv_[1]); return; }
        if (c_cores_enable(on) < 0) { out(COL_ERROR, "cores: not allowed"); return; }
        out(COL_GREEN, "Several cores %s from the next start.", on ? "on" : "off");
        return;
    }
    n = c_cores(&ci);
    if (n <= 0) { out(COL_ERROR, "cores: this kernel knows nothing about cores"); return; }
    np = c_processes(list, 64);
    out(COL_TEXT, "%d core%s running, %d working right now%s", ci.online, ci.online == 1 ? "" : "s", ci.active,
        ci.multicore ? "" : "  (several cores are switched off: sudo cores on)");
    for (int i = 0; i < n && i < 64; i++) {
        const char *who = i == 0 ? "Colibri (desktop, taskbar, system)" : "shared";
        char what[64] = "";
        for (int j = 0; j < np; j++) {
            if (ci.core[i].owner && list[j].pid == ci.core[i].owner) who = list[j].name;
            if (ci.core[i].pid && list[j].pid == ci.core[i].pid) snprintf(what, sizeof(what), "  now: %s", list[j].name);
        }
        if (i >= ci.active) out(COL_DIM, "  core %-2d  asleep (power saving)", i);
        else out(ci.core[i].load >= 80 ? COL_YELLOW : COL_TEXT, "  core %-2d  %3d %%  %s%s%s", i, ci.core[i].load,
                 ci.core[i].owner ? "only for " : "", who, what);
    }
}

/* gamemode: is game mode on, and for which game? sudo gamemode off */
static void b_gamemode(void) {
    static CProcess list[64];
    int pid = c_game_mode(C_GAME_WHO), np;
    if (argc_ > 1) {
        if (strcmp(argv_[1], "off")) { out(COL_ERROR, "gamemode: only \"off\" -- switch it on with Win+G in your game"); return; }
        if (!pid) { out(COL_DIM, "Game mode is already off."); return; }
        if (!in_sudo) { out(COL_ERROR, "gamemode off for another program -- use sudo gamemode off (or Win+G in the game)"); return; }
        c_game_mode(C_GAME_OFF);
        out(COL_GREEN, "Game mode off.");
        return;
    }
    if (!pid) { out(COL_TEXT, "Game mode is off. In your game, press Win+G to switch it on."); return; }
    np = c_processes(list, 64);
    for (int j = 0; j < np; j++)
        if (list[j].pid == pid) { out(COL_GREEN, "Game mode is on for %s (pid %d).", list[j].name, pid); return; }
    out(COL_GREEN, "Game mode is on (pid %d).", pid);
}

/* reset-pc: like Settings > General > Reset This PC (needs sudo and typing RESET) */
static void b_reset_pc(void) {
    if (!in_sudo) { out(COL_ERROR, "reset-pc erases all your files, users and settings -- use sudo reset-pc"); return; }
    out(COL_YELLOW, "This erases all files, users, passwords and settings of this PC and restarts it, like a new PC.");
    pw_mode = PW_RESET;
}

/* update: a newer Colibri from a USB stick (like Settings > General > Update) */
static void b_update(void) {
    CUpdate u;
    out(COL_DIM, "Looking at the USB sticks ...");
    draw_now();
    if (c_update_look(&u) < 0) { out(COL_ERROR, "update: the drives are busy -- try again"); return; }
    if (u.state == C_UPDATE_NO_STICK) { out(COL_TEXT, "No stick with a newer Colibri. This is Colibri %s.", u.old_version); return; }
    if (u.state == C_UPDATE_NOT_NEWER) { out(COL_GREEN, "Colibri %s is up to date (the stick has %s).", u.old_version, u.new_version); return; }
    out(COL_YELLOW, "Colibri %s is ready for %s (now: %s).", u.new_version, u.drive, u.old_version[0] ? u.old_version : "an older one");
    if (!in_sudo) { out(COL_TEXT, "Install it with:  sudo update   (files and settings stay, the PC restarts)"); return; }
    c_update_run(&u);                                             /* does not come back when it worked */
    out(COL_ERROR, "update: %s", u.error[0] ? u.error : "it did not start");
}

/* runtimes: what programs written for Java, Linux ... can run on */
static long long du_size(const char *p, int depth);
static void b_runtimes(void) {
    DIR *d = opendir("/system/runtimes");
    struct dirent *e;
    int n = 0;
    if (d) {
        while ((e = readdir(d))) {
            char version[32], path[160], size[24];
            if (e->d_name[0] == '.') continue;
            if (c_runtime_version(e->d_name, version, sizeof(version)) < 0) snprintf(version, sizeof(version), "?");
            snprintf(path, sizeof(path), "/system/runtimes/%s", e->d_name);
            c_size_text(size, sizeof(size), (unsigned long long)du_size(path, 0));
            if (!n++) out(COL_DIM, "%-16s %-14s %10s", "runtime", "version", "size");
            out(COL_TEXT, "%-16s %-14s %10s", e->d_name, version, size);
        }
        closedir(d);
    }
    if (!n) out(COL_TEXT, "No runtimes installed. A program that needs one (e.g. Java) says so; install its .colibri package.");
}

static void b_traceroute(void) {
    unsigned ip;
    if (argc_ < 2) { out(COL_ERROR, "traceroute: where to? e.g. traceroute google.com"); return; }
    if (!net_resolve(argv_[1], &ip)) return;
    out(COL_TEXT, "the way to %s (%s), at most 30 steps", argv_[1], c_ip_text(ip));
    for (int ttl = 1; ttl <= 30; ttl++) {
        CPingResult r = {0, 0};
        int ms;
        draw_now();
        ms = c_ping_ex(ip, 1500, ttl, &r);
        if (ms < 0) { out(COL_DIM, "%2d  *  (no answer)", ttl); continue; }
        if (!r.from) r.from = ip;                        /* (a kernel without traceroute: only the end answers) */
        out(r.kind == 3 ? COL_ERROR : COL_TEXT, "%2d  %-16s %d ms%s", ttl, c_ip_text(r.from), ms, r.kind == 3 ? "  (cannot go on)" : "");
        if (r.kind != 11) { if (r.kind == 0) out(COL_GREEN, "arrived after %d steps", ttl); return; }
    }
    out(COL_ERROR, "not arrived after 30 steps");
}
static void b_nslookup(void) {
    unsigned ip;
    if (argc_ < 2) { out(COL_ERROR, "nslookup: which name? e.g. nslookup example.com"); return; }
    if (net_resolve(argv_[1], &ip)) out(COL_TEXT, "%s  =  %s", argv_[1], c_ip_text(ip));
}
/* curl http://example.com/       fetch a page (plain http) and show it as text
   curl -o name http://host/file  save it into a file (also programs, pictures, ...) */
static void b_curl(void) {
    char host[128], path[512], req[800], save[300] = "";
    const char *u = 0;
    unsigned ip;
    int port = 80, h, n, total = 0, body = 0, i, ll = 0, hl = 0, status = 0;
    long long got = 0;
    FILE *fp = 0;
    static char buf[16384], line[1024], hdr[4096];
    for (i = 1; i < argc_; i++) {
        if (!strcmp(argv_[i], "-o") && i + 1 < argc_) resolve(argv_[++i], save, sizeof(save));
        else if (!strcmp(argv_[i], "-O")) save[0] = 1;
        else u = argv_[i];
    }
    if (!u) { out(COL_ERROR, "curl: which address? e.g. curl http://example.com  (save: curl -o name http://...)"); return; }
    if (!strncmp(u, "https://", 8)) { out(COL_ERROR, "https needs encryption: that comes with the browser"); return; }
    if (!strncmp(u, "http://", 7)) u += 7;
    for (i = 0; *u && *u != '/' && *u != ':' && i < 127; u++) host[i++] = *u;
    host[i] = 0;
    if (*u == ':') { port = atoi(u + 1); while (*u && *u != '/') u++; }
    snprintf(path, sizeof(path), "%s", *u ? u : "/");
    if (save[0] == 1) {                                  /* -O: name from the address */
        const char *nm = strrchr(path, '/');
        nm = nm && nm[1] ? nm + 1 : "download";
        resolve(nm, save, sizeof(save));
    }
    if (!net_resolve(host, &ip)) return;
    draw_now();
    h = c_tcp_connect(ip, port, 8000);
    if (h < 0) { out(COL_ERROR, "could not connect to %s:%d (%s)", host, port, h == -C_ECONNREFUSED ? "refused" : "no answer"); return; }
    snprintf(req, sizeof(req), "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: Colibri-curl/1.0\r\nAccept: */*\r\nConnection: close\r\n\r\n", path, host);
    if (c_tcp_send(h, req, (int)strlen(req)) < 0) { out(COL_ERROR, "the connection broke"); c_tcp_close(h); return; }
    while ((n = c_tcp_recv(h, buf, sizeof(buf), 8000)) > 0) {
        int start = 0;
        total += n;
        if (!body) {                                    /* the head: up to the empty line */
            for (i = 0; i < n && !body; i++) {
                if (hl < (int)sizeof(hdr) - 1) hdr[hl++] = buf[i];
                if (hl >= 4 && !memcmp(hdr + hl - 4, "\r\n\r\n", 4)) { body = 1; start = i + 1; }
                else if (hl >= 2 && !memcmp(hdr + hl - 2, "\n\n", 2)) { body = 1; start = i + 1; }
            }
            if (!body) continue;
            hdr[hl] = 0;
            { const char *sp = strchr(hdr, ' '); status = sp ? atoi(sp + 1) : 0; }
            if (status >= 300 && status < 400) {
                char *loc = strstr(hdr, "\nLocation:");
                if (!loc) loc = strstr(hdr, "\nlocation:");
                if (loc) { char *e = strchr(loc + 1, '\r'); if (e) *e = 0; out(COL_YELLOW, "moved to:%s", loc + 10); }
            } else if (status != 200) out(COL_ERROR, "the server says: %d", status);
            if (save[0]) {
                if (status != 200) break;
                fp = fopen(save, "wb");
                if (!fp) { out(COL_ERROR, "cannot write %s", save); break; }
            }
        }
        if (fp) { fwrite(buf + start, 1, n - start, fp); got += n - start; continue; }
        for (i = start; i < n; i++) {
            char ch = buf[i];
            if (ch == '\r') continue;
            if (ch == '\n' || ll >= (int)sizeof(line) - 1) {
                line[ll] = 0;
                if (count < 4000) out(COL_TEXT, "%s", line);
                ll = 0;
                continue;
            }
            if (ch == '\t') ch = ' ';
            line[ll++] = ch;
        }
    }
    if (ll && !fp) { line[ll] = 0; out(COL_TEXT, "%s", line); }
    c_tcp_close(h);
    if (n == 0) out(COL_ERROR, "(the server stopped answering)");
    if (fp) {
        fclose(fp);
        out(COL_GREEN, "saved %s (%lld bytes)", save, got);
        if (strlen(save) > 8 && !strcasecmp(save + strlen(save) - 8, ".colibri")) out(COL_DIM, "install it: start %s", save);
    } else out(COL_DIM, "%d bytes received", total);
}


/* --- Text tools: grep, head, tail, wc, sort -------------------------------- */
/* a file as lines; 0 = fine */
/* what a filter works on: the files named from argv_[first] on, or what came through | */

static const char *find_nocase(const char *h, const char *n) {
    size_t l = strlen(n);
    for (; *h; h++) if (!strncasecmp(h, n, l)) return h;
    return l ? 0 : h;
}
/* * and ? as wildcards; case does not matter */
static int wild(const char *p, const char *s) {
    if (!*p) return !*s;
    if (*p == '*') {
        for (;; s++) { if (wild(p + 1, s)) return 1; if (!*s) return 0; }
    }
    if (!*s) return 0;
    if (*p == '?' || tolower((unsigned char)*p) == tolower((unsigned char)*s)) return wild(p + 1, s + 1);
    return 0;
}
/* with * or ?: the whole name must fit; without: the name contains it */
static int name_matches(const char *pat, const char *name) {
    if (strchr(pat, '*') || strchr(pat, '?')) return wild(pat, name);
    return find_nocase(name, pat) != 0;
}





/* --- find: look for files and folders by name ------------------------------ */
static int find_count;
static void find_walk(const char *dir, const char *pat, int type, int depth) {
    DIR *d;
    struct dirent *e;
    if (depth > 24 || find_count >= 2000 || !(d = opendir(dir))) return;
    while ((e = readdir(d))) {
        char q[600];
        int isd = e->d_type == DT_DIR;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(q, sizeof(q), "%s/%s", strcmp(dir, "/") ? dir : "", e->d_name);
        if ((!pat || name_matches(pat, e->d_name)) && (!type || (type == 'd') == isd) && find_count++ < 2000)
            out(isd ? COL_FOLDER : COL_TEXT, "%s%s", q, isd ? "/" : "");
        if (isd) find_walk(q, pat, type, depth + 1);
    }
    closedir(d);
}
static void b_find(void) {
    const char *start = ".", *pat = 0;
    char p[512];
    int type = 0;
    for (int i = 1; i < argc_; i++) {
        if ((!strcmp(argv_[i], "-name") || !strcmp(argv_[i], "-iname")) && i + 1 < argc_) pat = argv_[++i];
        else if (!strcmp(argv_[i], "-type") && i + 1 < argc_) type = argv_[++i][0];
        else if (argv_[i][0] == '-') { out(COL_ERROR, "find: %s? e.g. find /documents -name \"*.txt\"  or  find notes", argv_[i]); return; }
        else {
            resolve(argv_[i], p, sizeof(p));
            if (i == 1 && is_dir(p) && argc_ > 2) start = argv_[i];      /* find FOLDER ... */
            else if (i == 1 && is_dir(p) && strchr(argv_[i], '/')) start = argv_[i];
            else pat = argv_[i];                                       /* find NAME: from here */
        }
    }
    resolve(start, p, sizeof(p));
    if (!is_dir(p)) { out(COL_ERROR, "find: %s is not a folder", start); return; }
    find_count = 0;
    find_walk(p, pat, type, 0);
    if (!find_count && !capturing) out(COL_DIM, "(nothing found)");
    else if (find_count > 2000) out(COL_DIM, "... and %d more (stopped after 2000)", find_count - 2000);
}

/* --- Space and memory: du, df, free, uptime -------------------------------- */
static long long du_size(const char *p, int depth) {
    struct stat st;
    long long sum = 0;
    DIR *d;
    struct dirent *e;
    if (stat(p, &st) < 0) return 0;
    if (!S_ISDIR(st.st_mode)) return st.st_size;
    if (depth > 32 || !(d = opendir(p))) return 0;
    while ((e = readdir(d))) {
        char q[600];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(q, sizeof(q), "%s/%s", strcmp(p, "/") ? p : "", e->d_name);
        sum += du_size(q, depth + 1);
    }
    closedir(d);
    return sum;
}
typedef struct { long long size; char name[256]; int dir; } DuEntry;
static int du_cmp(const void *a, const void *b) {
    long long x = ((const DuEntry *)a)->size, y = ((const DuEntry *)b)->size;
    return x < y ? 1 : x > y ? -1 : 0;
}
static void b_du(void) {
    const char *target = ".";
    char p[512], g[32];
    static DuEntry e[256];
    int n = 0, summary = 0;
    long long total = 0;
    DIR *d;
    struct dirent *de;
    for (int i = 1; i < argc_; i++) { if (!strcmp(argv_[i], "-s") || !strcmp(argv_[i], "-sh")) summary = 1; else if (argv_[i][0] != '-') target = argv_[i]; }
    resolve(target, p, sizeof(p));
    if (!exists(p)) { out(COL_ERROR, "du: %s: does not exist", target); return; }
    if (!is_dir(p) || summary) {
        c_size_text(g, sizeof(g), (unsigned long long)du_size(p, 0));
        out(COL_TEXT, "%10s  %s", g, p);
        return;
    }
    if (!(d = opendir(p))) return;
    while ((de = readdir(d)) && n < 256) {
        char q[600];
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        snprintf(q, sizeof(q), "%s/%s", strcmp(p, "/") ? p : "", de->d_name);
        e[n].size = du_size(q, 1);
        e[n].dir = de->d_type == DT_DIR;
        snprintf(e[n].name, sizeof(e[n].name), "%s", de->d_name);
        total += e[n++].size;
    }
    closedir(d);
    qsort(e, n, sizeof(DuEntry), du_cmp);
    for (int i = 0; i < n; i++) {
        c_size_text(g, sizeof(g), (unsigned long long)e[i].size);
        out(e[i].dir ? COL_FOLDER : COL_TEXT, "%10s  %s%s", g, e[i].name, e[i].dir ? "/" : "");
    }
    c_size_text(g, sizeof(g), (unsigned long long)total);
    out(COL_YELLOW, "%10s  in all (%s)", g, p);
}

static void b_df(void) {
    CDiskInfo d;
    CSysInfo i;
    char a[32], b[32], c[32];
    c_sysinfo(&i);
    out(COL_DIM, "%-24s %10s %10s %10s  %s", "", "size", "used", "free", "use");
    if (c_disk_info(&d) == 0 && d.saving) {
        if (d.free == ~0ull) {
            c_size_text(a, sizeof(a), (unsigned long long)d.total);
            out(COL_TEXT, "%-24s %10s %10s %10s", "stick (Colibri saves here)", a, "?", "?");
        } else {
            c_size_text(a, sizeof(a), (unsigned long long)d.total);
            c_size_text(b, sizeof(b), (unsigned long long)(d.total - d.free));
            c_size_text(c, sizeof(c), (unsigned long long)d.free);
            out(COL_TEXT, "%-24s %10s %10s %10s  %llu%%", "stick (Colibri saves here)", a, b, c, d.total ? (d.total - d.free) * 100 / d.total : 0);
        }
        if (d.unsaved) out(COL_YELLOW, "Some changes are not on the stick yet (Colibri saves about a second after a change).");
    } else out(COL_TEXT, "%-24s %s", "stick", d.found ? "found, but Colibri cannot save there (read-only?)" : "Colibri cannot save to a stick: changes stay in memory only");
    c_size_text(a, sizeof(a), (unsigned long long)i.mem_total);
    c_size_text(b, sizeof(b), (unsigned long long)(i.mem_total - i.mem_free));
    c_size_text(c, sizeof(c), (unsigned long long)i.mem_free);
    out(COL_TEXT, "%-24s %10s %10s %10s  %llu%%", "working memory (RAM)", a, b, c, i.mem_total ? (i.mem_total - i.mem_free) * 100 / i.mem_total : 0);
}

static void b_free(void) {
    CSysInfo i;
    c_sysinfo(&i);
    out(COL_DIM, "%-10s %10s %10s %10s", "", "total", "used", "free");
    out(COL_TEXT, "%-10s %7llu MB %7llu MB %7llu MB", "Memory", i.mem_total >> 20, (i.mem_total - i.mem_free) >> 20, i.mem_free >> 20);
}

static void b_uptime(void) {
    CSysInfo i;
    unsigned long long s;
    char t[64];
    time_t start;
    c_sysinfo(&i);
    s = i.uptime_ms / 1000;
    start = time(0) - (time_t)s;
    strftime(t, sizeof(t), "%H:%M", localtime(&start));
    if (s < 3600) out(COL_TEXT, "up %llu min %llu s (since %s), %d programs running", s / 60, s % 60, t, i.processes);
    else out(COL_TEXT, "up %llu h %llu min (since %s), %d programs running", s / 3600, s / 60 % 60, t, i.processes);
}

/* --- Who and what: whoami, uname, env, export ------------------------------ */
static void user_name(char *out, int max) {
    if (c_whoami(out, max) != 0 || !out[0]) snprintf(out, max, "colibri");
}
static void b_uname(void) {
    CSysInfo i;
    c_sysinfo(&i);
    if (argc_ > 1 && !strcmp(argv_[1], "-a")) out(COL_TEXT, "Colibri %s x86_64 (%s)", i.version, i.cpu);
    else if (argc_ > 1 && !strcmp(argv_[1], "-r")) out(COL_TEXT, "%s", i.version);
    else out(COL_TEXT, "Colibri");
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
static void show_pref(const char *key, int type) {
    char text[256];
    long long v = c_pref_int(key, 0);
    if (type == C_PREF_BOOL) out(COL_TEXT, "  %-30s %s", key, v ? "on" : "off");
    else if (type == C_PREF_INT) out(COL_TEXT, "  %-30s %lld", key, v);
    else if (type == C_PREF_COLOR) out(COL_TEXT, "  %-30s #%06llX", key, v & 0xFFFFFF);
    else if (c_pref_text(key, text, sizeof(text)) == 0) out(COL_TEXT, "  %-30s \"%s\"", key, text);
}

static void b_settings(void) {
    char key[48];
    const char *what = argc_ > 1 ? argv_[1] : "list";
    if (!strcmp(what, "list")) {
        int n = 0, t;
        for (int i = 0; (t = c_pref_list(i, key)) > 0; i++, n++) show_pref(key, t);
        if (!n) out(COL_DIM, "  (nothing stored yet -- everything is at its start value)");
    } else if (!strcmp(what, "get") && argc_ > 2) {
        int found = 0, t;
        for (int i = 0; (t = c_pref_list(i, key)) > 0; i++)
            if (!strcmp(key, argv_[2]) || (strchr(argv_[2], '.') == 0 && !strncmp(key, "terminal.", 9) && !strcmp(key + 9, argv_[2]))) {
                show_pref(key, t);
                found = 1;
            }
        if (!found) out(COL_ERROR, "settings: %s is not set", argv_[2]);
    } else if (!strcmp(what, "set") && argc_ > 3) {
        const char *v = argv_[3];
        char *end;
        long long num = strtoll(v, &end, 0);
        int r, type = C_PREF_TEXT;
        if (!strcmp(v, "on") || !strcmp(v, "true") || !strcmp(v, "yes")) { type = C_PREF_BOOL; num = 1; }
        else if (!strcmp(v, "off") || !strcmp(v, "false") || !strcmp(v, "no")) { type = C_PREF_BOOL; num = 0; }
        else if (v[0] == '#' && strlen(v) == 7) { type = C_PREF_COLOR; num = strtoll(v + 1, 0, 16); }
        else if (*v && !*end) type = C_PREF_INT;
        r = type == C_PREF_TEXT ? c_pref_set_text(argv_[2], v) : c_pref_set_int(argv_[2], type, num);
        if (r == -C_EPERM) out(COL_ERROR, "settings: %s belongs to someone else -- use sudo settings set ...", argv_[2]);
        else if (r == -C_EINVAL) out(COL_ERROR, "settings: %s needs on/off, a number or a colour like #FF6B9A", argv_[2]);
        else if (r < 0) out(COL_ERROR, "settings: could not set %s", argv_[2]);
        else out(COL_GREEN, "  saved");
    } else if (!strcmp(what, "delete") && argc_ > 2) {
        int r = c_pref_delete(argv_[2]);
        if (r == -C_EPERM) out(COL_ERROR, "settings: %s belongs to someone else -- use sudo", argv_[2]);
        else out(COL_GREEN, "  deleted (back to its start value at the next start)");
    } else {
        out(COL_TEXT, "settings                     list everything");
        out(COL_TEXT, "settings get KEY             one value");
        out(COL_TEXT, "settings set KEY VALUE       on/off, a number, #RRGGBB or text");
        out(COL_TEXT, "settings delete KEY          forget it");
    }
}

static void draw_now(void);

/* text from the system: one output line per line */
static void out_lines(char *text) {
    char *line, *end;
    for (line = text; *line; line = end + 1) {
        end = strchr(line, '\n');
        if (end) *end = 0;
        out(strstr(line, "not ") || strstr(line, "No ") || strstr(line, "stopped") ? COL_ERROR :
            strstr(line, "ready") || strstr(line, "connected --") ? COL_GREEN : COL_TEXT, "%s", line);
        if (!end) break;
    }
}

/* WiFi: wifi = status, wifi scan, wifi connect NAME (asks the password), wifi off */
static void wifi_show_networks(int wait_ms) {
    static char text[8192];
    uint64_t t0 = c_millis();
    int n = 0;
    do {
        usleep(400000);
        n = c_wifi(2, text, sizeof(text));
    } while (n <= 0 && c_millis() - t0 < (uint64_t)wait_ms);
    if (n <= 0) { out(COL_YELLOW, "  no networks found (yet) -- try \"wifi list\" in a few seconds"); return; }
    out(COL_DIM, "  signal  name                              lock      channel");
    out_lines(text);
    out(COL_DIM, "wifi connect NAME: join one (names with spaces in \"quotes\")");
}
static void b_wifi(void) {
    static char text[8192];
    const char *what = argc_ > 1 ? argv_[1] : "";
    int n;
    if (!*what) {
        if (c_wifi(0, text, sizeof(text)) < 0) { out(COL_ERROR, "wifi: failed"); return; }
        out_lines(text);
        out(COL_DIM, "wifi scan   wifi list   wifi connect NAME   wifi off");
    } else if (!strcmp(what, "scan")) {
        out(COL_DIM, "Switching the WiFi card on and looking for networks ...");
        draw_now();
        n = c_wifi(1, text, sizeof(text));
        if (n < 0) { out(COL_ERROR, "wifi: failed (%d)", n); return; }
        {
            int ok = !strstr(text, "did not") && !strstr(text, "No WiFi") && !strstr(text, "crashed");
            out_lines(text);                            /* (cuts text into lines: decide before) */
            draw_now();
            if (ok) wifi_show_networks(10000);
        }
    } else if (!strcmp(what, "list")) {
        wifi_show_networks(0);
    } else if (!strcmp(what, "connect") || !strcmp(what, "join")) {
        if (argc_ < 3) { out(COL_TEXT, "wifi connect NAME -- \"wifi scan\" shows the names"); return; }
        snprintf(wifi_name, sizeof(wifi_name), "%s", argv_[2]);
        for (int i = 3; i < argc_; i++) {             /* a name with spaces, typed without quotes */
            size_t l = strlen(wifi_name);
            snprintf(wifi_name + l, sizeof(wifi_name) - l, " %s", argv_[i]);
        }
        out(COL_DIM, "Leave the password empty for an open network.");
        pw_mode = PW_WIFI;
    } else if (!strcmp(what, "test")) {                 /* (for testing: the driver without a card) */
        c_wifi(5, text, sizeof(text));
        out_lines(text);
    } else if (!strcmp(what, "debug")) {                /* counters: where packets get lost */
        c_wifi(10, text, sizeof(text));
        out_lines(text);
    } else if (!strcmp(what, "crashtest")) {            /* (for testing: the safety net for driver crashes) */
        c_wifi(6, text, sizeof(text));
        out_lines(text);
    } else if (!strcmp(what, "off") || !strcmp(what, "disconnect")) {
        c_wifi(4, text, sizeof(text));
        out_lines(text);
    } else out(COL_TEXT, "wifi, wifi scan, wifi list, wifi connect NAME, wifi off");
}
static void wifi_password_entered(const char *pw) {
    static char text[1024];
    uint64_t t0;
    snprintf(text, sizeof(text), "%s\n%s", wifi_name, pw);
    if (c_wifi(3, text, sizeof(text)) < 0) { out(COL_ERROR, "wifi: failed"); return; }
    out_lines(text);
    if (!strstr(text, "Connecting")) return;
    draw_now();
    t0 = c_millis();                                 /* wait for it (up to 20 s) */
    while (c_millis() - t0 < 20000) {
        CNetInfo ni;
        usleep(500000);
        c_wifi(0, text, sizeof(text));
        if (strstr(text, "WiFi: connected")) {
            out(COL_GREEN, "Connected to %s.", wifi_name);
            draw_now();
            t0 = c_millis();
            while (c_millis() - t0 < 10000 && (c_net_info(&ni), ni.state != 3)) usleep(300000);
            if (ni.state == 3) out(COL_GREEN, "Internet address %s -- try: ping google.com", c_ip_text(ni.ip));
            else out(COL_YELLOW, "No address from the router yet -- \"ip\" shows it later.");
            return;
        }
    }
    out(COL_ERROR, "Not connected after 20 s (wrong password? \"wifi\" shows the state).");
}

/* graphics cards; "sudo gpu nvidia" lets the Nvidia driver recognise the card, "... start" also
   starts it, "... screens" also lists the screens on it (only reads). The driver works on its
   own beside everything else; its report comes in line by line, the Terminal stays usable. */
static void gpu_line(const char *line) {
    out(strstr(line, "failed") || strstr(line, "stop") || strstr(line, "crash") || strstr(line, "hang") ? COL_ERROR :
        strstr(line, "done") ? COL_GREEN : COL_TEXT, "%s", line);
}
static int gpu_on, gpu_shown;               /* a report is coming in: the main loop looks for new lines (gpu_step) */
static void gpu_step(void) {
    static char text[16384];
    int state = c_gpu(C_GPU_STATE, text, sizeof(text)), n = c_gpu(C_GPU_REPORT, text, sizeof(text));   /* (in this order: nothing is missed) */
    char *end;
    while (gpu_shown < n && (end = strchr(text + gpu_shown, '\n')) != 0) {
        *end = 0;
        gpu_line(text + gpu_shown);
        gpu_shown = (int)(end - text) + 1;
    }
    if (state == C_GPU_WORKING && n >= 0) return;
    gpu_on = 0;
    out(COL_DIM, "The whole report is also in /system/nvidia-report.txt");
}
static void b_gpu(void) {
    static const struct { const char *name; int what; } jobs[] = {
        {"", C_GPU_NVIDIA}, {"start", C_GPU_NVIDIA_START}, {"screens", C_GPU_NVIDIA_SCREENS},
        {"hangtest", C_GPU_NVIDIA_HANG}, {"crashtest", C_GPU_NVIDIA_CRASH}};
    static char text[2048];
    int nvidia = argc_ > 1 && !strcmp(argv_[1], "nvidia"), what = nvidia ? -1 : C_GPU_LIST, n;
    for (int i = 0; nvidia && i < 5; i++) if (!strcmp(argc_ > 2 ? argv_[2] : "", jobs[i].name)) what = jobs[i].what;
    if (what < 0) { out(COL_ERROR, "gpu nvidia: start or screens?"); return; }
    n = c_gpu(what, text, sizeof(text));
    if (n == -C_EPERM) { out(COL_ERROR, "gpu: the Nvidia driver test needs the password -- sudo gpu nvidia"); return; }
    if (n == -C_EBUSY) out(COL_YELLOW, "The driver is still at work. This is what it says:");
    else if (n < 0) { out(COL_ERROR, "gpu: failed (%d)", n); return; }
    if (!nvidia) {
        out_lines(text);
        out(COL_DIM, "sudo gpu nvidia: recognise the card  --  ... start: also start it  --  ... screens: list its screens");
        return;
    }
    if (what != C_GPU_NVIDIA) out(COL_DIM, "This can take a minute. The picture may stand still for a few seconds; you can go on working here.");
    gpu_on = 1;
    gpu_shown = 0;
    gpu_step();
}

/* drives: SSDs, hard disks, USB sticks -- with their parts and free space.
   disks = all of them, disk 1 = one in detail, sudo disk 1 dump 0 = one block as hex */
static void b_disks(void) {
    static char text[32768];
    int detail = !strcmp(argv_[0], "disk"), n, drive = 0;
    unsigned long long block = 0;
    int what = 0;
    if (detail) {
        if (argc_ < 2) { out(COL_ERROR, "disk: which one? e.g. disk 0   (all of them: disks)"); return; }
        drive = atoi(argv_[1]);
        what = 1;
        if (argc_ > 2) {
            if (strcmp(argv_[2], "dump") || argc_ < 4) { out(COL_ERROR, "disk: e.g. sudo disk 0 dump 0   (shows block 0)"); return; }
            what = 2;
            block = strtoull(argv_[3], 0, 0);
        }
    }
    out(COL_DIM, "Reading the drives ...");
    draw_now();
    n = c_disks(what, drive, block, text, sizeof(text));
    if (n == -C_EPERM) { out(COL_ERROR, "disk: showing raw blocks needs the password -- sudo disk %d dump %llu", drive, block); return; }
    if (n < 0) { out(COL_ERROR, "disks: failed (%d)", n); return; }
    for (char *line = text; *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        out(!strncmp(line, "Drive ", 6) ? COL_FOLDER : strstr(line, "WARNING") || strstr(line, "warns") || strstr(line, "failed") ? COL_ERROR
            : strstr(line, "Free") ? COL_GREEN : COL_TEXT, "%s", line);
        if (!end) break;
        line = end + 1;
    }
}

/* glass look: on/off, and the speed test's verdict.
   A PC too slow for glass only gets it with "sudo glass on". */
static void b_glass(void) {
    const char *what = argc_ > 1 ? argv_[1] : "";
    int locked = c_setting(SET_GLASS_LOCKED), ms = c_setting(SET_GLASS_SPEED);
    if (!strcmp(what, "on")) {
        if (!locked) { c_setting_set(SET_GLASS, 1); out(COL_GREEN, "  glass look on"); return; }
        if (c_pref_set_int("system.glass_anyway", C_PREF_BOOL, 1) == -C_EPERM) {
            out(COL_ERROR, "glass: this PC is too slow for the glass look -- \"sudo glass on\" turns it on anyway");
            return;
        }
        out(COL_GREEN, "  glass look on, even though this PC is slow (\"sudo glass auto\" undoes it)");
    } else if (!strcmp(what, "off")) {
        c_setting_set(SET_GLASS, 0);
        out(COL_GREEN, "  glass look off");
    } else if (!strcmp(what, "auto")) {
        if (c_pref_set_int("system.glass_anyway", C_PREF_BOOL, 0) == -C_EPERM) { out(COL_ERROR, "glass: use sudo glass auto"); return; }
        out(COL_GREEN, "  the speed test decides again%s", c_setting(SET_GLASS_LOCKED) ? " -- glass look off" : "");
    } else {
        out(COL_TEXT, "Glass look: %s", c_setting(SET_GLASS) ? "on" : "off");
        out(COL_TEXT, "Speed test: a whole screen of glass takes about %d ms here (limit 45 ms)", ms);
        if (locked) out(COL_YELLOW, "  too slow -- the glass look is off and hidden in Settings");
        else if (ms > 45) out(COL_YELLOW, "  too slow, but switched on anyway (sudo glass on)");
        out(COL_DIM, "  glass on / glass off   switch it");
        out(COL_DIM, "  sudo glass on          on, even on a slow PC");
        out(COL_DIM, "  sudo glass auto        let the speed test decide again");
    }
}

static void run(char *line);
static void run_line(char *line);
static void draw(void);
static void draw_now(void) { draw(); c_present(&win); }

/* runs a command that needs sudo -- only called once the password was right */
/* sudo shutdown [-r|-h] [now|+minutes|hh:mm]   sudo shutdown -c (cancel) */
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
        draw_now();
        if (mode == 2) c_reboot(); else c_power_off();
        out(COL_ERROR, "sudo: not allowed");
        return;
    }
    if (c_power_later(mode, seconds) < 0) { out(COL_ERROR, "shutdown: not allowed"); return; }
    if (seconds < 120) out(COL_GREEN, "%s in %d seconds.", mode == 2 ? "Restart" : "Shutdown", seconds);
    else out(COL_GREEN, "%s in %d minutes.  Cancel: sudo shutdown -c", mode == 2 ? "Restart" : "Shutdown", (seconds + 30) / 60);
}

static void sudo_run(char *what) {
    while (*what == ' ') what++;
    if (!strncmp(what, "shutdown", 8) && (what[8] == 0 || what[8] == ' ')) b_shutdown(what);
    else if (!strcmp(what, "poweroff")) {
        out(COL_DIM, "Switching off ...");
        draw_now();
        if (c_power_off() < 0) out(COL_ERROR, "sudo: not allowed");
    } else if (!strcmp(what, "reboot")) {
        c_reboot();
        out(COL_ERROR, "sudo: not allowed");
    } else if (!strncmp(what, "crash", 5) && (what[5] == 0 || what[5] == ' ')) {
        static const char *kinds[] = {"kernel", "hang", "mce", "ram", "gpu", "corrected", "nmi"};
        static const char *says[] = {
            "Crashing the kernel on purpose ...",
            "The kernel stops answering now. In about 30 seconds the watchdog shows \"Colibri froze\".",
            "Pretending the processor's cache broke (machine check) ...",
            "Pretending a memory chip broke ...",
            "Pretending the graphics card vanished: Colibri goes on, saves a report and beeps.",
            "Pretending the processor fixed a memory error by itself: a warning comes within 10 seconds.",
            "Pretending the mainboard sent an emergency signal (NMI) ..."};
        const char *k = what + 5;
        int kind = -1;
        while (*k == ' ') k++;
        if (!*k) kind = 0;
        for (int i = 0; i < 7; i++) if (!strcmp(k, kinds[i])) kind = i;
        if (kind < 0) { out(COL_ERROR, "sudo crash: kernel | hang | mce | ram | gpu | corrected | nmi"); return; }
        out(kind == 4 || kind == 5 ? COL_YELLOW : COL_ERROR, "%s", says[kind]);
        draw_now();
        if (c_crash_test(kind) < 0) out(COL_ERROR, "sudo crash: not allowed");
    } else if (*what) {
        in_sudo = 1;
        run_line(what);                  /* everything else works without sudo anyway */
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
    if (mode == PW_WIFI) {
        wifi_password_entered(pw);
        memset(pw, 0, strlen(pw));
        return;
    }
    if (mode == PW_RESET) {
        out(COL_TEXT, "Type RESET to erase everything of yours: %s", pw);
        if (!strcmp(pw, "RESET")) {
            out(COL_YELLOW, "Erasing everything and restarting ...");
            c_reset_pc();                                         /* does not come back */
            out(COL_ERROR, "reset-pc: not allowed (password time over? use sudo again)");
        } else out(COL_TEXT, "Nothing changed.");
        return;
    }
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
    if (strchr(name, '/')) resolve(name, path, max);
    else {
        snprintf(path, max, "/system/bin/%s", name);
        if (stat(path, &st) < 0) {                  /* or a runtime's command: java -> /system/runtimes/java/bin/java */
            DIR *d = opendir("/system/runtimes");
            struct dirent *e;
            while (d && (e = readdir(d))) {
                if (e->d_name[0] == '.') continue;
                snprintf(path, max, "/system/runtimes/%s/bin/%s", e->d_name, name);
                if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) break;
            }
            if (d) closedir(d);
        }
    }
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

/* Run n programs connected by pipes; out_file >= 0: the last one writes there.
   Comes back when all have ended. */
static void job_run(char ***avs, int *acs, int n, int out_file) {
    int in_p[2], out_p[2] = {-1, -1}, err_p[2], mid[6][2], tty_out = !capturing && out_file < 0;
    char paths[6][300];
    CEvent e;
    job_n = 0;
    job_keyboard = !have_pipe;
    for (int i = 0; i < n; i++)
        if (!find_command(avs[i][0], paths[i], sizeof(paths[i]))) { add_line(COL_ERROR, "a command is missing"); last_status = 127; return; }
    if (pipe(in_p) < 0 || pipe(err_p) < 0 || (out_file < 0 && pipe(out_p) < 0)) { add_line(COL_ERROR, "no pipe left -- close some programs"); return; }
    if (job_keyboard) ioctl(in_p[1], TIOC_COLIBRI_TTY, 0);
    ioctl(err_p[0], TIOC_COLIBRI_TTY, 0);
    if (tty_out) ioctl(out_p[0], TIOC_COLIBRI_TTY, 0);
    for (int i = 0; i < n - 1; i++) if (pipe(mid[i]) < 0) { add_line(COL_ERROR, "no pipe left"); return; }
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
        sp.fd_err = err_p[1];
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
    job_running = 1;
    job_plen[0] = job_plen[1] = 0;
    job_skip_nl[0] = job_skip_nl[1] = 0;
    job_part[0][0] = job_part[1][0] = 0;
    for (;;) {
        char buf[4096];
        int busy = 0, alive = 0, n2;
        for (int k = 0; k < 2; k++) {                   /* what they wrote */
            int *fd = k ? &job_err : &job_out;
            if (*fd < 0) continue;
            n2 = (int)read(*fd, buf, sizeof(buf));
            if (n2 > 0 && job_keyboard && job_in >= 0) job_screen(c_term_raw(job_in));      /* (asked after reading: it switched before it wrote) */
            if (n2 > 0) { if (screen) c_term_feed(screen, buf, n2); else job_bytes(buf, n2, k); busy = 1; }
            else if (n2 == 0) { close(*fd); *fd = -1; }
        }
        if (job_feed && job_in >= 0) {                  /* hand over the lines from before */
            if (job_feed_pos < job_feed_len) {
                n2 = (int)write(job_in, job_feed + job_feed_pos, job_feed_len - job_feed_pos);
                if (n2 > 0) { job_feed_pos += n2; busy = 1; }
                else if (errno != EAGAIN) job_feed_pos = job_feed_len;
            }
            if (job_feed_pos >= job_feed_len) { free(job_feed); job_feed = 0; close(job_in); job_in = -1; }
        }
        for (int i = 0; i < job_n; i++) {               /* who has ended */
            int st;
            if (job_pids[i] <= 0) continue;
            if (waitpid(job_pids[i], &st, WNOHANG) == job_pids[i]) {
                if (i == job_n - 1) last_status = WEXITSTATUS(st);
                job_pids[i] = 0;
            } else alive++;
        }
        if (!alive && job_out < 0 && job_err < 0) break;
        if (!alive && !busy) {                          /* all ended: take what is left, then stop */
            if (job_out >= 0) { close(job_out); job_out = -1; }
            if (job_err >= 0) { close(job_err); job_err = -1; }
            break;
        }
        if (job_in >= 0 && job_keyboard) {
            struct termios t;
            job_echo = tcgetattr(job_in, &t) < 0 || (t.c_lflag & ECHO);
            job_screen(c_term_raw(job_in));
            if (screen && (n2 = c_term_take(screen, buf, sizeof(buf))) > 0) { write(job_in, buf, n2); busy = 1; }
        }
        while (c_event(&e, busy ? 0 : 15)) {
            if (e.type == EV_CLOSE) { job_stop(); exit(0); }
            if (e.type == EV_RESIZE) { c_window_resize(&win, e.x, e.y); job_winsize(); }
            busy = 1;
            if (screen) { c_term_event(screen, &e, MARGIN, MARGIN); continue; }
            if (e.type == EV_KEY) job_key(e.key, e.mods);
            if (e.type == EV_WHEEL) scroll += e.wheel * 3;
        }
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
    else if (!strcmp(argv_[0], "ps")) b_ps();
    else if (!strcmp(argv_[0], "hardware") || !strcmp(argv_[0], "lsdev")) {   /* the device manager */
        static CHwDevice list[64];
        static const char *state[] = {"", "runs", "partly", "ready", "PROBLEM", "blocked", "no driver", "-"};
        static const char *kinds[] = {"", "graphics", "network", "wifi", "usb", "input", "disk", "sound", "bluetooth", "camera", "other", "system"};
        int n = c_hardware(list, 64), all = argc_ > 1 && !strcmp(argv_[1], "all"), hidden = 0;
        if (n <= 0) { out(COL_ERROR, "hardware: the device manager did not answer"); return; }
        out(COL_YELLOW, "%-10s %-10s %-34s %s", "kind", "state", "device", "driver");
        for (int i = 0; i < n; i++) {
            CHwDevice *d = &list[i];
            if (d->kind == C_HW_SYSTEM && !all) { hidden++; continue; }
            out(d->state == C_HW_WORKS ? COL_GREEN : d->state == C_HW_NO_DRIVER || d->state == C_HW_NOT_NEEDED ? COL_TEXT : COL_YELLOW,
                "%-10s %-10s %-34.34s %s", d->kind > 0 && d->kind < 12 ? kinds[d->kind] : "?",
                d->state > 0 && d->state < 8 ? state[d->state] : "?", d->name, d->driver);
        }
        if (hidden) out(COL_TEXT, "(%d mainboard parts that need no driver -- hardware all shows them)", hidden);
        show_sensors();
    }
    else if (!strcmp(argv_[0], "sensors") || !strcmp(argv_[0], "temp") || !strcmp(argv_[0], "battery")) show_sensors();
    else if (!strcmp(argv_[0], "brightness")) b_brightness();
    else if (!strcmp(argv_[0], "devices")) {         /* keyboards and mice that may type and click */
        char t[1200];
        int what = argc_ < 2 ? 0 : !strcmp(argv_[1], "off") ? 3 : !strcmp(argv_[1], "usual") ? 4
                 : !strcmp(argv_[1], "on") || !strcmp(argv_[1], "strict") ? 5 : !strcmp(argv_[1], "forget") ? 6 : -1;
        if (what < 0) { out(COL_ERROR, "devices: on | off | usual | forget"); return; }
        if (what && !in_sudo) { out(COL_ERROR, "devices %s changes a safety setting -- use sudo devices %s", argv_[1], argv_[1]); return; }
        if (c_devices(what, t, sizeof(t)) < 0) { out(COL_ERROR, "devices: not allowed"); return; }
        if (what) { out(COL_GREEN, "Done."); return; }
        {
            char *l = strchr(t, '\n');
            int mode = atoi(t);
            out(COL_YELLOW, "Check new keyboards and mice: %s", mode == 0 ? "off (every one works at once)"
                : mode == 2 ? "on (only the remembered ones work; a new one must show a code)"
                : "usual (the ones there at start work; one plugged in later must show a code)");
            if (l && l[1]) { out(COL_TEXT, "Remembered:"); out_lines(l + 1); }
            else out(COL_DIM, "Nothing remembered yet.");
            out(COL_DIM, "sudo devices on | off | usual | forget");
        }
    }
    else if (!strcmp(argv_[0], "kill")) {           /* kill 7  or  kill pagebird */
        CProcess l[64];
        int n = c_processes(l, 64), by_number = argc_ > 1 && isdigit((unsigned char)argv_[1][0]), found = 0;
        if (argc_ < 2) { out(COL_ERROR, "kill: which program? e.g. kill pagebird or kill 7 (ps shows them)"); return; }
        for (int i = 0; i < n; i++) {
            const char *nm = l[i].name;
            int sys = !strcmp(nm, "desktop") || !strcmp(nm, "taskbar") || !strcmp(nm, "setup");
            if (by_number ? l[i].pid != atoi(argv_[1]) : strcasecmp(nm, argv_[1]) != 0) continue;
            found++;
            if (l[i].pid == getpid()) { out(COL_ERROR, "kill: that is this terminal -- type exit instead"); continue; }
            if (sys && !in_sudo) { out(COL_ERROR, "kill: %s is part of the system -- use sudo kill %s", nm, argv_[1]); continue; }
            if (c_kill(l[i].pid) < 0) out(COL_ERROR, "kill: %s (%d) could not be ended", nm, l[i].pid);
            else out(COL_GREEN, "%s (%d) ended", nm, l[i].pid);
        }
        if (!found) out(COL_ERROR, "kill: no program called %s is running (ps shows them)", argv_[1]);
    } else if (!strcmp(argv_[0], "start") || !strcmp(argv_[0], "open")) b_start();
    else if (!strcmp(argv_[0], "info")) b_info();
    else if (!strcmp(argv_[0], "uname")) b_uname();
    else if (!strcmp(argv_[0], "version") || !strcmp(argv_[0], "ver")) {
        CSysInfo i;
        c_sysinfo(&i);
        out(COL_FOLDER, "Colibri OS %s", i.version);
        out(COL_DIM, "release . big . medium . small change -- the first number becomes 1 with the first real version");
    }
    else if (!strcmp(argv_[0], "find")) b_find();
    else if (!strcmp(argv_[0], "du")) b_du();
    else if (!strcmp(argv_[0], "df")) b_df();
    else if (!strcmp(argv_[0], "free")) b_free();
    else if (!strcmp(argv_[0], "uptime")) b_uptime();
    else if (!strcmp(argv_[0], "history")) b_history();
    else if (!strcmp(argv_[0], "env") || !strcmp(argv_[0], "printenv")) b_env();
    else if (!strcmp(argv_[0], "export") || !strcmp(argv_[0], "set")) b_export(0);
    else if (!strcmp(argv_[0], "unset")) b_export(1);
    else if (!strcmp(argv_[0], "top")) b_top();
    else if (!strcmp(argv_[0], "time") || !strcmp(argv_[0], "date")) {
        char t[64];
        time_t j = time(0);
        strftime(t, sizeof(t), "%A, %B %d, %Y  %H:%M:%S", localtime(&j));
        out(COL_TEXT, "%s", t);
    } else if (!strcmp(argv_[0], "clear") || !strcmp(argv_[0], "cls")) {
        for (int i = 0; i < count; i++) free(lines[i].t);
        count = 0;
    } else if (!strcmp(argv_[0], "help") || !strcmp(argv_[0], "?")) b_help();
    else if (!strcmp(argv_[0], "exit")) exit(0);
    else if (!strcmp(argv_[0], "sudo")) sudo_start(raw);
    else if (!strcmp(argv_[0], "settings") || !strcmp(argv_[0], "defaults")) b_settings();
    else if (!strcmp(argv_[0], "glass")) b_glass();
    else if (!strcmp(argv_[0], "gpu")) b_gpu();
    else if (!strcmp(argv_[0], "disks") || !strcmp(argv_[0], "disk")) b_disks();
    else if (!strcmp(argv_[0], "wifi") || !strcmp(argv_[0], "wlan")) b_wifi();
    else if (!strcmp(argv_[0], "accent")) b_accent();
    else if (!strcmp(argv_[0], "ip") || !strcmp(argv_[0], "ifconfig") || !strcmp(argv_[0], "net")) b_ip();
    else if (!strcmp(argv_[0], "ping")) b_ping();
    else if (!strcmp(argv_[0], "traceroute") || !strcmp(argv_[0], "tracert")) b_traceroute();
    else if (!strcmp(argv_[0], "cores")) b_cores();
    else if (!strcmp(argv_[0], "gamemode")) b_gamemode();
    else if (!strcmp(argv_[0], "runtimes")) b_runtimes();
    else if (!strcmp(argv_[0], "reset-pc")) b_reset_pc();
    else if (!strcmp(argv_[0], "update")) b_update();
    else if (!strcmp(argv_[0], "nslookup") || !strcmp(argv_[0], "host")) b_nslookup();
    else if (!strcmp(argv_[0], "curl") || !strcmp(argv_[0], "wget")) b_curl();
    else if (!strcmp(argv_[0], "hollywood")) {
        hollywood = 1;
        hw_seed = (unsigned)c_millis();
        out(COL_GREEN, "hollywood: hacking ... (press any key to stop)");
    }
    else if (!strcmp(argv_[0], "poweroff") || !strcmp(argv_[0], "shutdown") || !strcmp(argv_[0], "crash") ||
             !strcmp(argv_[0], "reboot"))
        out(COL_ERROR, "%s needs the password: sudo %s", argv_[0], argv_[0]);
    else {
        /* an app name on its own? */
        char p[300], d[300];
        snprintf(d, sizeof(d), "/apps/%s", argv_[0]);
        if (c_app_program(d, p, sizeof(p))) { argv_[1] = argv_[0]; argc_ = 2; b_start(); }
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

static void run_one(char *line) {
    char buf[1024], *stages[6], *redir = 0, *p;
    int ns = 0, append = 0, k = 0, quote = 0;
    /* $NAME and ${NAME} */
    for (p = line; *p && k < (int)sizeof(buf) - 1; p++) {
        if (*p == '$' && (isalpha((unsigned char)p[1]) || p[1] == '_' || p[1] == '{')) {
            char name[32];
            int n = 0, brace = p[1] == '{';
            const char *q = p + 1 + brace, *v;
            while ((isalnum((unsigned char)*q) || *q == '_') && n < 31) name[n++] = *q++;
            name[n] = 0;
            if (brace && *q == '}') q++;
            v = var_get(name);
            if (v) for (; *v && k < (int)sizeof(buf) - 1; v++) buf[k++] = *v;
            p = (char *)q - 1;
        } else buf[k++] = *p;
    }
    buf[k] = 0;
    p = buf;
    while (*p == ' ') p++;
    last_status = 0;
    if (!*p) return;
    if (!strncmp(p, "sudo", 4) && (p[4] == ' ' || !p[4]) && !sudo_program(p)) { run(p); return; }   /* built-in sudo runs the rest itself */
    /* split at | (not inside "quotes"), find > in the last part */
    stages[ns++] = p;
    for (char *c = p; *c; c++) {
        if (*c == '"') quote = !quote;
        else if (!quote && *c == '|' && ns < 6) { *c = 0; stages[ns++] = c + 1; }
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
    "accent", "battery", "brightness", "cat", "cd", "clear", "cores", "cp", "gamemode", "curl", "date", "devices", "df", "disk", "disks", "du", "echo", "env", "exit", "export",
    "find", "free", "glass", "gpu", "grep", "hardware", "sensors", "head", "help", "history", "hollywood", "info", "ip", "kill",
    "ls", "mkdir", "mv", "nslookup", "open", "ping", "ps", "pwd", "reset-pc", "rm", "rmdir", "runtimes", "settings", "sort", "start", "sudo",
    "tail", "top", "touch", "traceroute", "tree", "uname", "unset", "update", "uptime", "version", "wc", "wget", "whoami", "wifi", 0};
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
    else if (pw_mode == PW_RESET) snprintf(prompt, sizeof(prompt), "Type RESET to erase everything of yours: ");
    else if (pw_mode == PW_WIFI) snprintf(prompt, sizeof(prompt), "WiFi password for %s: ", wifi_name);
    else if (job_running) plain(job_part[job_plen[1] > 0], prompt, sizeof(prompt));   /* what the program asks */
    else snprintf(prompt, sizeof(prompt), "%s $ ", cwd);
    pl = c_utf8_count(prompt, -1);
    el = c_utf8_count(input, -1);
    input_rows = (pl + el) / cols + 1;

    c_fill(&win, 0, 0, win.w, win.h, bg);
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
        if ((pw_mode && pw_mode != PW_CONFIRM && pw_mode != PW_RESET) || (job_running && !job_echo)) {   /* never show the password itself */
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
        if (c_event(&e, hollywood ? 70 : top_on || gpu_on ? 250 : 530)) {
            if (e.type == EV_CLOSE) return 0;
            if (e.type == EV_RESIZE) c_window_resize(&win, e.x, e.y);
            if (e.type == EV_KEY && hollywood) { hollywood = 0; out(COL_DIM, "hollywood: stopped"); scroll = 0; }
            else if (e.type == EV_KEY && top_on) { top_on = 0; scroll = 0; }
            else if (e.type == EV_KEY) key(e.key, e.mods);
            if (e.type == EV_WHEEL) scroll += e.wheel * 3;
            if (e.type == EV_MENU && !pw_mode) {
                if (e.x == 1) c_spawn_app("terminal", cwd);
                else if (e.x == 2) { for (int i = 0; i < count; i++) free(lines[i].t); count = 0; }
                else if (e.x == 3) { argv_[0] = "help"; argc_ = 1; b_help(); }
            }
        }
        if (hollywood) { hollywood_step(); scroll = 0; }
        if (gpu_on) gpu_step();
        if (top_on && c_millis() >= top_next) { top_step(); top_next = c_millis() + 1000; }
        draw();
        c_present(&win);
    }
}
