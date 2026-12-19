/* Colibri OS SDK -- a terminal screen (like xterm) for windows: what programs such as nano,
   vim or top on another computer draw with control codes, and the keys back to them.
   Used by the Terminal and by the SSH app. See colibri.h, "A terminal screen". */
#include <colibri.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

/* --- One line being typed ------------------------------------------------------------- */
typedef void (*Show)(void *who, const char *t, int n);

static void back(Show show, void *who, int chars) {
    char t[16];
    if (chars > 0) show(who, t, snprintf(t, sizeof(t), "\033[%dD", chars));
}
/* everything from the cursor on is drawn again, the cursor stays */
static void rest(CLineEdit *e, Show show, void *who) {
    show(who, e->line + e->at, e->n - e->at);
    show(who, "\033[K", 3);
    back(show, who, c_utf8_count(e->line + e->at, e->n - e->at));
}
static void put_line(CLineEdit *e, const char *t, int n, Show show, void *who) {
    back(show, who, c_utf8_count(e->line, e->at));
    memmove(e->line, t, (size_t)n);
    e->n = n;
    e->at = 0;
    rest(e, show, who);
    show(who, e->line, n);
    e->at = n;
}
static void silent(void *who, const char *t, int n) { (void)who; (void)t; (void)n; }

static void from_history(CLineEdit *e, int older, Show show, void *who) {
    int max = e->past_n < C_LINE_PAST ? e->past_n : C_LINE_PAST, to = e->past_at + (older ? 1 : -1);
    const char *t;
    if (to < 0 || to > max) return;
    e->past_at = to;
    t = to ? e->past[(e->past_n - to) % C_LINE_PAST] : "";
    put_line(e, t, (int)strlen(t), show, who);
}

int c_line_type(CLineEdit *e, int ch, int visible, Show show, void *who) {
    if (!visible) show = silent;
    if (e->done) { e->n = e->at = e->done = 0; }
    if (e->esc) {                                       /* ESC [ 3 ~ and the like */
        if (e->esc == 1) { e->esc = ch == '[' || ch == 'O' ? 2 : 0; e->num = 0; return C_LINE_MORE; }
        if (ch >= '0' && ch <= '9') { e->num = e->num < 1000 ? e->num * 10 + ch - '0' : e->num; return C_LINE_MORE; }
        if (ch < 0x40 || ch > 0x7e) return C_LINE_MORE;
        e->esc = 0;
        if (ch == '~') ch = e->num == 1 || e->num == 7 ? 'H' : e->num == 4 || e->num == 8 ? 'F' : e->num == 3 ? 'x' : 0;
        if (ch == 'A' || ch == 'B') { if (visible) from_history(e, ch == 'A', show, who); }
        else if (ch == 'C' && e->at < e->n) { e->at = c_utf8_next(e->line, e->n, e->at); show(who, "\033[C", 3); }
        else if (ch == 'D' && e->at) { e->at = c_utf8_prev(e->line, e->at); back(show, who, 1); }
        else if (ch == 'H') { back(show, who, c_utf8_count(e->line, e->at)); e->at = 0; }
        else if (ch == 'F') { show(who, e->line + e->at, e->n - e->at); e->at = e->n; }
        else if (ch == 'x' && e->at < e->n) {
            int to = c_utf8_next(e->line, e->n, e->at);
            memmove(e->line + e->at, e->line + to, (size_t)(e->n - to));
            e->n -= to - e->at;
            rest(e, show, who);
        }
        return C_LINE_MORE;
    }
    switch (ch) {
    case 0x1b: e->esc = 1; return C_LINE_MORE;
    case '\r': case '\n':
        show(who, e->line + e->at, e->n - e->at);
        show(who, "\r\n", 2);
        e->line[e->n] = 0;
        if (visible && e->n && e->n < (int)sizeof(e->past[0]) &&       /* (a hidden line is a password: never kept) */
            (!e->past_n || strcmp(e->past[(e->past_n - 1) % C_LINE_PAST], e->line)))
            memcpy(e->past[e->past_n++ % C_LINE_PAST], e->line, (size_t)e->n + 1);
        e->past_at = 0;
        e->line[e->n++] = '\n';
        e->done = 1;
        return C_LINE_READY;
    case 0x7f: case 0x08:
        if (e->at) {
            int from = c_utf8_prev(e->line, e->at);
            memmove(e->line + from, e->line + e->at, (size_t)(e->n - e->at));
            e->n -= e->at - from;
            e->at = from;
            back(show, who, 1);
            rest(e, show, who);
        }
        return C_LINE_MORE;
    case 0x03: e->n = e->at = e->past_at = 0; return C_LINE_STOP;
    case 0x04: return e->n ? C_LINE_MORE : C_LINE_END;
    case 0x01: back(show, who, c_utf8_count(e->line, e->at)); e->at = 0; return C_LINE_MORE;
    case 0x05: show(who, e->line + e->at, e->n - e->at); e->at = e->n; return C_LINE_MORE;
    case 0x15: put_line(e, "", 0, show, who); return C_LINE_MORE;
    }
    if ((ch >= 0x20 || ch == '\t') && e->n < (int)sizeof(e->line) - 2) {
        char c = (char)ch;
        memmove(e->line + e->at + 1, e->line + e->at, (size_t)(e->n - e->at));
        e->line[e->at++] = c;
        e->n++;
        show(who, &c, 1);
        if (e->at < e->n && (e->line[e->at] & 0xC0) != 0x80) rest(e, show, who);
    }
    return C_LINE_MORE;
}

