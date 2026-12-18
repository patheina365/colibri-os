/* Birdwatcher -- what the PC is doing right now (like the Activity Monitor on the Mac).
     Programs     every running program: processor, memory, App or System; end it
     Performance  processor and memory, the last two minutes as a graph
     Sensors      temperatures, fans, battery (from the device manager)
     History      which programs started and ended while Birdwatcher was open
   Ending a part of Colibri (taskbar, desktop, commands in /system) needs the
   password: the kernel refuses it otherwise. Every app may be ended after a question. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <colibri.h>

#define W 860
#define H 580
#define HIST 120                    /* samples kept for the graphs (one per second) */
#define ROW 32
#define CX (C_SIDEBAR_W + 24)
#define RED C_COLOR_BAD
#define ORANGE C_COLOR_WARN
#define GREEN C_COLOR_GOOD

static CWindow win;
static CUi ui;

enum { P_PROGRAMS, P_PERFORMANCE, P_SENSORS, P_HISTORY, PAGES };
static const CSidebarItem pages[PAGES] = {
    {"Programs", C_SYM_APPS, C_RGB(255, 149, 0)},
    {"Performance", C_SYM_COMPUTER, C_RGB(10, 132, 255)},
    {"Sensors", C_SYM_SYSTEM, C_RGB(255, 69, 58)},
    {"History", C_SYM_DOCUMENTS, C_RGB(142, 146, 160)},
};
static int page;

/* a button as wide as its word in the language now (c_button writes it bold), at least min */
static int button_w(const char *label, int min) {
    int w = c_text_width(c_tr(label), C_FONT_BOLD) + 28;
    return w > min ? w : min;
}

/* --- Measuring ---------------------------------------------------------------- */
typedef struct { int pid; unsigned long long cpu_ms; } Seen;
static CProcess procs[64];
static int nprocs;
static int cpu_tenths[64];          /* per row of procs: processor use in 1/10 % */
static Seen seen[64];
static int nseen;
static unsigned long long last_ms;
static CSysInfo info;
static int busy_tenths;             /* the whole processor, 1/10 % */
static CCoreInfo cores;             /* each core: how busy, who has it */
static int ncores;
static int resort = 3;              /* > 0: the program list is sorted again (counts down with every look; the first look has no processor numbers yet) */

static int cpu_hist[HIST], mem_hist[HIST], temp_hist[HIST], nhist;   /* percent, percent, 1/10 degrees */
static CHwSensor sensors[16];
static int nsensors;

typedef struct { char when[12]; char name[48]; int pid, ended; } Event;   /* (the sentence is made when it is shown: in the language then) */
static Event events[60];
static int nevents;

static void push(int *h, int v) {
    memmove(h, h + 1, (HIST - 1) * sizeof(int));
    h[HIST - 1] = v;
}

static void now_text(char *out, int max) {
    time_t t = time(0);
    struct tm *tm = localtime(&t);
    if (tm) snprintf(out, max, "%02d:%02d:%02d", tm->tm_hour, tm->tm_min, tm->tm_sec);
    else snprintf(out, max, "--:--:--");
}

static void log_event(const CProcess *p, int ended) {
    if (nevents == 60) memmove(events, events + 1, 59 * sizeof(Event)), nevents = 59;
    now_text(events[nevents].when, sizeof(events[nevents].when));
    snprintf(events[nevents].name, sizeof(events[nevents].name), "%s", p->name);
    events[nevents].pid = p->pid;
    events[nevents].ended = ended;
    nevents++;
}

static const Seen *find_seen(int pid) {
    for (int i = 0; i < nseen; i++) if (seen[i].pid == pid) return &seen[i];
    return 0;
}

