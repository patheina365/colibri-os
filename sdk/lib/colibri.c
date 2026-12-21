/* Colibri OS -- windows, drawing and controls for programs */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <math.h>
#include <sys/stat.h>
#include "colibri.h"

#include "font.h"

CTheme c_theme;

/* --- System calls -------------------------------------------------------- */
int c_spawn(const char *p) { return (int)c_syscall(SYS_SPAWN, (long)p, 0, 0, 0, 0); }
int c_spawn_with(const char *p, const char *file) { return (int)c_syscall(SYS_SPAWN, (long)p, (long)file, 0, 0, 0); }
int c_setting(int nr) { return (int)c_syscall(SYS_SETTING_GET, nr, 0, 0, 0, 0); }
void c_setting_set(int nr, int v) { c_syscall(SYS_SETTING_SET, nr, v, 0, 0, 0); }
int c_sysinfo(CSysInfo *i) { return (int)c_syscall(SYS_SYSINFO, (long)i, 0, 0, 0, 0); }
int c_processes(CProcess *l, int max) { return (int)c_syscall(SYS_PROCESSES, (long)l, max, 0, 0, 0); }
int c_kill(int pid) { return (int)c_syscall(SYS_KILL, pid, 0, 0, 0, 0); }
void c_window_move(CWindow *win, int x, int y) { c_syscall(SYS_WINDOW_MOVE, win->id, x, y, 0, 0); }
int c_windows(CWindowInfo *list, int max) { return (int)c_syscall(SYS_WINDOWS, (long)list, max, 0, 0, 0); }
int c_window_action(int id, int action) { return (int)c_syscall(SYS_WINDOW_ACTION, id, action, 0, 0, 0); }
void c_reboot(void) { c_syscall(SYS_REBOOT, 0, 0, 0, 0, 0); }
int c_lock(void) { return (int)c_syscall(SYS_LOCK, 0, 0, 0, 0, 0); }
/* The menus as the app gave them (English): when the language changes, c_event sends them again */
static char menu_en[4096];
static int menu_win = -1;

static int menu_send(void) {
    static char t[4096];
    int n = 0;
    for (char *line = menu_en; *line && n < (int)sizeof(t) - 200; ) {
        char *f[4] = {line, 0, 0, 0}, *end = strchr(line, '\n');
        if (!end) break;
        *end = 0;
        for (int k = 1; k < 4; k++) { f[k] = strchr(f[k - 1], '\t'); if (!f[k]) break; *f[k]++ = 0; }
        if (f[3]) {
            char keys[40];
            n += snprintf(t + n, sizeof(t) - n, "%s\t%s\t%s\t%s\n", c_tr(f[0]), c_tr(f[1]), c_tr_keys(f[2], keys, sizeof(keys)), f[3]);
            for (int k = 1; k < 4; k++) f[k][-1] = '\t';
        }
        *end = '\n';
        line = end + 1;
    }
    return (int)c_syscall(SYS_MENU_SET, menu_win, (long)t, n, 0, 0);
}

int c_menu_set(CWindow *win, const CMenuItem *items, int count) {
    int n = 0;
    for (int i = 0; i < count && n < (int)sizeof(menu_en) - 200; i++)
        n += snprintf(menu_en + n, sizeof(menu_en) - n, "%s\t%s\t%s\t%d\n", items[i].menu, items[i].item,
                      items[i].keys ? items[i].keys : "", items[i].id);
    menu_win = win->id;
    return menu_send();
}
int c_menu_get(int window_id, char *text, int max) { return (int)c_syscall(SYS_MENU_GET, window_id, (long)text, max, 0, 0); }
int c_menu_pick(int window_id, int item) { return (int)c_syscall(SYS_MENU_PICK, window_id, item, 0, 0, 0); }