/* --- The screen ------------------------------------------------------------------------- */
#define PAST   3000                     /* lines kept above the screen */
#define PARAMS 16
enum { BOLD = 1, DIM = 2, UNDER = 4, SWAP = 8, HIDE = 16 };
typedef struct { uint32_t ch; CColor fg, bg; uint32_t look; } Cell;      /* fg, bg: 0 = the window's own */
typedef struct { Cell *c; int n; } Row;
typedef struct { int x, y; Cell pen; } Place;

struct CTerm {
    int cols, rows, x, y, full;         /* full: the last column is written, the next character wraps */
    int top, bottom;                    /* lines that scroll */
    Cell *screen[2];                    /* the usual one and the one nano & co draw on */
    int alt;
    Place kept[2];
    Cell pen;
    int app_keys, hidden, no_wrap, paste_marks, insert, lines_mode, origin, graphics;
    int state, param[PARAMS], params, mark, seen;
    int code, need;                     /* a UTF-8 character that is coming in */
    uint32_t last;
    Row past[PAST];
    int past_at, past_n;
    int up;                             /* scrolled up by so many lines */
    int sel, down, sx, sy, ex, ey;      /* marked text; lines counted from the oldest one kept */
    char *send;                         /* for the program: keys, answers */
    int send_n, send_max;
    int pid, in, out, ended, code_out;  /* c_term_start */
    CLineEdit edit;
};

static const CColor colors16[16] = {
    C_RGB(60, 64, 76), C_RGB(255, 110, 100), C_RGB(110, 220, 140), C_RGB(250, 210, 110),
    C_RGB(110, 170, 255), C_RGB(214, 140, 240), C_RGB(100, 214, 224), C_RGB(210, 214, 224),
    C_RGB(120, 128, 144), C_RGB(255, 145, 135), C_RGB(150, 240, 170), C_RGB(255, 226, 150),
    C_RGB(150, 196, 255), C_RGB(232, 176, 252), C_RGB(150, 234, 242), C_RGB(255, 255, 255)};

static CColor color256(int n) {
    static const unsigned char step[6] = {0, 95, 135, 175, 215, 255};
    if (n < 0 || n > 255) return 0;
    if (n < 16) return colors16[n];
    if (n >= 232) { int g = 8 + (n - 232) * 10; return C_RGB(g, g, g); }
    n -= 16;
    return C_RGB(step[n / 36], step[n / 6 % 6], step[n % 6]);
}