static void measure(void) {
    static CProcess before[64];
    static int nbefore, first = 1;
    unsigned long long now, span;
    int idle = -1;

    if (resort) resort--;
    memcpy(before, procs, sizeof(procs));
    nbefore = nprocs;
    c_sysinfo(&info);
    nprocs = c_processes(procs, 64);
    if (nprocs < 0) nprocs = 0;
    now = info.uptime_ms;
    span = now > last_ms ? now - last_ms : 0;

    for (int i = 0; i < nprocs; i++) {
        const Seen *s = find_seen(procs[i].pid);
        unsigned long long used = s && procs[i].cpu_ms >= s->cpu_ms ? procs[i].cpu_ms - s->cpu_ms : 0;
        cpu_tenths[i] = span && s ? (int)(used * 1000 / span) : 0;
        if (cpu_tenths[i] > 1000) cpu_tenths[i] = 1000;
        if (!strcmp(procs[i].name, "Idle") && procs[i].system) idle = i;
    }
    busy_tenths = idle >= 0 && span && !first ? 1000 - cpu_tenths[idle] : 0;   /* the first look has nothing to compare with */
    if (busy_tenths < 0) busy_tenths = 0;
    ncores = c_cores(&cores);                           /* (each core's owner: the Performance page) */
    if (ncores > 1 && !first) {                         /* several cores: their average, as everywhere */
        CStats s;
        c_stats(&s);
        busy_tenths = s.cpu * 10;
    }

    /* who came, who went (not on the first look: everything would be "new") */
    if (!first) {
        for (int j = 0; j < nbefore; j++) {               /* the ended ones first: a restart reads "ended, started" */
            int is = 0;
            for (int i = 0; i < nprocs; i++) if (before[j].pid == procs[i].pid) is = 1;
            if (!is) log_event(&before[j], 1);
        }
        for (int i = 0; i < nprocs; i++) {
            int was = 0;
            for (int j = 0; j < nbefore; j++) if (before[j].pid == procs[i].pid) was = 1;
            if (!was) log_event(&procs[i], 0);
        }
    }

    nseen = 0;
    for (int i = 0; i < nprocs; i++) { seen[nseen].pid = procs[i].pid; seen[nseen].cpu_ms = procs[i].cpu_ms; nseen++; }
    last_ms = now;

    nsensors = c_sensors(sensors, 16);
    if (nsensors < 0) nsensors = 0;
    if (!first) {
        int temp = 0;
        for (int i = 0; i < nsensors; i++) if (sensors[i].kind == C_SENSOR_TEMP) { temp = sensors[i].value; break; }
        push(cpu_hist, busy_tenths / 10);
        push(mem_hist, info.mem_total ? (int)((info.mem_total - info.mem_free) * 100 / info.mem_total) : 0);
        push(temp_hist, temp);
        if (nhist < HIST) nhist++;
    }
    first = 0;
}

/* --- Small drawing helpers ----------------------------------------------------- */
/* A graph card: the last HIST values, 0..top, newest on the right */
static void graph(int x, int y, int w, int h, const int *hist, int top, CColor color) {
    int n = nhist < HIST ? nhist : HIST;
    c_round_rect(&win, x, y, w, h, 10, c_theme.surface);
    for (int k = 1; k < 4; k++) c_fill(&win, x + 10, y + h * k / 4, w - 20, 1, c_theme.line);
    if (n < 2 || top <= 0) return;
    {
        int px = -1, py = 0;
        for (int i = HIST - n; i < HIST; i++) {
            int v = hist[i] < 0 ? 0 : hist[i] > top ? top : hist[i];
            int gx = x + 8 + (w - 16) * i / (HIST - 1);         /* newest at the right, like on the Mac */
            int gy = y + h - 8 - (h - 16) * v / top;
            int nx = x + 8 + (w - 16) * (i + 1) / (HIST - 1);
            if (i < HIST - 1) c_fill(&win, gx, gy, nx - gx, y + h - 8 - gy, (color & 0x00FFFFFFu) | 0x38000000u);
            if (px >= 0) { c_line(&win, px, py, gx, gy, color); c_line(&win, px, py + 1, gx, gy + 1, color); }
            px = gx; py = gy;
        }
    }
}

/* --- Programs -------------------------------------------------------------------- */
enum { SORT_CPU, SORT_MEMORY, SORT_NAME };
static int sort_by = SORT_CPU, scroll, selected_pid = -1;   /* -1 = nothing (the kernel itself is pid 0) */
static int order[64];               /* the rows: index in procs */
static enum { ASK_NONE, ASK_SURE, ASK_PASSWORD } asking;
static char message[120];
static CColor message_color;

static int name_cmp(const char *a, const char *b) {       /* a = A: "birdwatcher" before "Colibri kernel" */
    for (;; a++, b++) {
        int x = (*a >= 'A' && *a <= 'Z') ? *a + 32 : *a, y = (*b >= 'A' && *b <= 'Z') ? *b + 32 : *b;
        if (x != y || !x) return x - y;
    }
}

