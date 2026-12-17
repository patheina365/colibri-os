/* Streamer -- this PC's screen on a Mac (or another computer), live (a package: it has to be installed).

   The Mac begins: tools/colibri_viewer.py signs in here through Remote Login (SSH) and starts this
   app with --to NAME. So nothing new is open on this PC, and all of it is encrypted. The system asks
   the person here, every time, and shows in the menu bar that the screen is seen. This window says
   how it goes, and ends it: the button, or closing the window.
   Started like any app, it only explains how to begin. The stream itself: stream.c. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <colibri.h>
#include "stream.h"

#define W  520
#define HELP_W 660
#define CX 24
#define CW (W - 2 * CX)
#define VIEWER "/apps/streamer/data/viewer.py"      /* tools/colibri_viewer.py: it comes along, so it always fits */

static CWindow win;
static CUi ui;
static int paused, quality;
static const struct { const char *name; int quality; } qualities[] = {{"Sharp", 85}, {"Usual", 70}, {"Small", 45}};

static void state_line(int y, CColor light, const char *title, const char *text) {
    c_circle(&win, CX + 12, y + c_font_height(C_FONT_LARGE) / 2, 6, light);
    c_text(&win, CX + 30, y, title, C_FONT_LARGE, c_theme.text);
    c_text(&win, CX + 30, y + c_font_height(C_FONT_LARGE) + 4, text, C_FONT_NORMAL, c_theme.text_dim);
}

/* -> 0: the person ends it */
static int draw_stream(const char *to) {
    char pictures[40] = "Nothing changes", data[40], delay[32] = "–", now[32], t[100];
    int y = 24, x = CX + CW - 16;
    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);
    snprintf(t, sizeof(t), "to %s", to);
    if (stream.locked) state_line(y, C_COLOR_WARN, "This PC is locked", t);
    else if (paused) state_line(y, C_COLOR_WARN, "Paused", t);
    else if (!stream.watched) state_line(y, C_COLOR_WARN, "Nobody is watching", t);
    else state_line(y, C_COLOR_GOOD, "Streaming", t);
    y = c_group(&win, CX, y + 76, CW, "RIGHT NOW", 4);
    if (stream.fps) snprintf(pictures, sizeof(pictures), "%d a second", stream.fps);
    snprintf(data, sizeof(data), "%lld.%lld Mbit/s", stream.rate * 8 / 1000000, stream.rate * 8 / 100000 % 10);
    if (stream.delay >= 0) snprintf(delay, sizeof(delay), "%d ms", stream.delay);
    snprintf(now, sizeof(now), "%d %%", stream.quality);
    c_group_row(&win, CX, y, CW, 0, "Pictures", pictures);
    c_group_row(&win, CX, y + C_ROW_H, CW, 1, "Data", data);
    c_group_row(&win, CX, y + 2 * C_ROW_H, CW, 2, "Delay", delay);
    c_group_row(&win, CX, y + 3 * C_ROW_H, CW, 3, "Quality", now);
    y = c_group(&win, CX, y + 4 * C_ROW_H + 18, CW, "AT MOST", 1);
    c_group_row(&win, CX, y, CW, 0, "Quality", 0);
    for (int i = 2; i >= 0; i--) {
        x -= 84;
        if (c_button(&win, &ui, x, y + (C_ROW_H - C_BUTTON_H) / 2, 84, C_BUTTON_H, qualities[i].name, quality == qualities[i].quality)) {
            quality = qualities[i].quality;
            stream_quality(quality);
            c_pref_set_int("quality", C_PREF_INT, quality);
        }
        x -= C_SPACE;
    }
    y += C_ROW_H + 10;
    c_text_wrap(&win, CX + 4, y, CW - 8, "On a slow line it goes lower by itself. The other computer only sees the screen: "
                "it cannot type or click here.", C_FONT_NORMAL, c_theme.text_dim);
    y = win.h - 24 - C_BUTTON_H;
    if (c_button(&win, &ui, CX + CW - 120, y, 120, C_BUTTON_H, "End Stream", 1)) return 0;
    if (c_button(&win, &ui, CX + CW - 120 - C_SPACE - 100, y, 100, C_BUTTON_H, paused ? "Go On" : "Pause", 0)) {
        paused = !paused;
        stream_pause(paused);
    }
    return 1;
}

