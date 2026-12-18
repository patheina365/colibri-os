/* Calculator -- pocket calculator for Colibri OS.
   Use the mouse or the keyboard (digits, + - * /, Enter, Backspace, Esc). */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <colibri.h>

#define W 340
#define H 540
#define MARGIN 16
#define GAP 12
#define KEY ((W - 2 * MARGIN - 3 * GAP) / 4)
#define TOP (H - MARGIN - 5 * KEY - 4 * GAP)

static CWindow win;
static CUi ui;

/* --- Arithmetic ----------------------------------------------------------- */
static double acc;              /* intermediate result */
static int op;                  /* pending operation: + - * / or 0 */
static char input[32] = "0";    /* what is being typed right now */
static int fresh = 1;           /* next digit starts a new number */
static int error;
static char history[96];        /* e.g. "12.5 × 4 =" */
static int last_op; static double last_num;   /* for = = = */

static char pressed_char;       /* let a key light up briefly */
static unsigned long long pressed_until;

static double number(void) {
    return strtod(input, 0);
}

/* Pretty number: 1,234,567.89 -- at most 12 digits */
static void format(char *z, int max, double v) {
    char raw[48], *p, whole[32], frac[24] = "";
    int digits = 0, i, n, k = 0, neg = v < 0;
    if (v != v || fabs(v) >= 1e15) { snprintf(z, max, "%s", c_tr("Error")); error = 1; return; }
    if (neg) v = -v;
    for (double t = v; t >= 1 && digits < 16; t /= 10) digits++;
    snprintf(raw, sizeof(raw), "%.*f", digits >= 12 ? 0 : 12 - (digits ? digits : 1), v);
    p = strchr(raw, '.');
    if (p) {
        *p = 0;
        strncpy(frac, p + 1, sizeof(frac) - 1);
        n = (int)strlen(frac);
        while (n > 0 && frac[n - 1] == '0') frac[--n] = 0;
    }
    n = (int)strlen(raw);
    for (i = 0; i < n; i++) {
        whole[k++] = raw[i];
        if ((n - 1 - i) % 3 == 0 && i < n - 1) whole[k++] = ',';
    }
    whole[k] = 0;
    snprintf(z, max, "%s%s%s%s", neg && (strcmp(whole, "0") || frac[0]) ? "-" : "", whole, frac[0] ? "." : "", frac);
}

static const char *op_text(int o) { return o == '+' ? "+" : o == '-' ? "−" : o == '*' ? "×" : o == '/' ? "÷" : ""; }

static double calc(double a, int o, double b) {
    switch (o) {
    case '+': return a + b;
    case '-': return a - b;
    case '*': return a * b;
    case '/': if (b == 0) { error = 1; return 0; } return a / b;
    }
    return b;
}

static void show_result(double v) {
    char t[48];
    format(t, sizeof(t), v);
    if (error) { strcpy(input, "Error"); return; }
    /* store without thousands separators so we can keep calculating */
    {
        int i, k = 0;
        for (i = 0; t[i] && k < 31; i++) if (t[i] != ',') input[k++] = t[i];
        input[k] = 0;
    }
}

static void clear_all(void) {
    acc = 0; op = 0; strcpy(input, "0"); fresh = 1; error = 0; history[0] = 0; last_op = 0;
}