static int cmp(const void *a, const void *b) {
    int i = *(const int *)a, j = *(const int *)b;
    if (sort_by == SORT_NAME) return name_cmp(procs[i].name, procs[j].name);
    if (sort_by == SORT_MEMORY) return procs[j].memory > procs[i].memory ? 1 : procs[j].memory < procs[i].memory ? -1 : 0;
    if (cpu_tenths[j] != cpu_tenths[i]) return cpu_tenths[j] - cpu_tenths[i];
    return name_cmp(procs[i].name, procs[j].name);
}

/* The rows stay where they are while the numbers change -- a list that sorts itself every
   second cannot be read or clicked. By processor and memory it is sorted once: when
   Birdwatcher opens and at a click on the heading. What ended leaves, what is new comes
   at the end. By name it is always in order (names do not change). */
static int build_rows(void) {
    static int kept[64], nkept;
    int rows = 0;
    for (int k = 0; k < nkept; k++)
        for (int i = 0; i < nprocs; i++) if (procs[i].pid == kept[k]) order[rows++] = i;
    for (int i = 0; i < nprocs; i++) {
        int there = procs[i].system && !strcmp(procs[i].name, "Idle");      /* idle time is not a program */
        for (int k = 0; k < nkept && !there; k++) there = procs[i].pid == kept[k];
        if (!there) order[rows++] = i;
    }
    if (resort || !nkept || sort_by == SORT_NAME) qsort(order, rows, sizeof(int), cmp);
    nkept = rows;
    for (int k = 0; k < rows; k++) kept[k] = procs[order[k]].pid;
    return rows;
}

static CProcess *selected(void) {
    for (int i = 0; i < nprocs; i++) if (procs[i].pid == selected_pid) return &procs[i];
    return 0;
}

static void end_selected(void) {
    CProcess *p = selected();
    int r;
    if (!p) return;
    r = c_kill(p->pid);
    if (r == 0) { snprintf(message, sizeof(message), c_tr("%s was ended."), p->name); message_color = c_theme.text_dim; selected_pid = -1; }
    else if (r == -C_EPERM) { snprintf(message, sizeof(message), c_tr("%s is part of Colibri: it needs the password."), p->name); message_color = RED; }
    else { snprintf(message, sizeof(message), c_tr("%s cannot be ended (the kernel keeps it)."), p->name); message_color = RED; }
    asking = ASK_NONE;
    measure();
}

static void ask_end(void) {
    CProcess *p = selected();
    message[0] = 0;
    if (!p) return;
    if (p->system && c_sudo(0, 0) != 0 && c_sudo(0, 0) != 1) asking = ASK_PASSWORD;   /* 0 = allowed now, 1 = no password set */
    else asking = ASK_SURE;
}

/* The bar at the bottom: "End PowerBird?" (for a part of Colibri the password is asked on a card, c_ask_sudo) */
static void ask_bar(int x, int y, int w) {
    CProcess *p = selected();
    char t[200];
    int we = button_w("End", 94), wc = button_w("Cancel", 90);
    if (!p) { asking = ASK_NONE; return; }
    c_round_rect(&win, x, y, w, 64, 10, c_theme.surface);
    snprintf(t, sizeof(t), c_tr(p->system ? "End %s? It is part of Colibri: the screen may stop working until a restart."
                                          : "End %s? Anything not saved in it is lost."), p->name);
    c_text_wrap(&win, x + 16, y + 12, w - 32 - we - wc - 26, t, C_FONT_NORMAL, c_theme.text);
    if (c_button(&win, &ui, x + w - 16 - we - 10 - wc, y + 17, wc, C_BUTTON_H, "Cancel", 0) || ui.key == K_ESC) asking = ASK_NONE;
    if (c_button(&win, &ui, x + w - 16 - we, y + 17, we, C_BUTTON_H, "End", 1) || ui.key == K_ENTER) end_selected();
}

static void header(int x, int y, const char *label, int key, int right_aligned) {
    label = c_tr(label);
    int w = c_text_width(label, C_FONT_BOLD);
    int lx = right_aligned ? x - w : x;
    CColor c = sort_by == key ? c_theme.accent : c_theme.text_dim;
    c_text(&win, lx, y, label, C_FONT_BOLD, c);
    if (ui.clicked && ui.my >= y - 4 && ui.my < y + 22 && ui.mx >= lx - 4 && ui.mx < lx + w + 4) { sort_by = key; resort = 1; scroll = 0; }
}