static int stream_window(const char *to) {
    char title[80];
    StreamInfo shown;
    memset(&shown, 0, sizeof(shown));
    quality = (int)c_pref_int("quality", qualities[1].quality);
    if (quality < STREAM_QUALITY_MIN || quality > 100) quality = qualities[1].quality;
    stream_start(to, quality);
    while (stream.state == C_CAPTURE_ASKING) {          /* (the system's question stands alone on the screen) */
        int wait = stream_step();
        if (wait < 0) return stream.state == C_CAPTURE_REFUSED;
        usleep((unsigned)wait * 1000);
    }
    snprintf(title, sizeof(title), "Streaming to %s", to);
    if (c_window_open(&win, W, 520, title, 0) < 0) { stream_end(); return 1; }
    for (int dirty = 1;;) {
        CEvent e;
        int wait = stream_step();
        if (wait < 0) return 0;
        if (c_event(&e, wait)) {
            if (e.type == EV_CLOSE) { stream_end(); return 0; }
            c_ui_event(&ui, &e);
            dirty = 1;
        }
        {   /* the numbers: once a second, and only when something else moved too (this window is in the stream) */
            StreamInfo now = stream;
            if (memcmp(&now, &shown, sizeof(now))) { shown = now; dirty = 1; }
        }
        if (!dirty) continue;
        dirty = 0;
        if (!draw_stream(to)) { stream_end(); return 0; }
        if (ui.clicked) { ui.clicked = 0; draw_stream(to); }        /* (what the click changed) */
        c_ui_end(&ui);
        c_present_changes(&win);
    }
}

/* --- Started at this PC: how it begins ---------------------------------------------------- */
static int streaming(void) {                            /* does somebody see a stream of us now? */
    CCaptureUse list[C_CAPTURES];
    int n = c_captures(list);
    for (int i = 0; i < n; i++) if (list[i].state == C_CAPTURE_ON && !strcmp(list[i].program, "streamer")) return 1;
    return 0;
}

static void command(int y, int row, const char *text) {
    c_group_row(&win, CX, y, HELP_W - 2 * CX, row, "", 0);
    c_text(&win, CX + 16, y + row * C_ROW_H + (C_ROW_H - c_font_height(C_FONT_MONO)) / 2, text, C_FONT_MONO, c_theme.text);
}

static void draw_help(void) {
    CNetInfo n;
    CSsh s;
    char me[40], who[80], t[200];
    int w = HELP_W - 2 * CX, y = 24;
    memset(&s, 0, sizeof(s));
    memset(&n, 0, sizeof(n));
    c_ssh(C_SSH_INFO, &s);
    c_net_info(&n);
    if (c_whoami(me, sizeof(me)) != 0) snprintf(me, sizeof(me), "NAME");
    c_ssh_me(who, sizeof(who));
    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);
    c_text(&win, CX, y, "This screen on your Mac", C_FONT_LARGE, c_theme.text);
    y += 40;
    y += c_text_wrap(&win, CX, y, w, "The Mac finds this PC by itself in the same network, and you are asked here every time. "
                     "It only sees the screen: it cannot type or click. The connection is encrypted.", C_FONT_NORMAL, c_theme.text_dim) + 20;
    y = c_group(&win, CX, y, w, "1.  AT THIS PC", 2);
    c_group_row(&win, CX, y, w, 0, "Remote Login", s.on ? "On" : 0);
    if (!s.on && c_button(&win, &ui, CX + w - 16 - 130, y + (C_ROW_H - C_BUTTON_H) / 2, 130, C_BUTTON_H, "Open Settings", 1))
        c_spawn_app("settings", 0);
    c_group_row(&win, CX, y + C_ROW_H, w, 1, "Network", n.state == 3 ? c_ip_text(n.ip) : "Not connected");
    y = c_group(&win, CX, y + 2 * C_ROW_H + 18, w, "2.  ON THE MAC, IN THE TERMINAL: THE FIRST TIME", 1);
    snprintf(t, sizeof(t), "ssh %s cat %s > viewer.py", who, VIEWER);
    command(y, 0, t);
    y += C_ROW_H + 10;
    y += c_text_wrap(&win, CX + 4, y, w - 8, "This fetches the program that shows the picture. A Mac that was never here before "
                     "needs a code: Settings, Remote Login, Show Code.", C_FONT_NORMAL, c_theme.text_dim) + 18;
    y = c_group(&win, CX, y, w, "3.  EVERY TIME", 1);
    snprintf(t, sizeof(t), strchr(me, ' ') ? "python3 viewer.py \"%s\"" : "python3 viewer.py %s", me);
    command(y, 0, t);
}

static int help_window(void) {
    if (c_window_open(&win, HELP_W, 500, "Streamer", 0) < 0) return 1;
    for (;;) {
        CEvent e;
        draw_help();
        c_ui_end(&ui);
        c_present_changes(&win);
        if (c_event(&e, 1000)) {
            if (e.type == EV_CLOSE) return 0;
            c_ui_event(&ui, &e);
        }
        if (streaming()) return 0;                      /* it has begun: that window takes over */
    }
}

/* The other computer says its name itself, and it stands in the system's question: only letters,
   digits and - _ . or a space, and not long. Nothing else it says can look like part of the question */
static const char *clean_name(const char *from) {
    static char name[33];
    int n = 0;
    while (*from && n < 28) {
        int c = c_utf8_decode(&from);
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c && strchr(" -_.", c) && c < 128) ||
            (c >= 0xC0 && c < 0x250 && c != 0xD7 && c != 0xF7)) n += c_utf8_encode(name + n, c);
    }
    name[n] = 0;
    return n ? name : "another computer";
}

int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "--to")) return stream_window(clean_name(argv[2]));
    return help_window();
}
