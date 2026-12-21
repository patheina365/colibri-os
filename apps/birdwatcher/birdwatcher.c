/* Birdwatcher -- what the PC is doing right now (like the Activity Monitor on the Mac).
     Programs     every running program: processor, memory, App or System; end it
     Performance  processor (each core) and memory (what it is used for), the last two minutes as graphs
     Network      what comes and goes a second, the connection
     Drives       the drives and how saving to the stick goes
     Drivers      the drivers' helpers, the graphics card, the services
     Sensors      temperatures, fans, battery (from the device manager)
     History      which programs started and ended while Birdwatcher was open
   Every number comes from a system call the Terminal has too (cores, free, ip, disks, gpu, services).
   Ending a part of Colibri (taskbar, desktop, commands in /system) needs the
   password: the kernel refuses it otherwise. Every app may be ended after a question. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <colibri.h>

#define W 900
#define H 640
#define HIST 120                    /* samples kept for the graphs (one per second) */
#define ROW 32
#define CX (C_SIDEBAR_W + 24)
#define RED C_COLOR_BAD
#define ORANGE C_COLOR_WARN
#define GREEN C_COLOR_GOOD

static CWindow win;
static CUi ui;

enum { P_PROGRAMS, P_PERFORMANCE, P_NETWORK, P_DRIVES, P_DRIVERS, P_SENSORS, P_HISTORY, PAGES };
static const CSidebarItem pages[PAGES] = {
    {"Programs", C_SYM_APPS, C_RGB(255, 149, 0)},
    {"Performance", C_SYM_COMPUTER, C_RGB(10, 132, 255)},
    {"Network", C_SYM_NETWORK, C_RGB(48, 176, 199)},
    {"Drives", C_SYM_DOWNLOADS, C_RGB(162, 132, 94)},
    {"Drivers", C_SYM_GEAR, C_RGB(88, 86, 214)},
    {"Sensors", C_SYM_BATTERY, C_RGB(255, 69, 58)},
    {"History", C_SYM_DOCUMENTS, C_RGB(142, 146, 160)},
};
static int page;