/* --- Network --- */
int c_net_info(CNetInfo *out) { return (int)c_syscall(SYS_NET_INFO, (long)out, 0, 0, 0, 0); }
int c_dns_lookup(const char *name, unsigned *ip, int timeout_ms) { return (int)c_syscall(SYS_DNS, (long)name, (long)ip, timeout_ms, 0, 0); }
int c_tcp_connect(unsigned ip, int port, int timeout_ms) { return (int)c_syscall(SYS_TCP_CONNECT, ip, port, timeout_ms, 0, 0); }
int c_tcp_send(int h, const void *buf, int len) {
    const char *p = buf;
    while (len > 0) {
        int n = (int)c_syscall(SYS_TCP_SEND, h, (long)p, len, 0, 0);
        if (n < 0) return n;
        p += n; len -= n;
    }
    return 0;
}
int c_tcp_send_some(int h, const void *buf, int len) { return (int)c_syscall(SYS_TCP_SEND, h, (long)buf, len, 1, 0); }
int c_tcp_recv(int h, void *buf, int max, int timeout_ms) { return (int)c_syscall(SYS_TCP_RECV, h, (long)buf, max, timeout_ms, 0); }
void c_tcp_close(int h) { c_syscall(SYS_TCP_CLOSE, h, 0, 0, 0, 0); }
int c_tcp_listen(int port) { return (int)c_syscall(SYS_TCP_LISTEN, port, 0, 0, 0, 0); }
int c_tcp_accept(int listener, unsigned *ip, int *port) {
    unsigned peer[2] = {0, 0};
    int h = (int)c_syscall(SYS_TCP_ACCEPT, listener, (long)peer, 0, 0, 0);
    if (h >= 0) { *ip = peer[0]; *port = (int)peer[1]; }
    return h;
}
void c_tcp_unlisten(int listener) { c_syscall(SYS_TCP_UNLISTEN, listener, 0, 0, 0, 0); }
int c_ssh(int what, CSsh *info) { return (int)c_syscall(SYS_SSH, what, (long)info, 0, 0, 0); }
int c_ssh_forget(const char *key) { return (int)c_syscall(SYS_SSH, C_SSH_FORGET, (long)key, 0, 0, 0); }
int c_ssh_check_code(const char *code) { return (int)c_syscall(SYS_SSH, C_SSH_CHECK_CODE, (long)code, 0, 0, 0); }
int c_cores(CCoreInfo *info) { return (int)c_syscall(SYS_CORES, 0, (long)info, 0, 0, 0); }
int c_cores_request(int n) { return (int)c_syscall(SYS_CORES, 1, n, 0, 0, 0); }
int c_cores_enable(int on) { return (int)c_syscall(SYS_CORES, 2, on, 0, 0, 0); }
int c_ping(unsigned ip, int timeout_ms) { return (int)c_syscall(SYS_PING, ip, timeout_ms, 0, 0, 0); }
int c_ping_ex(unsigned ip, int timeout_ms, int ttl, CPingResult *r) { return (int)c_syscall(SYS_PING, ip, timeout_ms, ttl, (long)r, 0); }
const char *c_ip_text(unsigned ip) {
    static char t[20];
    snprintf(t, sizeof(t), "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
    return t;
}
int c_window_glass_top(CWindow *win, int pixels) { return (int)c_syscall(SYS_WINDOW_GLASS_TOP, win->id, pixels, 0, 0, 0); }

/* --- Drag and drop between programs (see colibri.h) ------------------------ */
int c_drag_start(int kind, const char *text, CWindow *pic) {
    int size = pic && pic->w == pic->h && pic->scale == c_scale() ? pic->w : 0;
    return (int)c_syscall(SYS_DRAG_START, kind, (long)text, text ? (long)strlen(text) : 0, size ? (long)pic->pixels : 0, size);
}
int c_drag_get(int *kind, char *out, int max) { return (int)c_syscall(SYS_DRAG_GET, (long)kind, (long)out, max, 0, 0); }
int c_drag_accept(int taken) { return (int)c_syscall(SYS_DRAG_ACCEPT, taken, 0, 0, 0, 0); }
/* the files let go here (a line each, taken over: they stay where they are), 0 = it was no drop of files */
static char *dropped_files(const CEvent *e) {
    static char got[C_DRAG_TEXT];
    int kind = 0;
    if (e->type != EV_DROP) return 0;
    if (c_drag_get(&kind, got, sizeof(got)) < 0 || kind != C_DRAG_FILES) { c_drag_accept(0); return 0; }
    c_drag_accept(0);
    return got;
}
int c_drop_file(const CEvent *e, char *path, int max) {
    char *got;
    struct stat st;
    if (max < 2 || !(got = dropped_files(e))) return 0;
    got[strcspn(got, "\n")] = 0;
    if (stat(got, &st) < 0 || S_ISDIR(st.st_mode)) return 0;
    snprintf(path, (size_t)max, "%s", got);
    return 1;
}
int c_drop_names(const CEvent *e, char *out, int max) {
    char *got;
    int n = 0;
    if (max < 4 || !(got = dropped_files(e))) return 0;
    for (char *line = got, *next; line && *line; line = next) {
        int quote = strcspn(line, " \t'\"$`\\&;|<>()*?") < strcspn(line, "\n"), need;
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        need = (int)strlen(line) + 4;                    /* (two quotes, the space, the 0 ...) */
        if (quote) for (const char *c = line; *c; c++) need += strchr("\"$`\\", *c) != 0;    /* (... and a \ before each of these) */
        if (n + need > max) break;
        if (quote) out[n++] = '"';
        for (char *c = line; *c; c++) {
            if (quote && strchr("\"$`\\", *c)) out[n++] = '\\';
            out[n++] = *c;
        }
        if (quote) out[n++] = '"';
        out[n++] = ' ';
    }
    out[n] = 0;
    return n;
}
int c_cursor_show(int visible) { return (int)c_syscall(SYS_CURSOR, visible, 0, 0, 0, 0); }
int c_cursor_image(CWindow *win, const uint32_t *px, int w, int h, int hx, int hy) {
    return (int)c_syscall(SYS_CURSOR_IMAGE, win->id, (long)px, (long)(w | h << 16), (long)(hx | hy << 16), 0);
}
int c_cursor_shape(CWindow *win, int shape) { return (int)c_syscall(SYS_CURSOR_IMAGE, win->id, 0, shape, 0, 0); }
int c_window_for(CWindow *win, int pid) { return (int)c_syscall(SYS_WINDOW_FOR, win->id, pid, 0, 0, 0); }
int c_random_bytes(void *buf, size_t n) {
    for (size_t k = 0; k < n; k += 4096) {          /* (the kernel gives at most 4096 at a time) */
        size_t m = n - k < 4096 ? n - k : 4096;
        if (c_syscall(SYS_RANDOM, (long)((char *)buf + k), (long)m, 0, 0, 0) < 0) return -1;
    }
    return 0;
}
int c_game_mode(int what) { return (int)c_syscall(SYS_GAME_MODE, (long)what, 0, 0, 0, 0); }

int c_stats(CStats *s) {
    static CCoreInfo ci;
    static CHwSensor sens[16];
    CSysInfo si;
    int n, sum = 0;
    memset(s, 0, sizeof(*s));
    if (c_sysinfo(&si) == 0) { s->mem_total = si.mem_total; s->mem_used = si.mem_total - si.mem_free; }
    n = c_cores(&ci);
    if (n > 0) {
        s->cores = ci.online;
        s->active = ci.active > 0 ? ci.active : n;
        for (int i = 0; i < n && i < 64; i++) s->core_load[i] = ci.core[i].load;
        for (int i = 0; i < s->active && i < 64; i++) sum += ci.core[i].load;
        s->cpu = s->active ? sum / s->active : 0;
    }
    n = c_sensors(sens, 16);
    for (int i = 0; i < n; i++) if (sens[i].kind == C_SENSOR_TEMP) { s->temp = sens[i].value; break; }
    s->game_pid = c_game_mode(C_GAME_WHO);
    s->fps = s->game_pid ? c_game_mode(C_GAME_FPS) : 0;
    return 0;
}

int c_program_pid(const char *name) {
    static CProcess list[64];
    int n = c_processes(list, 64);
    for (int i = 0; i < n; i++) if (!strcmp(list[i].name, name)) return list[i].pid;
    return 0;
}

const char *const c_overlay_names[C_OV_COUNT] = {"Pictures a second", "Processor", "Memory", "Temperature", "Clock"};
int c_overlay_get(int n, int *x, int *y) {
    char k[32];
    int size;
    snprintf(k, sizeof(k), "playbird.overlay.%d.x", n);
    if (x) *x = (int)c_pref_int(k, -1);
    snprintf(k, sizeof(k), "playbird.overlay.%d.y", n);
    if (y) *y = (int)c_pref_int(k, -1);
    snprintf(k, sizeof(k), "playbird.overlay.%d", n);
    size = (int)c_pref_int(k, 0);
    return size < 0 || size > 2 ? 0 : size;
}
void c_overlay_set(int n, int size, int x, int y) {
    char k[32];
    snprintf(k, sizeof(k), "playbird.overlay.%d", n);
    c_pref_set_int(k, C_PREF_INT, size);
    snprintf(k, sizeof(k), "playbird.overlay.%d.x", n);
    c_pref_set_int(k, C_PREF_INT, x);
    snprintf(k, sizeof(k), "playbird.overlay.%d.y", n);
    c_pref_set_int(k, C_PREF_INT, y);
}

int c_canvas(CWindow *c, int w, int h) {
    memset(c, 0, sizeof(*c));
    c->id = -1;
    c->w = w;
    c->h = h;
    c->scale = c_scale();
    c->pw = w * c->scale;
    c->ph = h * c->scale;
    c->pixels = calloc((size_t)c->pw * c->ph, 4);
    if (!c->pixels) return -1;
    c_clip(c, 0, 0, 0, 0);
    return 0;
}
void c_canvas_free(CWindow *c) { free(c->pixels); c->pixels = 0; }
int c_power_later(int mode, int seconds) { return (int)c_syscall(SYS_POWER_LATER, mode, seconds, 0, 0, 0); }
int c_notify(const char *text) {
    long n = 0;
    text = c_tr(text);
    while (text[n] && n < 255) n++;
    while (n && text[n] && ((unsigned char)text[n] & 0xC0) == 0x80) n--;     /* (cut between letters, not inside one) */
    return n ? (int)c_syscall(SYS_NOTIFY, (long)text, n, 0, 0, 0) : 0;
}
int c_event_fd(void) { return (int)c_syscall(SYS_EVENT_FD, 0, 0, 0, 0, 0); }
int c_service_get(int index, CService *out) { return (int)c_syscall(SYS_SERVICES, C_SERVICES_GET, index, 0, (long)out, 0); }
int c_service_set(int what, const char *name) { return (int)c_syscall(SYS_SERVICES, what, 0, (long)name, 0, 0); }
int c_copy_text(const char *text, size_t n) { return (int)c_syscall(SYS_CLIPBOARD, C_CLIPBOARD_SET, (long)text, (long)n, 0, 0); }
char *c_paste_text(size_t *n) {
    long all = c_syscall(SYS_CLIPBOARD, C_CLIPBOARD_GET, 0, 0, 0, 0), got;
    char *t = all > 0 ? malloc((size_t)all + 1) : 0;
    if (!t) return 0;
    got = c_syscall(SYS_CLIPBOARD, C_CLIPBOARD_GET, (long)t, all, 0, 0);       /* (it may have changed meanwhile) */
    if (got <= 0) { free(t); return 0; }
    if (got > all) got = all;
    t[got] = 0;
    if (n) *n = (size_t)got;
    return t;
}
int c_meminfo(CMemInfo *m) { return (int)c_syscall(SYS_MEMINFO, (long)m, 0, 0, 0, 0); }
int c_wifi(int what, char *text, int max) { return (int)c_syscall(SYS_WIFI, what, (long)text, max, 0, 0); }
int c_wifi_status(CWifiStatus *st) { return c_wifi(7, (char *)st, sizeof(*st)) == (int)sizeof(*st) ? 0 : -1; }

int c_wifi_join_start(CWifiJoin *j, const char *name, const char *password) {
    snprintf(j->name, sizeof(j->name), "%s", name);
    j->since = c_millis();
    j->message[0] = 0;
    if (c_wifi_join(name, password) == 0) return 0;
    snprintf(j->message, sizeof(j->message), c_tr("Could not start joining \"%s\"."), name);
    j->name[0] = 0;
    return -1;
}

/* joined (the card is connected to it), or no luck within 25 seconds */
int c_wifi_join_check(CWifiJoin *j, const CWifiStatus *status) {
    if (!j->name[0]) return 0;
    if (status->state == 4 && !strcmp(status->ssid, j->name)) { j->name[0] = 0; j->message[0] = 0; return 0; }
    if (c_millis() - j->since <= 25000) return 1;
    snprintf(j->message, sizeof(j->message), c_tr("Could not join \"%s\". Wrong password?"), j->name);
    j->name[0] = 0;
    return 0;
}
/* The networks in a steady order, so a list does not jump about as their signals change: the one it is in,
   then the saved one, then the others by name */
static char wifi_now[33], wifi_saved[33];
static int wifi_rank(const CWifiNet *w) { return !strcmp(w->ssid, wifi_now) ? 0 : !strcmp(w->ssid, wifi_saved) ? 1 : 2; }
static int wifi_order(const void *a, const void *b) {
    const CWifiNet *x = a, *y = b;
    int r = wifi_rank(x) - wifi_rank(y);
    return r ? r : strcasecmp(x->ssid, y->ssid);
}
int c_wifi_networks(CWifiNet *list, int max) {
    CWifiStatus st;
    int n = c_wifi(8, (char *)list, max * (int)sizeof(CWifiNet));
    if (n <= 0) return 0;
    memset(&st, 0, sizeof(st));
    c_wifi_status(&st);
    snprintf(wifi_now, sizeof(wifi_now), "%s", st.state >= 3 ? st.ssid : "");
    snprintf(wifi_saved, sizeof(wifi_saved), "%s", st.saved);
    qsort(list, (size_t)n, sizeof(CWifiNet), wifi_order);
    return n;
}
int c_wifi_join(const char *name, const char *password) {
    char buf[128], out[512];
    snprintf(buf, sizeof(buf), "%s\n%s", name, password ? password : "");
    memcpy(out, buf, sizeof(buf));
    memset(buf, 0, sizeof(buf));
    int n = c_wifi(3, out, sizeof(out));
    int ok = n > 0 && strstr(out, "Connecting to") != 0;
    memset(out, 0, sizeof(out));
    return ok ? 0 : -1;
}
void c_wifi_off(void) { char t[128]; c_wifi(4, t, sizeof(t)); }

/* Wi-Fi on/off from a switch: starting the card takes a moment and the program waits for it, so the knob
   slides first and the switching happens a little later (c_wifi_power_due, every frame) */
static int wifi_wish;                                   /* 1 on, 2 off */
static uint64_t wifi_wish_at;
void c_wifi_power(int on) { wifi_wish = on ? 1 : 2; wifi_wish_at = c_millis() + 220; c_animate(260); }
int c_wifi_power_due(void) {
    char t[256];
    if (!wifi_wish) return 0;
    if (c_millis() < wifi_wish_at) { c_animate(60); return 0; }
    if (wifi_wish == 1) c_wifi(1, t, sizeof(t)); else c_wifi_off();
    wifi_wish = 0;
    return 1;
}
void c_wifi_forget(void) { char t[128]; c_wifi(9, t, sizeof(t)); }
int c_devices(int what, char *text, int max) { return (int)c_syscall(SYS_DEVICES, what, (long)text, max, 0, 0); }
int c_hardware(CHwDevice *list, int max) { return (int)c_syscall(SYS_HARDWARE, (long)list, max, 0, 0, 0); }
int c_reset_pc(void) { return (int)c_syscall(SYS_RESET_PC, 0, 0, 0, 0, 0); }
int c_sensors(CHwSensor *list, int max) { return (int)c_syscall(SYS_HW_SENSORS, (long)list, max, 0, 0, 0); }
int c_battery(CBattery *b) { return (int)c_syscall(SYS_BATTERY, (long)b, 0, 0, 0, 0); }
void c_battery_retry(void) { c_syscall(SYS_BATTERY, 0, 0, 0, 0, 0); }
void c_battery_text(const CBattery *b, char *out, int max) {
    char t[32] = "";
    if (b->minutes >= 60) snprintf(t, sizeof(t), "%d h %d min", b->minutes / 60, b->minutes % 60);
    else if (b->minutes >= 0) snprintf(t, sizeof(t), "%d min", b->minutes);
    switch (b->state) {
    case C_BATTERY_DISCHARGING: snprintf(out, (size_t)max, c_tr(*t ? "%s left" : "On battery"), t); break;
    case C_BATTERY_CHARGING: snprintf(out, (size_t)max, c_tr(*t ? "Charging, full in %s" : "Charging"), t); break;
    case C_BATTERY_FULL: snprintf(out, (size_t)max, "%s", c_tr("Full, plugged in")); break;
    case C_BATTERY_IDLE: snprintf(out, (size_t)max, "%s", c_tr("Plugged in, not charging")); break;
    case C_BATTERY_WAIT: snprintf(out, (size_t)max, "%s", c_tr("Being read ...")); break;
    case C_BATTERY_FAILED: snprintf(out, (size_t)max, "%s", c_tr(b->why)); break;
    default: snprintf(out, (size_t)max, "%s", c_tr("No battery"));
    }
}
int c_gpu(int what, char *text, int max) { return (int)c_syscall(SYS_GPU, what, (long)text, max, 0, 0); }
int c_disks(int what, int drive, unsigned long long block, char *text, int max) {
    return (int)c_syscall(SYS_DISKS, what | drive << 8, (long)block, (long)text, max, 0);
}
int c_install(int what, int choice, unsigned long long size_mb, char *text, int max) {
    return (int)c_syscall(SYS_INSTALL, what | choice << 8, (long)size_mb, (long)text, max, 0);
}
/* (-C_EAGAIN: Colibri is saving right now) */
static int update_call(int what, CUpdate *u) {
    int r;
    memset(u, 0, sizeof(*u));
    for (int t = 0; (r = (int)c_syscall(SYS_UPDATE, what, (long)u, 0, 0, 0)) == -C_EAGAIN && t < 100; t++) usleep(50000);
    return r;
}
int c_update_look(CUpdate *u) { return update_call(0, u); }
int c_update_run(CUpdate *u) { return update_call(1, u); }
int c_net_cards(CNetCard *list, int max) {
    uint32_t raw[16];
    int n = (int)c_syscall(SYS_NET_DEVICES, (long)raw, max > 8 ? 8 : max, 0, 0, 0), i;
    for (i = 0; i < n; i++) {
        list[i].vendor = raw[2 * i] & 0xFFFF;
        list[i].device = raw[2 * i] >> 16;
        list[i].wireless = ((raw[2 * i + 1] >> 8) & 255) != 0;
    }
    return n < 0 ? 0 : n;
}

static int transparent;

int c_scale(void) {
    static int scale;
    if (!scale) { scale = c_setting(SET_SCALE); if (scale < 1 || scale > 2) scale = 1; }
    return scale;
}

/* The colours for dark or light, with or without glass (glass only shows in a see-through window) */
void c_theme_make(CTheme *t, int dark, int glass) {
    uint32_t a = (uint32_t)c_setting(SET_ACCENT);
    int see = transparent && glass;
    t->glass = glass;
    t->dark = dark;
    t->accent = 0xFF000000u | a;
    t->accent_text = C_RGB(255, 255, 255);
    if (dark) {
        t->background = transparent ? C_RGBA(30, 32, 40, glass ? 0 : 255) : C_RGB(30, 32, 40);
        t->surface = see ? C_RGBA(255, 255, 255, 22) : C_RGB(44, 47, 56);
        t->surface2 = see ? C_RGBA(255, 255, 255, 38) : C_RGB(58, 62, 72);
        t->text = C_RGB(242, 244, 248);
        t->text_dim = C_RGB(160, 166, 180);
        t->line = C_RGBA(255, 255, 255, 30);
    } else {
        t->background = transparent ? C_RGBA(250, 250, 252, glass ? 0 : 255) : C_RGB(250, 250, 252);
        t->surface = see ? C_RGBA(255, 255, 255, 120) : C_RGB(240, 241, 245);
        t->surface2 = see ? C_RGBA(255, 255, 255, 170) : C_RGB(228, 230, 236);
        t->text = C_RGB(24, 26, 32);
        t->text_dim = C_RGB(100, 106, 120);
        t->line = C_RGBA(0, 0, 0, 26);
    }
    t->system_dark = c_setting(SET_DARK);
    t->system_glass = c_setting(SET_GLASS);
}

/* What the app wants (c_look): follow the settings, or always light / dark, glass off */
static int look_dark = C_LOOK_SYSTEM, look_glass = C_LOOK_SYSTEM;
void c_look(int dark, int glass) {
    look_dark = dark;
    look_glass = glass;
    c_theme_load();
}
void c_theme_load(void) {
    int dark = c_setting(SET_DARK), glass = c_setting(SET_GLASS);
    if (look_dark == C_LOOK_LIGHT) dark = 0;
    if (look_dark == C_LOOK_DARK) dark = 1;
    if (look_glass == C_LOOK_OFF) glass = 0;
    c_theme_make(&c_theme, dark, glass);
}

/* --- Windows ------------------------------------------------------------- */
int c_window_fullscreen(CWindow *win, int on) { return (int)c_syscall(SYS_WINDOW_ACTION, win->id, on ? WA_FULLSCREEN : WA_WINDOWED, 0, 0, 0); }
/* The last title (English) of each window: when the language changes, c_event sends them again */
#define TITLES_KEPT 8
static struct { int id, as_is; char text[160]; } titles[TITLES_KEPT];      /* as_is: a document's name, not translated */
static void title_keep(int id, const char *t, int as_is) {
    int k = 0;
    for (int i = 0; i < TITLES_KEPT; i++) if (titles[i].id == id + 1 || !titles[i].id) { k = i; if (titles[i].id) break; }
    titles[k].id = id + 1;
    titles[k].as_is = as_is;
    snprintf(titles[k].text, sizeof(titles[k].text), "%s", t);
}
static void title_send(int id, const char *t, int as_is) { c_syscall(SYS_WINDOW_TITLE, id, (long)(as_is ? t : c_tr(t)), 0, 0, 0); }
int c_window_open(CWindow *win, int w, int h, const char *title, int flags) {
    uint64_t buffer = 0;
    long id;
    if (!(flags & (WINDOW_PANEL | WINDOW_BACKGROUND | WINDOW_OVERLAY | WINDOW_FULLSCREEN))) {   /* too big for this screen? make it fit (like macOS does);
                                                              the desktop always covers the whole screen */
        CSysInfo s;
        if (c_sysinfo(&s) == 0 && s.screen_w > 0 && s.screen_h > 0) {
            int most_w = s.screen_w - 24, most_h = s.screen_h - 32 - 40 - 74 - 28;   /* bar, title, dock and a little air */
            if (most_h < 40) most_h = s.screen_h - 32 - 40;
            if (w > most_w) w = most_w;
            if (h > most_h) h = most_h;
            if (w < 80) w = 80;
            if (h < 40) h = 40;
        }
    }
    id = c_syscall(SYS_WINDOW_NEW, w | flags, h, (long)(title ? c_tr(title) : title), (long)&buffer, 0);
    if (id < 0) return (int)id;
    win->id = (int)id;
    if (title) title_keep(win->id, title, 0);
    win->w = w;
    win->h = h;
    win->scale = c_scale();
    win->pw = w * win->scale;
    win->ph = h * win->scale;
    win->shown = (uint32_t *)buffer;
    win->pixels = malloc((size_t)win->pw * win->ph * 4);
    if (!win->pixels) win->pixels = win->shown;           /* no memory: draw where it is seen */
    else memcpy(win->pixels, win->shown, (size_t)win->pw * win->ph * 4);
    win->flags = flags;
    transparent = (flags & WINDOW_TRANSPARENT) != 0;
    c_clip(win, 0, 0, 0, 0);
    c_theme_load();
    return 0;
}
void c_window_title_color(CWindow *win, CColor color) {
    c_syscall(SYS_WINDOW_TITLE_COLOR, win->id, color ? (long)((color & 0xFFFFFF) | 0x1000000) : 0, 0, 0, 0);   /* bit 24: black counts too */
}
void c_window_min_size(CWindow *win, int w, int h) { c_syscall(SYS_WINDOW_MIN_SIZE, win->id, w, h, 0, 0); }
void c_window_title(CWindow *win, const char *t) {
    title_keep(win->id, t, 0);
    title_send(win->id, t, 0);
}
int c_window_resize(CWindow *win, int w, int h) {
    uint64_t buffer = 0;
    long r = c_syscall(SYS_WINDOW_RESIZE, win->id, w, h, (long)&buffer, 0);
    if (r < 0) return (int)r;
    win->w = w;
    win->h = h;
    win->pw = w * win->scale;
    win->ph = h * win->scale;
    if (win->pixels != win->shown) free(win->pixels);
    win->shown = (uint32_t *)buffer;
    win->pixels = malloc((size_t)win->pw * win->ph * 4);
    if (!win->pixels) win->pixels = win->shown;
    else memcpy(win->pixels, win->shown, (size_t)win->pw * win->ph * 4);
    c_clip(win, 0, 0, 0, 0);
    return 0;
}
int c_sudo(const char *pw, const char *new_pw) { return (int)c_syscall(SYS_SUDO, (long)pw, (long)new_pw, 0, 0, 0); }
const char *c_sudo_text(int r) {
    return r >= 0 ? "" : c_tr(r == -C_EAGAIN ? "Too soon after a wrong password -- wait a moment."      /* 2 seconds; minutes after several */
                              : r == -C_EACCES ? "Locked -- use the emergency console (hold F8)." : "Wrong password.");
}
int c_users(CUser *list, int max) { return (int)c_syscall(SYS_USERS, (long)list, max, 0, 0, 0); }
int c_user_add(const char *name, const char *pw, unsigned rights) { return (int)c_syscall(SYS_USER_ADD, (long)name, (long)pw, rights, 0, 0); }
int c_user_delete(const char *name, int files_too) { return (int)c_syscall(SYS_USER_DELETE, (long)name, files_too, 0, 0, 0); }
int c_user_rights(const char *name, unsigned rights) { return (int)c_syscall(SYS_USER_RIGHTS, (long)name, rights, 0, 0, 0); }
int c_user_password(const char *name, const char *pw) { return (int)c_syscall(SYS_USER_PASSWORD, (long)name, (long)pw, 0, 0, 0); }
int c_whoami(char *name, int max) {
    CUser u[16];
    int n = c_users(u, 16);
    for (int i = 0; i < n && i < 16; i++)
        if (u[i].current) { snprintf(name, max, "%s", u[i].name); return 0; }
    return -1;
}
int c_power_off(void) { return (int)c_syscall(SYS_POWEROFF, 0, 0, 0, 0, 0); }
int c_crash_system(void) { return c_crash_test(C_CRASH_KERNEL); }
int c_crash_test(int kind) { return (int)c_syscall(SYS_CRASH, kind, 0, 0, 0, 0); }
int c_disk_info(CDiskInfo *i) { return (int)c_syscall(SYS_DISK_INFO, (long)i, 0, 0, 0, 0); }

/* --- Settings store ------------------------------------------------------ */
long long c_pref_int(const char *key, long long fallback) {
    long long v = 0;
    int t = (int)c_syscall(SYS_PREF_GET, (long)key, (long)&v, 8, 0, 0);
    return t > 0 && t != C_PREF_TEXT ? v : fallback;
}
int c_pref_text(const char *key, char *out, int size) {
    char buf[256];
    int t = (int)c_syscall(SYS_PREF_GET, (long)key, (long)buf, sizeof(buf), 0, 0);
    if (t != C_PREF_TEXT || size <= 0) return -1;
    buf[sizeof(buf) - 1] = 0;
    strncpy(out, buf, size - 1);
    out[size - 1] = 0;
    return 0;
}
int c_pref_set_int(const char *key, int type, long long value) {
    return (int)c_syscall(SYS_PREF_SET, (long)key, type, (long)&value, 8, 0);
}
int c_pref_set_text(const char *key, const char *text) {
    return (int)c_syscall(SYS_PREF_SET, (long)key, C_PREF_TEXT, (long)text, (long)strlen(text) + 1, 0);
}
int c_pref_delete(const char *key) { return (int)c_syscall(SYS_PREF_SET, (long)key, 0, 0, 0, 0); }
int c_pref_list(int index, char key[48]) { return (int)c_syscall(SYS_PREF_LIST, index, (long)key, 0, 0, 0); }
void c_window_close(CWindow *win) {
    for (int i = 0; i < TITLES_KEPT; i++) if (titles[i].id == win->id + 1) titles[i].id = 0;
    c_syscall(SYS_WINDOW_CLOSE, win->id, 0, 0, 0, 0);
}
/* copy the finished part (points) from the unseen picture to the shown one */
static void copy_shown(CWindow *win, int x, int y, int w, int h) {
    int S = win->scale;
    if (win->pixels == win->shown) return;
    x *= S; y *= S; w *= S; h *= S;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > win->pw) w = win->pw - x;
    if (y + h > win->ph) h = win->ph - y;
    if (w <= 0 || h <= 0) return;
    if (x == 0 && w == win->pw) { memcpy(win->shown + (size_t)y * win->pw, win->pixels + (size_t)y * win->pw, (size_t)w * h * 4); return; }
    for (int j = y; j < y + h; j++) memcpy(win->shown + (size_t)j * win->pw + x, win->pixels + (size_t)j * win->pw + x, (size_t)w * 4);
}
void c_present(CWindow *win) {
    copy_shown(win, 0, 0, win->w, win->h);
    c_syscall(SYS_WINDOW_PRESENT, win->id, 0, 0, 0, 0);
}
void c_present_rect(CWindow *win, int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) copy_shown(win, 0, 0, win->w, win->h);
    else copy_shown(win, x, y, w, h);
    c_syscall(SYS_WINDOW_PRESENT, win->id, x, y, w, h);
}
/* Show only what changed since the last time (compared row by row with what
   the screen shows): much faster than c_present for big windows when little
   changed, e.g. typing in a document. (Was PowerBird's present_changes.) */