static void programs_page(int top) {
    int x = CX, w = win.w - CX - 24, right = x + w - 12, bottom = win.h - (asking == ASK_SURE ? 84 : 16) - (message[0] ? 28 : 0);
    int c_cpu = right - 250, c_mem = right - 130, c_kind = right;
    int list_top = top + 30, visible, rows;
    char t[64];

    header(x + 12, top + 4, "Program", SORT_NAME, 0);
    header(c_cpu, top + 4, "Processor", SORT_CPU, 1);
    header(c_mem, top + 4, "Memory", SORT_MEMORY, 1);
    c_text_right(&win, c_kind, top + 4, c_tr("Kind"), C_FONT_BOLD, c_theme.text_dim);
    c_fill(&win, x, list_top - 4, w, 1, c_theme.line);

    rows = build_rows();
    visible = (bottom - list_top) / ROW;
    if (scroll > rows - visible) scroll = rows - visible;
    if (scroll < 0) scroll = 0;

    c_clip(&win, x, list_top, w, bottom - list_top);
    for (int k = scroll; k < rows && k < scroll + visible + 1; k++) {
        CProcess *p = &procs[order[k]];
        int y = list_top + (k - scroll) * ROW, ty = y + (ROW - c_font_height(C_FONT_NORMAL)) / 2;
        int hover = !asking && c_ui_hover(&ui, x, y, w, ROW);
        int sel = p->pid == selected_pid;
        if (sel) c_round_rect(&win, x, y, w, ROW, 8, c_theme.accent);
        else if (hover) c_round_rect(&win, x, y, w, ROW, 8, c_theme.surface);
        else if ((k & 1)) c_round_rect(&win, x, y, w, ROW, 8, (c_theme.surface & 0x00FFFFFFu) | 0x50000000u);
        {
            CColor tc = sel ? c_theme.accent_text : c_theme.text, dim = sel ? c_theme.accent_text : c_theme.text_dim;
            c_text(&win, x + 12, ty, p->name, C_FONT_NORMAL, tc);
            snprintf(t, sizeof(t), "%d.%d %%", cpu_tenths[order[k]] / 10, cpu_tenths[order[k]] % 10);
            c_text_right(&win, c_cpu, ty, t, C_FONT_NORMAL, !sel && cpu_tenths[order[k]] >= 500 ? ORANGE : tc);
            c_size_text(t, sizeof(t), p->memory);
            c_text_right(&win, c_mem, ty, t, C_FONT_NORMAL, tc);
            c_text_right(&win, c_kind, ty, c_tr(p->system ? "System" : "App"), C_FONT_NORMAL, dim);
        }
        if (hover && ui.clicked && ui.my >= list_top && ui.my < bottom) { selected_pid = p->pid; message[0] = 0; asking = ASK_NONE; }
    }
    c_clip(&win, 0, 0, 0, 0);
    if (ui.wheel && ui.mx > x && ui.my > list_top && ui.my < bottom) scroll -= ui.wheel * 3;

    if (!asking && (ui.key == K_DOWN || ui.key == K_UP) && rows) {           /* walk through the list with the arrow keys */
        int at = -1;
        for (int k = 0; k < rows; k++) if (procs[order[k]].pid == selected_pid) at = k;
        at = ui.key == K_DOWN ? (at < 0 ? 0 : at + 1 < rows ? at + 1 : at) : (at <= 0 ? 0 : at - 1);
        selected_pid = procs[order[at]].pid;
        message[0] = 0;
        if (at < scroll) scroll = at;
        if (at >= scroll + visible) scroll = at - visible + 1;
    }
    if (message[0]) c_text(&win, x + 4, bottom + 6, message, C_FONT_NORMAL, message_color);
    if (asking == ASK_SURE) ask_bar(x, win.h - 80, w);
    else if (ui.key == K_DELETE && selected()) ask_end();
}