static Cell *row_at(CTerm *t, int y) { return t->screen[t->alt] + y * t->cols; }
static void blank(CTerm *t, Cell *c, int n) {
    for (int i = 0; i < n; i++) c[i] = (Cell){' ', 0, t->pen.bg, 0};
}
static int bound(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void to_send(CTerm *t, const char *b, int n) {
    if (n <= 0 || t->send_n + n > (1 << 20)) return;
    if (t->send_n + n > t->send_max) {
        int max = (t->send_n + n) * 2 + 256;
        char *s = realloc(t->send, (size_t)max);
        if (!s) return;
        t->send = s;
        t->send_max = max;
    }
    memcpy(t->send + t->send_n, b, (size_t)n);
    t->send_n += n;
}

static void keep_row(CTerm *t, const Cell *c) {          /* a line leaves at the top */
    Row *r;
    int n = t->cols;
    while (n && c[n - 1].ch == ' ' && !c[n - 1].bg) n--;
    if (t->past_n == PAST) {
        r = &t->past[t->past_at];
        free(r->c);
        t->past_at = (t->past_at + 1) % PAST;
        t->sel = t->down = 0;                           /* (its line numbers are wrong now) */
    } else r = &t->past[(t->past_at + t->past_n++) % PAST];
    r->c = n ? malloc((size_t)n * sizeof(Cell)) : 0;
    r->n = r->c ? n : 0;
    if (r->c) memcpy(r->c, c, (size_t)n * sizeof(Cell));
    if (t->up) t->up = bound(t->up + 1, 0, t->past_n);
}

static void scroll_up(CTerm *t, int top, int n) {
    int h = t->bottom - top + 1;
    n = bound(n, 0, h);
    if (top == 0 && !t->alt) for (int i = 0; i < n; i++) keep_row(t, row_at(t, i));
    memmove(row_at(t, top), row_at(t, top + n), (size_t)((h - n) * t->cols) * sizeof(Cell));
    blank(t, row_at(t, t->bottom - n + 1), n * t->cols);
}
static void scroll_down(CTerm *t, int top, int n) {
    int h = t->bottom - top + 1;
    n = bound(n, 0, h);
    memmove(row_at(t, top + n), row_at(t, top), (size_t)((h - n) * t->cols) * sizeof(Cell));
    blank(t, row_at(t, top), n * t->cols);
}
static void line_down(CTerm *t) {
    if (t->y == t->bottom) scroll_up(t, t->top, 1);
    else if (t->y < t->rows - 1) t->y++;
}
static void go(CTerm *t, int x, int y) {
    int lo = t->origin ? t->top : 0, hi = t->origin ? t->bottom : t->rows - 1;
    t->x = bound(x, 0, t->cols - 1);
    t->y = bound(y + lo, lo, hi);
    t->full = 0;
}

static void put_char(CTerm *t, uint32_t ch) {
    static const unsigned short lines[] = {              /* DEC line drawing, from '`' to '~' */
        0x25C6, 0x2592, 0x2409, 0x240C, 0x240D, 0x240A, 0xB0, 0xB1, 0x2424, 0x240B, 0x2518, 0x2510, 0x250C, 0x2514, 0x253C, 0x23BA,
        0x23BB, 0x2500, 0x23BC, 0x23BD, 0x251C, 0x2524, 0x2534, 0x252C, 0x2502, 0x2264, 0x2265, 0x3C0, 0x2260, 0xA3, 0xB7};
    Cell *c;
    if ((ch >= 0x300 && ch < 0x370) || (ch >= 0x200B && ch <= 0x200F) || (ch >= 0xFE00 && ch <= 0xFE0F)) return;   /* no width of its own */
    if (t->graphics && ch >= 0x60 && ch <= 0x7e) ch = lines[ch - 0x60];
    if (t->full && !t->no_wrap) { t->x = 0; line_down(t); }
    t->full = 0;
    c = row_at(t, t->y) + t->x;
    if (t->insert) memmove(c + 1, c, (size_t)(t->cols - t->x - 1) * sizeof(Cell));
    *c = t->pen;
    c->ch = t->last = ch;
    if (t->x == t->cols - 1) t->full = 1; else t->x++;
}

static void set_look(CTerm *t) {                         /* ESC [ ... m */
    for (int i = 0; i < t->params; i++) {
        int p = t->param[i];
        if (p == 0) { t->pen = (Cell){' ', 0, 0, 0}; }
        else if (p == 1) t->pen.look |= BOLD;
        else if (p == 2) t->pen.look |= DIM;
        else if (p == 4) t->pen.look |= UNDER;
        else if (p == 7) t->pen.look |= SWAP;
        else if (p == 8) t->pen.look |= HIDE;
        else if (p == 22) t->pen.look &= ~(uint32_t)(BOLD | DIM);
        else if (p == 24) t->pen.look &= ~(uint32_t)UNDER;
        else if (p == 27) t->pen.look &= ~(uint32_t)SWAP;
        else if (p == 28) t->pen.look &= ~(uint32_t)HIDE;
        else if (p >= 30 && p <= 37) t->pen.fg = colors16[p - 30];
        else if (p >= 90 && p <= 97) t->pen.fg = colors16[p - 82];
        else if (p == 39) t->pen.fg = 0;
        else if (p >= 40 && p <= 47) t->pen.bg = colors16[p - 40];
        else if (p >= 100 && p <= 107) t->pen.bg = colors16[p - 92];
        else if (p == 49) t->pen.bg = 0;
        else if (p == 38 || p == 48) {
            CColor c = 0;
            if (i + 2 < t->params && t->param[i + 1] == 5) { c = color256(t->param[i + 2]); i += 2; }
            else if (i + 4 < t->params && t->param[i + 1] == 2) {
                c = C_RGB(t->param[i + 2] & 255, t->param[i + 3] & 255, t->param[i + 4] & 255);
                i += 4;
            } else return;
            if (p == 38) t->pen.fg = c; else t->pen.bg = c;
        }
    }
}

static void use_screen(CTerm *t, int alt) {
    if (t->alt == alt) return;
    t->alt = alt;
    t->up = t->sel = t->down = 0;
    if (alt) blank(t, row_at(t, 0), t->cols * t->rows);
}
static void keep_place(CTerm *t) { t->kept[t->alt] = (Place){t->x, t->y, t->pen}; }
static void old_place(CTerm *t) {
    Place p = t->kept[t->alt];
    t->x = bound(p.x, 0, t->cols - 1);
    t->y = bound(p.y, 0, t->rows - 1);
    t->pen = p.pen;
    t->full = 0;
}

static void set_mode(CTerm *t, int on) {                 /* ESC [ ? ... h / l */
    for (int i = 0; i < t->params; i++) {
        int p = t->param[i];
        if (t->mark != '?') { if (p == 4) t->insert = on; continue; }
        switch (p) {
        case 1: t->app_keys = on; break;
        case 6: t->origin = on; go(t, 0, 0); break;
        case 7: t->no_wrap = !on; break;
        case 25: t->hidden = !on; break;
        case 47: case 1047: use_screen(t, on); break;
        case 1048: if (on) keep_place(t); else old_place(t); break;
        case 1049:
            if (on) { keep_place(t); use_screen(t, 1); }
            else { use_screen(t, 0); old_place(t); }
            break;
        case 2004: t->paste_marks = on; break;
        }
    }
}

static void reset(CTerm *t) {
    t->pen = (Cell){' ', 0, 0, 0};
    t->alt = t->x = t->y = t->full = t->top = t->insert = t->origin = t->graphics = 0;
    t->app_keys = t->hidden = t->no_wrap = t->paste_marks = 0;
    t->bottom = t->rows - 1;
    blank(t, t->screen[0], t->cols * t->rows);
    blank(t, t->screen[1], t->cols * t->rows);
    memset(t->kept, 0, sizeof(t->kept));
}

static void control(CTerm *t, int c) {                   /* ESC [ numbers c */
    int n = t->param[0] ? t->param[0] : 1, room = t->cols - t->x;
    Cell *row = row_at(t, t->y), *at = row + t->x;
    char a[40];
    if (t->mark && t->mark != '?') {                     /* ESC [ > c: which terminal? */
        if (t->mark == '>' && c == 'c') to_send(t, "\033[>0;0;0c", 9);
        return;
    }
    switch (c) {
    case 'A': t->y = bound(t->y - n, t->y >= t->top ? t->top : 0, t->rows - 1); t->full = 0; break;
    case 'B': case 'e': t->y = bound(t->y + n, 0, t->y <= t->bottom ? t->bottom : t->rows - 1); t->full = 0; break;
    case 'C': case 'a': t->x = bound(t->x + n, 0, t->cols - 1); t->full = 0; break;
    case 'D': t->x = bound(t->x - n, 0, t->cols - 1); t->full = 0; break;
    case 'E': t->y = bound(t->y + n, 0, t->rows - 1); t->x = t->full = 0; break;
    case 'F': t->y = bound(t->y - n, 0, t->rows - 1); t->x = t->full = 0; break;
    case 'G': case '`': t->x = bound(n - 1, 0, t->cols - 1); t->full = 0; break;
    case 'd': go(t, t->x, n - 1); break;
    case 'H': case 'f': go(t, (t->params > 1 && t->param[1] ? t->param[1] : 1) - 1, n - 1); break;
    case 'J':
        if (t->param[0] == 0) blank(t, at, t->cols * (t->rows - t->y) - t->x);
        else if (t->param[0] == 1) blank(t, row_at(t, 0), t->y * t->cols + t->x + 1);
        else if (t->param[0] == 2) blank(t, row_at(t, 0), t->cols * t->rows);
        else if (t->param[0] == 3) { for (int i = 0; i < PAST; i++) { free(t->past[i].c); t->past[i].c = 0; } t->past_n = t->past_at = t->up = t->sel = 0; }
        break;
    case 'K':
        if (t->param[0] == 0) blank(t, at, room);
        else if (t->param[0] == 1) blank(t, row, t->x + 1);
        else if (t->param[0] == 2) blank(t, row, t->cols);
        break;
    case 'L': if (t->y >= t->top && t->y <= t->bottom) scroll_down(t, t->y, n); break;
    case 'M':
        if (t->y >= t->top && t->y <= t->bottom) {
            int alt = t->alt, h = t->bottom - t->y + 1;  /* (lines taken out are gone, not history) */
            n = bound(n, 0, h);
            memmove(row, row + n * t->cols, (size_t)((h - n) * t->cols) * sizeof(Cell));
            blank(t, t->screen[alt] + (t->bottom - n + 1) * t->cols, n * t->cols);
        }
        break;
    case 'P': n = bound(n, 0, room); memmove(at, at + n, (size_t)(room - n) * sizeof(Cell)); blank(t, row + t->cols - n, n); break;
    case '@': n = bound(n, 0, room); memmove(at + n, at, (size_t)(room - n) * sizeof(Cell)); blank(t, at, n); break;
    case 'X': blank(t, at, bound(n, 0, room)); break;
    case 'S': scroll_up(t, t->top, n); break;
    case 'T': scroll_down(t, t->top, n); break;
    case 'b': for (n = bound(n, 0, t->cols * t->rows); n > 0 && t->last; n--) put_char(t, t->last); break;
    case 'm': set_look(t); break;
    case 'h': set_mode(t, 1); break;
    case 'l': set_mode(t, 0); break;
    case 'r': {
        int top = n - 1, bottom = (t->params > 1 && t->param[1] ? t->param[1] : t->rows) - 1;
        if (t->mark || bottom >= t->rows) bottom = t->rows - 1;
        if (!t->mark && top < bottom) { t->top = top; t->bottom = bottom; go(t, 0, 0); }
        break;
    }
    case 's': keep_place(t); break;
    case 'u': old_place(t); break;
    case 'c': if (!t->mark) to_send(t, "\033[?62;22c", 9); break;        /* which terminal? one with colours */
    case 'n':
        if (t->param[0] == 6) to_send(t, a, snprintf(a, sizeof(a), "\033[%d;%dR", t->y - (t->origin ? t->top : 0) + 1, t->x + 1));
        else if (t->param[0] == 5) to_send(t, "\033[0n", 4);
        break;
    }
}

enum { TEXT, ESCAPE, CONTROL, WORDS, WORDS_END, CHARSET, SKIP };
static void one_byte(CTerm *t, unsigned char b) {
    if (t->state == WORDS || t->state == WORDS_END) {    /* a title and the like, up to BEL or ESC \ : not shown */
        if (b == 7 || b == 0x18 || (t->state == WORDS_END && b == '\\')) t->state = TEXT;
        else t->state = b == 27 ? WORDS_END : WORDS;
        return;
    }
    if (b < 32 || b == 127) {                            /* these work even inside a control sequence */
        t->need = 0;
        switch (b) {
        case 8: if (t->x) t->x--; t->full = 0; break;
        case 9: t->x = bound((t->x / 8 + 1) * 8, 0, t->cols - 1); t->full = 0; break;
        case 10: case 11: case 12: line_down(t); t->full = 0; break;
        case 13: t->x = t->full = 0; break;
        case 14: t->graphics = 1; break;
        case 15: t->graphics = 0; break;
        case 0x18: case 0x1a: t->state = TEXT; break;
        case 27: t->state = ESCAPE; break;
        }
        return;
    }
    switch (t->state) {
    case ESCAPE:
        t->state = TEXT;
        switch (b) {
        case '[': t->state = CONTROL; t->params = 1; t->mark = t->seen = 0; memset(t->param, 0, sizeof(t->param)); break;
        case ']': case 'P': case '_': case '^': case 'X': t->state = WORDS; break;
        case '(': t->state = CHARSET; break;
        case ')': case '*': case '+': case '#': case '%': case ' ': t->state = SKIP; break;
        case '7': keep_place(t); break;
        case '8': old_place(t); break;
        case 'D': line_down(t); break;
        case 'E': t->x = t->full = 0; line_down(t); break;
        case 'M': if (t->y == t->top) scroll_down(t, t->top, 1); else if (t->y) t->y--; t->full = 0; break;
        case 'c': reset(t); break;
        }
        return;
    case CHARSET: t->graphics = b == '0'; t->state = TEXT; return;
    case SKIP: t->state = TEXT; return;
    case CONTROL:
        if (b >= '0' && b <= '9') { int *p = &t->param[t->params - 1]; if (*p < 10000) *p = *p * 10 + b - '0'; }
        else if (b == ';' || b == ':') { if (t->params < PARAMS) t->params++; }
        else if (b >= '<' && b <= '?') t->mark = b;
        else if (b >= 0x20 && b < 0x30) t->seen = b;     /* ESC [ 2 SP q (the cursor's shape): nothing for us */
        else { t->state = TEXT; if (!t->seen) control(t, b); }
        return;
    }
    if (b < 0x80) { t->need = 0; put_char(t, b); return; }
    if (b >= 0xC0) { t->need = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : 1; t->code = b & (0x3F >> t->need); return; }
    if (t->need) { t->code = t->code << 6 | (b & 0x3F); if (!--t->need) put_char(t, (uint32_t)t->code); }
}

void c_term_feed(CTerm *t, const char *b, int n) {
    for (int i = 0; i < n; i++) one_byte(t, (unsigned char)b[i]);
}

CTerm *c_term_new(int cols, int rows) {
    CTerm *t = calloc(1, sizeof(CTerm));
    if (!t) return 0;
    t->cols = bound(cols, 2, 500);
    t->rows = bound(rows, 2, 300);
    t->in = t->out = -1;
    for (int i = 0; i < 2; i++) t->screen[i] = malloc((size_t)(t->cols * t->rows) * sizeof(Cell));
    if (!t->screen[0] || !t->screen[1]) { c_term_free(t); return 0; }
    reset(t);
    return t;
}

void c_term_free(CTerm *t) {
    if (!t) return;
    c_term_stop(t);
    for (int i = 0; i < PAST; i++) free(t->past[i].c);
    free(t->screen[0]);
    free(t->screen[1]);
    free(t->send);
    memset(t, 0, sizeof(*t));
    free(t);
}

static void tell_size(CTerm *t) {
    struct winsize w = {(unsigned short)t->rows, (unsigned short)t->cols, 0, 0};
    if (t->in >= 0) ioctl(t->in, TIOCSWINSZ, &w);
    if (t->out >= 0) ioctl(t->out, TIOCSWINSZ, &w);
}

void c_term_resize(CTerm *t, int cols, int rows) {
    Cell *now[2];
    int oc = t->cols, or = t->rows, off = 0;
    cols = bound(cols, 2, 500);
    rows = bound(rows, 2, 300);
    if (cols == oc && rows == or) return;
    for (int i = 0; i < 2; i++) now[i] = malloc((size_t)(cols * rows) * sizeof(Cell));
    if (!now[0] || !now[1]) { free(now[0]); free(now[1]); return; }
    if (t->y >= rows) off = t->y - rows + 1;             /* lower than before: lines leave at the top */
    if (!t->alt) for (int y = 0; y < off; y++) keep_row(t, t->screen[0] + y * oc);
    for (int i = 0; i < 2; i++) {
        for (int k = 0; k < cols * rows; k++) now[i][k] = (Cell){' ', 0, 0, 0};
        for (int y = 0; y < rows && y + off < or; y++)
            memcpy(now[i] + y * cols, t->screen[i] + (y + off) * oc, (size_t)(cols < oc ? cols : oc) * sizeof(Cell));
        free(t->screen[i]);
        t->screen[i] = now[i];
    }
    t->cols = cols;
    t->rows = rows;
    t->top = 0;
    t->bottom = rows - 1;
    t->x = bound(t->x, 0, cols - 1);
    t->y = bound(t->y - off, 0, rows - 1);
    t->full = t->sel = t->down = 0;
    tell_size(t);
}

/* --- Reading it back ---------------------------------------------------------------------- */
static const Cell *line_cells(CTerm *t, int line, int *n) {       /* 0 = the oldest kept */
    if (line < t->past_n) {
        Row *r = &t->past[(t->past_at + line) % PAST];
        *n = r->n;
        return r->c;
    }
    *n = t->cols;
    return row_at(t, line - t->past_n);
}

int c_term_lines(CTerm *t) {
    int n = t->rows;
    if (t->alt) { t->alt = 0; n = t->rows; }             /* (what was on the usual screen) */
    while (n > 0) {
        Cell *c = row_at(t, n - 1);
        int k = 0;
        while (k < t->cols && c[k].ch == ' ') k++;
        if (k < t->cols) break;
        n--;
    }
    return t->past_n + n;
}

static int cells_text(const Cell *c, int from, int to, char *out, int max) {
    int k = 0;
    while (to > from && c[to - 1].ch == ' ') to--;
    for (int i = from; i < to && k < max - 5; i++) k += c_utf8_encode(out + k, (int)c[i].ch);
    out[k] = 0;
    return k;
}
int c_term_line(CTerm *t, int line, char *out, int max) {
    int n;
    const Cell *c;
    out[0] = 0;
    if (line < 0 || line >= t->past_n + t->rows) return 0;
    c = line_cells(t, line, &n);
    return cells_text(c, 0, n, out, max);
}

static void marked(CTerm *t, int *x0, int *y0, int *x1, int *y1) {       /* in reading order; x1 not in it */
    int turn = t->ey < t->sy || (t->ey == t->sy && t->ex < t->sx);
    *x0 = turn ? t->ex : t->sx; *y0 = turn ? t->ey : t->sy;
    *x1 = (turn ? t->sx : t->ex) + 1; *y1 = turn ? t->sy : t->ey;
}

static void copy(CTerm *t) {
    int x0, y0, x1, y1, k = 0, max;
    char *out;
    if (!t->sel) return;
    marked(t, &x0, &y0, &x1, &y1);
    max = (y1 - y0 + 1) * (t->cols * 4 + 8);
    if (!(out = malloc((size_t)max))) return;
    for (int y = y0; y <= y1; y++) {
        int n, a, b;
        const Cell *c = line_cells(t, y, &n);
        a = y == y0 ? bound(x0, 0, n) : 0;
        b = y == y1 ? bound(x1, 0, n) : n;
        if (b > a) k += cells_text(c, a, b, out + k, max - k);
        if (y < y1) out[k++] = '\n';
    }
    out[k] = 0;
    c_copy_text(out, (size_t)k);
    free(out);
}

static void paste(CTerm *t) {
    char *clip = c_paste_text(0);
    if (!clip) return;
    if (t->paste_marks) to_send(t, "\033[200~", 6);
    for (char *c = clip; *c; c++) { char b = *c == '\n' ? '\r' : *c; if ((unsigned char)b >= 32 || b == '\r' || b == '\t') to_send(t, &b, 1); }
    if (t->paste_marks) to_send(t, "\033[201~", 6);
    free(clip);
}

/* --- Keys and mouse -------------------------------------------------------------------------- */
static void type_key(CTerm *t, int key, int mods) {
    static const struct { int key; const char *end; int num; } list[] = {
        {K_UP, "A", 0}, {K_DOWN, "B", 0}, {K_RIGHT, "C", 0}, {K_LEFT, "D", 0}, {K_HOME, "H", 0}, {K_END, "F", 0},
        {K_F1, "P", -1}, {K_F2, "Q", -1}, {K_F3, "R", -1}, {K_F4, "S", -1}, {K_DELETE, "~", 3}, {K_PAGE_UP, "~", 5},
        {K_PAGE_DOWN, "~", 6}, {K_F5, "~", 15}, {K_F6, "~", 17}, {K_F7, "~", 18}, {K_F8, "~", 19}, {K_F9, "~", 20},
        {K_F10, "~", 21}, {K_F11, "~", 23}, {K_F12, "~", 24}};
    char a[24];
    int m = 1 + (mods & MOD_SHIFT ? 1 : 0) + (mods & MOD_ALT ? 2 : 0) + (mods & MOD_CTRL ? 4 : 0), n = 0;
    for (unsigned i = 0; i < sizeof(list) / sizeof(list[0]); i++) {
        if (list[i].key != key) continue;
        if (list[i].num > 0) n = m > 1 ? snprintf(a, sizeof(a), "\033[%d;%d~", list[i].num, m) : snprintf(a, sizeof(a), "\033[%d~", list[i].num);
        else if (m > 1) n = snprintf(a, sizeof(a), "\033[1;%d%s", m, list[i].end);
        else n = snprintf(a, sizeof(a), "\033%c%s", list[i].num < 0 || t->app_keys ? 'O' : '[', list[i].end);
        to_send(t, a, n);
        return;
    }
    if (key == K_TAB && (mods & MOD_SHIFT)) { to_send(t, "\033[Z", 3); return; }
    if (mods & MOD_ALT) a[n++] = 27;
    if (key == K_ENTER) a[n++] = '\r';
    else if (key == K_TAB) a[n++] = '\t';
    else if (key == K_ESC) a[n++] = 27;
    else if (key == K_BACKSPACE) a[n++] = 127;
    else if (mods & MOD_CTRL) {
        if (key >= 'a' && key <= 'z') key -= 32;
        if (key == ' ') key = '@';
        if (key < '@' || key > '_') return;
        a[n++] = (char)(key & 31);
    } else if ((key >= 32 && key < 0x100 && key != 127) || key >= 0x2000) n += c_utf8_encode(a + n, key);
    else return;
    to_send(t, a, n);
}

void c_term_cell(int *w, int *h) {
    *w = c_text_width("M", C_FONT_MONO);
    *h = c_font_height(C_FONT_MONO) + 4;
}

int c_term_event(CTerm *t, const CEvent *e, int x, int y) {
    int cw, ch, col, line;
    c_term_cell(&cw, &ch);
    col = bound((e->x - x) / cw, 0, t->cols - 1);
    line = t->past_n - t->up + bound((e->y - y) / ch, 0, t->rows - 1);
    switch (e->type) {
    case EV_KEY:
        if ((e->mods & MOD_CTRL) && (e->mods & MOD_SHIFT) && (e->key == 'c' || e->key == 'C')) { copy(t); return 1; }
        if ((e->mods & MOD_CTRL) && (e->mods & MOD_SHIFT) && (e->key == 'v' || e->key == 'V')) { t->up = 0; paste(t); return 1; }
        if ((e->mods & MOD_SHIFT) && !t->alt && (e->key == K_PAGE_UP || e->key == K_PAGE_DOWN)) {
            c_term_scroll(t, e->key == K_PAGE_UP ? t->rows - 1 : 1 - t->rows);
            return 1;
        }
        t->up = t->sel = 0;
        type_key(t, e->key, e->mods);
        return 1;
    case EV_WHEEL:
        if (t->alt) for (int i = 0; i < 3; i++) type_key(t, e->wheel > 0 ? K_UP : K_DOWN, 0);    /* (nano & co: no history there) */
        else c_term_scroll(t, e->wheel * 3);
        return 1;
    case EV_MOUSE_DOWN:
        if (e->x < x || e->y < y || e->x >= x + t->cols * cw || e->y >= y + t->rows * ch) return 0;
        t->down = 1;
        t->sel = 0;
        t->sx = t->ex = col;
        t->sy = t->ey = line;
        return 1;
    case EV_MOUSE_MOVE:
        if (!t->down) return 0;
        if (col != t->ex || line != t->ey) { t->ex = col; t->ey = line; t->sel = 1; }
        return 1;
    case EV_MOUSE_UP: if (!t->down) return 0; t->down = 0; return 1;
    case EV_DRAG_OVER: return 1;
    case EV_DROP: {                                       /* a file let go here: its path is typed (like on the Mac) */
        char names[C_DRAG_TEXT * 2];
        int n = c_drop_names(e, names, sizeof(names));
        if (n <= 0) return 1;
        t->up = 0;
        if (t->paste_marks) to_send(t, "\033[200~", 6);
        to_send(t, names, n);
        if (t->paste_marks) to_send(t, "\033[201~", 6);
        return 1;
    }
    case EV_FOCUS: t->down = 0; return 0;
    }
    return 0;
}
int c_term_marked(CTerm *t) { return t->sel; }
void c_term_copy(CTerm *t) { copy(t); }
void c_term_paste(CTerm *t) { t->up = 0; paste(t); }
void c_term_scroll(CTerm *t, int lines) { t->up = t->alt ? 0 : bound(t->up + lines, 0, t->past_n); }

int c_term_take(CTerm *t, char *out, int max) {
    int n = t->send_n < max ? t->send_n : max;
    if (n <= 0) return 0;
    memcpy(out, t->send, (size_t)n);
    c_term_sent(t, n);
    return n;
}
void c_term_sent(CTerm *t, int n) {
    n = bound(n, 0, t->send_n);
    memmove(t->send, t->send + n, (size_t)(t->send_n - n));
    t->send_n -= n;
}

/* --- Drawing ------------------------------------------------------------------------------------ */
/* frames and blocks are drawn, not written: so they meet, also from line to line */
static int draw_frame(CWindow *win, int x, int y, int w, int h, uint32_t ch, CColor c) {
    /* the arms of 0x2500..0x257F: 1 up, 2 down, 4 left, 8 right */
    static const unsigned char arms[128] = {
        12, 12, 3, 3, 12, 12, 3, 3, 12, 12, 3, 3, 10, 10, 10, 10, 6, 6, 6, 6, 9, 9, 9, 9, 5, 5, 5, 5, 11, 11, 11, 11,
        11, 11, 11, 11, 7, 7, 7, 7, 7, 7, 7, 7, 14, 14, 14, 14, 14, 14, 14, 14, 13, 13, 13, 13, 13, 13, 13, 13, 15, 15, 15, 15,
        15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 12, 12, 3, 3, 12, 3, 10, 10, 10, 6, 6, 6, 9, 9, 9, 5, 5, 5, 11, 11,
        11, 7, 7, 7, 14, 14, 14, 13, 13, 13, 15, 15, 15, 10, 6, 5, 9, 0, 0, 0, 4, 1, 8, 2, 4, 1, 8, 2, 12, 3, 12, 3};
    int mx = x + w / 2, my = y + h / 2;
    if (ch >= 0x2500 && ch < 0x2580) {
        int a = arms[ch - 0x2500];
        if (!a) return 0;
        if (a & 1) c_fill(win, mx, y, 1, my - y + 1, c);
        if (a & 2) c_fill(win, mx, my, 1, y + h - my, c);
        if (a & 4) c_fill(win, x, my, mx - x + 1, 1, c);
        if (a & 8) c_fill(win, mx, my, x + w - mx, 1, c);
        return 1;
    }
    if (ch == 0x2580) c_fill(win, x, y, w, h / 2, c);
    else if (ch > 0x2580 && ch <= 0x2588) { int k = h * (int)(ch - 0x2580) / 8; c_fill(win, x, y + h - k, w, k, c); }
    else if (ch > 0x2588 && ch < 0x2590) { int k = w * (int)(0x2590 - ch) / 8; c_fill(win, x, y, k ? k : 1, h, c); }
    else if (ch == 0x2590) c_fill(win, x + w / 2, y, w - w / 2, h, c);
    else if (ch >= 0x2591 && ch <= 0x2593) c_fill(win, x, y, w, h, (c & 0xFFFFFF) | ((ch - 0x2590) * 0x40000000u));
    else return 0;
    return 1;
}

void c_term_draw(CTerm *t, CWindow *win, int x, int y, CColor text, CColor ground, int active) {
    static int bold = -2;
    char run[512];
    int cw, ch, x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    if (bold == -2) { bold = c_font("JetBrainsMono-Bold", 14); if (bold >= 0 && c_text_width("M", bold) != c_text_width("M", C_FONT_MONO)) bold = -1; }
    c_term_cell(&cw, &ch);
    if (t->sel) marked(t, &x0, &y0, &x1, &y1);
    for (int r = 0; r < t->rows; r++) {
        int line = t->past_n - t->up + r, n, py = y + r * ch;
        const Cell *c = line_cells(t, line, &n);
        for (int i = 0; i < n; ) {                       /* cells that look the same, at once */
            Cell k = c[i];
            int from = i, len = 0, mark, words = 0;
            CColor fg, bg;
#define MARKED(i) (t->sel && (line > y0 || (line == y0 && (i) >= x0)) && (line < y1 || (line == y1 && (i) < x1)))
            mark = MARKED(i);
            if (k.ch < 0x80) {
                for (; i < n && c[i].ch < 0x80 && c[i].fg == k.fg && c[i].bg == k.bg && c[i].look == k.look && len < (int)sizeof(run) - 1 && MARKED(i) == mark; i++) {
                    run[len++] = (char)c[i].ch;
                    words |= c[i].ch != ' ';
                }
            } else { len = c_utf8_encode(run, (int)k.ch); i++; words = 1; }
            run[len] = 0;
            fg = k.fg ? k.fg : text;
            bg = k.bg;
            if (k.look & SWAP) { CColor f = fg; fg = k.bg ? k.bg : ground | 0xFF000000u; bg = f; }
            if (k.look & DIM) fg = (fg & 0xFFFFFF) | 0x99000000u;
            if (bg) c_fill(win, x + from * cw, py, (i - from) * cw, ch, bg);
            if (mark) c_fill(win, x + from * cw, py, (i - from) * cw, ch, (c_theme.accent & 0xFFFFFF) | 0x80000000u);
            if (k.look & HIDE) continue;
            if (words && !draw_frame(win, x + from * cw, py, cw, ch, k.ch, fg))
                c_text(win, x + from * cw, py + 2, run, (k.look & BOLD) && bold >= 0 ? bold : C_FONT_MONO, fg);
            if (k.look & UNDER) c_fill(win, x + from * cw, py + ch - 2, (i - from) * cw, 1, fg);
        }
    }
    if (!t->hidden && !t->up) {
        int px = x + t->x * cw, py = y + t->y * ch;
        if (!active) c_round_outline(win, px, py, cw, ch, 1, text);
        else if ((c_millis() / 530) % 2 == 0) {
            const Cell *c = row_at(t, t->y) + t->x;
            c_fill(win, px, py, cw, ch, text);
            if (c->ch != ' ') { run[c_utf8_encode(run, (int)c->ch)] = 0; c_text(win, px, py + 2, run, C_FONT_MONO, ground | 0xFF000000u); }
        }
    }
    if (t->up && t->past_n) {                            /* where in the history you are */
        int h = t->rows * ch, all = t->past_n + t->rows, bar = h * t->rows / all;
        if (bar < 24) bar = 24;
        c_round_rect(win, x + t->cols * cw + 2, y + (h - bar) * (t->past_n - t->up) / t->past_n, 4, bar, 2, (text & 0xFFFFFF) | 0x60000000u);
    }
}

/* --- A program in it ------------------------------------------------------------------------------ */
int c_term_raw(int fd) {
    struct termios k;
    return tcgetattr(fd, &k) == 0 && !(k.c_lflag & ICANON);
}

int c_term_start(CTerm *t, const char *path, const char *const *argv, int argc) {
    int in[2], out[2];
    CSpawn s;
    c_term_stop(t);
    if (pipe(in) < 0) return -1;
    if (pipe(out) < 0) { close(in[0]); close(in[1]); return -1; }
    ioctl(in[1], TIOC_COLIBRI_TTY, 0);
    ioctl(out[0], TIOC_COLIBRI_TTY, 0);
    t->in = in[1];
    t->out = out[0];
    tell_size(t);
    memset(&s, 0, sizeof(s));
    s.path = path;
    s.argv = argv;
    s.argc = argc;
    s.fd_in = in[0];
    s.fd_out = s.fd_err = out[1];
    s.cwd = "/documents";
    t->pid = c_spawn_ex(&s);
    close(in[0]);
    close(out[1]);
    t->ended = t->send_n = 0;
    t->code_out = -1;
    if (t->pid < 0) { t->pid = 0; c_term_stop(t); return -1; }
    c_keep_on_broken_pipe();
    fcntl(t->in, F_SETFL, O_NONBLOCK);
    fcntl(t->out, F_SETFL, O_NONBLOCK);
    return t->pid;
}

void c_term_stop(CTerm *t) {
    if (t->pid > 0 && !t->ended) { c_kill(t->pid); waitpid(t->pid, 0, 0); }
    t->pid = 0;
    if (t->in >= 0) close(t->in);
    if (t->out >= 0) close(t->out);
    t->in = t->out = -1;
}

static void show_typed(void *who, const char *b, int n) { c_term_feed(who, b, n); }

int c_term_run(CTerm *t, int *changed) {
    static char b[16384];
    int n, st, more = 0;
    *changed = 0;
    if (t->pid <= 0) return 0;
    if (!t->ended && waitpid(t->pid, &st, WNOHANG) == t->pid) { t->ended = 1; t->code_out = WEXITSTATUS(st); }
    for (int i = 0; i < 16 && t->out >= 0; i++) {
        n = (int)read(t->out, b, sizeof(b));
        if (n == 0) { close(t->out); t->out = -1; }
        if (n <= 0) break;
        more = *changed = 1;
        if (c_term_raw(t->in)) c_term_feed(t, b, n);     /* (asked after reading: it switched before it wrote) */
        else for (int k = 0; k < n; k++) { if (b[k] == '\n') c_term_feed(t, "\r", 1); c_term_feed(t, b + k, 1); }
    }
    if (t->ended && !more) { c_term_stop(t); *changed = 1; return 0; }
    if (!t->send_n || t->in < 0) { if (t->in < 0) t->send_n = 0; return 1; }
    if (c_term_raw(t->in)) {
        n = (int)write(t->in, t->send, (size_t)t->send_n);
        if (n > 0) c_term_sent(t, n);
    } else {                                             /* it wants whole lines: typed here */
        struct termios k;
        int visible = tcgetattr(t->in, &k) < 0 || (k.c_lflag & ECHO);
        for (int i = 0; i < t->send_n; i++) {
            int r = c_line_type(&t->edit, (unsigned char)t->send[i], visible, show_typed, t);
            if (r == C_LINE_READY) write(t->in, t->edit.line, (size_t)t->edit.n);
            else if (r == C_LINE_STOP) { c_term_feed(t, "^C\r\n", 4); c_kill(t->pid); break; }
            else if (r == C_LINE_END) { close(t->in); t->in = -1; break; }
            if (r == C_LINE_READY) {
                if (!visible) memset(t->edit.line, 0, sizeof(t->edit.line));
                c_term_sent(t, i + 1);                   /* the rest may already be for what comes next */
                *changed = 1;
                return 1;
            }
        }
        t->send_n = 0;
        *changed = 1;
    }
    return 1;
}
int c_term_code(CTerm *t) { return t->code_out; }