static int same_row(const uint32_t *a, const uint32_t *b, int n) {
    const uint64_t *x = (const uint64_t *)a, *y = (const uint64_t *)b;    /* 8 bytes at a time */
    int k = n / 2;
    for (int i = 0; i < k; i++) if (x[i] != y[i]) return 0;
    return !(n & 1) || a[n - 1] == b[n - 1];
}
void c_present_changes(CWindow *win) {
    int s = win->scale, pw = win->pw, ph = win->ph, band = 8 * s, y, run = -1, rx0 = 0, rx1 = 0;
    if (win->pixels == win->shown) { c_present(win); return; }
    for (y = 0; y <= ph; y += band) {               /* bands of 8 points; neighbouring changed bands are joined */
        int x0 = pw, x1 = -1;
        for (int j = y; j < y + band && j < ph; j++) {
            uint32_t *a = win->pixels + (long)j * pw, *b = win->shown + (long)j * pw;
            int l = 0, r = pw - 1;
            if (same_row(a, b, pw)) continue;
            while (a[l] == b[l]) l++;
            while (a[r] == b[r]) r--;
            if (l < x0) x0 = l;
            if (r > x1) x1 = r;
        }
        if (x1 >= 0) {
            if (run < 0) { run = y; rx0 = x0; rx1 = x1; }
            else { if (x0 < rx0) rx0 = x0; if (x1 > rx1) rx1 = x1; }
        } else if (run >= 0) {
            int px = rx0 / s, py = run / s;
            c_present_rect(win, px, py, rx1 / s - px + 1, (y > ph ? ph : y) / s - py);
            run = -1;
        }
    }
    if (run >= 0) { int px = rx0 / s, py = run / s; c_present_rect(win, px, py, rx1 / s - px + 1, ph / s - py); }
}

int c_dialog_kept_event(CEvent *e);
/* Something of the SDK moves (a switch sliding over): until then c_event comes back after one picture's
   time, so the app draws again even when nothing happens */
static uint64_t anim_until;
void c_animate(int ms) { uint64_t t = c_millis() + (uint64_t)ms; if (t > anim_until) anim_until = t; }
int c_animating(void) { return anim_until && c_millis() < anim_until; }

int c_event(CEvent *e, int timeout_ms) {
    int r;
    if (anim_until && c_millis() < anim_until && (timeout_ms < 0 || timeout_ms > 16)) timeout_ms = 16;
    if (c_dialog_kept_event(e)) r = 1;          /* events that waited while an Open/Save window was open */
    else r = (int)c_syscall(SYS_EVENT, (long)e, timeout_ms, 0, 0, 0);
    if (r == 1 && e->type == EV_REDRAW) {
        c_theme_load();
        if (c_language_check()) {                       /* another language: menus and titles in it */
            if (menu_win >= 0) menu_send();
            for (int i = 0; i < TITLES_KEPT; i++)
                if (titles[i].id && !titles[i].as_is) title_send(titles[i].id - 1, titles[i].text, 0);
        }
    }
    return r;
}

/* --- Drawing ------------------------------------------------------------- */
/* Everything below works in real pixels (p_...); the public c_ functions
   take points and multiply by win->scale. */
void c_clip(CWindow *win, int x, int y, int w, int h) {
    int S = win->scale;
    if (w <= 0 || h <= 0) { win->cx0 = 0; win->cy0 = 0; win->cx1 = win->pw; win->cy1 = win->ph; return; }
    x *= S; y *= S; w *= S; h *= S;
    win->cx0 = x < 0 ? 0 : x;
    win->cy0 = y < 0 ? 0 : y;
    win->cx1 = x + w > win->pw ? win->pw : x + w;
    win->cy1 = y + h > win->ph ? win->ph : y + h;
}

static inline void plot(CWindow *win, int x, int y, CColor c, uint32_t a) {
    uint32_t *p;
    if (x < win->cx0 || y < win->cy0 || x >= win->cx1 || y >= win->cy1) return;
    p = win->pixels + (long)y * win->pw + x;
    *p = c_mix(*p, c, a);
}

static void p_fill(CWindow *win, int x, int y, int w, int h, CColor c) {
    int i, j;
    /* Filling the whole window with the background = starting over: replace
       instead of blending, otherwise the old image shows through. (Other see-
       through colours, e.g. darkening behind a dialog, are blended as usual.) */
    if (((c >> 24) == 255 || (c >> 24) == 0 || c == c_theme.background) &&
        x <= 0 && y <= 0 && x + w >= win->pw && y + h >= win->ph &&
        win->cx0 == 0 && win->cy0 == 0 && win->cx1 == win->pw && win->cy1 == win->ph) {
        uint32_t *row = win->pixels, *end = win->pixels + (long)win->pw * win->ph;
        while (row < end) *row++ = c;
        return;
    }
    if (x < win->cx0) { w -= win->cx0 - x; x = win->cx0; }
    if (y < win->cy0) { h -= win->cy0 - y; y = win->cy0; }
    if (x + w > win->cx1) w = win->cx1 - x;
    if (y + h > win->cy1) h = win->cy1 - y;
    if (w <= 0 || h <= 0) return;
    for (j = y; j < y + h; j++) {
        uint32_t *row = win->pixels + (long)j * win->pw + x;
        if ((c >> 24) == 255 || !transparent) {
            if ((c >> 24) == 255) for (i = 0; i < w; i++) row[i] = c;
            else for (i = 0; i < w; i++) row[i] = c_mix(row[i], c, 255);
        } else for (i = 0; i < w; i++) row[i] = ((c >> 24) == 0) ? c : c_mix(row[i], c, 255);
    }
}

/* How much of a pixel lies inside a circle: exact distance from the pixel
   centre to the edge, in 1/256 pixel. Result 0..256 -> 256 smooth steps. */
static void p_round_rect(CWindow *win, int x, int y, int w, int h, int r, CColor c) {
    int i, j;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (r <= 0) { p_fill(win, x, y, w, h, c); return; }
    p_fill(win, x, y + r, w, h - 2 * r, c);
    for (j = 0; j < r; j++) {
        p_fill(win, x + r, y + j, w - 2 * r, 1, c);
        p_fill(win, x + r, y + h - 1 - j, w - 2 * r, 1, c);
        for (i = 0; i < r; i++) {
            uint32_t a = c_circle_coverage(i, j, r, r, r) * 255 / 256;
            if (!a) continue;
            plot(win, x + i, y + j, c, a);
            plot(win, x + w - 1 - i, y + j, c, a);
            plot(win, x + i, y + h - 1 - j, c, a);
            plot(win, x + w - 1 - i, y + h - 1 - j, c, a);
        }
    }
}

static void p_round_outline(CWindow *win, int x, int y, int w, int h, int r, CColor c) {
    int i, j;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    p_fill(win, x + r, y, w - 2 * r, 1, c);
    p_fill(win, x + r, y + h - 1, w - 2 * r, 1, c);
    p_fill(win, x, y + r, 1, h - 2 * r, c);
    p_fill(win, x + w - 1, y + r, 1, h - 2 * r, c);
    for (j = 0; j < r; j++)
        for (i = 0; i < r; i++) {
            int d = c_circle_coverage(i, j, r, r, r) - c_circle_coverage(i, j, r, r, r - 1);
            uint32_t a = (d < 0 ? 0 : d) * 255 / 256;
            if (!a) continue;
            plot(win, x + i, y + j, c, a);
            plot(win, x + w - 1 - i, y + j, c, a);
            plot(win, x + i, y + h - 1 - j, c, a);
            plot(win, x + w - 1 - i, y + h - 1 - j, c, a);
        }
}

/* Start the window's picture over in one colour: replaces every pixel, also with a see-through colour (a glass
   window's background). c_fill blends a see-through colour over what is there -- the old picture would shine
   through and fade only slowly. */
void c_clear(CWindow *win, CColor c) {
    uint32_t *row = win->pixels, *end = win->pixels + (long)win->pw * win->ph;
    while (row < end) *row++ = c;
}

void c_fill(CWindow *win, int x, int y, int w, int h, CColor c) {
    int S = win->scale;
    p_fill(win, x * S, y * S, w * S, h * S, c);
}
void c_round_rect(CWindow *win, int x, int y, int w, int h, int r, CColor c) {
    int S = win->scale;
    p_round_rect(win, x * S, y * S, w * S, h * S, r * S, c);
}
void c_round_outline(CWindow *win, int x, int y, int w, int h, int r, CColor c) {
    int S = win->scale;
    p_round_outline(win, x * S, y * S, w * S, h * S, r * S, c);
    if (S == 2) p_round_outline(win, x * 2 + 1, y * 2 + 1, w * 2 - 2, h * 2 - 2, r * 2 - 1, c);    /* 1 point thick */
}
void c_circle(CWindow *win, int cx, int cy, int r, CColor c) { c_round_rect(win, cx - r, cy - r, 2 * r, 2 * r, r, c); }

void c_line(CWindow *win, int x0, int y0, int x1, int y1, CColor c) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1, e = dx + dy, S = win->scale;
    for (;;) {
        p_fill(win, x0 * S, y0 * S, S, S, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;                              /* once per step: both tests see the same error */
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}

void c_gradient(CWindow *win, int x, int y, int w, int h, CColor top, CColor bottom) {
    int j, k, S = win->scale;
    h *= S;
    for (j = 0; j < h; j++) {
        uint32_t c = 0;
        for (k = 0; k < 32; k += 8) {
            int a = (top >> k) & 255, b = (bottom >> k) & 255;
            c |= (uint32_t)(a + (b - a) * j / (h > 1 ? h - 1 : 1)) << k;
        }
        p_fill(win, x * S, y * S + j, w * S, 1, c);
    }
}

void c_image(CWindow *win, int x, int y, int w, int h, const uint32_t *p) {
    int i, j, S = win->scale;
    x *= S; y *= S; w *= S; h *= S;
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++) plot(win, x + i, y + j, p[j * w + i] | 0, 255);
}

/* --- Fonts: the standard ones are set up the first time they are used ------- */
static const struct { const char *name; int size; } standard[C_FONT_FIRST_FREE] = {
    {"Inter-Regular", 15}, {"Inter-SemiBold", 15}, {"InterDisplay-SemiBold", 24},
    {"InterDisplay-Bold", 46}, {"JetBrainsMono-Regular", 14},
};

