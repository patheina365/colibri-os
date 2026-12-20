/* Colibri OS -- the shared part of the commands (see common.h) */
#include <stdarg.h>
#include <termios.h>
#include "common.h"

const char *prog = "?";
int on_screen;

void cmd_start(int argc, char **argv) {
    const char *s = argc > 0 && argv[0] ? strrchr(argv[0], '/') : 0;
    prog = s ? s + 1 : argc > 0 && argv[0] ? argv[0] : "?";
    on_screen = isatty(1);
}

void fail(const char *fmt, ...) {
    char t[600];
    va_list va;
    int n = snprintf(t, sizeof(t), "%s: ", prog);
    va_start(va, fmt);
    n += vsnprintf(t + n, sizeof(t) - n - 1, fmt, va);
    va_end(va);
    if (n > (int)sizeof(t) - 2) n = sizeof(t) - 2;
    t[n++] = '\n';
    write(2, t, n);
}

void full_path(const char *p, char *out, int max) {
    char t[600], *parts[64], cwd[256];
    int n = 0, k = 0;
    if (!p || !*p) p = ".";
    if (p[0] == '/') snprintf(t, sizeof(t), "%s", p);
    else if (p[0] == '~') snprintf(t, sizeof(t), "/documents%s", p + 1);
    else snprintf(t, sizeof(t), "%s/%s", getcwd(cwd, sizeof(cwd)) ? cwd : "/", p);
    for (char *s = strtok(t, "/"); s && n < 64; s = strtok(0, "/")) {
        if (!strcmp(s, ".")) continue;
        if (!strcmp(s, "..")) { if (n) n--; continue; }
        parts[n++] = s;
    }
    if (!n) { snprintf(out, max, "/"); return; }
    out[0] = 0;
    for (int i = 0; i < n && k < max - 2; i++) k += snprintf(out + k, max - k, "/%s", parts[i]);
}

int is_dir(const char *p) { struct stat s; return stat(p, &s) == 0 && S_ISDIR(s.st_mode); }
int exists(const char *p) { struct stat s; return stat(p, &s) == 0; }

void fail_missing(const char *name) {
    if (errno == EACCES) fail("%s: not allowed -- it belongs to another user, or to Colibri alone", name);
    else fail("%s: does not exist", name);
}

long now_s(void) { return (long)(c_millis() / 1000); }
int have_sudo(void) { return c_sudo(0, 0) == 0; }

