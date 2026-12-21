/* sh -- a small shell: reads a line, starts the commands (from Colibri Lite). For signing in
   from another computer (sshd) and "sh -c ..."; the Terminal has its own, with more built in.

   What it understands:
     ls -l | grep txt | wc        commands joined by pipes (up to 8)
     cat a > b    cat a >> b      output into a file (new / appended)
     sort < list                  input from a file
     make ; ls    make && ls      one after the other / only if the first worked
     a || b                       b only if a failed
     "with spaces"  'as is'  \x  quotes and escapes
     $?  $HOME  $USER  $PWD       a few variables
     # comment
   Built in (they change the shell itself): cd, exit, help, history, clear.
   sh FILE runs a script: its lines one after the other.
   Everything else is a program in /system/bin (or a path with a /). */
#include "common.h"
#include <fcntl.h>
#include <sys/wait.h>
#include <dirent.h>

#define MAX_WORDS 64
#define MAX_STAGES 8

static int last_status;
static char history[32][256];
static int history_n;

/* --- Reading a line -------------------------------------------------------- */
static int read_line(char *buf, int max) {
    int n = 0;
    while (n < max - 1) {
        char c;
        int r = (int)read(0, &c, 1);
        if (r <= 0) return n ? n : -1;              /* the end of the input */
        if (c == '\n') break;
        buf[n++] = c;
    }
    buf[n] = 0;
    return n;
}

/* --- Splitting into words -------------------------------------------------- */
/* Operators come out as words of their own, marked with a leading \001 so that
   a quoted "|" stays a plain word. */
static const char *var_value(const char *name, int len, char *tmp, int max) {
    if (len == 1 && name[0] == '?') { snprintf(tmp, max, "%d", last_status); return tmp; }
    if (len == 4 && !strncmp(name, "HOME", 4)) return "/documents";
    if (len == 4 && !strncmp(name, "USER", 4)) { if (c_whoami(tmp, max)) snprintf(tmp, max, "nobody"); return tmp; }
    if (len == 3 && !strncmp(name, "PWD", 3)) return getcwd(tmp, max) ? tmp : "/";
    if (len == 4 && !strncmp(name, "PATH", 4)) return "/system/bin";
    if (len == 5 && !strncmp(name, "SHELL", 5)) return "/system/bin/sh";
    return "";
}

static int split(const char *s, char *store, int store_max, char **words) {
    int n = 0, k = 0;
    while (*s && n < MAX_WORDS - 1) {
        int in_word = 0, quote = 0;
        while (*s == ' ' || *s == '\t') s++;
        if (!*s || *s == '#') break;
        if (s[0] == '2' && s[1] == '>') {               /* 2>&1 (errors where the output goes), 2> file */
            int both = s[2] == '&' && s[3] == '1';
            words[n++] = store + k;
            store[k++] = '\001';
            memcpy(store + k, both ? "2>&1" : "2>", both ? 4 : 2);
            k += both ? 4 : 2;
            store[k++] = 0;
            s += both ? 4 : 2;
            continue;
        }
        if (strchr("|;&<>", *s)) {                      /* an operator */
            words[n++] = store + k;
            store[k++] = '\001';
            store[k++] = *s;
            if ((s[0] == '|' && s[1] == '|') || (s[0] == '&' && s[1] == '&') || (s[0] == '>' && s[1] == '>')) store[k++] = *++s;
            store[k++] = 0;
            s++;
            continue;
        }
        words[n++] = store + k;
        while (*s && k < store_max - 64) {
            if (quote) {
                if (*s == quote) { quote = 0; s++; continue; }
                if (quote == '"' && *s == '$') goto var;
                store[k++] = *s++;
                continue;
            }
            if (*s == ' ' || *s == '\t' || strchr("|;&<>", *s)) break;
            if (*s == '"' || *s == '\'') { quote = *s++; in_word = 1; continue; }
            if (*s == '\\' && s[1]) { store[k++] = s[1]; s += 2; continue; }
            if (*s == '$') {
            var: {
                    char tmp[256];
                    const char *v;
                    int len = 0;
                    s++;
                    if (*s == '?') { store[k++] = '\002'; s++; continue; }   /* $?: filled in just before its command runs */
                    while ((s[len] >= 'A' && s[len] <= 'Z') || (s[len] >= 'a' && s[len] <= 'z') || s[len] == '_') len++;
                    if (!len) { store[k++] = '$'; continue; }
                    v = var_value(s, len, tmp, sizeof(tmp));
                    s += len;
                    while (*v && k < store_max - 64) store[k++] = *v++;
                    continue;
                }
            }
            if (*s == '~' && !in_word && (s[1] == '/' || !s[1] || s[1] == ' ')) {
                const char *h = "/documents";
                while (*h) store[k++] = *h++;
                s++;
                in_word = 1;
                continue;
            }
            store[k++] = *s++;
            in_word = 1;
        }
        if (quote) { fail("a quote is not closed"); return -1; }
        store[k++] = 0;
    }
    words[n] = 0;
    return n;
}