static int font_ok(int font) {
    if (font < 0) return 0;
    if (font < C_FONT_FIRST_FREE && !font_ready(font)) {
        int S = c_scale();
        if (!font_setup_named(font, standard[font].name, standard[font].size * S)) return 0;
        /* small text: thin edges a bit stronger (finer on Retina) */
        if (standard[font].size < 20) font_set_boost(font, S == 2 ? 12 : 25);
    }
    return font_ready(font);
}

int c_font(const char *name, int size) {
    int f = c_font_px(name, size * c_scale());
    if (f >= 0 && size < 20) font_set_boost(f, c_scale() == 2 ? 12 : 25);
    return f;
}

int c_font_height(int font) { return font_ok(font) ? font_height(font) / c_scale() : 16; }

int c_text_width(const char *t, int font) {
    int w = 0, S = c_scale();
    if (!font_ok(font)) return 0;
    while (*t) w += font_glyph(font, c_utf8_decode(&t))->adv;
    return (w + S - 1) / S;
}

int c_text(CWindow *win, int x, int y, const char *t, int font, CColor color) {
    int S = win->scale, start, baseline;
    if (!font_ok(font)) return 0;
    x *= S; y *= S;
    start = x; baseline = y + font_ascent(font);
    while (*t) {
        const CGlyph *g = font_glyph(font, c_utf8_decode(&t));
        int gx = x + g->x0, gy = baseline + g->y0, i, j;
        if (g->a && gx < win->cx1 && gx + g->w > win->cx0)
            for (j = 0; j < g->h; j++) {
                const unsigned char *q = g->a + j * g->w;
                for (i = 0; i < g->w; i++) if (q[i]) plot(win, gx + i, gy + j, color, q[i]);
            }
        x += g->adv;
    }
    return (x - start + S - 1) / S;
}

int c_text_wrap(CWindow *win, int x, int y, int w, const char *t, int font, CColor color) {
    int lh = c_font_height(font) + 4, cy = y;
    char line[512];
    while (*t) {
        int n = 0, last_space = -1, tw;
        while (t[n] && t[n] != '\n' && n < 500) {
            char probe[512];
            memcpy(probe, t, n + 1);
            probe[n + 1] = 0;
            if (t[n] == ' ') last_space = n;
            tw = c_text_width(probe, font);
            if (tw > w && n > 0) break;
            n++;
        }
        if (t[n] && t[n] != '\n' && last_space > 0) n = last_space;
        else while (n > 1 && ((unsigned char)t[n] & 0xC0) == 0x80) n--;      /* a long word: not inside a letter */
        memcpy(line, t, n);
        line[n] = 0;
        if (win) c_text(win, x, cy, line, font, color);
        cy += lh;
        t += n;
        if (*t == ' ' || *t == '\n') t++;
    }
    return cy - y;
}

/* --- Controls ------------------------------------------------------------ */
void c_ui_event(CUi *ui, const CEvent *e) {
    switch (e->type) {
    case EV_MOUSE_MOVE: ui->mx = e->x; ui->my = e->y; ui->mods = e->mods; break;
    case EV_MOUSE_DOWN:
        ui->mx = e->x; ui->my = e->y; ui->down = 1; ui->mods = e->mods;
        ui->press_x = e->x; ui->press_y = e->y;
        break;
    case EV_MOUSE_UP: ui->mx = e->x; ui->my = e->y; ui->down = 0; ui->clicked = 1; ui->mods = e->mods; break;
    case EV_RIGHT_CLICK:
        ui->mx = ui->right_x = e->x; ui->my = ui->right_y = e->y;
        ui->right_clicked = 1; ui->mods = e->mods;
        break;
    case EV_KEY: ui->key = e->key; ui->mods = e->mods; break;
    case EV_WHEEL: ui->wheel += e->wheel; ui->mods = e->mods; break;
    case EV_FOCUS: if (!e->x) ui->down = 0; break;
    case EV_DRAG_END: ui->down = 0; break;               /* (the system took the button up) */
    }
}

void c_ui_end(CUi *ui) { ui->clicked = 0; ui->key = 0; ui->wheel = 0; ui->right_clicked = 0; }

/* --- Context menu ---------------------------------------------------------- */
#define MENU_ROW 28
#define MENU_LINE 9

void c_menu_open(CMenu *m, CUi *ui) {
    m->open = 1;
    m->x = ui->right_clicked ? ui->right_x : ui->mx;
    m->y = ui->right_clicked ? ui->right_y : ui->my;
    ui->right_clicked = 0;
    ui->clicked = 0;
}

void c_menu_hide_input(CUi *ui, CMenu *m) {
    int focus = ui->focus;
    if (!m->open) return;
    m->saved = *ui;
    m->hidden = 1;
    memset(ui, 0, sizeof(*ui));
    ui->mx = ui->my = ui->press_x = ui->press_y = -10000;
    ui->focus = focus;
}

/* --- A question on a card (see colibri.h) ---------------------------------- */
/* The card itself: title and text wrap at its width, the buttons are as wide as their (translated) labels.
   cancel 1: Cancel on the left; 0: only the buttons named (c_tell: OK) */
static int ask_card(CWindow *win, CUi *ui, const char *title, const char *text, const char *yes, const char *no,
                    int width, int room, int cancel, int *rx, int *ry, int *rw) {
    int dw = width > 0 ? width : 480, tw, th, tt, top, dh, dx, dy, bx, off = yes && yes[0] == '!';
    if (dw > win->w - 40) dw = win->w - 40;
    tw = dw - 44;
    if (off) yes++;
    title = c_tr(title);
    if (text) text = c_tr(text);
    tt = c_text_wrap(0, 0, 0, tw, title, C_FONT_BOLD, 0);
    th = text ? c_text_wrap(0, 0, 0, tw, text, C_FONT_NORMAL, 0) : 0;
    top = 22 + tt + (text ? 8 + th : 0) + 14;
    if (top < (text ? 80 : 52)) top = text ? 80 : 52;      /* (the same place as before for one line) */
    dh = top + room + 80;
    dx = (win->w - dw) / 2;
    dy = (win->h - dh) / 2;
    if (dy < 8) dy = 8;
    c_fill(win, 0, 0, win->w, win->h, C_RGBA(0, 0, 0, 70));                       /* the rest darkened */
    c_round_rect(win, dx, dy + 4, dw, dh, 16, C_RGBA(0, 0, 0, 50));                 /* soft shadow */
    c_round_rect(win, dx, dy, dw, dh, 16, c_theme.dark ? C_RGB(44, 47, 56) : C_RGB(250, 250, 252));
    c_round_outline(win, dx, dy, dw, dh, 16, c_theme.line);
    c_clip(win, dx + 10, dy, dw - 20, dh);                                         /* (a long name without spaces) */
    c_text_wrap(win, dx + 22, dy + 22, tw, title, C_FONT_BOLD, c_theme.text);
    if (text) c_text_wrap(win, dx + 22, dy + 22 + tt + 8, tw, text, C_FONT_NORMAL, c_theme.text_dim);
    c_clip(win, 0, 0, 0, 0);
    if (rx) *rx = dx + 22;
    if (ry) *ry = dy + top;
    if (rw) *rw = tw;
    bx = dx + dw - 22;
    if (yes) {
        int w = c_button_width(yes, 100);
        bx -= w;
        if (c_button(win, ui, bx, dy + dh - 52, w, 32, yes, off ? 2 : 1)) return 1;
        bx -= 10;
    }
    if (no) {
        int w = c_button_width(no, 100);
        bx -= w;
        if (c_button(win, ui, bx, dy + dh - 52, w, 32, no, 0)) return 2;
    }
    if (cancel && c_button(win, ui, dx + 22, dy + dh - 52, c_button_width("Cancel", 100), 32, "Cancel", 0)) return 3;
    if (ui->key == K_ESC) { ui->key = 0; return 3; }
    if (!cancel && ui->key == K_ENTER) { ui->key = 0; return 1; }
    return 0;
}

int c_ask_room(CWindow *win, CUi *ui, const char *title, const char *text, const char *yes, const char *no,
               int room, int *rx, int *ry, int *rw) {
    return ask_card(win, ui, title, text, yes, no, 0, room, 1, rx, ry, rw);
}

int c_tell(CWindow *win, CUi *ui, const char *title, const char *text) {
    return ask_card(win, ui, title, text, "OK", 0, 0, 0, 0, 0, 0, 0) ? 1 : 0;
}

void c_sheet_open(CSheet *s, CUi *ui) {
    s->open = 1;
    s->hidden = 0;
    if (ui) { ui->focus = 0; ui->clicked = 0; }      /* (the click that opened it is used: no field on the card loses its focus to it) */
}

void c_sheet_hide_input(CUi *ui, CSheet *s) {
    int focus = ui->focus;
    if (!s->open) return;
    s->saved = *ui;
    s->hidden = 1;
    memset(ui, 0, sizeof(*ui));
    ui->mx = ui->my = ui->press_x = ui->press_y = -10000;
    ui->focus = focus;
}

void c_sheet_input(CUi *ui, CSheet *s) {
    if (s->hidden) {                        /* the real input back, for the card and what is on it */
        int focus = ui->focus;
        *ui = s->saved;
        ui->focus = focus;
        s->hidden = 0;
    }
}

int c_sheet(CWindow *win, CUi *ui, CSheet *s, const char *title, const char *text, int w, int room,
            const char *yes, const char *no, int *rx, int *ry, int *rw) {
    int a;
    c_sheet_input(ui, s);
    if (!s->open) return 0;
    a = ask_card(win, ui, title, text, yes, no, w, room, 1, rx, ry, rw);
    if (a == 3) s->open = 0;
    return a;
}

/* --- Progress and messages in a page ------------------------------------------------------------------ */
void c_progress(CWindow *win, int x, int y, int w, long long done, long long total) {
    CColor track = c_theme.dark ? C_RGBA(255, 255, 255, 40) : C_RGBA(0, 0, 0, 22), fill = c_theme.accent;
    c_smooth_rect(win, x, y, w, 8, 4.0f, track, track, 0);
    if (total > 0) {
        long long d = done < 0 ? 0 : done > total ? total : done;
        int f = 8 + (int)((w - 8) * d / total);
        c_smooth_rect(win, x, y, f, 8, 4.0f, fill, fill, 0);
    } else {                                /* nobody knows how long: a stripe runs along */
        int seg = w / 4 < 24 ? 24 : w / 4, at = (int)(c_millis() * (w + seg) / 1400 % (w + seg)) - seg;
        int a = at < 0 ? 0 : at, b = at + seg > w ? w : at + seg;
        if (b - a >= 8) c_smooth_rect(win, x + a, y, b - a, 8, 4.0f, fill, fill, 0);
        c_animate(60);
    }
}

int c_notice(CWindow *win, int x, int y, int w, int kind, const char *text) {
    CColor col = kind == C_NOTICE_BAD ? C_COLOR_BAD : kind == C_NOTICE_GOOD ? C_COLOR_GOOD : c_theme.accent;
    int th = c_text_wrap(0, 0, 0, w - 52, text, C_FONT_NORMAL, 0), h = th + 22;
    if (h < 40) h = 40;
    if (!win) return h;
    {
        CColor ground = (col & 0x00FFFFFFu) | ((uint32_t)(c_theme.dark ? 46 : 30) << 24);
        c_smooth_rect(win, x, y, w, h, 10.0f, ground, ground, 0);
    }
    c_circle(win, x + 20, y + h / 2, 5, col);
    c_text_wrap(win, x + 36, y + (h - th) / 2, w - 52, text, C_FONT_NORMAL, c_theme.text);
    return h;
}

int c_ask(CWindow *win, CUi *ui, const char *title, const char *text, const char *yes, const char *no) {
    if (win->flags & (WINDOW_BACKGROUND | WINDOW_PANEL)) {     /* the desktop, a bar: its own window lies under the others */
        int a = c_ask_window(title, text, yes, no);
        ui->clicked = 0; ui->key = 0;
        return a;
    }
    return c_ask_room(win, ui, title, text, yes, no, 0, 0, 0, 0);
}

/* The sudo password: the system's own small window, in front of everything, the same for every app (dialog.c,
   c_sudo_window) -- also for the desktop, whose own window always lies at the bottom. Called every frame like the
   other questions, it answers at the first call: 1 = may, 3 = cancelled. */
int c_ask_sudo(CWindow *win, CUi *ui, const char *title, const char *text) {
    int a;
    (void)win;
    a = c_sudo_window(title, text);
    ui->focus = 0;
    ui->clicked = 0;
    return a;
}

int c_ask_save(CWindow *win, CUi *ui, const char *what) {
    char t[160];
    snprintf(t, sizeof(t), "Save the changes%s%s?", what ? " " : "", what ? what : "");   /* the whole question is translated */
    return c_ask(win, ui, t, "Otherwise they are lost.", "Save", "Don't Save");
}

void c_window_document(CWindow *win, const char *path, const char *untitled, int modified) {
    static char last[300];
    static int last_id = -1;
    char t[300];
    snprintf(t, sizeof(t), "%s%s", path && path[0] ? c_path_name(path) : c_tr(untitled ? untitled : "Untitled"), modified ? " \xE2\x80\xA2" : "");
    if (win->id == last_id && !strcmp(t, last)) return;
    last_id = win->id;
    snprintf(last, sizeof(last), "%s", t);
    title_keep(win->id, t, 1);                          /* a file's name: never translated ("Untitled" follows at the next call) */
    title_send(win->id, t, 1);
}

/* --- The search strip ---------------------------------------------------------------------------- */
void c_find_bar_open(CFindBar *f, CUi *ui) { f->on = 1; ui->focus = C_FINDBAR_FIELD; }
void c_find_bar_close(CFindBar *f, CUi *ui) {
    f->on = 0;
    f->searched[0] = 0;
    if (ui->focus == C_FINDBAR_FIELD) ui->focus = 0;
}
int c_find_step(CFindBar *f, int dir) {
    if (!f->text[0]) return C_FINDBAR_NOTHING;
    if (strcmp(f->text, f->searched)) { snprintf(f->searched, sizeof(f->searched), "%s", f->text); return C_FINDBAR_NEW; }
    return dir < 0 ? C_FINDBAR_BEFORE : C_FINDBAR_NEXT;
}
int c_find_bar(CWindow *win, CUi *ui, CFindBar *f, int x, int y, int w, int found, int at) {
    int r = C_FINDBAR_NOTHING, fw = w - 290 < 250 ? w - 290 : 250, esc;
    char t[40];
    if (!f->on) return r;
    esc = ui->focus == C_FINDBAR_FIELD && ui->key == K_ESC;     /* (before the field takes the key) */
    if (fw < 120) fw = 120;
    c_fill(win, x, y, w, 1, c_theme.line);
    if (c_textfield(win, ui, C_FINDBAR_FIELD, x + 12, y + 8, fw, f->text, sizeof(f->text), "Find")) r = c_find_step(f, 1);
    if (f->searched[0] && !strcmp(f->searched, f->text)) {
        if (found) snprintf(t, sizeof(t), c_tr("%d of %d"), at, found); else snprintf(t, sizeof(t), "%s", c_tr("Not found"));
        c_text(win, x + fw + 26, y + 18, t, C_FONT_NORMAL, c_theme.text_dim);
    }
    if (c_button(win, ui, x + w - 76, y + 11, 60, C_BUTTON_H, "Done", 0) || esc) {
        if (esc) ui->key = 0;
        c_find_bar_close(f, ui);
        return C_FINDBAR_DONE;
    }
    if (c_button(win, ui, x + w - 120, y + 11, 38, C_BUTTON_H, "\xE2\x80\xBA", 0)) r = c_find_step(f, 1);
    if (c_button(win, ui, x + w - 162, y + 11, 38, C_BUTTON_H, "\xE2\x80\xB9", 0)) r = c_find_step(f, -1);
    return r;
}