/* --- Performance ------------------------------------------------------------------ */
static void performance_page(int top) {
    int x = CX, w = win.w - CX - 24, gh = (win.h - top - 120 - (ncores > 1 ? 34 : 0)) / 2;
    char t[96], a[32], b[32];
    unsigned long long used = info.mem_total - info.mem_free;
    if (gh < 80) gh = 80;

    c_text(&win, x, top, c_tr("Processor"), C_FONT_BOLD, c_theme.text);
    snprintf(t, sizeof(t), c_tr("%d.%d %% busy"), busy_tenths / 10, busy_tenths % 10);
    c_text_right(&win, x + w, top, t, C_FONT_BOLD, busy_tenths >= 800 ? ORANGE : c_theme.accent);
    graph(x, top + 26, w, gh, cpu_hist, 100, C_RGB(10, 132, 255));

    if (ncores > 1) {                                   /* one small bar per core */
        int n = ncores > 64 ? 64 : ncores, gap = 6, bw = (w - gap * (n - 1)) / n, by = top + 26 + gh + 10;
        if (bw > 160) bw = 160;
        for (int i = 0; i < n; i++) {
            int bx = x + i * (bw + gap), asleep = i >= cores.active, load = cores.core[i].load;
            c_round_rect(&win, bx, by, bw, 8, 4, (c_theme.surface & 0x00FFFFFFu) | 0xA0000000u);
            if (!asleep && load > 0)
                c_round_rect(&win, bx, by, bw * (load > 100 ? 100 : load) / 100 < 8 ? 8 : bw * (load > 100 ? 100 : load) / 100, 8, 4,
                             load >= 80 ? ORANGE : cores.core[i].owner ? GREEN : C_RGB(10, 132, 255));
        }
        snprintf(t, sizeof(t), c_tr(!cores.multicore ? "%d cores, only one in use" : cores.active < ncores ? "%d cores, some asleep to save power" : "%d cores"), ncores);
        c_text(&win, x, by + 14, t, C_FONT_NORMAL, c_theme.text_dim);
        top += 34;
    }

    top += gh + 44;
    c_size_text(a, sizeof(a), used);
    c_size_text(b, sizeof(b), info.mem_total);
    c_text(&win, x, top, c_tr("Memory"), C_FONT_BOLD, c_theme.text);
    snprintf(t, sizeof(t), c_tr("%s of %s"), a, b);
    c_text_right(&win, x + w, top, t, C_FONT_BOLD, GREEN);
    graph(x, top + 26, w, gh, mem_hist, 100, GREEN);

    top += gh + 40;
    {
        unsigned long long s = info.uptime_ms / 1000;
        int programs = nprocs > 0 ? nprocs - 1 : 0;      /* without Idle */
        snprintf(t, sizeof(t), c_tr(programs == 1 ? "%d program  ·  running for %lluh %02llum  ·  %s" : "%d programs  ·  running for %lluh %02llum  ·  %s"),
                 programs, s / 3600, (s / 60) % 60, info.cpu);
        c_text(&win, x, top, t, C_FONT_NORMAL, c_theme.text_dim);
    }
}

/* --- Sensors ------------------------------------------------------------------------- */
static void sensors_page(int top) {
    int x = CX, w = win.w - CX - 24, sy, temps = 0;
    char t[96];
    if (!nsensors) {
        c_text_wrap(&win, x, top, w, c_tr("This PC tells Colibri nothing about its temperature, fans or battery yet. "
                    "The device manager reads them when it has a driver for the chip that measures them."),
                    C_FONT_NORMAL, c_theme.text_dim);
        return;
    }
    sy = c_group(&win, x, top, w, "MEASURED NOW", nsensors);
    for (int i = 0; i < nsensors; i++) {
        CHwSensor *s = &sensors[i];
        CColor col = c_theme.text;
        int ry = sy + i * C_ROW_H;
        if (s->kind == C_SENSOR_TEMP) {
            snprintf(t, sizeof(t), "%d.%d °C", s->value / 10, abs(s->value % 10));
            if (s->hot && s->value >= s->hot) col = RED;
            else if (s->hot && s->value >= s->hot - 150) col = ORANGE;
            temps++;
        } else if (s->kind == C_SENSOR_BATTERY) {
            CBattery b;
            char more[64] = "";
            if (c_battery(&b) == 0) c_battery_text(&b, more, sizeof(more));
            snprintf(t, sizeof(t), "%d %%  ·  %s", s->value, more);
            if (b.state == C_BATTERY_DISCHARGING && s->value <= C_BATTERY_LOW) col = RED;
        }
        else snprintf(t, sizeof(t), c_tr("%d rpm"), s->value);
        c_group_row(&win, x, ry, w, i, s->name, 0);
        c_text_right(&win, x + w - 16, ry + (C_ROW_H - c_font_height(C_FONT_NORMAL)) / 2, t, C_FONT_NORMAL, col);
    }
    if (temps) {
        int gy = sy + nsensors * C_ROW_H + 24, gh = win.h - gy - 50, most = 0;
        for (int i = 0; i < HIST; i++) if (temp_hist[i] > most) most = temp_hist[i];
        if (gh >= 70) {
            snprintf(t, sizeof(t), c_tr("%s, the last two minutes"), sensors[0].kind == C_SENSOR_TEMP ? sensors[0].name : c_tr("Temperature"));
            c_text(&win, x, gy, t, C_FONT_BOLD, c_theme.text);
            graph(x, gy + 26, w, gh, temp_hist, most < 800 ? 1000 : most + 100, RED);
        }
    }
}

