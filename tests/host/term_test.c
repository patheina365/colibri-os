/* The terminal of the Terminal and the SSH app (sdk/lib/term.c), on the Mac: the line being typed
   (arrows, history, Ctrl keys, UTF-8, passwords) and the screen that programs draw on with control codes.
   clang -I tests/host -DTIOC_COLIBRI_TTY=0x5490 tests/host/term_test.c sdk/lib/term.c sdk/lib/utf8.c -Wl,-undefined,dynamic_lookup && /tmp/term */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "colibri.h"
#include "check.h"

CTheme c_theme;
uint64_t c_millis(void) { return 0; }
static char screen[4096];
static int screen_n;
static void shown(void *who, const char *t, int n) { (void)who; if (screen_n + n < (int)sizeof(screen)) { memcpy(screen + screen_n, t, (size_t)n); screen_n += n; } }

static int type(CLineEdit *e, const char *keys, int visible) {     /* -> what the last key gave */
    int r = C_LINE_MORE;
    for (const unsigned char *k = (const unsigned char *)keys; *k; k++) r = c_line_type(e, *k, visible, shown, 0);
    return r;
}
static const char *line(CLineEdit *e) { static char t[1100]; memcpy(t, e->line, (size_t)e->n); t[e->n] = 0; return t; }

static void line_edit(void) {
    CLineEdit e;
    memset(&e, 0, sizeof(e));
    must_int("typing: not ready yet", type(&e, "hello", 1), C_LINE_MORE);
    must_int("Enter: the line is ready", type(&e, "\r", 1), C_LINE_READY);
    must_str("... with its new line", line(&e), "hello\n");
    type(&e, "wrld", 1);
    type(&e, "\033[D\033[D\033[D", 1);                 /* three to the left */
    type(&e, "o", 1);
    must_int("an arrow left, then typing: put in there", type(&e, "\r", 1), C_LINE_READY);
    must_str("... \"world\"", line(&e), "world\n");
    type(&e, "abc\x7f\x7f" "x\r", 1);
    must_str("Backspace takes letters away", line(&e), "ax\n");
    type(&e, "middle\x01" ">> \x05 <<\r", 1);
    must_str("Ctrl+A goes to the start, Ctrl+E to the end", line(&e), ">> middle <<\n");
    type(&e, "gone\x15" "new\r", 1);
    must_str("Ctrl+U empties the line", line(&e), "new\n");
    type(&e, "\033[A\r", 1);
    must_str("arrow up: the line before", line(&e), "new\n");
    type(&e, "\033[A\033[A\033[A\r", 1);
    must_str("arrow up three times: three lines back (new, >> middle <<, ax)", line(&e), "ax\n");
    type(&e, "\033[A\033[A\033[B\r", 1);
    must_str("up, up, down", line(&e), "ax\n");
    type(&e, "Gr\xC3\xBC\xC3\x9F" "\x7f" "e\r", 1);
    must_str("Backspace takes a whole letter (UTF-8: two bytes)", line(&e), "Gr\xC3\xBC" "e\n");
    type(&e, "\xC3\xA4" "b\033[D\033[D" "X\r", 1);
    must_str("arrows go over whole letters", line(&e), "X\xC3\xA4" "b\n");
    type(&e, "abc\033[H\033[3~\r", 1);
    must_str("Home, then Delete", line(&e), "bc\n");
    type(&e, "abc\033[H\033[F!\r", 1);
    must_str("Home, then End", line(&e), "abc!\n");
    must_int("Ctrl+C stops the line", type(&e, "half\x03", 1), C_LINE_STOP);
    must_int("Ctrl+D on an empty line: the end", type(&e, "\x04", 1), C_LINE_END);
    must_int("Ctrl+D with text: nothing happens", type(&e, "x\x04", 1), C_LINE_MORE);
    type(&e, "\x15", 1);
    screen_n = 0;
    must_int("a password", type(&e, "secret\r", 0), C_LINE_READY);
    must_str("... comes through", line(&e), "secret\n");
    must_int("... but nothing of it is shown", screen_n, 0);
    type(&e, "\033[A\r", 1);
    must("... and it is not in the history", strcmp(line(&e), "secret\n") != 0);
    memset(&e, 0, sizeof(e));
    for (int i = 0; i < 2000; i++) c_line_type(&e, 'x', 1, shown, 0);
    must("a very long line stops at its room", e.n <= (int)sizeof(e.line) - 2);
    type(&e, "\r", 1);
    for (int i = 0; i < C_LINE_PAST + 5; i++) { char t[16]; snprintf(t, sizeof(t), "cmd%d\r", i); type(&e, t, 1); }
    type(&e, "\033[A\r", 1);
    { char want[16]; snprintf(want, sizeof(want), "cmd%d\n", C_LINE_PAST + 4); must_str("the history keeps the newest", line(&e), want); }
    type(&e, "same\r" "same\r", 1);
    type(&e, "\033[A\033[A\r", 1);
    must("the same line twice is kept once", strcmp(line(&e), "same\n") != 0);
}