int c_menu(CWindow *win, CUi *ui, CMenu *m, const char *const *items, int n) {
    int i, w = 0, h = 10, x, y, cy, choice = -1, fh = c_font_height(C_FONT_NORMAL);
    if (!m->open) return -1;
    if (m->hidden) {                            /* the real input again */
        m->saved.focus = ui->focus;
        *ui = m->saved;
        m->hidden = 0;
    }
    for (i = 0; i < n; i++) {
        const char *t = c_tr(items[i][0] == '!' ? items[i] + 1 : items[i]);
        int tw = c_text_width(t, C_FONT_NORMAL);
        if (strcmp(items[i], "-") && tw > w) w = tw;
        h += strcmp(items[i], "-") ? MENU_ROW : MENU_LINE;
    }
    w += 44;
    if (w < 160) w = 160;
    x = m->x; y = m->y;
    if (x + w > win->w - 4) x = win->w - 4 - w;
    if (y + h > win->h - 4) y = m->y - h;
    if (y < 4) y = 4;
    if (x < 4) x = 4;
    /* first decide, then draw: a menu that closes now is not drawn at all
       (otherwise its picture stays until the next event) */
    cy = y + 5;
    for (i = 0; i < n; i++) {
        int row = strcmp(items[i], "-") ? MENU_ROW : MENU_LINE;
        if (row == MENU_ROW && items[i][0] != '!' && ui->clicked && c_ui_hover(ui, x + 5, cy, w - 10, MENU_ROW)) choice = i;
        cy += row;
    }
    if (choice >= 0 || ui->key == K_ESC || ((ui->clicked || ui->right_clicked) && !c_ui_hover(ui, x, y, w, h))) {
        m->open = 0;
        ui->clicked = 0;
        ui->right_clicked = 0;
        if (ui->key == K_ESC) ui->key = 0;
        return choice;
    }
    c_round_rect(win, x - 1, y + 2, w + 2, h + 2, 11, C_RGBA(0, 0, 0, 40));        /* soft shadow */
    c_round_rect(win, x, y, w, h, 10, c_theme.dark ? C_RGBA(48, 51, 61, 250) : C_RGBA(252, 252, 254, 250));
    c_round_outline(win, x, y, w, h, 10, c_theme.line);
    cy = y + 5;
    for (i = 0; i < n; i++) {
        int off = items[i][0] == '!', over;
        const char *t = c_tr(off ? items[i] + 1 : items[i]);
        if (!strcmp(items[i], "-")) {
            c_fill(win, x + 10, cy + MENU_LINE / 2, w - 20, 1, c_theme.line);
            cy += MENU_LINE;
            continue;
        }
        over = !off && c_ui_hover(ui, x + 5, cy, w - 10, MENU_ROW);
        if (over) c_round_rect(win, x + 5, cy, w - 10, MENU_ROW, 6, c_theme.accent);
        c_text(win, x + 16, cy + (MENU_ROW - fh) / 2, t, C_FONT_NORMAL,
               over ? c_theme.accent_text : off ? c_theme.text_dim : c_theme.text);
        cy += MENU_ROW;
    }
    ui->clicked = 0;
    ui->right_clicked = 0;
    return choice;
}

int c_ui_hover(CUi *ui, int x, int y, int w, int h) {
    return ui->mx >= x && ui->mx < x + w && ui->my >= y && ui->my < y + h;
}

static int pressed_inside(CUi *ui, int x, int y, int w, int h) {
    return ui->press_x >= x && ui->press_x < x + w && ui->press_y >= y && ui->press_y < y + h;
}

static CColor brighten(CColor c, int by) {
    int r = ((c >> 16) & 255) + by, g = ((c >> 8) & 255) + by, b = (c & 255) + by;
    if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255;
    if (r < 0) r = 0; if (g < 0) g = 0; if (b < 0) b = 0;
    return (c & 0xFF000000u) | (r << 16) | (g << 8) | b;
}

/* Buttons and fields get a little depth: a soft line below, a light edge on
   top, a thin border -- like on the Mac. */
/* how wide a button must be for its (translated) label, at least min */
int c_button_width(const char *label, int min) {
    int w = c_text_width(c_tr(label), C_FONT_BOLD) + 28;
    return w > min ? w : min;
}

/* the order of a file list: folders first, then by name without caring about capitals (for qsort) */
int c_name_order(int a_folder, const char *a, int b_folder, const char *b) {
    if (a_folder != b_folder) return b_folder - a_folder;
    return strcasecmp(a, b);
}

int c_button(CWindow *win, CUi *ui, int x, int y, int w, int h, const char *text, int style) {
    /* The same shape language as the cards (c_row_group) and fields: flat, softly rounded, no frame, no shadow.
       style 1: the main button, in the accent colour; 0: a quiet one in the "a bit stronger" surface colour */
    int off = style == 2, hover = !off && c_ui_hover(ui, x, y, w, h), pressed = hover && ui->down && pressed_inside(ui, x, y, w, h);
    CColor base = style == 1 ? c_theme.accent : c_theme.surface2, fg = style == 1 ? c_theme.accent_text : off ? c_theme.text_dim : c_theme.text;
    int tw;
    text = c_tr(text);
    tw = c_text_width(text, C_FONT_BOLD);
    if (pressed) base = brighten(base, c_theme.dark ? 22 : -22);
    else if (hover) base = brighten(base, c_theme.dark ? 12 : -10);
    c_smooth_rect(win, x, y, w, h, 8.0f, base, base, 0);
    c_text(win, x + (w - tw) / 2, y + (h - c_font_height(C_FONT_BOLD)) / 2, text, C_FONT_BOLD, fg);
    return ui->clicked && hover && pressed_inside(ui, x, y, w, h);
}

/* "Back" in a toolbar: a round button with an arrow head, at x. 1 = clicked */
int c_toolbar_back(CWindow *win, CUi *ui, int x) {
    int s = 30, y = (C_TOOLBAR_H - s) / 2, hover = c_ui_hover(ui, x, y, s, s), pressed = hover && ui->down && pressed_inside(ui, x, y, s, s);
    if (hover || pressed) {
        CColor c = c_theme.dark ? C_RGBA(255, 255, 255, pressed ? 40 : 22) : C_RGBA(0, 0, 0, pressed ? 26 : 14);
        c_smooth_rect(win, x, y, s, s, s / 2.0f, c, c, 0);
    }
    c_chevron(win, x + 3, y + 3, 24, -1, c_theme.text);
    return ui->clicked && hover && pressed_inside(ui, x, y, s, s);
}

int c_switch(CWindow *win, CUi *ui, int x, int y, int *value) {
    /* The knob slides over and the colour follows. Each switch is known by its window and place, not by its
       value's address: a list often draws every row's switch from the same local variable.
       A switch that shows the system's state (WiFi on, a service running) gets that state again every frame,
       and the system takes a moment to follow a click: the click's side is shown until the value follows
       (or 5 s pass), so the knob slides once instead of jumping back and forth */
    static struct { const CWindow *w; int x, y, on, wish; float from; uint64_t since, used, wish_until; } seen[48];
    static uint64_t frame;
    int w = 48, h = 28, click = ui->clicked && c_ui_hover(ui, x, y, w, h) && pressed_inside(ui, x, y, w, h);
    int kx, k, free_k = -1;
    float pos, t;
    CColor off = c_theme.dark ? C_RGB(70, 74, 86) : C_RGB(220, 222, 228);
    int shown;
    if (click) *value = !*value;
    for (k = 0; k < 48 && !(seen[k].w == win && seen[k].x == x && seen[k].y == y); k++)
        if (free_k < 0 || seen[k].used < seen[free_k].used) free_k = k;          /* (else the one unused longest) */
    if (k == 48) { k = free_k; seen[k].w = win; seen[k].x = x; seen[k].y = y; seen[k].on = *value != 0; seen[k].since = 0; seen[k].wish = -1; }
    seen[k].used = ++frame;
    if (click) { seen[k].wish = *value != 0; seen[k].wish_until = c_millis() + 5000; }
    if (seen[k].wish >= 0 && ((*value != 0) == seen[k].wish || c_millis() > seen[k].wish_until)) seen[k].wish = -1;
    shown = seen[k].wish >= 0 ? seen[k].wish : *value != 0;
    if (shown != seen[k].on) {                      /* it changed (a click, or the app): slide from where it is */
        t = seen[k].since ? (float)(c_millis() - seen[k].since) / 180.0f : 1;
        seen[k].from = t >= 1 ? (float)seen[k].on : seen[k].from + ((float)seen[k].on - seen[k].from) * c_ease(t);   /* where it is now */
        seen[k].on = shown;
        seen[k].since = c_millis();
        c_animate(200);
    }
    t = seen[k].since ? (float)(c_millis() - seen[k].since) / 180.0f : 1;
    if (t >= 1) { pos = seen[k].on; seen[k].since = 0; seen[k].from = (float)seen[k].on; }
    else pos = seen[k].from + ((float)seen[k].on - seen[k].from) * c_ease(t);
    kx = x + h / 2 + (int)((w - h) * pos + 0.5f);
    c_round_rect(win, x, y, w, h, h / 2, c_mix(off, C_RGB(52, 199, 89), (uint32_t)(pos * 255)));
    c_circle(win, kx, y + h / 2 + 2, h / 2 - 2, C_RGBA(0, 0, 0, 22));                     /* knob shadow */
    c_circle(win, kx, y + h / 2 + 1, h / 2 - 2, C_RGBA(0, 0, 0, 28));
    c_circle(win, kx, y + h / 2, h / 2 - 2, C_RGB(255, 255, 255));
    return click;
}

int c_slider(CWindow *win, CUi *ui, int x, int y, int w, int *value, int lo, int hi) {
    int h = 28, old = *value, kx;
    if (hi <= lo) hi = lo + 1;
    if (ui->down && pressed_inside(ui, x - 10, y, w + 20, h)) {           /* held: follows the mouse */
        int p = ui->mx - x;
        if (p < 0) p = 0;
        if (p > w) p = w;
        *value = lo + (int)((long long)(hi - lo) * p / w);
    }
    if (*value < lo) *value = lo;
    if (*value > hi) *value = hi;
    kx = x + (int)((long long)(*value - lo) * w / (hi - lo));
    c_round_rect(win, x, y + h / 2 - 3, w, 6, 3, c_theme.dark ? C_RGB(70, 74, 86) : C_RGB(220, 222, 228));
    c_round_rect(win, x, y + h / 2 - 3, kx - x + 3, 6, 3, c_theme.accent);
    c_circle(win, kx, y + h / 2 + 1, h / 2 - 2, C_RGBA(0, 0, 0, 30));      /* knob shadow */
    c_circle(win, kx, y + h / 2, h / 2 - 2, C_RGB(255, 255, 255));
    return *value != old;
}

/* An eye (show/hide password), drawn smooth: every pixel is sampled 4x4 times.
   crossed: a line through it (the password is visible now). */
int c_scrollbar(CWindow *win, CUi *ui, int x, int y, int w, int h, long total, long shown, long *at) {
    long range = total - shown, old = *at;
    int th, ty, over;
    if (range <= 0 || h < 30) return 0;
    th = (int)(h * shown / total);
    if (th < 28) th = 28;
    if (ui->down && ui->press_x >= x && ui->press_x < x + w && ui->press_y >= y && ui->press_y < y + h) {
        long p = (long)(ui->my - y - th / 2) * range / (h - th > 0 ? h - th : 1);
        *at = p < 0 ? 0 : p > range ? range : p;
    }
    ty = y + (int)((long)(h - th) * (*at > range ? range : *at < 0 ? 0 : *at) / range);
    over = c_ui_hover(ui, x, y, w, h) || (ui->down && ui->press_x >= x && ui->press_x < x + w);
    c_round_rect(win, x + w - (over ? 10 : 8), ty + 2, over ? 8 : 6, th - 4, over ? 4 : 3, c_theme.dark ? C_RGBA(255, 255, 255, over ? 130 : 70) : C_RGBA(0, 0, 0, over ? 130 : 70));
    return *at != old;
}

static void draw_eye(CWindow *win, int cx, int cy, int size, CColor color, int crossed) {
    int S = win->scale, W = size * S / 2, H = size * S * 3 / 10, R = size * S / 7 + 1;
    float th = S * 1.6f;
    for (int py = -H - 2 * S; py <= H + 2 * S; py++)
        for (int px = -W - 2 * S; px <= W + 2 * S; px++) {
            int hits = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    float fx = px + (sx + 0.5f) / 4, fy = py + (sy + 0.5f) / 4, t = fx / W, edge, ay = fy < 0 ? -fy : fy;
                    int on = 0;
                    if (t > -1.1f && t < 1.1f) {
                        edge = H * (1 - t * t);
                        if (edge > -th && ay - edge < th / 2 && ay - edge > -th / 2) on = 1;   /* the lid lines */
                    }
                    if (fx * fx + fy * fy <= (float)R * R) on = 1;                            /* the pupil */
                    if (crossed) {                                                             /* the slash */
                        float lx = (fx + fy * 0.9f) / 1.345f, d = (fy - fx * 0.9f) / 1.345f;
                        if (lx > -W * 0.9f && lx < W * 0.9f && d < th / 2 && d > -th / 2) on = 1;
                    }
                    hits += on;
                }
            if (hits) {
                uint32_t a = ((color >> 24) & 255) * (uint32_t)hits / 16;
                p_fill(win, cx * S + px, cy * S + py, 1, 1, (color & 0xFFFFFF) | (a << 24));
            }
        }
}

static uint64_t pw_shown;                           /* which password fields show their text (by id) */