/* --- History --------------------------------------------------------------------------- */
static int hist_scroll;
static void history_page(int top) {
    char t[96];
    int x = CX, w = win.w - CX - 24, bottom = win.h - 16, visible = (bottom - top) / ROW;
    if (!nevents) {
        c_text_wrap(&win, x, top, w, c_tr("Nothing yet. While Birdwatcher is open, it writes down every program that starts or ends."),
                    C_FONT_NORMAL, c_theme.text_dim);
        return;
    }
    if (hist_scroll > nevents - visible) hist_scroll = nevents - visible;
    if (hist_scroll < 0) hist_scroll = 0;
    c_clip(&win, x, top, w, bottom - top);
    for (int k = hist_scroll; k < nevents && k < hist_scroll + visible + 1; k++) {
        Event *e = &events[nevents - 1 - k];                          /* newest first */
        int y = top + (k - hist_scroll) * ROW, ty = y + (ROW - c_font_height(C_FONT_NORMAL)) / 2;
        if (k & 1) c_round_rect(&win, x, y, w, ROW, 8, (c_theme.surface & 0x00FFFFFFu) | 0x50000000u);
        c_circle(&win, x + 16, y + ROW / 2, 4, e->ended ? c_theme.text_dim : GREEN);
        c_text(&win, x + 32, ty, e->when, C_FONT_MONO, c_theme.text_dim);
        snprintf(t, sizeof(t), c_tr(e->ended ? "Ended %s (%d)" : "Started %s (%d)"), e->name, e->pid);
        c_text(&win, x + 120, ty, t, C_FONT_NORMAL, c_theme.text);
    }
    c_clip(&win, 0, 0, 0, 0);
    if (ui.wheel && ui.mx > x) hist_scroll -= ui.wheel * 3;
}

/* --- Window ------------------------------------------------------------------------------ */
static void draw(void) {
    int clicked, y, right = win.w;
    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);
    clicked = c_sidebar(&win, &ui, 0, pages, PAGES, page);
    if (clicked >= 0) { page = clicked; asking = ASK_NONE; message[0] = 0; }
    y = c_toolbar(&win, C_SIDEBAR_W, pages[page].label) + 12;
    if (page == P_PROGRAMS) {
        CProcess *p = selected();
        if (p && !asking && c_toolbar_button(&win, &ui, &right, button_w(p->system ? "End..." : "End", 110), p->system ? "End..." : "End", 1)) ask_end();
    }
    switch (page) {
    case P_PROGRAMS: programs_page(y); break;
    case P_PERFORMANCE: performance_page(y + 8); break;
    case P_SENSORS: sensors_page(y + 8); break;
    case P_HISTORY: history_page(y + 8); break;
    }
    if (asking == ASK_PASSWORD) {                       /* a part of Colibri: the sudo password first */
        CProcess *p = selected();
        char t[120];
        int a;
        if (!p) { asking = ASK_NONE; return; }
        snprintf(t, sizeof(t), c_tr("End %s?"), p->name);
        a = c_ask_sudo(&win, &ui, t, "It is part of Colibri: the screen may stop working until a restart.");
        if (a == 1) end_selected();
        if (a == 3) asking = ASK_NONE;
    }
}

int main(void) {
    CEvent e;
    unsigned long long next = 0;
    int dirty = 1;
    if (c_window_open(&win, W, H, "Birdwatcher", WINDOW_TRANSPARENT) < 0) return 1;
    c_window_min_size(&win, 640, 420);
    measure();
    draw();
    c_present(&win);
    next = info.uptime_ms + 1000;
    for (;;) {
        /* draw only when something happened or once a second: watching must not cost much itself */
        int got = c_event(&e, 200);
        c_sysinfo(&info);
        if (info.uptime_ms >= next) { measure(); next = info.uptime_ms + 1000; dirty = 1; }
        if (got) {
            if (e.type == EV_CLOSE) return 0;
            if (e.type == EV_RESIZE) c_window_resize(&win, e.x, e.y);
            c_ui_event(&ui, &e);
            dirty = 1;
        }
        if (!dirty) continue;
        draw();
        c_ui_end(&ui);
        c_present_changes(&win);
        dirty = 0;
    }
}
