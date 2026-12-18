/* Overlays -- little boxes over the game (and over everything else): pictures a
   second, processor, memory, temperature, clock. Each one small (one line) or big
   (a card with the last minute as a graph), where PlayBird pinned it -- or stacked
   at the top left.
   PlayBird chooses them (settings "overlay.<n>", see colibri.h); this program only
   draws them. Their windows are WINDOW_OVERLAY: on top of a full-screen game, and
   clicks go through them. Ends by itself when all of them are off. */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <colibri.h>

#define MARGIN 14
#define GAP 8
#define HIST 60                         /* one value a second: the last minute */
#define BOX C_RGBA(16, 18, 24, 190)
#define TEXT C_RGB(245, 246, 250)
#define DIM C_RGB(170, 174, 186)

typedef struct { int size, x, y, w, h, open; CWindow win; } Box;
static Box boxes[C_OV_COUNT];
static CStats st;
static int hist[C_OV_COUNT][HIST], nhist;
static int screen_w, screen_h;

/* The value of overlay n as text, and as a number for its graph */
static int value(int n, char *out, int max) {
    int mem = st.mem_total ? (int)(st.mem_used * 100 / st.mem_total) : 0;
    switch (n) {
    case C_OV_FPS:
        if (st.game_pid) snprintf(out, max, "%d FPS", st.fps);
        else snprintf(out, max, "%s", c_tr("FPS: game mode off"));
        return st.fps;
    case C_OV_CPU: snprintf(out, max, "CPU %d %%", st.cpu); return st.cpu;
    case C_OV_MEMORY: snprintf(out, max, "RAM %d %%", mem); return mem;
    case C_OV_TEMP:
        if (st.temp) snprintf(out, max, "%d \xC2\xB0""C", (st.temp + 5) / 10);
        else snprintf(out, max, "-- \xC2\xB0""C");
        return st.temp / 10;
    default: {
        time_t t = time(0);
        struct tm *tm = localtime(&t);
        if (tm) snprintf(out, max, "%02d:%02d", tm->tm_hour, tm->tm_min);
        else snprintf(out, max, "--:--");
        return 0;
    }
    }
}

static int graph_top(int n) {
    int top = n == C_OV_FPS ? 60 : 100;                /* FPS: at least 60, more if the game makes more */
    if (n == C_OV_FPS) for (int i = 0; i < nhist; i++) if (hist[n][HIST - 1 - i] > top) top = hist[n][HIST - 1 - i];
    return top;
}

static void draw_box(int n) {
    Box *b = &boxes[n];
    CWindow *w = &b->win;
    char text[48];
    int v = value(n, text, sizeof(text));
    c_fill(w, 0, 0, b->w, b->h, 0);                     /* see-through around the rounded box */
    c_round_rect(w, 0, 0, b->w, b->h, 10, BOX);
    if (b->size == 1) {
        c_text(w, 12, (b->h - c_font_height(C_FONT_BOLD)) / 2, text, C_FONT_BOLD, TEXT);
    } else {
        int top = graph_top(n), gx = 12, gy = 40, gw = b->w - 24, gh = b->h - 50, px = -1, py = 0;
        CColor col = n == C_OV_FPS ? C_COLOR_GOOD : C_COLOR_LEVEL(v);
        c_text(w, 12, 8, c_tr(c_overlay_names[n]), C_FONT_NORMAL, DIM);
        c_text_right(w, b->w - 12, 8, text, C_FONT_BOLD, TEXT);
        if (n == C_OV_CLOCK) {                          /* the clock: the date instead of a graph */
            time_t t = time(0);
            struct tm *tm = localtime(&t);
            static const char *const days[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
            static const char *const months[12] = {"January", "February", "March", "April", "May", "June", "July",
                                                   "August", "September", "October", "November", "December"};
            if (tm && tm->tm_wday >= 0 && tm->tm_wday < 7 && tm->tm_mon >= 0 && tm->tm_mon < 12) {   /* (in the system's language) */
                snprintf(text, sizeof(text), c_tr("%s, %d %s"), c_tr(days[tm->tm_wday]), tm->tm_mday, c_tr(months[tm->tm_mon]));
                c_text(w, 12, 46, text, C_FONT_NORMAL, DIM);
            }

        } else for (int i = HIST - nhist; i < HIST; i++) {
            int x = gx + gw * i / (HIST - 1), hv = hist[n][i] > top ? top : hist[n][i];
            int y = gy + gh - (top ? gh * hv / top : 0);
            if (px >= 0) c_line(w, px, py, x, y, col);
            px = x; py = y;
        }
    }
    c_present(w);
}

static void place_all(void) {
    int stack = 40;                                     /* the unpinned ones: top left, under the menu bar */
    for (int n = 0; n < C_OV_COUNT; n++) {
        Box *b = &boxes[n];
        int x = b->x, y = b->y;
        if (!b->open) continue;
        if (x < 0 || y < 0) { x = MARGIN; y = stack; stack += b->h + GAP; }
        if (x > screen_w - b->w) x = screen_w - b->w;
        if (y > screen_h - b->h) y = screen_h - b->h;
        c_window_move(&b->win, x, y);
    }
}

/* Read the settings: open, close or resize boxes. Returns how many are on. */
static int follow_settings(void) {
    int on = 0, moved = 0;
    for (int n = 0; n < C_OV_COUNT; n++) {
        Box *b = &boxes[n];
        int x, y, size = c_overlay_get(n, &x, &y);
        if (size != b->size) {
            if (b->open) { c_window_close(&b->win); b->open = 0; }
            b->size = size;
            if (size) {
                char text[48];
                value(n, text, sizeof(text));
                b->w = size == 2 ? C_OV_BIG_W : c_text_width(text, C_FONT_BOLD) + 24 + 30;   /* room for longer numbers */
                b->h = size == 2 ? C_OV_BIG_H : C_OV_SMALL_H;
                if (c_window_open(&b->win, b->w, b->h, c_overlay_names[n], WINDOW_OVERLAY | WINDOW_TRANSPARENT) == 0) b->open = 1;
            }
            moved = 1;
        }
        if (b->open && (x != b->x || y != b->y)) moved = 1;     /* pinned somewhere else */
        b->x = x;
        b->y = y;
        if (b->open) on++;
    }
    if (moved) place_all();
    return on;
}

int main(void) {
    CEvent e;
    CSysInfo si;
    uint64_t next = 0;
    if (c_sysinfo(&si) < 0) return 1;
    screen_w = si.screen_w;
    screen_h = si.screen_h;
    for (;;) {
        if (c_millis() >= next) {                       /* once a second: measure, follow PlayBird, draw */
            char t[48];
            next = c_millis() + 1000;
            c_stats(&st);
            if (!follow_settings()) return 0;           /* none on any more */
            for (int n = 0; n < C_OV_COUNT; n++) {
                memmove(hist[n], hist[n] + 1, (HIST - 1) * sizeof(int));
                hist[n][HIST - 1] = value(n, t, sizeof(t));
            }
            if (nhist < HIST) nhist++;
            for (int n = 0; n < C_OV_COUNT; n++) if (boxes[n].open) draw_box(n);
        }
        if (c_event(&e, 250) && e.type == EV_CLOSE) return 0;
    }
}