static int textfield(CWindow *win, CUi *ui, int id, int x, int y, int w, char *text, int max, const char *placeholder, int secret) {
    int h = 36, focus = ui->focus == id, enter = 0, tw, eye_x = x + w - 34, shown = secret && id >= 0 && id < 64 && ((pw_shown >> id) & 1);
    if (secret && ui->clicked && c_ui_hover(ui, eye_x, y, 34, h)) {            /* the eye: show / hide */
        if (id >= 0 && id < 64) pw_shown ^= 1ull << id;
        shown = !shown;
        ui->focus = id;
        focus = 1;
        ui->clicked = 0;
    }
    if (ui->clicked) {
        if (c_ui_hover(ui, x, y, w, h)) ui->focus = id, focus = 1;
        else if (focus) ui->focus = 0, focus = 0;
    }
    if (focus && ui->key) {
        int n = (int)strlen(text);
        if (ui->key == K_BACKSPACE) {
            if (n) { n = c_utf8_prev(text, n); text[n] = 0; }
        } else if (ui->key == K_ENTER) {
            enter = 1;
        } else if (ui->key == K_ESC) {
            ui->focus = 0;
        } else if ((ui->key >= 32 && ui->key < 0x100) || (ui->key >= 0x2000 && ui->key < 0xFFFF)) {
            char t[4];
            int k = c_utf8_encode(t, ui->key);
            if (n + k < max) { memcpy(text + n, t, k); text[n + k] = 0; }
        }
        ui->key = 0;            /* consumed */
    }
    {
        int ty = y + (h - c_font_height(C_FONT_NORMAL)) / 2;
        CColor ring = (c_theme.accent & 0xFFFFFF) | 0x50000000u;
        if (focus) c_round_outline(win, x - 3, y - 3, w + 6, h + 6, 11, ring);         /* focus ring */
        if (focus) c_round_outline(win, x - 2, y - 2, w + 4, h + 4, 10, ring);
        c_round_rect(win, x, y, w, h, 8, !c_theme.dark && !transparent ? C_RGB(255, 255, 255) : c_theme.surface);
        c_round_outline(win, x, y, w, h, 8, focus ? c_theme.accent : (c_theme.dark ? C_RGBA(255, 255, 255, 30) : C_RGBA(0, 0, 0, 40)));
        c_clip(win, x + 8, y, w - 16 - (secret ? 26 : 0), h);
        if (text[0] && secret && !shown) {          /* a password: only dots */
            char dots[3 * 64 + 1];
            int n = 0;
            for (const char *p = text; *p && n < 64 * 3; p++)
                if (((unsigned char)*p & 0xC0) != 0x80) { memcpy(dots + n, "\xE2\x80\xA2", 3); n += 3; }
            dots[n] = 0;
            tw = c_text(win, x + 12, ty, dots, C_FONT_NORMAL, c_theme.text);
        } else if (text[0]) tw = c_text(win, x + 12, ty, text, C_FONT_NORMAL, c_theme.text);
        else { tw = 0; if (placeholder) c_text(win, x + 12 + (focus ? 6 : 0), ty, c_tr(placeholder), C_FONT_NORMAL, c_theme.text_dim); }  /* the cursor stands before it, not in its first letter */
        if (focus && (c_millis() / 530) % 2 == 0) c_fill(win, x + 13 + tw, ty + 1, 2, c_font_height(C_FONT_NORMAL) - 2, c_theme.accent);
    }
    c_clip(win, 0, 0, 0, 0);
    if (secret) draw_eye(win, eye_x + 17, y + h / 2, 18, c_ui_hover(ui, eye_x, y, 34, h) ? c_theme.text : c_theme.text_dim, shown);
    return enter;
}

int c_textfield(CWindow *win, CUi *ui, int id, int x, int y, int w, char *text, int max, const char *placeholder) {
    return textfield(win, ui, id, x, y, w, text, max, placeholder, 0);
}
int c_password_field(CWindow *win, CUi *ui, int id, int x, int y, int w, char *text, int max, const char *placeholder) {
    return textfield(win, ui, id, x, y, w, text, max, placeholder, 1);
}

/* --- Files: icons and opening -------------------------------------------- */
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <ctype.h>
#include <sys/stat.h>
#include <dirent.h>
#include <fcntl.h>
#include <errno.h>

void c_draw_folder_icon(CWindow *win, int x, int y, int s) {
    CColor back = C_RGB(76, 156, 230), front = C_RGB(110, 182, 245);
    int r = s >= 40 ? 6 : 3;
    c_round_rect(win, x, y + s / 6, s * 5 / 12, s / 4, r, back);
    c_round_rect(win, x, y + s / 4, s, s * 3 / 4 - 1, r + 1, back);
    c_round_rect(win, x, y + s * 3 / 8, s, s * 5 / 8 - 1, r + 1, front);
}

/* the colour of a kind of file */
static CColor group_color(int group) {
    switch (group) {
    case C_TYPE_TEXT: case C_TYPE_MARKDOWN: return C_RGB(90, 120, 230);
    case C_TYPE_CODE: return C_RGB(60, 170, 120);
    case C_TYPE_IMAGE: case C_TYPE_VECTOR: return C_RGB(230, 120, 60);
    case C_TYPE_PDF: return C_RGB(214, 56, 56);
    case C_TYPE_MODEL: return C_RGB(150, 96, 220);
    case C_TYPE_TABLE: return C_RGB(40, 150, 84);
    case C_TYPE_ARCHIVE: return C_RGB(160, 120, 70);
    case C_TYPE_FONT: return C_RGB(40, 150, 190);
    case C_TYPE_SOUND: case C_TYPE_FILM: return C_RGB(214, 70, 150);
    }
    return C_RGB(140, 146, 160);
}

void c_draw_file_icon(CWindow *win, int x, int y, int s, const char *name) {
    int w = s * 3 / 4, ox = x + (s - w) / 2, corner = s / 4;
    const char *e = strrchr(name, '.');
    CColor color = C_RGB(140, 146, 160);
    if (e && !strcasecmp(e, ".colibri")) {          /* an installer package: a box with a hummingbird */
        int font = c_font("Colibri", s * 2 / 3 > 6 ? s * 2 / 3 : 6), tw;
        c_round_rect(win, x, y, s, s, s / 4, C_RGB(214, 150, 84));
        c_gradient(win, x + 2, y + s / 2, s - 4, s / 2 - 2, C_RGBA(255, 255, 255, 0), C_RGBA(120, 60, 20, 90));
        c_round_rect(win, x + s / 8, y + s * 5 / 8, s * 3 / 4, s / 5, s / 10, C_RGB(150, 92, 44));   /* the box edge */
        if (font >= 0) {
            tw = c_text_width(C_CHAR_BIRD, font);
            c_text(win, x + (s - tw) / 2, y + s / 12, C_CHAR_BIRD, font, C_RGB(255, 255, 255));
        }
        return;
    }
    c_round_rect(win, ox, y, w, s, s >= 40 ? 5 : 3, C_RGB(255, 255, 255));
    c_round_outline(win, ox, y, w, s, s >= 40 ? 5 : 3, C_RGBA(0, 0, 0, 50));
    c_fill(win, ox + w - corner, y, corner, corner, C_RGB(222, 226, 234));
    if (e && e[1]) {
        char t[5];
        int i, lh = s >= 40 ? 16 : 9;
        for (i = 0; i < 3 && e[i + 1]; i++) t[i] = (char)toupper((unsigned char)e[i + 1]);
        t[i] = 0;
        color = group_color(c_file_type_name(name)->group);
        c_round_rect(win, ox - 2, y + s - lh - 2, w + 4, lh, 3, color);
        if (s >= 40) c_text(win, ox + (w - c_text_width(t, C_FONT_BOLD)) / 2, y + s - lh - 2, t, C_FONT_BOLD, C_RGB(255, 255, 255));
    }
}

void c_draw_app_letter_icon(CWindow *win, int x, int y, int s, const char *name) {
    char t[2] = {(char)toupper((unsigned char)name[0]), 0};
    int font = s >= 40 ? C_FONT_LARGE : C_FONT_BOLD;
    c_round_rect(win, x, y, s, s, s / 4, c_theme.accent);
    c_text(win, x + (s - c_text_width(t, font)) / 2, y + (s - c_font_height(font)) / 2, t, font, C_RGB(255, 255, 255));
}

uint32_t *c_load_app_icon(const char *dir, int size) {
    const int n = C_ICON_SIZE;
    char p[300];
    uint32_t *raw, *out;
    FILE *f;
    snprintf(p, sizeof(p), "%s/icon.rgba", dir);
    f = fopen(p, "r");
    if (!f) return 0;
    raw = malloc(n * n * 4);
    if (!raw || fread(raw, 4, n * n, f) != (size_t)(n * n)) { fclose(f); free(raw); return 0; }
    fclose(f);
    out = c_icon_scaled(raw, size);
    free(raw);
    return out;
}

uint32_t *c_icon_scaled(const uint32_t *raw, int size) {
    const int n = C_ICON_SIZE;
    uint32_t *out;
    size *= c_scale();                      /* real pixels */
    out = malloc((size_t)size * size * 4);
    if (!out) return 0;
    /* shrinking: average of all source pixels that fall into a target pixel
       (weighted by opacity, so edges stay clean); growing: nearest pixel */
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            unsigned s[4] = {0, 0, 0, 0}, cnt = 0;
            int x0 = x * n / size, x1 = (x + 1) * n / size, y0 = y * n / size, y1 = (y + 1) * n / size;
            if (x1 <= x0) x1 = x0 + 1;
            if (y1 <= y0) y1 = y0 + 1;
            for (int j = y0; j < y1; j++)
                for (int i = x0; i < x1; i++, cnt++) {
                    uint32_t c = raw[j * n + i];
                    unsigned a = c >> 24;
                    s[0] += a;
                    s[1] += ((c >> 16) & 255) * a; s[2] += ((c >> 8) & 255) * a; s[3] += (c & 255) * a;
                }
            out[y * size + x] = s[0] ? ((s[0] / cnt) << 24) | ((s[1] / s[0]) << 16) | ((s[2] / s[0]) << 8) | (s[3] / s[0]) : 0;
        }
    return out;
}

int c_is_text_file(const char *name) {
    int g = c_file_type_name(name)->group;
    return g >= C_TYPE_MARKDOWN || g == C_TYPE_TABLE || !strchr(c_path_name(name), '.');       /* no ending: try as text */
}

/* --- Saving a document safely (see colibri.h) ---------------------------------- */
FILE *c_save_begin(const char *path) {
    char tmp[520];
    c_make_folders(path);                            /* the folders on the way */
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    return fopen(tmp, "w");
}

static int save_finish(FILE *f, const char *path, int ok) {
    char tmp[520];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    fclose(f);
    if (!ok || rename(tmp, path) < 0) { remove(tmp); return -1; }    /* the old file stays as it was */
    return 0;
}

int c_save_end(FILE *f, const char *path) { return save_finish(f, path, !ferror(f)); }

int c_save_file(const char *path, const void *data, size_t n) {
    FILE *f = c_save_begin(path);
    if (!f) return -1;
    return save_finish(f, path, !n || fwrite(data, 1, n, f) == n);
}

/* delete a file, or a folder with everything in it */
int c_remove_all(const char *path) {
    struct stat st;
    if (stat(path, &st) < 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        for (;;) {                           /* again and again: the list changes while deleting */
            DIR *d = opendir(path);
            struct dirent *e;
            char q[600];
            int any = 0;
            if (!d) return -1;
            while ((e = readdir(d))) {
                if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
                snprintf(q, sizeof(q), "%s/%s", path, e->d_name);
                any = 1;
                break;
            }
            closedir(d);
            if (!any) break;
            if (c_remove_all(q) < 0) return -1;
        }
        return rmdir(path);
    }
    return unlink(path);
}