/* a button as wide as its word in the language now (c_button writes it bold), at least min */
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
static int rx_hist[HIST], tx_hist[HIST];                            /* KB a second */
static CMemInfo mem;
static CNetInfo net, net_before;
static CWifiStatus wifi;
static char drives_text[4096], save_text[200], gpu_text[1024];
static int gpu_state, have_net_before;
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
    c_meminfo(&mem);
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
    net_before = net;
    if (c_net_info(&net) < 0) memset(&net, 0, sizeof(net));
    if (c_wifi_status(&wifi) < 0) memset(&wifi, 0, sizeof(wifi));
    if (c_disks(3, 0, 0, save_text, sizeof(save_text)) < 0) save_text[0] = 0;
    {
        static int round;
        if (round++ % 5 == 0) {                         /* the slower ones every 5 s */
            if (c_disks(0, 0, 0, drives_text, sizeof(drives_text)) < 0) drives_text[0] = 0;
            if (c_gpu(C_GPU_LIST, gpu_text, sizeof(gpu_text)) < 0) gpu_text[0] = 0;
        }
        gpu_state = c_gpu(C_GPU_STATE, 0, 1);
    }
    if (!first) {
        unsigned long long secs = span ? span : 1000;
        push(rx_hist, have_net_before && net.rx_bytes >= net_before.rx_bytes ? (int)((net.rx_bytes - net_before.rx_bytes) * 1000 / secs / 1024) : 0);
        push(tx_hist, have_net_before && net.tx_bytes >= net_before.tx_bytes ? (int)((net.tx_bytes - net_before.tx_bytes) * 1000 / secs / 1024) : 0);
    }
    have_net_before = 1;
    if (!first) {
        int temp = 0;
        for (int i = 0; i < nsensors; i++) if (sensors[i].kind == C_SENSOR_TEMP) { temp = sensors[i].value; break; }
        push(cpu_hist, busy_tenths / 10);
        push(mem_hist, mem.total ? (int)((mem.total - mem.free) * 100 / mem.total) : info.mem_total ? (int)((info.mem_total - info.mem_free) * 100 / info.mem_total) : 0);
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

/* One program, one row: the processes a program starts from itself (Firefox: one per website, Chrome does the
   same) are folded into the one that started them, with their processor and memory added -- like the Windows
   Task Manager. head_of[i] = the row process i belongs to; for a row: how many, and the sums */
static int head_of[64], members[64], group_cpu[64];
static unsigned long long group_mem[64];
static void fold(void) {
    for (int i = 0; i < nprocs; i++) { members[i] = 0; group_cpu[i] = 0; group_mem[i] = 0; }
    for (int i = 0; i < nprocs; i++) {
        int h = i;
        for (int depth = 0; depth < 8; depth++) {       /* up to the first one of this program */
            int up = -1;
            for (int j = 0; j < nprocs; j++)
                if (procs[j].pid == procs[h].parent && j != h && procs[j].path[0] && !strcmp(procs[j].path, procs[h].path)) up = j;
            if (up < 0) break;
            h = up;
        }
        head_of[i] = h;
        members[h]++;
        group_cpu[h] += cpu_tenths[i];
        group_mem[h] += procs[i].memory;
    }
}

static int cmp(const void *a, const void *b) {
    int i = *(const int *)a, j = *(const int *)b;
    if (sort_by == SORT_NAME) return name_cmp(procs[i].name, procs[j].name);
    if (sort_by == SORT_MEMORY) return group_mem[j] > group_mem[i] ? 1 : group_mem[j] < group_mem[i] ? -1 : 0;
    if (group_cpu[j] != group_cpu[i]) return group_cpu[j] - group_cpu[i];
    return name_cmp(procs[i].name, procs[j].name);
}

/* The rows stay where they are while the numbers change -- a list that sorts itself every
   second cannot be read or clicked. By processor and memory it is sorted once: when
   Birdwatcher opens and at a click on the heading. What ended leaves, what is new comes
   at the end. By name it is always in order (names do not change). */
static int build_rows(void) {
    static int kept[64], nkept;
    int rows = 0;
    fold();
    for (int k = 0; k < nkept; k++)
        for (int i = 0; i < nprocs; i++) if (procs[i].pid == kept[k] && head_of[i] == i) order[rows++] = i;
    for (int i = 0; i < nprocs; i++) {
        int there = (procs[i].system && !strcmp(procs[i].name, "Idle")) || head_of[i] != i;   /* idle time is not a program;
                                                                           a program's own helpers are in its row */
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
    for (int i = 0; i < nprocs; i++) if (&procs[i] != p && procs[head_of[i]].pid == p->pid) c_kill(procs[i].pid);   /* its helpers too */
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
    int we = c_button_width("End", 94), wc = c_button_width("Cancel", 90);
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
            if (members[order[k]] > 1) { snprintf(t, sizeof(t), "%s (%d)", p->name, members[order[k]]); c_text(&win, x + 12, ty, t, C_FONT_NORMAL, tc); }
            else c_text(&win, x + 12, ty, p->name, C_FONT_NORMAL, tc);
            snprintf(t, sizeof(t), "%d.%d %%", group_cpu[order[k]] / 10, group_cpu[order[k]] % 10);
            c_text_right(&win, c_cpu, ty, t, C_FONT_NORMAL, !sel && group_cpu[order[k]] >= 500 ? ORANGE : tc);
            c_size_text(t, sizeof(t), group_mem[order[k]]);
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
/* One row of a legend: a colour dot, a word, an amount */
static void legend(int x, int y, CColor col, const char *label, unsigned long long bytes) {
    char t[32];
    c_circle(&win, x + 5, y + 9, 5, col);
    c_text(&win, x + 16, y, c_tr(label), C_FONT_NORMAL, c_theme.text);
    c_size_text(t, sizeof(t), bytes);
    c_text(&win, x + 16 + c_text_width(c_tr(label), C_FONT_NORMAL) + 8, y, t, C_FONT_NORMAL, c_theme.text_dim);
}

static void performance_page(int top) {
    int x = CX, w = win.w - CX - 24, n = ncores > 64 ? 64 : ncores, per_row, rows_c, cell, gh;
    char t[96], a[32], b[32];
    unsigned long long total = mem.total ? mem.total : info.mem_total, used = total - (mem.total ? mem.free : info.mem_free);

    per_row = n > 8 ? (n + 1) / 2 : n;                  /* the cores: one or two rows of small cards */
    rows_c = n > 1 ? (n + per_row - 1) / per_row : 0;
    cell = rows_c ? 46 : 0;
    gh = (win.h - top - 150 - rows_c * cell) / 2;
    if (gh < 70) gh = 70;

    c_text(&win, x, top, c_tr("Processor"), C_FONT_BOLD, c_theme.text);
    snprintf(t, sizeof(t), c_tr("%d.%d %% busy"), busy_tenths / 10, busy_tenths % 10);
    c_text_right(&win, x + w, top, t, C_FONT_BOLD, busy_tenths >= 800 ? ORANGE : c_theme.accent);
    graph(x, top + 26, w, gh, cpu_hist, 100, C_RGB(10, 132, 255));
    top += 26 + gh + 10;

    if (n > 1) {                                        /* every core on its own: how busy, who has it to itself */
        int gap = 8, cw = (w - gap * (per_row - 1)) / per_row;
        for (int i = 0; i < n; i++) {
            int cx = x + (i % per_row) * (cw + gap), cy = top + (i / per_row) * cell, asleep = i >= cores.active;
            int load = cores.core[i].load > 100 ? 100 : cores.core[i].load;
            CColor col = load >= 80 ? ORANGE : cores.core[i].owner ? GREEN : C_RGB(10, 132, 255);
            c_round_rect(&win, cx, cy, cw, cell - 8, 8, c_theme.surface);
            snprintf(t, sizeof(t), asleep ? "%d" : "%d  %d %%", i, load);
            c_text(&win, cx + 8, cy + 4, asleep ? c_tr("asleep") : t, C_FONT_NORMAL, asleep ? c_theme.text_dim : c_theme.text);
            c_round_rect(&win, cx + 8, cy + cell - 18, cw - 16, 5, 2, c_theme.surface2);
            if (!asleep && load) c_round_rect(&win, cx + 8, cy + cell - 18, (cw - 16) * load / 100 < 5 ? 5 : (cw - 16) * load / 100, 5, 2, col);
        }
        top += rows_c * cell;
        snprintf(t, sizeof(t), c_tr(!cores.multicore ? "%d cores, only one in use" : cores.active < ncores ? "%d cores, some asleep to save power" : "%d cores"), ncores);
        c_text(&win, x, top, t, C_FONT_NORMAL, c_theme.text_dim);
        top += 28;
    }

    c_size_text(a, sizeof(a), used);
    c_size_text(b, sizeof(b), total);
    c_text(&win, x, top, c_tr("Memory"), C_FONT_BOLD, c_theme.text);
    snprintf(t, sizeof(t), c_tr("%s of %s"), a, b);
    c_text_right(&win, x + w, top, t, C_FONT_BOLD, GREEN);
    top += 26;
    if (mem.total) {                                    /* what it is used for: one bar, in parts */
        static const CColor cols[4] = {C_RGB(52, 199, 89), C_RGB(10, 132, 255), C_RGB(142, 146, 160), C_RGB(175, 82, 222)};
        unsigned long long part[4] = {mem.programs, mem.files, mem.system, mem.zipped_size};
        int bx = x;
        c_round_rect(&win, x, top, w, 12, 6, c_theme.surface);
        for (int k = 0; k < 4; k++) {
            int pw = (int)((unsigned long long)w * part[k] / mem.total);
            if (pw > 0) c_fill(&win, bx, top, pw, 12, cols[k]);
            bx += pw;
        }
        top += 20;
        legend(x, top, cols[0], "Programs", mem.programs);
        legend(x + w / 4, top, cols[1], "Files", mem.files);
        legend(x + w / 2, top, cols[2], "System", mem.system);
        legend(x + w * 3 / 4, top, cols[3], "Packed", mem.zipped_size);
        top += 22;
        c_size_text(a, sizeof(a), mem.shared);
        c_size_text(b, sizeof(b), mem.zipped);
        snprintf(t, sizeof(t), c_tr(mem.zipped ? "Shared by several programs: %s (counted once). Not used for a while and packed: %s." : "Shared by several programs: %s (counted once)."), a, b);
        c_text(&win, x, top, t, C_FONT_NORMAL, c_theme.text_dim);
        top += 26;
    }
    graph(x, top, w, gh, mem_hist, 100, GREEN);
    top += gh + 16;
    {
        unsigned long long s = info.uptime_ms / 1000;
        int programs = nprocs > 0 ? nprocs - 1 : 0;      /* without Idle */
        snprintf(t, sizeof(t), c_tr(programs == 1 ? "%d program  ·  running for %lluh %02llum  ·  %s" : "%d programs  ·  running for %lluh %02llum  ·  %s"),
                 programs, s / 3600, (s / 60) % 60, info.cpu);
        c_text(&win, x, top, t, C_FONT_NORMAL, c_theme.text_dim);
    }
}

/* --- Network ---------------------------------------------------------------------------- */
static void rate_text(char *t, int max, int kb) {
    if (kb >= 1024) snprintf(t, max, "%d.%d MB/s", kb / 1024, kb % 1024 * 10 / 1024);
    else snprintf(t, max, "%d KB/s", kb);
}
static int hist_top(const int *h) {
    int most = 0;
    for (int i = 0; i < HIST; i++) if (h[i] > most) most = h[i];
    return most < 16 ? 16 : most + most / 4;
}
static void network_page(int top) {
    int x = CX, w = win.w - CX - 24, gh, sy;
    char t[160], a[32], b[32];
    const char *how = net.state == 3 ? (net.wifi ? "WiFi" : "Cable") : net.state == 2 ? "Getting an address ..." : net.state == 1 ? "No cable" : "No network card";
    sy = c_group(&win, x, top, w, "CONNECTION", 3);
    if (net.wifi && wifi.state == 4) snprintf(t, sizeof(t), c_tr("%s  ·  %s  ·  signal %d %%"), c_tr(how), wifi.ssid, wifi.signal);
    else snprintf(t, sizeof(t), "%s", c_tr(how));
    c_group_row(&win, x, sy, w, 0, "Network", t);
    snprintf(t, sizeof(t), "%s", net.state == 3 ? c_ip_text(net.ip) : "-");
    c_group_row(&win, x, sy + C_ROW_H, w, 1, "Address", t);
    c_size_text(a, sizeof(a), net.rx_bytes);
    c_size_text(b, sizeof(b), net.tx_bytes);
    snprintf(t, sizeof(t), c_tr("%s in  ·  %s out"), a, b);
    c_group_row(&win, x, sy + 2 * C_ROW_H, w, 2, "Since the start", t);
    top = sy + 3 * C_ROW_H + 22;
    gh = (win.h - top - 80) / 2;
    if (gh < 60) gh = 60;
    c_text(&win, x, top, c_tr("Coming in"), C_FONT_BOLD, c_theme.text);
    rate_text(t, sizeof(t), rx_hist[HIST - 1]);
    c_text_right(&win, x + w, top, t, C_FONT_BOLD, C_RGB(48, 176, 199));
    graph(x, top + 24, w, gh, rx_hist, hist_top(rx_hist), C_RGB(48, 176, 199));
    top += 24 + gh + 14;
    c_text(&win, x, top, c_tr("Going out"), C_FONT_BOLD, c_theme.text);
    rate_text(t, sizeof(t), tx_hist[HIST - 1]);
    c_text_right(&win, x + w, top, t, C_FONT_BOLD, ORANGE);
    graph(x, top + 24, w, gh, tx_hist, hist_top(tx_hist), ORANGE);
}

/* --- Text from a system call, line by line (drives, graphics cards) ----------------------- */
static int text_lines(int x, int y, int w, int bottom, const char *text) {
    char line[200];
    const char *s = text;
    int fh = c_font_height(C_FONT_NORMAL) + 4;
    while (*s && y + fh <= bottom) {
        int n = 0;
        while (s[n] && s[n] != '\n') n++;
        snprintf(line, sizeof(line), "%.*s", n < 199 ? n : 199, s);
        c_text(&win, x, y, line, !strncmp(line, "Drive ", 6) ? C_FONT_BOLD : C_FONT_NORMAL, !strncmp(line, "Drive ", 6) ? c_theme.text : c_theme.text_dim);
        y += fh;
        s += n;
        if (*s) s++;
    }
    (void)w;
    return y;
}

/* --- Drives ---------------------------------------------------------------------------- */
static void drives_page(int top) {
    int x = CX, w = win.w - CX - 24;
    char t[220];
    c_text(&win, x, top, c_tr("Saving to the stick"), C_FONT_BOLD, c_theme.text);
    snprintf(t, sizeof(t), "%s", save_text);
    { char *nl = strchr(t, '\n'); if (nl) *nl = 0; }
    c_text_wrap(&win, x, top + 24, w, t, C_FONT_NORMAL, c_theme.text_dim);
    top += 70;
    c_text(&win, x, top, c_tr("Drives"), C_FONT_BOLD, c_theme.text);
    c_clip(&win, x, top + 24, w, win.h - top - 40);
    text_lines(x, top + 28, w, win.h - 16, drives_text[0] ? drives_text : c_tr("Reading the drives ..."));
    c_clip(&win, 0, 0, 0, 0);
}

/* --- Drivers: their helpers, the graphics card, the services ------------------------------ */
static void drivers_page(int top) {
    int x = CX, w = win.w - CX - 24, sy, rows = 0, fh = c_font_height(C_FONT_NORMAL);
    char t[160];
    static const char *const helpers[] = {"WiFi driver", "Nvidia driver", "Saving files", "Battery"};
    for (int i = 0; i < nprocs; i++)
        for (int k = 0; k < 4; k++) rows += !strcmp(procs[i].name, helpers[k]);
    sy = c_group(&win, x, top, w, "DRIVERS' HELPERS", rows ? rows : 1);
    if (!rows) c_group_row(&win, x, sy, w, 0, "None running now", 0);
    rows = 0;
    for (int i = 0; i < nprocs; i++)
        for (int k = 0; k < 4; k++) {
            int core = -1;
            if (strcmp(procs[i].name, helpers[k])) continue;
            for (int c = 0; c < ncores && c < 64; c++) if (cores.core[c].pid == procs[i].pid) core = c;
            if (core >= 0) snprintf(t, sizeof(t), c_tr("working on core %d  ·  %d.%d %%"), core, cpu_tenths[i] / 10, cpu_tenths[i] % 10);
            else snprintf(t, sizeof(t), "%s", c_tr("waiting for work"));
            c_group_row(&win, x, sy + rows * C_ROW_H, w, rows, procs[i].name, 0);
            c_text_right(&win, x + w - 16, sy + rows * C_ROW_H + (C_ROW_H - fh) / 2, t, C_FONT_NORMAL, core >= 0 ? GREEN : c_theme.text_dim);
            rows++;
        }
    top = sy + (rows ? rows : 1) * C_ROW_H + 22;

    c_text(&win, x, top, c_tr("Graphics"), C_FONT_BOLD, c_theme.text);
    snprintf(t, sizeof(t), c_tr("Picture %d x %d  ·  Nvidia driver: %s"), info.screen_w, info.screen_h,
             c_tr(gpu_state == C_GPU_WORKING ? "working" : gpu_state == C_GPU_OFF ? "stopped (it hung or crashed: restart the PC)" : "idle"));
    c_text(&win, x, top + 24, t, C_FONT_NORMAL, gpu_state == C_GPU_OFF ? RED : c_theme.text_dim);
    top = text_lines(x, top + 24 + fh + 6, w, top + 24 + fh + 6 + 3 * (fh + 4), gpu_text) + 18;

    {
        CService s;
        int n = c_service_get(0, &s);
        if (n <= 0) return;
        sy = c_group(&win, x, top, w, "SERVICES", n);
        for (int i = 0; i < n && c_service_get(i, &s) >= 0 && sy + i * C_ROW_H < win.h - 10; i++) {
            const char *state = s.state == C_SERVICE_RUNNING ? "Running" : s.state == C_SERVICE_OFF ? "Off" : s.state == C_SERVICE_FAILED ? "Failed" : "Waiting";
            c_group_row(&win, x, sy + i * C_ROW_H, w, i, s.name, 0);
            c_text_right(&win, x + w - 16, sy + i * C_ROW_H + (C_ROW_H - fh) / 2, c_tr(state), C_FONT_NORMAL,
                         s.state == C_SERVICE_FAILED ? RED : s.state == C_SERVICE_RUNNING ? GREEN : c_theme.text_dim);
        }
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
        if (p && !asking && c_toolbar_button(&win, &ui, &right, c_button_width(p->system ? "End..." : "End", 110), p->system ? "End..." : "End", 1)) ask_end();
    }
    switch (page) {
    case P_PROGRAMS: programs_page(y); break;
    case P_PERFORMANCE: performance_page(y + 8); break;
    case P_NETWORK: network_page(y + 8); break;
    case P_DRIVES: drives_page(y + 8); break;
    case P_DRIVERS: drivers_page(y + 8); break;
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
