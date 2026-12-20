/* Colibri OS -- what all commands in /system/bin share.

   Every command is its own small program, like on Linux: the Terminal (or
   any program) starts it with c_spawn_ex. It reads from 0 (stdin), writes
   to 1 (stdout) and its errors to 2 (stderr). When 1 is the Terminal window
   (isatty), commands may colour their output; into a pipe or a file they
   write plain text, one thing per line. */
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include <colibri.h>

extern const char *prog;                /* the command's name, for messages: set by cmd_start */
extern int on_screen;                   /* stdout is the Terminal window */

void cmd_start(int argc, char **argv);  /* first thing in main */
void fail(const char *fmt, ...);        /* "prog: ..." on stderr */
void fail_missing(const char *name);    /* "name: does not exist" -- or "someone else's" (errno EACCES) */
void full_path(const char *p, char *out, int max);   /* absolute, . and .. worked out */
int is_dir(const char *p);
int exists(const char *p);
long now_s(void);                       /* seconds since the start (never jumps) */
int have_sudo(void);                    /* this command runs with sudo */
int ask_yes(const char *question);      /* question on stderr, answer from stdin: 1 = yes */
int read_secret(const char *prompt, char *out, int max);   /* a password: the typing is not shown. 0 = ok */
const char *why(int err);               /* a kernel answer (-C_E...) in words */
void size_text(char *t, int max, long n);
/* colours (only when on_screen): folder, dim, ok, warn, off */
const char *col(int which);
enum { C_FOLDER, C_DIM, C_OK, C_WARN, C_OFF };

/* Reports (the commands that came from the Terminal: wifi, ip, gpu ...): a line (or more, with '\n')
   in a colour on the screen, plain text into a pipe; COL_ERROR goes to stderr */
enum { COL_TEXT, COL_DIM, COL_GREEN, COL_YELLOW, COL_ERROR, COL_FOLDER };
void out(int color, const char *fmt, ...);
extern int out_failed;                  /* something went to COL_ERROR: the exit status */
void out_report(char *text);            /* a report of the kernel's, line by line: problems red, "ready" green */
void out_sensors(void);                 /* the temperature, battery and fan sensors */
int net_resolve(const char *name, unsigned *ip);       /* a name (or address) -> ip; says why not. 1 = ok */

/* Text commands: every line of the files given (or of stdin when none) to fn.
   Returns 1 if a file could not be read. */
int each_line(int argc, char **argv, int first, void (*fn)(const char *line, const char *file));