static void press(char c) {
    pressed_char = c;
    pressed_until = c_millis() + 140;
    if (error && c != 'C') clear_all();
    if (c >= '0' && c <= '9') {
        if (fresh) { strcpy(input, "0"); fresh = 0; }
        if (strlen(input) >= 15) return;
        if (!strcmp(input, "0")) input[0] = c;
        else if (!strcmp(input, "-0")) input[1] = c;
        else { int n = (int)strlen(input); input[n] = c; input[n + 1] = 0; }
    } else if (c == '.') {
        if (fresh) { strcpy(input, "0"); fresh = 0; }
        if (!strchr(input, '.')) strcat(input, ".");
    } else if (c == '+' || c == '-' || c == '*' || c == '/') {
        char t[48];
        if (op && !fresh) acc = calc(acc, op, number());
        else if (!op || !fresh) acc = number();
        op = c;
        fresh = 1;
        last_op = 0;
        show_result(acc);
        format(t, sizeof(t), acc);
        snprintf(history, sizeof(history), "%s %s", t, op_text(op));
    } else if (c == '=') {
        char a[48], b2[48], e[48];
        double b;
        if (op) { b = number(); last_op = op; last_num = b; }
        else if (last_op) { acc = number(); b = last_num; op = last_op; }
        else return;
        format(a, sizeof(a), acc);
        format(b2, sizeof(b2), b);
        acc = calc(acc, op, b);
        format(e, sizeof(e), acc);
        snprintf(history, sizeof(history), "%s %s %s =", a, op_text(op), b2);
        show_result(acc);
        op = 0;
        fresh = 1;
    } else if (c == 'C') {
        if (!fresh && strcmp(input, "0")) { strcpy(input, "0"); }
        else clear_all();
    } else if (c == 'n') {              /* +/- */
        if (input[0] == '-') memmove(input, input + 1, strlen(input));
        else if (strcmp(input, "0")) { memmove(input + 1, input, strlen(input) + 1); input[0] = '-'; }
    } else if (c == '%') {
        double v = number() / 100;
        if (op == '+' || op == '-') v *= acc;         /* 200 + 10 % = 220 */
        show_result(v);
        fresh = 0;
    } else if (c == 'r') {              /* backspace */
        int n = (int)strlen(input);
        if (fresh) return;
        if (n > 1 && !(n == 2 && input[0] == '-')) input[n - 1] = 0;
        else strcpy(input, "0");
    }
}

/* --- Drawing -------------------------------------------------------------- */
typedef struct { const char *text; char ch; int kind; int width; } Button;
/* kind: 0 digit, 1 function (top row), 2 operator */
static const Button buttons[5][4] = {
    {{"AC", 'C', 1, 1}, {"±", 'n', 1, 1}, {"%", '%', 1, 1}, {"÷", '/', 2, 1}},
    {{"7", '7', 0, 1}, {"8", '8', 0, 1}, {"9", '9', 0, 1}, {"×", '*', 2, 1}},
    {{"4", '4', 0, 1}, {"5", '5', 0, 1}, {"6", '6', 0, 1}, {"−", '-', 2, 1}},
    {{"1", '1', 0, 1}, {"2", '2', 0, 1}, {"3", '3', 0, 1}, {"+", '+', 2, 1}},
    {{"0", '0', 0, 2}, {0, 0, 0, 0}, {".", '.', 0, 1}, {"=", '=', 2, 1}},
};

static void draw_button(const Button *k, int x, int y, int w) {
    int h = KEY, hover = c_ui_hover(&ui, x, y, w, h);
    int down = (hover && ui.down) || (pressed_char == k->ch && c_millis() < pressed_until);
    int active = k->kind == 2 && op == k->ch && fresh;
    CColor bg, fg;
    const char *text = k->text;
    int dark = c_theme.dark, tw, font = C_FONT_LARGE;
    if (k->ch == 'C' && !fresh && strcmp(input, "0")) text = "C";
    if (k->kind == 2) { bg = c_theme.accent; fg = C_RGB(255, 255, 255); }
    else if (k->kind == 1) { bg = dark ? C_RGBA(255, 255, 255, 70) : C_RGBA(0, 0, 0, 38); fg = c_theme.text; }
    else { bg = dark ? C_RGBA(255, 255, 255, 30) : C_RGBA(255, 255, 255, 190); fg = c_theme.text; }
    if (!c_theme.glass) bg |= 0xFF000000u, bg = k->kind == 2 ? bg : (dark ? (k->kind ? C_RGB(90, 94, 106) : C_RGB(56, 60, 70)) : (k->kind ? C_RGB(206, 208, 214) : C_RGB(255, 255, 255)));
    if (active) { bg = C_RGB(255, 255, 255); fg = c_theme.accent; }
    if (down) bg = c_color_mix(bg, dark ? C_RGB(255, 255, 255) : C_RGB(0, 0, 0), 50) | (bg & 0xFF000000u);
    else if (hover) bg = c_color_mix(bg, dark ? C_RGB(255, 255, 255) : C_RGB(0, 0, 0), 20) | (bg & 0xFF000000u);
    c_round_rect(&win, x, y, w, h, h / 2, bg);
    tw = c_text_width(text, font);
    if (w > h) c_text(&win, x + h / 2 - tw / 2, y + (h - c_font_height(font)) / 2, text, font, fg);
    else c_text(&win, x + (w - tw) / 2, y + (h - c_font_height(font)) / 2, text, font, fg);
}