static int is_op(const char *w, const char *op) { return w && w[0] == '\001' && !strcmp(w + 1, op); }
static int any_op(const char *w) { return w && w[0] == '\001'; }

/* --- Finding and starting commands ----------------------------------------- */
static int find_command(const char *name, char *path, int max) {
    struct stat st;
    if (!strchr(name, '/')) return c_find_command(name, path, max);    /* /system/bin, the runtimes (python3 ...) */
    full_path(name, path, max);
    return stat(path, &st) == 0 && !S_ISDIR(st.st_mode);
}

/* One pipeline, taken apart: the commands with their words, and where its input and output go */
typedef struct {
    char *argv[MAX_STAGES][MAX_WORDS];
    int argc[MAX_STAGES], stages;
    int in_fd, out_fd, opened_in, opened_out;
    int merge[MAX_STAGES], err_fd[MAX_STAGES];          /* 2>&1, 2> file: per command of the line (-1: the screen) */
} Pipeline;

/* Split words[0..count) at | and open the files of < > >>. 0 = run it, -1 = stop (*status says why) */
static int parse_pipeline(char **w, int count, Pipeline *pl, int *status) {
    int i;
    for (i = 0; i < count; i++) {
        if (is_op(w[i], "|")) {
            if (!pl->argc[pl->stages]) { fail("nothing before |"); *status = 2; return -1; }
            if (++pl->stages >= MAX_STAGES) { fail("at most %d commands in a row", MAX_STAGES); *status = 2; return -1; }
            continue;
        }
        if (is_op(w[i], "2>&1")) { pl->merge[pl->stages] = 1; continue; }
        if (is_op(w[i], "2>")) {
            char p[300];
            if (i + 1 >= count || any_op(w[i + 1])) { fail("a file name is missing after 2>"); *status = 2; return -1; }
            full_path(w[++i], p, sizeof(p));
            if (pl->err_fd[pl->stages] >= 0) close(pl->err_fd[pl->stages]);
            pl->err_fd[pl->stages] = open(p, O_WRONLY | O_CREAT | O_TRUNC);
            if (pl->err_fd[pl->stages] < 0) { fail("%s: cannot write there", w[i]); *status = 1; return -1; }
            continue;
        }
        if (is_op(w[i], ">") || is_op(w[i], ">>") || is_op(w[i], "<")) {
            char p[300];
            int out = w[i][1] == '>';
            if (i + 1 >= count || any_op(w[i + 1])) { fail("a file name is missing after %s", w[i] + 1); *status = 2; return -1; }
            full_path(w[++i], p, sizeof(p));
            if (out) {
                if (pl->opened_out >= 0) close(pl->opened_out);
                pl->opened_out = open(p, O_WRONLY | O_CREAT | (w[i - 1][2] == '>' ? O_APPEND : O_TRUNC));
                if (pl->opened_out < 0) { fail("%s: cannot write there", w[i]); *status = 1; return -1; }
                pl->out_fd = pl->opened_out;
            } else {
                if (pl->opened_in >= 0) close(pl->opened_in);
                pl->opened_in = open(p, O_RDONLY);
                if (pl->opened_in < 0) { fail_missing(w[i]); *status = 1; return -1; }
                pl->in_fd = pl->opened_in;
            }
            continue;
        }
        if (any_op(w[i])) { fail("%s is not allowed here", w[i] + 1); *status = 2; return -1; }
        if (pl->argc[pl->stages] < MAX_WORDS - 1) pl->argv[pl->stages][pl->argc[pl->stages]++] = w[i];
    }
    if (!pl->argc[pl->stages]) { if (pl->stages) { fail("nothing after |"); *status = 2; } return -1; }
    pl->stages++;
    return 0;
}