/* move a file or folder into another folder (drag and drop) */
int c_copy_tree(const char *from, const char *to) {
    struct stat st;
    if (stat(from, &st) < 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d;
        struct dirent *e;
        int r = 0;
        if (mkdir(to, 0755) < 0 || !(d = opendir(from))) return -1;
        while ((e = readdir(d))) {
            char a[600], b[600];
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            snprintf(a, sizeof(a), "%s/%s", from, e->d_name);
            snprintf(b, sizeof(b), "%s/%s", to, e->d_name);
            if (c_copy_tree(a, b) < 0) r = -1;
        }
        closedir(d);
        return r;
    }
    {
        static char buf[65536];
        int q = open(from, O_RDONLY), z;
        ssize_t n;
        if (q < 0) return -1;
        if ((z = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0) { close(q); return -1; }
        while ((n = read(q, buf, sizeof(buf))) > 0)
            if (write(z, buf, (size_t)n) != n) { n = -1; break; }
        close(q);
        if (close(z) != 0) n = -1;                          /* (a full stick may say so only now: then it is no copy) */
        return n < 0 ? -1 : 0;
    }
}

static int wallpaper_put(const char *picture, int move);

/* --- Into (or out of) a system folder: the sudo password first -------------------------
   c_move_into and c_copy_into try; when the system says no for a system folder, they keep the
   job and return -C_EPERM without a word. The app draws c_file_job_ask every frame: the
   password card (c_ask_sudo), and with the right password the job is done. */
static struct { int copy, shown; char folder[300]; char *paths; size_t n; } job;   /* paths: one per line */
static int refused(const char *path, const char *folder) {
    return (errno == EPERM || errno == EACCES) && (c_is_system_path(folder) || c_is_system_path(path)) && c_sudo(0, 0) != 0;
}
static int job_keep(int copy, const char *path, const char *folder) {
    size_t l = strlen(path);
    char *p;
    if (job.paths && (job.copy != copy || strcmp(job.folder, folder))) { free(job.paths); job.paths = 0; job.n = 0; }   /* a new one */
    if (!(p = realloc(job.paths, job.n + l + 2))) return -C_ENOMEM;
    job.paths = p;
    memcpy(p + job.n, path, l);
    p[job.n + l] = '\n';
    p[job.n + l + 1] = 0;
    job.n += l + 1;
    job.copy = copy;
    job.shown = 0;
    snprintf(job.folder, sizeof(job.folder), "%s", folder);
    return -C_EPERM;
}

static int is_wallpapers(const char *folder) {
    size_t n = strlen("/system/wallpapers");
    return !strncasecmp(folder, "/system/wallpapers", n) && (!folder[n] || !strcmp(folder + n, "/"));
}
static int in_wallpapers(const char *path) { return !strncasecmp(path, "/system/wallpapers/", 19); }   /* (one of them already) */

static int move_one(const char *path, const char *folder) {
    const char *name = c_path_name(path);
    size_t n = strlen(path);
    char to[600];
    struct stat st;
    if (!*name) return -C_EINVAL;
    if (is_wallpapers(folder)) return in_wallpapers(path) ? 0 : wallpaper_put(path, 1);
    if (!strncasecmp(folder, path, n) && (folder[n] == '/' || !folder[n])) {  /* into itself (A and a: the same name) */
        c_notify("A folder cannot go into itself");
        return -C_EINVAL;
    }
    snprintf(to, sizeof(to), "%s/%s", strcmp(folder, "/") ? folder : "", name);
    if (!strcmp(to, path)) return 0;                                         /* it is there already */
    if (stat(to, &st) == 0) { c_notify("There is one with this name there already"); return -C_EEXIST; }
    if (rename(path, to) < 0) {
        if (refused(path, folder)) return job_keep(0, path, folder);
        c_notify("Could not move it there");
        return -1;
    }
    return 1;
}

static int copy_one(const char *path, const char *folder, char *made, int max) {
    const char *name = c_path_name(path);
    size_t n = strlen(path);
    char to[600];
    if (!*name || path[0] != '/') return -C_EINVAL;
    if (is_wallpapers(folder)) return in_wallpapers(path) ? 0 : wallpaper_put(path, 0);
    if (!strncasecmp(folder, path, n) && (folder[n] == '/' || !folder[n])) {  /* into itself (A and a: the same name) */
        c_notify("A folder cannot go into itself");
        return -C_EINVAL;
    }
    snprintf(to, sizeof(to), "%s/%s", strcmp(folder, "/") ? folder : "", name);
    c_name_free(to, sizeof(to));                                             /* the same folder: "a 2.txt" */
    if (c_copy_tree(path, to) < 0) {
        int why = errno;
        c_remove_all(to);                                                    /* no half copy */
        errno = why;
        if (refused(path, folder)) return job_keep(1, path, folder);
        c_notify(why == EPERM || why == EACCES ? "Not allowed to copy it there" : why == ENOSPC ? "No room left for the copy" : "Could not copy it");
        return -1;
    }
    if (made) snprintf(made, (size_t)max, "%s", to);
    return 1;
}

int c_move_into(const char *path, const char *folder) { return move_one(path, folder); }
int c_copy_into(const char *path, const char *folder, char *made, int max) { return copy_one(path, folder, made, max); }

int c_file_job_waiting(void) { return job.paths != 0; }

int c_file_job_ask(CWindow *win, CUi *ui) {
    char t[160];
    int a;
    if (!job.paths) return 0;
    snprintf(t, sizeof(t), c_tr(job.copy ? "Copy into \xE2\x80\x9C%s\xE2\x80\x9D?" : "Move into \xE2\x80\x9C%s\xE2\x80\x9D?"), c_path_name(job.folder));
    a = c_ask_sudo(win, ui, t, "This is a folder of the system: it needs the sudo password.");
    if (a == 1) {
        char *paths = job.paths, *line, *next;
        job.paths = 0;
        job.n = 0;
        for (line = paths; line && *line; line = next) {
            next = strchr(line, '\n');
            if (next) *next++ = 0;
            if (job.copy) copy_one(line, job.folder, 0, 0);
            else move_one(line, job.folder);
        }
        if (job.paths) { free(job.paths); job.paths = 0; job.n = 0; c_notify("Not allowed, even with the password"); }   /* (said no again) */
        free(paths);
        return 1;
    }
    if (a == 3) { free(job.paths); job.paths = 0; job.n = 0; return 3; }
    return 0;
}

int c_copy_files(const char *paths) { return c_copy_text(paths, strlen(paths)); }

int c_paste_files(const char *folder) {
    char *t = c_paste_text(0), *line, *next;
    int done = 0, files = 0;
    struct stat st;
    for (line = t; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        if (line[0] != '/' || stat(line, &st) < 0) continue;               /* (the clipboard may hold any text) */
        files++;
        if (c_copy_into(line, folder, 0, 0) > 0) done++;
    }
    if (!files) c_notify("Nothing to paste -- copy a file first");
    free(t);
    return done;
}

const char *c_path_name(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

int c_ends_with(const char *s, const char *end) {
    size_t a = strlen(s), b = strlen(end);
    return a >= b && !strcasecmp(s + a - b, end);
}

int c_is_app_file(const char *name) {
    size_t n = strlen(name);
    return n > 4 && !strcasecmp(name + n - 4, ".app");
}

int c_app_program(const char *folder, char *out, int max) {
    DIR *d = opendir(folder);
    struct dirent *de;
    struct stat st;
    int found = 0;
    char p[320];
    if (d) {
        while (!found && (de = readdir(d)))
            if (c_is_app_file(de->d_name)) {
                snprintf(p, sizeof(p), "%s/%s", folder, de->d_name);
                if (stat(p, &st) == 0 && S_ISREG(st.st_mode)) { snprintf(out, max, "%s", p); found = 1; }
            }
        closedir(d);
    }
    if (!found) {                               /* apps from before: ".../program" */
        snprintf(p, sizeof(p), "%s/program", folder);
        if (stat(p, &st) == 0 && S_ISREG(st.st_mode)) { snprintf(out, max, "%s", p); found = 1; }
    }
    return found;
}

int c_is_app_dir(const char *path) {
    char p[320];
    return c_app_program(path, p, sizeof(p));
}

int c_spawn_app(const char *app, const char *file) {
    char dir[160], p[320];
    snprintf(dir, sizeof(dir), "/apps/%s", app);
    if (!c_app_program(dir, p, sizeof(p))) {                    /* the system's own programs (installer, ...) */
        snprintf(dir, sizeof(dir), "/system/core/%s", app);
        if (!c_app_program(dir, p, sizeof(p))) return -C_ENOENT;
    }
    return file ? c_spawn_with(p, file) : c_spawn(p);
}

void lang_tr_in(const char *folder, const char *s, char *out, int max);      /* (lang.c) */
void c_app_title(const char *app, char *out, int max) {
    char p[200], name[200];
    FILE *f;
    snprintf(p, sizeof(p), "/apps/%s/name.txt", app);
    snprintf(name, sizeof(name), "%s", app);
    if ((f = fopen(p, "r"))) {
        if (fgets(p, sizeof(p), f)) {
            p[strcspn(p, "\r\n")] = 0;
            if (p[0]) snprintf(name, sizeof(name), "%s", p);
        }
        fclose(f);
    }
    snprintf(p, sizeof(p), "/apps/%s", app);
    lang_tr_in(p, name, out, max);                              /* in the system language: the app's own word for it first */
}

/* An app's subtitle: the first line of its subtitle.txt, in the system language (its lang file) */
void c_app_subtitle(const char *app, char *out, int max) {
    char p[200], line[200] = "";
    FILE *f;
    out[0] = 0;
    snprintf(p, sizeof(p), "/apps/%s/subtitle.txt", app);
    if (!(f = fopen(p, "r"))) return;
    if (fgets(line, sizeof(line), f)) line[strcspn(line, "\r\n")] = 0;
    fclose(f);
    if (!line[0]) return;
    snprintf(p, sizeof(p), "/apps/%s", app);
    lang_tr_in(p, line, out, max);
}

/* The same rule as the kernel's path_system (kernel/process.c), which has the last word:
   this is for asking for the password before trying. */
int c_is_system_path(const char *path) {
    static const char *const places[] = {"/system", "/apps", "/drivers", "/users"};
    for (int i = 0; i < 4; i++) {
        size_t l = strlen(places[i]);
        if (strncasecmp(path, places[i], l) || (path[l] && path[l] != '/')) continue;
        return i < 3 || !path[l] || !strchr(path + l + 1, '/');      /* /users and /users/name, not what is in it */
    }
    return 0;
}

void c_shown_name(const char *file, char *out, int max) {
    snprintf(out, (size_t)max, "%s", file);
    if (c_ends_with(out, C_SHORTCUT) && strlen(out) > strlen(C_SHORTCUT)) out[strlen(out) - strlen(C_SHORTCUT)] = 0;
}

int c_shortcut_make(const char *app, const char *folder, char *name, int max) {
    char title[64], p[400];
    FILE *f;
    c_app_title(app, title, sizeof(title));
    snprintf(name, (size_t)max, "%s" C_SHORTCUT, title);
    snprintf(p, sizeof(p), "%s/%s", folder, name);
    if (!(f = fopen(p, "w"))) return -1;
    fprintf(f, "%s\n", app);
    return fclose(f) == 0 ? 0 : -1;
}

int c_shortcut_app(const char *path, char *app, int max) {
    char t[64] = "";
    FILE *f;
    if (!c_ends_with(path, C_SHORTCUT) || !(f = fopen(path, "r"))) return 0;
    if (!fgets(t, sizeof(t), f)) t[0] = 0;
    fclose(f);
    t[strcspn(t, "\r\n")] = 0;
    if (!t[0] || t[0] == '.' || strchr(t, '/')) return 0;      /* (only a name in /apps, never a path) */
    snprintf(app, (size_t)max, "%s", t);
    return 1;
}

int c_load_wallpaper(uint32_t *out, int w, int h) {
    FILE *f = fopen("/system/wallpaper.raw", "r");
    uint32_t head[2], *img;
    long iw, ih, sx, sy, ox = 0, oy = 0;
    if (!f) return 0;
    if (fread(head, 4, 2, f) != 2 || head[0] == 0 || head[1] == 0 || head[0] > 8192 || head[1] > 8192) { fclose(f); return 0; }
    iw = head[0]; ih = head[1];
    img = malloc(iw * ih * 4);
    if (!img || (long)fread(img, 4, iw * ih, f) != iw * ih) { fclose(f); free(img); return 0; }
    fclose(f);
    /* scale to cover the screen, centred */
    if (iw * h > ih * w) { sy = ih; sx = ih * w / h; ox = (iw - sx) / 2; }
    else { sx = iw; sy = iw * h / w; oy = (ih - sy) / 2; }
    for (long y = 0; y < h; y++) {
        uint32_t *src = img + (oy + y * sy / h) * iw + ox;
        for (long x = 0; x < w; x++) out[y * w + x] = src[x * sx / w] | 0xFF000000u;
    }
    free(img);
    return 1;
}

/* --- Pictures put into /system/wallpapers ---------------------------------------
   The system's wallpapers lie there packed: <number>-<name>.qoi (what is unpacked as the wallpaper)
   and <number>-<name>.png (the small picture Settings shows). A picture that is moved or copied there
   is packed the same way, here in the program -- with the sudo password like everything there. */
static unsigned char *qoi_pack(const uint32_t *px, int w, int h, size_t *n) {
    unsigned char *o = malloc(14 + (size_t)w * h * 4 + 8), idx[64][4];   /* idx[..][3]: 1 = set (unset ones are see-through black) */
    uint32_t prev = 0xFF000000u;
    size_t k = 0, run = 0, all = (size_t)w * h;
    if (!o) return 0;
    memset(idx, 0, sizeof(idx));
    memcpy(o, "qoif", 4);
    o[4] = (unsigned char)(w >> 24); o[5] = (unsigned char)(w >> 16); o[6] = (unsigned char)(w >> 8); o[7] = (unsigned char)w;
    o[8] = (unsigned char)(h >> 24); o[9] = (unsigned char)(h >> 16); o[10] = (unsigned char)(h >> 8); o[11] = (unsigned char)h;
    o[12] = 3; o[13] = 0;
    k = 14;
    for (size_t i = 0; i < all; i++) {
        uint32_t c = px[i] | 0xFF000000u;
        unsigned char r = (unsigned char)(c >> 16), g = (unsigned char)(c >> 8), b = (unsigned char)c;
        if (c == prev) {
            if (++run == 62 || i == all - 1) { o[k++] = (unsigned char)(0xC0 | (run - 1)); run = 0; }
            continue;
        }
        if (run) { o[k++] = (unsigned char)(0xC0 | (run - 1)); run = 0; }
        {
            int at = (r * 3 + g * 5 + b * 7 + 255 * 11) & 63;
            int dr = r - (unsigned char)(prev >> 16), dg = g - (unsigned char)(prev >> 8), db = b - (unsigned char)prev;
            signed char vr = (signed char)dr, vg = (signed char)dg, vb = (signed char)db;
            if (idx[at][3] && idx[at][0] == r && idx[at][1] == g && idx[at][2] == b) o[k++] = (unsigned char)at;
            else if (vr >= -2 && vr <= 1 && vg >= -2 && vg <= 1 && vb >= -2 && vb <= 1)
                o[k++] = (unsigned char)(0x40 | (vr + 2) << 4 | (vg + 2) << 2 | (vb + 2));
            else if (vg >= -32 && vg <= 31 && vr - vg >= -8 && vr - vg <= 7 && vb - vg >= -8 && vb - vg <= 7) {
                o[k++] = (unsigned char)(0x80 | (vg + 32));
                o[k++] = (unsigned char)((vr - vg + 8) << 4 | (vb - vg + 8));
            } else { o[k++] = 0xFE; o[k++] = r; o[k++] = g; o[k++] = b; }
            idx[at][0] = r; idx[at][1] = g; idx[at][2] = b; idx[at][3] = 1;
        }
        prev = c;
    }
    memcpy(o + k, "\0\0\0\0\0\0\0\1", 8);
    *n = k + 8;
    return o;
}
/* px (w x h) made smaller so it is at most mw x mh, the shape kept (each pixel: the average it covers) */
static uint32_t *shrink(const uint32_t *px, int w, int h, int mw, int mh, int *ow, int *oh) {
    int nw = w, nh = h;
    uint32_t *o;
    if ((long)w * mh > (long)h * mw) { if (w > mw) { nw = mw; nh = (int)((long)h * mw / w); } }
    else if (h > mh) { nh = mh; nw = (int)((long)w * mh / h); }
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    if (!(o = malloc((size_t)nw * nh * 4))) return 0;
    c_downscale(px, w, h, w, o, nw, nh);
    *ow = nw; *oh = nh;
    return o;
}
int c_is_picture(const char *path) {
    static char last[512];                  /* (menus ask with every picture they draw) */
    static int was;
    struct stat st;
    static long long last_size;
    int w, h;
    uint32_t *px;
    if (stat(path, &st) < 0 || !S_ISREG(st.st_mode)) return 0;
    if (!strcmp(last, path) && last_size == (long long)st.st_size) return was;
    px = c_image_load(path, &w, &h);
    free(px);
    snprintf(last, sizeof(last), "%s", path);
    last_size = (long long)st.st_size;
    return was = px != 0;
}
static int wallpaper_put(const char *picture, int move) {
    int w, h, bw, bh, sw, sh, nr = 4, k = 0, ok = 0;
    uint32_t *px, *big = 0, *small = 0;
    unsigned char *q = 0;
    size_t qn = 0;
    char name[40], path[96];
    DIR *d;
    struct dirent *e;
    FILE *f;
    if (!(px = c_image_load(picture, &w, &h))) { c_notify("Only pictures can go into the wallpapers"); return -C_EINVAL; }
    if ((d = opendir("/system/wallpapers"))) {                  /* the next number */
        while ((e = readdir(d))) { int v = atoi(e->d_name); if (v > nr) nr = v; }
        closedir(d);
    }
    nr++;
    for (const char *c = c_path_name(picture); *c && *c != '.' && k < (int)sizeof(name) - 1; c++)   /* letters, digits, - */
        if (isalnum((unsigned char)*c)) name[k++] = *c;
        else if (k && name[k - 1] != '-') name[k++] = '-';
    while (k && name[k - 1] == '-') k--;
    name[k] = 0;
    if (!k) snprintf(name, sizeof(name), "picture");
    snprintf(path, sizeof(path), "/system/wallpapers/%d-%s.qoi", nr, name);
    if (!(f = fopen(path, "w"))) {                              /* allowed? (before the work of packing) */
        free(px);
        if (refused(picture, "/system/wallpapers")) return job_keep(!move, picture, "/system/wallpapers");
        c_notify("Could not put it into the wallpapers");
        return -1;
    }
    if ((big = shrink(px, w, h, 3840, 2400, &bw, &bh)) && (small = shrink(px, w, h, 320, 200, &sw, &sh)) &&
        (q = qoi_pack(big, bw, bh, &qn))) {
        ok = fwrite(q, 1, qn, f) == qn;
        if (fclose(f) != 0) ok = 0;
        f = 0;
        snprintf(path, sizeof(path), "/system/wallpapers/%d-%s.png", nr, name);
        ok = ok && c_image_save(path, small, sw, sh) == 0;      /* the small preview the pickers show */
    }
    if (f) fclose(f);
    if (!ok) {                                                  /* nothing half written stays (the picker counts the .png) */
        snprintf(path, sizeof(path), "/system/wallpapers/%d-%s.qoi", nr, name); unlink(path);
        snprintf(path, sizeof(path), "/system/wallpapers/%d-%s.png", nr, name); unlink(path);
    }
    free(px); free(big); free(small); free(q);
    if (!ok) { c_notify("Could not put it into the wallpapers"); return -1; }
    if (move) unlink(picture);
    c_setting_set(SET_WALLPAPER, nr);
    c_notify("It is one of the wallpapers now, and the wallpaper (Settings > Appearance)");
    return 1;
}

/* --- Layout: the same building blocks in every app ------------------------ */
CColor c_sidebar_color(void) {
    if (c_theme.glass && transparent) return c_theme.dark ? C_RGBA(0, 0, 0, 40) : C_RGBA(255, 255, 255, 70);
    return c_theme.dark ? C_RGB(38, 41, 50) : C_RGB(238, 239, 243);
}

/* one band of the WiFi fan: a ring piece from r0 to r1 (pixels), 45 degrees to each side of "up", round ends */
static void wifi_band(CWindow *win, float cx, float cy, float r0, float r1, CColor c) {
    float p[2 * 40];
    int n = 0, steps = 16, k;
    const float a0 = 225.f * 3.14159265f / 180, a1 = 315.f * 3.14159265f / 180;
    for (k = 0; k <= steps; k++) {                      /* outside, left to right */
        float a = a0 + (a1 - a0) * k / steps;
        p[2 * n] = cx + r1 * cosf(a); p[2 * n + 1] = cy + r1 * sinf(a); n++;
    }
    if (r0 > 0.5f)
        for (k = steps; k >= 0; k--) {                  /* inside, right to left */
            float a = a0 + (a1 - a0) * k / steps;
            p[2 * n] = cx + r0 * cosf(a); p[2 * n + 1] = cy + r0 * sinf(a); n++;
        }
    else { p[2 * n] = cx; p[2 * n + 1] = cy; n++; }    /* the bottom piece is a wedge */
    c_office_polygon(win, p, &n, 1, c, 0);
    if (r0 > 0.5f) {                                    /* round ends */
        float rr = (r1 - r0) / 2, rm = (r0 + r1) / 2;
        for (int e = 0; e < 2; e++) {
            float a = e ? a1 : a0, ex = cx + rm * cosf(a), ey = cy + rm * sinf(a), q[2 * 12];
            int m = 12;
            for (k = 0; k < 12; k++) { q[2 * k] = ex + rr * cosf(k * 6.2831853f / 12); q[2 * k + 1] = ey + rr * sinf(k * 6.2831853f / 12); }
            c_office_polygon(win, q, &m, 1, c, 0);
        }
    }
}

void c_draw_wifi(CWindow *win, int x, int y, int s, int level, CColor on, CColor off) {
    float S = (float)win->scale, R = s * 0.66f * S, cx = (x + s / 2.f) * S, cy = (y + s * 0.5f) * S + R * 0.5f;
    float t = 0.17f * R, g = 0.105f * R, w = R - 3 * t - 3 * g;
    wifi_band(win, cx, cy, 0, w, level >= 0 ? on : off);
    for (int i = 0; i < 3; i++) {
        float r0 = w + g + i * (t + g);
        wifi_band(win, cx, cy, r0, r0 + t, level > i ? on : off);
    }
}

void c_draw_battery(CWindow *win, int x, int y, int w, int h, const CBattery *b, CColor on) {
    int r = h / 4, edge = h / 12 > 1 ? h / 12 : 1, in = edge + (h / 12 > 1 ? h / 12 : 1), body = w - h / 5 - 1, room = body - 2 * in, fill;
    CColor back = (on & 0xFFFFFF) | 0x70000000u, level = on;
    for (int i = 0; i < edge; i++) c_round_outline(win, x + i, y + i, body - 2 * i, h - 2 * i, r - i, back);
    c_round_rect(win, x + body + 1, y + h / 3, h / 5, h - 2 * (h / 3), h / 10, back);       /* the pole */
    if (b->percent < 0) return;
    if (b->state == C_BATTERY_CHARGING) level = C_COLOR_GOOD;
    else if (b->state == C_BATTERY_DISCHARGING && b->percent <= C_BATTERY_LOW) level = C_COLOR_BAD;
    fill = room * b->percent / 100;
    if (fill < 2) fill = 2;
    c_round_rect(win, x + in, y + in, fill, h - 2 * in, fill / 2 < r - in + 1 ? fill / 2 : r - in + 1, level);
    if (b->mains == 1) {                                            /* plugged in: a flash, with a rim to stand out */
        static const float f[12] = {0.12f, -0.62f, -0.34f, 0.10f, -0.04f, 0.10f, -0.12f, 0.62f, 0.34f, -0.10f, 0.04f, -0.10f};
        float p[12], S = (float)win->scale, cx = (x + body / 2.0f) * S, cy = (y + h / 2.0f) * S;
        int n = 6, dark_rim = ((on >> 8) & 255) > 128;
        for (int k = 1; k >= 0; k--) {
            float g = h * S * (k ? 0.92f : 0.70f);
            for (int i = 0; i < 6; i++) { p[2 * i] = cx + f[2 * i] * g * (k ? 1.15f : 1); p[2 * i + 1] = cy + f[2 * i + 1] * g; }
            c_office_polygon(win, p, &n, 1, k ? (dark_rim ? C_RGB(30, 32, 40) : C_RGB(250, 250, 252)) : on, 0);
        }
    }
}

int c_sidebar(CWindow *win, CUi *ui, const char *heading, const CSidebarItem *items, int count, int selected) {
    static CWindow *scroll_win;                         /* the sidebar scrolls when it is taller than the window */
    static int scroll;
    int clicked = -1, y, grouped = 0, step, total = 16 + (heading ? 32 : 0) + 16;
    for (int i = 0; i < count; i++) grouped |= !items[i].symbol && !items[i].color;
    step = grouped ? 32 : 36;
    for (int i = 0; i < count; i++) total += !items[i].symbol && !items[i].color ? (i ? 34 : 24) : step;
    if (scroll_win != win) scroll_win = win, scroll = 0;
    if (ui->wheel && ui->mx >= 0 && ui->mx < C_SIDEBAR_W) { scroll -= ui->wheel * 40; ui->wheel = 0; }
    if (scroll > total - win->h) scroll = total - win->h;
    if (scroll < 0) scroll = 0;
    y = 16 - scroll;
    c_fill(win, 0, 0, C_SIDEBAR_W, win->h, c_sidebar_color());
    c_fill(win, C_SIDEBAR_W - 1, 0, 1, win->h, c_theme.line);
    c_clip(win, 0, 0, C_SIDEBAR_W - 1, win->h);
    if (heading) {
        c_text(win, 20, y, c_tr(heading), C_FONT_BOLD, c_theme.text_dim);
        y += 32;
    }
    for (int i = 0; i < count; i++, y += step) {
        int hover, active = i == selected;
        if (!items[i].symbol && !items[i].color) {      /* a heading: dim, like a group's in the content */
            y += i ? 10 : 0;
            c_text(win, 20, y + 4, c_tr(items[i].label), C_FONT_BOLD, c_theme.text_dim);
            y += 24 - step;                             /* (the next row starts 24 below) */
            continue;
        }
        hover = c_ui_hover(ui, 8, y, C_SIDEBAR_W - 16, 30);
        if (active) c_round_rect(win, 8, y, C_SIDEBAR_W - 16, 32, 8, (c_theme.accent & 0xFFFFFF) | 0x40000000u);
        else if (hover) c_round_rect(win, 8, y, C_SIDEBAR_W - 16, 32, 8, c_theme.surface);
        if (items[i].symbol && grouped) c_draw_icon(win, 15, y + 4, 24, items[i].symbol, C_ICON_TILE, items[i].color);   /* Settings: a coloured tile each */
        else if (items[i].symbol) c_draw_symbol(win, 16, y + 5, 22, items[i].symbol, items[i].color);
        c_text(win, items[i].symbol ? 48 : 20, y + (32 - c_font_height(C_FONT_NORMAL)) / 2, c_tr(items[i].label),
               active ? C_FONT_BOLD : C_FONT_NORMAL, c_theme.text);
        if (hover && ui->clicked && pressed_inside(ui, 8, y, C_SIDEBAR_W - 16, 32)) clicked = i;
    }
    c_clip(win, 0, 0, 0, 0);
    return clicked;
}

int c_toolbar(CWindow *win, int x, const char *title) {
    c_fill(win, x, C_TOOLBAR_H - 1, win->w - x, 1, c_theme.line);
    if (title) {
        c_clip(win, x, 0, win->w - x, C_TOOLBAR_H);
        c_text(win, x + 20, (C_TOOLBAR_H - c_font_height(C_FONT_LARGE)) / 2, c_tr(title), C_FONT_LARGE, c_theme.text);
        c_clip(win, 0, 0, 0, 0);
    }
    return C_TOOLBAR_H;
}

int c_toolbar_button(CWindow *win, CUi *ui, int *right, int width, const char *label, int primary) {
    if (width <= 0) width = c_button_width(label, 80);
    if (*right >= win->w) *right = win->w - 12;      /* first button: margin from the edge */
    *right -= width;
    int r = c_button(win, ui, *right, (C_TOOLBAR_H - C_BUTTON_H) / 2, width, C_BUTTON_H, label, primary);
    *right -= C_SPACE;
    return r;
}

int c_group(CWindow *win, int x, int y, int w, const char *heading, int rows) {
    if (heading) {
        c_text(win, x + 4, y, c_tr(heading), C_FONT_BOLD, c_theme.text_dim);
        y += 26;
    }
    c_round_rect(win, x, y, w, rows * C_ROW_H, 12, c_theme.surface);
    return y;
}

int c_group_row_lit(CWindow *win, CUi *ui, int x, int y, int w, int h, int chosen) {
    int hover = c_ui_hover(ui, x, y, w, h);
    if (chosen || hover) c_round_rect(win, x + 4, y + 4, w - 8, h - 8, 8, chosen ? c_theme.accent : c_theme.surface2);   /* (inside the card's corners) */
    return hover;
}
void c_group_row(CWindow *win, int x, int y, int w, int index, const char *label, const char *value) {
    int ty = y + (C_ROW_H - c_font_height(C_FONT_NORMAL)) / 2;
    if (index > 0) c_fill(win, x + 16, y, w - 32, 1, c_theme.line);
    c_text(win, x + 16, ty, c_tr(label), C_FONT_NORMAL, c_theme.text);
    if (value) c_text(win, x + w - 16 - c_text_width(value, C_FONT_NORMAL), ty, value, C_FONT_NORMAL, c_theme.text_dim);
}

/* --- Small helpers that many apps need ------------------------------------- */
void c_text_cut(const char *s, int font, int w, char *out, int max) {
    int n;
    snprintf(out, max, "%s", s);
    if (c_text_width(out, font) <= w) return;
    n = (int)strlen(out);
    while (n > 0) {
        n = c_utf8_prev(out, n);
        out[n] = 0;
        if (n + 4 > max) continue;
        memcpy(out + n, "\xE2\x80\xA6", 4);                 /* "..." as one letter, and the 0 */
        if (c_text_width(out, font) <= w) return;
        out[n] = 0;
    }
    snprintf(out, max, "\xE2\x80\xA6");
}

int c_text_fit(CWindow *win, int x, int y, int w, const char *text, int font, CColor color) {
    char t[512];
    c_text_cut(text, font, w, t, sizeof(t));
    return c_text(win, x, y, t, font, color);
}

int c_text_right(CWindow *win, int right, int y, const char *text, int font, CColor color) {
    return c_text(win, right - c_text_width(text, font), y, text, font, color);
}

void c_size_text(char *out, int max, unsigned long long n) {
    char dot = c_decimal_point();
    if (n < 1024) snprintf(out, max, c_tr(n == 1 ? "%llu byte" : "%llu bytes"), n);
    else if (n < (1ull << 20)) snprintf(out, max, "%llu%c%llu KB", n >> 10, dot, (n & 1023) * 10 / 1024);
    else if (n < (1ull << 30)) snprintf(out, max, "%llu%c%llu MB", n >> 20, dot, (n & ((1ull << 20) - 1)) * 10 >> 20);
    else snprintf(out, max, "%llu%c%llu GB", n >> 30, dot, (n & ((1ull << 30) - 1)) * 10 >> 30);
}

float c_ease(float t) { return t <= 0 ? 0 : t >= 1 ? 1 : t * t * (3 - 2 * t); }

uint32_t c_crc32(const void *data, size_t len) {
    static uint32_t table[256];
    const unsigned char *p = data;
    uint32_t c = 0xFFFFFFFF;
    if (!table[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t t = i;
            for (int k = 0; k < 8; k++) t = (t >> 1) ^ (0xEDB88320 & -(t & 1));
            table[i] = t;
        }
    while (len--) c = table[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return ~c;
}
/* A runtime (Java, the Linux base ...) keeps its version in /system/runtimes/<id>/version */
int c_runtime_version(const char *id, char *out, int max) {
    char path[160];
    FILE *f;
    int n;
    if (!id || !*id || strchr(id, '/') || !out || max < 1) return -1;
    snprintf(path, sizeof(path), "/system/runtimes/%s/version", id);
    if (!(f = fopen(path, "r"))) return -1;
    n = (int)fread(out, 1, max - 1, f);
    fclose(f);
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' ')) n--;
    out[n] = 0;
    return n;
}