static void draw(void) {
    char display[48];
    int r, s, x, y, tw, font = C_FONT_TITLE;
    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);

    /* Display */
    if (error) snprintf(display, sizeof(display), "%s", c_tr("Error"));
    else if (fresh && strcmp(input, "0")) format(display, sizeof(display), number());
    else {
        /* typed number with thousands separators, decimal part as typed */
        char *k = strchr(input, '.');
        int before = k ? (int)(k - input) : (int)strlen(input), i, n = 0, start = input[0] == '-';
        for (i = 0; i < before; i++) {
            display[n++] = input[i];
            if (i >= start && (before - 1 - i) % 3 == 0 && i < before - 1) display[n++] = ',';
        }
        if (k) { strcpy(display + n, k); n += (int)strlen(k); }
        display[n] = 0;
    }
    tw = c_text_width(display, font);
    if (tw > W - 2 * MARGIN - 8) { font = C_FONT_LARGE; tw = c_text_width(display, font); }
    c_text(&win, W - MARGIN - 6 - tw, TOP - 26 - c_font_height(font), display, font, c_theme.text);
    if (history[0]) {
        int hw = c_text_width(history, C_FONT_NORMAL);
        c_text(&win, W - MARGIN - 6 - hw, TOP - 98, history, C_FONT_NORMAL, c_theme.text_dim);
    }

    /* Keys */
    for (r = 0; r < 5; r++)
        for (s = 0; s < 4; s++) {
            const Button *k = &buttons[r][s];
            int w;
            if (!k->text) continue;
            x = MARGIN + s * (KEY + GAP);
            y = TOP + r * (KEY + GAP);
            w = k->width * KEY + (k->width - 1) * GAP;
            draw_button(k, x, y, w);
            if (ui.clicked && c_ui_hover(&ui, x, y, w, KEY) &&
                ui.press_x >= x && ui.press_x < x + w &&
                ui.press_y >= y && ui.press_y < y + KEY) {
                ui.clicked = 0;
                press(k->ch);
                draw();                 /* right away with the new state */
                return;
            }
        }
}

static void key(int t, int mods) {
    if (mods & MOD_CTRL) return;
    if (t >= '0' && t <= '9') press((char)t);
    else if (t == ',' || t == '.') press('.');
    else if (t == '+' || t == '-' || t == '/') press((char)t);
    else if (t == '*' || t == 'x' || t == 'X' || t == 0xD7) press('*');
    else if (t == 0xF7 || t == ':') press('/');
    else if (t == K_ENTER || t == '=') press('=');
    else if (t == K_BACKSPACE || t == K_DELETE) press('r');
    else if (t == K_ESC || t == 'c' || t == 'C') press('C');
    else if (t == '%') press('%');
}

int main(void) {
    CEvent e;
    if (c_window_open(&win, W, H, "Calculator", WINDOW_TRANSPARENT) < 0) return 1;
    draw();
    c_present(&win);
    for (;;) {
        int wait = c_millis() < pressed_until ? (int)(pressed_until - c_millis()) + 5 : -1;
        if (c_event(&e, wait)) {
            if (e.type == EV_CLOSE) return 0;
            if (e.type == EV_KEY) key(e.key, e.mods);
            c_ui_event(&ui, &e);
            ui.key = 0;
        }
        draw();
        c_ui_end(&ui);
        c_present(&win);
    }
}