/* Built-ins run in the shell, without a child to inherit the redirection.
   A history line is at most 255 bytes plus its number and padding. */
static int builtin_print(int fd, const char *fmt, ...) {
    char text[320];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    if (n < 0 || n >= (int)sizeof(text)) return 1;
    for (int at = 0; at < n; ) {
        ssize_t wrote = write(fd, text + at, n - at);
        if (wrote <= 0) return 1;
        at += (int)wrote;
    }
    return 0;
}

/* help: the built-in commands and the programs in /system/bin */
static int show_help(int fd) {
    int status = 0;
    DIR *d = opendir("/system/bin");
    struct dirent *e;
    int col = 0;
    status |= builtin_print(fd, "\033[1mColibri\033[0m -- built in: cd, exit, clear, history, help\n");
    status |= builtin_print(fd, "Programs in /system/bin:\n");
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        status |= builtin_print(fd, "  %-12s", e->d_name);
        if (++col % 6 == 0) status |= builtin_print(fd, "\n");
    }
    if (col % 6) status |= builtin_print(fd, "\n");
    if (d) closedir(d);
    status |= builtin_print(fd, "Joined:  a | b   a > file   a >> file   a < file   a ; b   a && b   a || b\n");
    return status;
}

/* built in: only alone (they change the shell itself). 1 = it was one of them */
static int run_builtin(Pipeline *pl, int *status) {
    char **a = pl->argv[0];
    int argc = pl->argc[0];
    pl->argv[0][argc] = 0;
    if (!strcmp(a[0], "cd")) {
        char p[300];
        full_path(argc > 1 ? a[1] : "~", p, sizeof(p));
        if (chdir(p) < 0) { fail_missing(argc > 1 ? a[1] : "~"); *status = 1; }
        return 1;
    }
    if (!strcmp(a[0], "exit")) exit(argc > 1 ? atoi(a[1]) : last_status);
    if (!strcmp(a[0], "clear")) { *status = builtin_print(pl->out_fd, "\033[2J\033[H"); return 1; }
    if (!strcmp(a[0], "history")) {
        int total = history_n < 32 ? history_n : 32;
        for (int i = 0; i < total; i++) *status |= builtin_print(pl->out_fd, "%4d  %s\n", history_n - total + i + 1, history[(history_n - total + i) % 32]);
        return 1;
    }
    if (!strcmp(a[0], "help")) { *status = show_help(pl->out_fd); return 1; }
    return 0;
}

/* Start the commands, joined by pipes, and wait for all of them. -> the status of the last */
static int start_pipeline(Pipeline *pl) {
    int mid[MAX_STAGES][2], pids[MAX_STAGES] = {0}, prev = pl->in_fd, broken = 0, status = 0, stages = pl->stages, i;
    char path[300];
    for (i = 0; i < stages; i++) {
        pl->argv[i][pl->argc[i]] = 0;
        if (!find_command(pl->argv[i][0], path, sizeof(path))) {
            fail("%s: command not found (help lists them)", pl->argv[i][0]);
            return 127;
        }
    }
    for (i = 0; i < stages; i++) {
        CSpawn sp;
        int next_in = -1;
        memset(&sp, 0, sizeof(sp));
        find_command(pl->argv[i][0], path, sizeof(path));
        if (i < stages - 1) {
            if (pipe(mid[i]) < 0) { fail("no pipe left"); stages = i; broken = 1; break; }      /* (those before it see the end of their pipe) */
            sp.fd_out = mid[i][1];
            next_in = mid[i][0];
        } else sp.fd_out = pl->out_fd;
        sp.path = path;
        sp.argv = (const char *const *)pl->argv[i];
        sp.argc = pl->argc[i];
        sp.fd_in = prev;
        sp.fd_err = pl->merge[i] ? sp.fd_out : pl->err_fd[i] >= 0 ? pl->err_fd[i] : 2;
        sp.flags = C_SPAWN_SUDO;
        pids[i] = c_spawn_ex(&sp);
        if (pids[i] < 0) {
            fail("%s: could not start", pl->argv[i][0]);
            pids[i] = 0;
        }
        if (i < stages - 1) close(mid[i][1]);      /* the writer is the program's now */
        if (prev != pl->in_fd) close(prev);
        prev = next_in;
    }
    if (prev >= 0 && prev != pl->in_fd) close(prev);
    for (i = 0; i < stages; i++) {
        int st = 0;
        if (pids[i] > 0 && waitpid(pids[i], &st, 0) == pids[i]) status = (st >> 8) & 255;
        else if (!pids[i]) status = 126;
    }
    if (broken) status = 1;                        /* (so "a | b && c" does not run c) */
    return status;
}