/* --- the screen ------------------------------------------------------------------------------ */
static void feed(CTerm *t, const char *s) { c_term_feed(t, s, (int)strlen(s)); }
static const char *row(CTerm *t, int i) { static char out[400]; c_term_line(t, i, out, sizeof(out)); return out; }

static void screen_codes(void) {
    CTerm *t = c_term_new(20, 5);
    char w[80];
    must("a terminal of 20 x 5", t != 0);
    feed(t, "hello\r\nworld");
    must_str("line 1", row(t, 0), "hello");
    must_str("line 2", row(t, 1), "world");
    must_int("two lines of text", c_term_lines(t), 2);
    feed(t, "\033[2J\033[H");
    must_int("\\e[2J clears the screen", c_term_lines(t), 0);
    feed(t, "\033[3;5HX");
    must_str("\\e[3;5H puts the cursor at line 3, column 5", row(t, 2), "    X");
    feed(t, "\033[H" "abcdef\033[1;3H\033[K");
    must_str("\\e[K clears to the end of the line", row(t, 0), "ab");
    feed(t, "\033[2J\033[H" "12345678901234567890ABC");
    must_str("a long line wraps at the edge", row(t, 0), "12345678901234567890");
    must_str("... and goes on below", row(t, 1), "ABC");
    feed(t, "\033[2J\033[H" "a\tb");
    must_str("a tab goes to the next 8th column", row(t, 0), "a       b");
    feed(t, "\033[2J\033[H" "abc\b\bX");
    must_str("backspace moves back", row(t, 0), "aXc");
    feed(t, "\033[2J\033[H" "\033[31mred\033[0m \033[1;44mbold\033[m");
    must_str("colours do not become text", row(t, 0), "red bold");
    feed(t, "\033[2J\033[H" "Gr\xC3\xBC\xC3\x9F" "e\xF0\x9F\x90\xA6");
    must_str("UTF-8 letters", row(t, 0), "Gr\xC3\xBC\xC3\x9F" "e\xF0\x9F\x90\xA6");
    feed(t, "\033[2J\033[H" "Gr");
    c_term_feed(t, "\xC3", 1);
    c_term_feed(t, "\xBC", 1);
    must_str("a letter in two pieces", row(t, 0), "Gr\xC3\xBC");
    feed(t, "\033[2J\033[H" "x\033[5Cy\033[2Dz");
    must_str("\\e[5C right, \\e[2D left", row(t, 0), "x    zy");
    feed(t, "\033[2J\033[H");
    for (int i = 0; i < 12; i++) { snprintf(w, sizeof(w), "line %d\r\n", i); feed(t, w); }
    must_int("what scrolled off is kept above", c_term_lines(t), 12);
    must_str("the first line is still there", row(t, 0), "line 0");
    must_str("the last line", row(t, 11), "line 11");
    c_term_resize(t, 30, 8);
    must_str("after a resize the text stays", row(t, 11), "line 11");
    feed(t, "\033[?1049h" "nano screen");
    feed(t, "\033[?1049l");
    must_str("nano's own screen is gone afterwards, the text is back", row(t, 11), "line 11");
    feed(t, "\033[6n");
    {
        char back[64];
        int n = c_term_take(t, back, sizeof(back) - 1);
        back[n > 0 ? n : 0] = 0;
        must("\\e[6n: the terminal answers where the cursor is", n > 0 && back[0] == '\033' && strchr(back, 'R'));
    }
    feed(t, "\033[999;999H" "edge");
    must("a cursor far outside is kept inside", c_term_lines(t) >= 12);
    feed(t, "\033[");
    feed(t, "1;1H" "in two pieces");
    {
        int found = 0;
        for (int i = 0; i < c_term_lines(t); i++) found |= strstr(row(t, i), "in two pieces") != 0;
        must("a control code in two pieces still works", found);
    }
    c_term_free(t);
    t = c_term_new(10, 3);
    {
        char junk[3000];
        unsigned r = 3;
        for (int k = 0; k < 200; k++) {
            for (int i = 0; i < (int)sizeof(junk); i++) { r = r * 1103515245 + 12345; junk[i] = (char)(r >> 16); }
            c_term_feed(t, junk, (int)sizeof(junk));
        }
        must("600 000 random bytes do not break it", c_term_lines(t) >= 0);
    }
    c_term_free(t);
}

int main(void) {
    CHECKS_START();
    line_edit();
    screen_codes();
    return checks_done();
}