int read_secret(const char *prompt, char *out, int max) {
    struct termios t, old;
    int n, quiet = tcgetattr(0, &old) == 0;
    if (quiet) { t = old; t.c_lflag &= ~ECHO; tcsetattr(0, TCSANOW, &t); }
    write(2, prompt, strlen(prompt));
    n = (int)read(0, out, max - 1);
    if (quiet) tcsetattr(0, TCSANOW, &old);
    write(2, "\n", 1);
    if (n <= 0) return -1;
    out[n] = 0;
    while (n && (out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = 0;
    return 0;
}

const char *why(int err) {
    switch (err) {
    case -C_EPERM: return "not allowed -- this needs sudo (or the password was wrong)";
    case -C_EEXIST: return "there is already a user with that name";
    case -C_ENOENT: return "no user with that name";
    case -C_EBUSY: return "not the one who is signed in now";
    case -C_EINVAL: return "name: letters, digits, - _ and spaces, at most 24; password: at least 4 characters";
    case -C_ENOSPC: return "no room for more users (8 at most)";
    case -C_EAGAIN: case -C_EACCES: return c_sudo_text(err);
    default: return "did not work";
    }
}

int ask_yes(const char *question) {
    char a[16];
    int n;
    const char *last = strrchr(question, '\n');
    if (last && isatty(2)) {                            /* the explaining lines yellow, the question itself plain */
        write(2, "\033[33m", 5);
        write(2, question, last + 1 - question);
        question = last + 1;
    }
    write(2, question, strlen(question));
    n = (int)read(0, a, sizeof(a) - 1);
    if (n <= 0) return 0;
    a[n] = 0;
    return (a[0] == 'y' || a[0] == 'Y' || a[0] == 'j' || a[0] == 'J') && (a[1] == '\n' || a[1] == 0 || !strncasecmp(a, "yes", 3) || !strncasecmp(a, "ja", 2));
}

void size_text(char *t, int max, long n) {
    if (n < 1024) snprintf(t, max, "%ld B", n);
    else if (n < 1048576) snprintf(t, max, "%ld.%ld KB", n / 1024, n % 1024 * 10 / 1024);
    else snprintf(t, max, "%ld.%ld MB", n / 1048576, n % 1048576 * 10 / 1048576);
}

const char *col(int which) {
    static const char *c[] = {"\033[34m", "\033[90m", "\033[32m", "\033[33m", "\033[0m"};
    return on_screen && which >= 0 && which <= C_OFF ? c[which] : "";
}

int out_failed;

void out(int color, const char *fmt, ...) {
    static const int ansi[] = {0, 90, 32, 33, 31, 34};
    char t[2048];
    va_list va;
    FILE *to = color == COL_ERROR && !on_screen ? stderr : stdout;      /* (on the screen: in order with the rest) */
    if (color == COL_ERROR) out_failed = 1;
    va_start(va, fmt);
    vsnprintf(t, sizeof(t), fmt, va);
    va_end(va);
    if (on_screen && color > 0 && color <= COL_FOLDER) fprintf(to, "\033[%dm%s\033[0m\n", ansi[color], t);
    else fprintf(to, "%s\n", t);
    fflush(to);
}

int net_resolve(const char *name, unsigned *ip) {
    CNetInfo ni;
    int r;
    if (c_net_info(&ni) == 0 && ni.state != 3) {
        fail("%s: no network (%s)", name, ni.state == 0 ? "no network card" : ni.state == 1 ? "not connected" : "still getting an address");
        return 0;
    }
    if ((r = c_dns_lookup(name, ip, 5000)) == 0) return 1;
    fail("%s: %s", name, r == -C_ENOENT ? "no such name" : "no answer from the name server");
    return 0;
}

/* one line at a time (any length up to 8 KB), without the '\n' */
static void lines_of(FILE *f, const char *name, void (*fn)(const char *, const char *)) {
    static char line[8192];
    while (fgets(line, sizeof(line), f)) {
        int l = (int)strlen(line);
        if (l && line[l - 1] == '\n') line[--l] = 0;
        fn(line, name);
    }
}

int each_line(int argc, char **argv, int first, void (*fn)(const char *, const char *)) {
    int bad = 0, any = 0;
    for (int i = first; i < argc; i++) {
        char p[512];
        FILE *f;
        if (argv[i][0] == '-' && argv[i][1]) continue;          /* options were read by the command */
        any = 1;
        full_path(argv[i], p, sizeof(p));
        if (is_dir(p)) { fail("%s is a folder", argv[i]); bad = 1; continue; }
        if (!(f = fopen(p, "r"))) { fail_missing(argv[i]); bad = 1; continue; }
        lines_of(f, argv[i], fn);
        fclose(f);
    }
    if (!any) lines_of(stdin, "-", fn);
    return bad;
}

/* A report the kernel wrote (devices, gpu, wifi ...): line by line, problems red, ready ones green */
void out_report(char *text) {
    char *line, *end;
    for (line = text; *line; line = end + 1) {
        end = strchr(line, '\n');
        if (end) *end = 0;
        out(strstr(line, "not ") || strstr(line, "No ") || strstr(line, "stopped") ? COL_ERROR :
            strstr(line, "ready") || strstr(line, "connected --") ? COL_GREEN : COL_TEXT, "%s", line);
        if (!end) break;
    }
}

/* The temperature, battery and fan sensors (hardware, sensors) */
void out_sensors(void) {
    CHwSensor l[8];
    int n = c_sensors(l, 8);
    if (n <= 0) { out(COL_DIM, "No sensors known on this PC yet (temperature: AMD Ryzen and Intel Core)."); return; }
    out(COL_YELLOW, "%-12s %-10s %s", "sensor", "value", "device");
    for (int i = 0; i < n; i++) {
        char v[24];
        int col = COL_GREEN;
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