/* One pipeline: words[from..to) without ; && || -- returns its status */
static int run_pipeline(char **w, int count) {
    Pipeline pl;
    int status = 0;
    memset(&pl, 0, sizeof(pl));
    pl.in_fd = 0;
    pl.out_fd = 1;
    pl.opened_in = pl.opened_out = -1;
    for (int i = 0; i < MAX_STAGES; i++) pl.err_fd[i] = -1;
    if (parse_pipeline(w, count, &pl, &status) == 0 && !(pl.stages == 1 && run_builtin(&pl, &status)))
        status = start_pipeline(&pl);
    if (pl.opened_in >= 0) close(pl.opened_in);
    if (pl.opened_out >= 0) close(pl.opened_out);
    for (int i = 0; i < MAX_STAGES; i++) if (pl.err_fd[i] >= 0) close(pl.err_fd[i]);
    return status;
}

/* $? stands as \002 until here: the status of the command just before, not of the line before */
static void fill_status(char **w, int count, char *buf, int max) {
    int k = 0;
    for (int i = 0; i < count; i++) {
        char *from = w[i];
        if (!strchr(from, '\002')) continue;
        w[i] = buf + k;
        for (; *from && k < max - 8; from++) {
            if (*from == '\002') k += snprintf(buf + k, (size_t)(max - k), "%d", last_status);
            else buf[k++] = *from;
        }
        buf[k++] = 0;
    }
}

/* a whole line: pipelines joined by ; && || */
static void run_line(char *line) {
    static char store[4096], filled[4096];
    char *w[MAX_WORDS];
    int n = split(line, store, sizeof(store), w), start = 0, i, skip = 0;
    if (n <= 0) return;
    for (i = 0; i <= n; i++) {
        if (i < n && !is_op(w[i], ";") && !is_op(w[i], "&&") && !is_op(w[i], "||")) continue;
        if (!skip && i > start) {
            fill_status(w + start, i - start, filled, sizeof(filled));
            last_status = run_pipeline(w + start, i - start);
        }
        if (i < n) {
            if (is_op(w[i], "&&")) skip = last_status != 0;
            else if (is_op(w[i], "||")) skip = last_status == 0;
            else skip = 0;
        }
        start = i + 1;
    }
}

static void prompt(void) {
    char user[40], cwd[256];
    if (c_whoami(user, sizeof(user))) snprintf(user, sizeof(user), "root");
    if (!getcwd(cwd, sizeof(cwd))) snprintf(cwd, sizeof(cwd), "/");
    {   /* your own documents folder shows as ~ */
        char home[96];
        int n = snprintf(home, sizeof(home), "/users/%s/documents", user);
        if (!strncmp(cwd, home, n) && (cwd[n] == '/' || !cwd[n])) { cwd[0] = '~'; memmove(cwd + 1, cwd + n, strlen(cwd + n) + 1); }
    }
    printf("\033[96m%s\033[0m@colibri:\033[94m%s\033[0m%s ", user, cwd, have_sudo() ? "#" : "$");
    fflush(stdout);
}

int main(int argc, char **argv) {
    char line[512];
    cmd_start(argc, argv);
    if (argc > 2 && !strcmp(argv[1], "-c")) { run_line(argv[2]); return last_status; }
    if (argc > 1 && argv[1][0] != '-') {                /* sh FILE: run the script, line by line */
        FILE *f = fopen(argv[1], "r");
        if (!f) { fail_missing(argv[1]); return 127; }
        while (fgets(line, sizeof(line), f)) {
            size_t l = strlen(line);
            while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
            if (line[0] == '#' && line[1] == '!') continue;     /* (#!/bin/sh) */
            run_line(line);
            fflush(stdout);
        }
        fclose(f);
        return last_status;
    }
    chdir("/documents");
    for (;;) {
        prompt();
        if (read_line(line, sizeof(line)) < 0) { printf("\n"); return last_status; }
        if (line[0]) {
            snprintf(history[history_n % 32], sizeof(history[0]), "%s", line);
            history_n++;
        }
        run_line(line);
        fflush(stdout);
    }
}
