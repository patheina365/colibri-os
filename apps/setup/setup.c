/* Setup -- the first start of Colibri, like a new Mac or iPhone.

   The kernel runs only this app (no desktop, no taskbar) until it sets
   system.setup_done. Steps:
     Language (English or Deutsch: the rest follows at once) -> Welcome -> Where should Colibri live? (only from a stick: on the SSD or not)
     -> Your account (name + password) -> Look (light/dark, glass)
     -> Internet (cable or Wi-Fi) -> Where are you? (one city gives the time
     zone and summer time; the time comes from the internet, without it you
     set the clock once) -> Your keyboard and mouse -> Done (+ a little show)

   Little text on purpose: one short line per page, the important part on
   the buttons, and the rest is something you do (type the code, click the
   dot) instead of something you read.

   The password is the sudo password and the one for the lock screen. */
#include <colibri.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <strings.h>

enum { S_LANGUAGE, S_WELCOME, S_DISK, S_ACCOUNT, S_LOOK, S_NET, S_PLACE, S_DEVICES, S_DONE, S_COUNT };

#define CARD_W 680
#define CARD_H 500
#define PAD 40

static CWindow win;
static CUi ui;
static uint32_t *wallpaper;
static int step, card_x, card_y;
static int dk_offered;                  /* the "Where should Colibri live?" page was shown */
static int disk_load(void);

/* account */
static char name[40], pw[64], pw2[64], msg[120];
static int msg_warn, no_pw_asked;       /* msg is only a warning (orange); "no password" was pressed once */
static int has_password;                /* the PC has a password already (stick used before) */

/* where you are: one city says everything else (time zone, summer time rule:
   1 = Europe, 2 = USA/Canada, 0 = none) */
static const struct { const char *city, *country; int minutes, dst; } cities[] = {
    {"Berlin", "Germany", 60, 1}, {"Hamburg", "Germany", 60, 1}, {"Munich", "Germany", 60, 1},
    {"Cologne", "Germany", 60, 1}, {"Frankfurt", "Germany", 60, 1}, {"Stuttgart", "Germany", 60, 1},
    {"Vienna", "Austria", 60, 1}, {"Zurich", "Switzerland", 60, 1}, {"Bern", "Switzerland", 60, 1},
    {"Paris", "France", 60, 1}, {"Amsterdam", "Netherlands", 60, 1}, {"Brussels", "Belgium", 60, 1},
    {"Luxembourg", "Luxembourg", 60, 1}, {"Copenhagen", "Denmark", 60, 1}, {"Stockholm", "Sweden", 60, 1},
    {"Oslo", "Norway", 60, 1}, {"Warsaw", "Poland", 60, 1}, {"Prague", "Czechia", 60, 1},
    {"Budapest", "Hungary", 60, 1}, {"Rome", "Italy", 60, 1}, {"Madrid", "Spain", 60, 1},
    {"London", "United Kingdom", 0, 1}, {"Dublin", "Ireland", 0, 1}, {"Lisbon", "Portugal", 0, 1},
    {"Athens", "Greece", 120, 1}, {"Helsinki", "Finland", 120, 1}, {"Kyiv", "Ukraine", 120, 1},
    {"Bucharest", "Romania", 120, 1}, {"Istanbul", "Turkey", 180, 0}, {"Moscow", "Russia", 180, 0},
    {"Johannesburg", "South Africa", 120, 0}, {"Nairobi", "Kenya", 180, 0}, {"Lagos", "Nigeria", 60, 0},
    {"Dubai", "United Arab Emirates", 240, 0}, {"Karachi", "Pakistan", 300, 0}, {"Delhi", "India", 330, 0},
    {"Mumbai", "India", 330, 0}, {"Bangkok", "Thailand", 420, 0}, {"Jakarta", "Indonesia", 420, 0},
    {"Singapore", "Singapore", 480, 0}, {"Beijing", "China", 480, 0}, {"Hong Kong", "China", 480, 0},
    {"Perth", "Australia", 480, 0}, {"Tokyo", "Japan", 540, 0}, {"Seoul", "South Korea", 540, 0},
    {"Brisbane", "Australia", 600, 0}, {"New York", "USA", -300, 2}, {"Washington", "USA", -300, 2},
    {"Toronto", "Canada", -300, 2}, {"Chicago", "USA", -360, 2}, {"Dallas", "USA", -360, 2},
    {"Denver", "USA", -420, 2}, {"Los Angeles", "USA", -480, 2}, {"San Francisco", "USA", -480, 2},
    {"Vancouver", "Canada", -480, 2}, {"Mexico City", "Mexico", -360, 0}, {"Sao Paulo", "Brazil", -180, 0},
    {"Buenos Aires", "Argentina", -180, 0}, {"Reykjavik", "Iceland", 0, 0},
};
#define CITIES ((int)(sizeof(cities) / sizeof(cities[0])))
static int city, city_scroll, city_seen = -1;   /* city_seen: the list follows the pick only when it changes */
static char city_find[32];

/* the time: the PC clock (as if it were UTC) and what the real UTC is */
static long long raw_at_start;          /* the PC clock, read raw when the page opened ... */
static uint64_t raw_ms;                 /* ... at this c_millis() */
static long long fix;                   /* real UTC - PC clock (from the internet or your answer) */
static int time_source;                 /* 0 not known yet, 1 internet, 2 you set it */
static int time_tried;

/* --- helpers ------------------------------------------------------------------------ */
static void center_text(int y, const char *t, int font, CColor c) {
    t = c_tr(t);
    c_text(&win, card_x + (CARD_W - c_text_width(t, font)) / 2, y, t, font, c);
}

/* what the keys do on this page (setting up must work without a mouse) */
static void key_hint(const char *t) {
    center_text(card_y + CARD_H - 70, t, C_FONT_NORMAL, c_theme.text_dim);
}

static void next_step(int to) {
    step = to;
    msg[0] = 0;
    msg_warn = 0;
    ui.focus = to == S_ACCOUNT ? 1 : to == S_PLACE ? 4 : 0;
}

/* the three buttons at the bottom of a card: Back (left), an optional middle one, the main one (right) */
#define BTN_Y (card_y + CARD_H - 80)
static int back_button(void) {
    if (c_button(&win, &ui, card_x + PAD, BTN_Y, 100, 36, "Back", 0) || ui.key == K_ESC) { ui.key = 0; return 1; }
    return 0;
}
static int main_button(const char *label) {
    int w = c_text_width(c_tr(label), C_FONT_BOLD) + 48;
    if (w < 140) w = 140;
    if (c_button(&win, &ui, card_x + CARD_W - PAD - w, BTN_Y, w, 36, label, 1) || ui.key == K_ENTER) { ui.key = 0; return 1; }
    return 0;
}
static int side_button(const char *label, int right_of_main) {      /* left of the main button */
    int w = c_text_width(c_tr(label), C_FONT_BOLD) + 40;
    return c_button(&win, &ui, card_x + CARD_W - PAD - right_of_main - 12 - w, BTN_Y, w, 36, label, 0);
}

/* --- time ----------------------------------------------------------------------------- */
static long long days_from_civil(int y, int m, int d) {           /* days since 1970-01-01 (libc's mktime) */
    struct tm t = {0};
    t.tm_year = y - 1900; t.tm_mon = m - 1; t.tm_mday = d;
    return mktime(&t) / 86400;
}
static int last_sunday(int y, int m) {                              /* day of the last Sunday of that month */
    int days = m == 3 || m == 10 ? 31 : 30, d;
    long long wd = (days_from_civil(y, m, days) + 4) % 7;           /* 0 = Sunday */
    d = days - (int)wd;
    return d;
}
static int nth_sunday(int y, int m, int n) {
    long long wd = (days_from_civil(y, m, 1) + 4) % 7;
    return 1 + (int)((7 - wd) % 7) + 7 * (n - 1);
}
/* minutes ahead of UTC in that city right now (with summer time) */
static int city_offset(int c, long long utc) {
    int off = cities[c].minutes;
    struct tm *t;
    time_t tt = (time_t)utc;
    t = gmtime(&tt);
    int y = t->tm_year + 1900;
    if (cities[c].dst == 1) {
        long long a = days_from_civil(y, 3, last_sunday(y, 3)) * 86400 + 3600, b = days_from_civil(y, 10, last_sunday(y, 10)) * 86400 + 3600;
        if (utc >= a && utc < b) off += 60;
    } else if (cities[c].dst == 2) {
        long long local = utc + off * 60;
        long long a = days_from_civil(y, 3, nth_sunday(y, 3, 2)) * 86400 + 7200, b = days_from_civil(y, 11, nth_sunday(y, 11, 1)) * 86400 + 3600;
        if (local >= a && local < b) off += 60;
    }
    return off;
}
static long long raw_now(void) { return raw_at_start + (long long)((c_millis() - raw_ms) / 1000); }
static long long utc_now(void) { return raw_now() + fix; }

/* read the PC clock raw: no zone, no correction */
static void read_raw_clock(void) {
    c_pref_set_int("system.clock_utc", C_PREF_BOOL, 1);
    c_pref_set_int("system.tz_minutes", C_PREF_INT, 0);
    c_pref_set_int("system.tz_dst", C_PREF_INT, 0);
    c_pref_set_int("system.clock_fix", C_PREF_INT, 0);
    raw_at_start = (long long)time(0);
    raw_ms = c_millis();
}

static int month_nr(const char *m) {
    static const char *names = "JanFebMarAprMayJunJulAugSepOctNovDec";
    for (int i = 0; i < 12; i++) if (!memcmp(names + i * 3, m, 3)) return i + 1;
    return 0;
}
/* The exact time from the internet: every web server says it in its answer
   ("Date: Sat, 12 Dec 2026 15:43:07 GMT"). 1 = got it. */
static int internet_time(long long *utc) {
    static const char *hosts[] = {"www.google.com", "www.cloudflare.com", "www.wikipedia.org"};
    char buf[2048], req[160], *d;
    for (int h = 0; h < 3; h++) {
        unsigned ip;
        int s, n = 0, r;
        if (c_dns_lookup(hosts[h], &ip, 3000) != 0) { fprintf(stderr, "time: no address for %s\n", hosts[h]); continue; }
        if ((s = c_tcp_connect(ip, 80, 3000)) < 0) { fprintf(stderr, "time: cannot reach %s (%d)\n", hosts[h], s); continue; }
        snprintf(req, sizeof(req), "HEAD / HTTP/1.0\r\nHost: %s\r\nUser-Agent: Colibri\r\n\r\n", hosts[h]);
        if (c_tcp_send(s, req, (int)strlen(req)) < 0) { c_tcp_close(s); continue; }
        while (n < (int)sizeof(buf) - 1 && (r = c_tcp_recv(s, buf + n, (int)sizeof(buf) - 1 - n, 3000)) > 0) n += r;
        c_tcp_close(s);
        buf[n] = 0;
        for (d = buf; (d = strchr(d, '\n')); d++) {          /* "Date: Sat, 12 Dec 2026 15:43:07 GMT" */
            const char *q = d + 1;
            int day, year, hh, mm, ss, mon;
            if (strncasecmp(q, "date:", 5)) continue;
            q += 5;
            while (*q == ' ') q++;
            while (*q && *q != ' ') q++;                    /* the weekday */
            day = (int)strtol(q, (char **)&q, 10);
            while (*q == ' ') q++;
            mon = month_nr(q);
            q += 3;
            year = (int)strtol(q, (char **)&q, 10);
            hh = (int)strtol(q, (char **)&q, 10);
            if (*q == ':') q++;
            mm = (int)strtol(q, (char **)&q, 10);
            if (*q == ':') q++;
            ss = (int)strtol(q, (char **)&q, 10);
            if (mon && year > 2020 && day >= 1 && day <= 31) {
                *utc = days_from_civil(year, mon, day) * 86400 + hh * 3600 + mm * 60 + ss;
                fprintf(stderr, "time: from %s\n", hosts[h]);
                return 1;
            }
        }
        fprintf(stderr, "time: %s sent %d bytes but no date\n", hosts[h], n);
    }
    return 0;
}

static void clock_text(char *out, int max, long long utc_s, int c, int with_date) {
    static const char *days[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char *months[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    time_t t = (time_t)(utc_s + city_offset(c, utc_s) * 60);
    struct tm *tm = gmtime(&t);
    if (with_date) snprintf(out, max, c_tr("%s, %d %s %d"), c_tr(days[tm->tm_wday]), tm->tm_mday, c_tr(months[tm->tm_mon]), tm->tm_year + 1900);
    else snprintf(out, max, "%d:%02d", tm->tm_hour, tm->tm_min);
}

/* --- steps -------------------------------------------------------------------------- */
/* The language comes first: a click changes it at once, so the next pages are already in it */
static void draw_language(void) {
    int bird = c_font("Colibri", 72), y = card_y + 50, x = card_x + PAD + 120, w = CARD_W - 2 * PAD - 240, gy, now = c_language();
    if (bird >= 0) c_text(&win, card_x + (CARD_W - c_text_width(C_CHAR_BIRD, bird)) / 2, y, C_CHAR_BIRD, bird, c_theme.accent);
    center_text(y + 100, "Choose Your Language", C_FONT_LARGE, c_theme.text);
    if (ui.key == K_UP || ui.key == K_DOWN) {           /* keys: up and down */
        int to = now + (ui.key == K_DOWN ? 1 : -1);
        ui.key = 0;
        if (to >= 0 && to < C_LANG_COUNT) c_language_set(to);
    }
    gy = c_group(&win, x, y + 150, w, 0, C_LANG_COUNT);
    for (int i = 0; i < C_LANG_COUNT; i++) {
        int ry = gy + i * C_ROW_H, hover = c_ui_hover(&ui, x, ry, w, C_ROW_H);
        if (i == now) c_round_rect(&win, x + 4, ry + 3, w - 8, C_ROW_H - 6, 9, c_theme.accent);
        else if (hover) c_round_rect(&win, x + 4, ry + 3, w - 8, C_ROW_H - 6, 9, c_theme.surface2);
        c_text(&win, x + 20, ry + (C_ROW_H - c_font_height(C_FONT_NORMAL)) / 2, c_language_name(i), i == now ? C_FONT_BOLD : C_FONT_NORMAL,
               i == now ? c_theme.accent_text : c_theme.text);
        if (hover && ui.clicked && i != now) c_language_set(i);
    }
    key_hint("\xe2\x86\x91\xe2\x86\x93 choose   Enter continue");
    if (main_button("Continue")) next_step(S_WELCOME);
}

static void draw_welcome(void) {
    int bird = c_font("Colibri", 96), y = card_y + 70;
    if (bird >= 0) {
        int w = c_text_width(C_CHAR_BIRD, bird);
        c_text(&win, card_x + (CARD_W - w) / 2, y, C_CHAR_BIRD, bird, c_theme.accent);
    }
    center_text(y + 140, "Welcome to Colibri", C_FONT_TITLE, c_theme.text);
    center_text(y + 206, "Let's set up your PC. It only takes a minute.", C_FONT_NORMAL, c_theme.text_dim);
    if (c_button(&win, &ui, card_x + (CARD_W - 200) / 2, card_y + CARD_H - 96, 200, 40, "Get Started", 1) || ui.key == K_ENTER) {
        ui.key = 0;
        dk_offered = disk_load();
        next_step(dk_offered ? S_DISK : S_ACCOUNT);
    }
    if (back_button()) next_step(S_LANGUAGE);
}

/* how hard to guess: 0 too short, 1 easy to guess, 2 okay, 3 strong */
static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int same_text(const char *a, const char *b) {
    while (*a && lower(*a) == lower(*b)) { a++; b++; }
    return !*a && !*b;
}
static int password_strength(const char *p) {
    static const char *common[] = {"password", "passwort", "qwertz", "qwerty", "hallo", "hello", "letmein", "admin",
                                   "colibri", "abc123", "iloveyou", "geheim", "secret", "welcome", "test", "test1", 0};
    int n = (int)strlen(p), digits = 0, letters = 0, upper = 0, others = 0, same = 1, step = 1, kinds;
    if (n < 4) return 0;
    for (int i = 0; i < n; i++) {
        if (p[i] >= '0' && p[i] <= '9') digits++;
        else if (lower(p[i]) >= 'a' && lower(p[i]) <= 'z') { letters++; if (p[i] >= 'A' && p[i] <= 'Z') upper++; }
        else others++;
        if (i && p[i] != p[0]) same = 0;
        if (i && p[i] != p[i - 1] + 1) step = 0;      /* 1234, abcd */
    }
    for (int i = 0; common[i]; i++) if (same_text(p, common[i])) return 1;
    if (name[0] && same_text(p, name)) return 1;
    if (n < 8 || same || step || (digits == n && n < 10) || (letters == n && n < 10 && !others)) return 1;
    kinds = (digits > 0) + (letters - upper > 0) + (upper > 0) + (others > 0);
    return n >= 12 && kinds >= 3 ? 3 : 2;
}

/* the strength bar under the password: colour and one short word -- never a "no" */
static void strength_bar(int x, int y, int w) {
    static const char *words[] = {"Too short (at least 4)", "Easy to guess -- you can still use it", "Good", "Strong"};
    static const CColor colors[] = {C_RGB(230, 70, 70), C_RGB(240, 150, 30), C_RGB(52, 170, 220), C_RGB(52, 199, 89)};
    int st = password_strength(pw), seg = (w - 3 * 6) / 4;
    if (!pw[0]) return;
    for (int i = 0; i < 4; i++)
        c_round_rect(&win, x + i * (seg + 6), y, seg, 5, 2, i <= st ? colors[st] : c_theme.line);
    c_text(&win, x, y + 10, c_tr(words[st]), C_FONT_NORMAL, colors[st]);
}

static int account_ok(int without_password) {
    int r;
    msg_warn = 0;
    if (!name[0]) { snprintf(msg, sizeof(msg), "%s", c_tr("Please type your name.")); ui.focus = 1; return 0; }
    if (without_password) {
        c_pref_set_text("system.user_name", name);
        return 1;
    }
    c_pref_set_text("system.user_name", name);           /* first: the first user gets this name */
    if (has_password) {
        r = c_sudo(pw, 0);
    } else {
        if (!pw[0]) { snprintf(msg, sizeof(msg), "%s", c_tr("Type a password -- or press \"No Password\".")); ui.focus = 2; return 0; }
        if (strlen(pw) < 4) { snprintf(msg, sizeof(msg), "%s", c_tr("At least 4 characters, please.")); ui.focus = 2; return 0; }
        if (strcmp(pw, pw2)) { snprintf(msg, sizeof(msg), "%s", c_tr("The two passwords are not the same.")); pw2[0] = 0; ui.focus = 3; return 0; }
        r = c_sudo(0, pw);
        if (r == 0) r = c_sudo(pw, 0);
    }
    if (r != 0) {
        snprintf(msg, sizeof(msg), "%s", c_tr(c_sudo_text(r < 0 ? r : -C_EPERM)));
        if (r != -C_EAGAIN) { pw[0] = 0; ui.focus = 2; }     /* (too soon: keep what was typed) */
        return 0;
    }
    memset(pw, 0, sizeof(pw));
    memset(pw2, 0, sizeof(pw2));
    c_pref_set_text("system.user_name", name);
    return 1;
}

static void draw_account(void) {
    int x = card_x + PAD + 120, w = CARD_W - 2 * PAD - 240, y = card_y + 52, enter = 0, last = has_password ? 2 : 3;
    center_text(y, "Your Account", C_FONT_LARGE, c_theme.text);
    center_text(y + 40, has_password ? "This PC has a password already -- type it."
                                     : "One password for unlocking and for system changes.", C_FONT_NORMAL, c_theme.text_dim);
    y += 84;
    c_text(&win, x, y, c_tr("Name"), C_FONT_BOLD, c_theme.text);
    enter |= c_textfield(&win, &ui, 1, x, y + 24, w, name, sizeof(name), "Your name");
    y += 76;
    c_text(&win, x, y, c_tr("Password"), C_FONT_BOLD, c_theme.text);
    enter |= c_password_field(&win, &ui, 2, x, y + 24, w, pw, sizeof(pw), has_password ? "Password of this PC" : "Password");
    if (!has_password) {
        strength_bar(x, y + 66, w);
        y += 100;
        c_text(&win, x, y, c_tr("Repeat Password"), C_FONT_BOLD, c_theme.text);
        enter |= c_password_field(&win, &ui, 3, x, y + 24, w, pw2, sizeof(pw2), "The same again");
        if (pw2[0] && strcmp(pw, pw2) && strlen(pw2) >= strlen(pw))
            c_text(&win, x, y + 66, c_tr("Not the same yet"), C_FONT_NORMAL, C_COLOR_WARN);
    }
    if (msg[0]) center_text(card_y + CARD_H - 112, msg, C_FONT_BOLD, msg_warn ? C_COLOR_WARN : C_COLOR_BAD);
    if (pw[0] || pw2[0]) no_pw_asked = 0;
    if (enter && ui.focus < last && !(ui.focus == 1 && !name[0])) { ui.focus++; enter = 0; }
    if (main_button("Continue") || enter) {
        if (account_ok(0)) next_step(S_LOOK);
        return;
    }
    /* no password: the warning is the button itself (a second press means "yes, really") */
    if (!has_password && !pw[0] && !pw2[0] &&
        side_button(no_pw_asked ? "Sure? Anyone can use this PC" : "No Password", 140)) {
        if (no_pw_asked) { if (account_ok(1)) next_step(S_LOOK); no_pw_asked = 0; }
        else no_pw_asked = 1;
        return;
    }
    if (back_button()) next_step(dk_offered ? S_DISK : S_WELCOME);
}

/* Where are you? One city gives time zone, summer time and with that the
   clock. Typing filters the list. The time comes from the internet; without
   internet you set the clock once with - and +. */
static int contains(const char *t, const char *f) {
    for (; *t; t++) {
        int k = 0;
        while (f[k] && lower(t[k]) == lower(f[k])) k++;
        if (!f[k]) return 1;
    }
    return 0;
}
static int city_matches(int c) {                                /* the city or the country contains it, in English or as shown */
    const char *f = city_find;
    return !*f || contains(cities[c].city, f) || contains(cities[c].country, f) ||
           contains(c_tr(cities[c].city), f) || contains(c_tr(cities[c].country), f);
}

static void place_enter(void) {
    CNetInfo ni;
    read_raw_clock();
    if (time_source == 1) return;                       /* already have the internet time */
    c_net_info(&ni);
    if (ni.state == 3 && !time_tried) {
        long long utc;
        time_tried = 1;
        center_text(card_y + CARD_H / 2, "Getting the time from the internet ...", C_FONT_NORMAL, c_theme.text_dim);
        c_present_rect(&win, card_x, card_y, CARD_W, CARD_H);
        if (internet_time(&utc)) { fix = utc - raw_now(); time_source = 1; return; }
    }
    if (!time_source) fix = -(long long)city_offset(city, raw_now()) * 60;   /* guess: the PC clock shows local time (like Windows) */
}

static void draw_place(void) {
    int x = card_x + PAD, w = CARD_W - 2 * PAD, y = card_y + 36, list_y, list_h = 176, row = 30, i, shown = 0, first = -1;
    char t[64], d[64];
    long long now = utc_now();
    center_text(y, "Where Are You?", C_FONT_LARGE, c_theme.text);
    y += 48;
    if (c_textfield(&win, &ui, 4, x, y, w, city_find, sizeof(city_find), "Type your city")) ui.key = K_ENTER;   /* Enter in the field = Continue */
    list_y = y + 46;
    if (ui.key == K_UP || ui.key == K_DOWN) {            /* the arrows move through the (filtered) list */
        int dir = ui.key == K_DOWN ? 1 : -1, to = city;
        ui.key = 0;
        for (to += dir; to >= 0 && to < CITIES && !city_matches(to); to += dir) ;
        if (to >= 0 && to < CITIES) city = to;
    }
    c_round_rect(&win, x, list_y, w, list_h, 10, c_theme.surface);
    if (c_ui_hover(&ui, x, list_y, w, list_h)) city_scroll -= ui.wheel * row * 2;
    for (i = 0; i < CITIES; i++) if (city_matches(i)) { if (first < 0) first = i; shown++; }
    if (first >= 0 && !city_matches(city)) city = first;  /* typing picks the first that fits */
    if (city != city_seen) {                             /* keep the picked one in view -- only when it changes, */
        int pos = 0;                                     /* so the wheel can scroll freely */
        city_seen = city;
        for (i = 0; i < city; i++) if (city_matches(i)) pos++;
        if (pos * row < city_scroll) city_scroll = pos * row;
        if (pos * row + row + 8 > city_scroll + list_h) city_scroll = pos * row + row + 8 - list_h;
    }
    if (city_scroll > shown * row - list_h + 8) city_scroll = shown * row - list_h + 8;
    if (city_scroll < 0) city_scroll = 0;
    c_clip(&win, x, list_y + 4, w, list_h - 8);
    if (!shown) c_text(&win, x + 16, list_y + 12, c_tr("Not in the list -- try a big city near you."), C_FONT_NORMAL, c_theme.text_dim);
    for (i = 0, shown = 0; i < CITIES; i++) {
        int ry, hover;
        if (!city_matches(i)) continue;
        ry = list_y + 4 + shown++ * row - city_scroll;
        if (ry + row < list_y || ry > list_y + list_h) continue;
        hover = c_ui_hover(&ui, x + 4, ry, w - 8, row) && c_ui_hover(&ui, x, list_y, w, list_h);
        if (i == city) {                                 /* picked: full colour and a tick */
            c_round_rect(&win, x + 4, ry, w - 8, row, 7, c_theme.accent);
            for (int k = 0; k < 2; k++) {
                c_line(&win, x + 14, ry + row / 2 + k, x + 18, ry + row / 2 + 4 + k, c_theme.accent_text);
                c_line(&win, x + 18, ry + row / 2 + 4 + k, x + 25, ry + row / 2 - 4 + k, c_theme.accent_text);
            }
        } else if (hover) {                              /* only pointed at: a light frame */
            c_round_rect(&win, x + 4, ry, w - 8, row, 7, (c_theme.accent & 0x00FFFFFF) | 0x22000000);
            c_round_outline(&win, x + 4, ry, w - 8, row, 7, c_theme.accent);
        }
        snprintf(t, sizeof(t), "%s, %s", c_tr(cities[i].city), c_tr(cities[i].country));
        c_text(&win, x + 32, ry + 6, t, i == city ? C_FONT_BOLD : C_FONT_NORMAL, i == city ? c_theme.accent_text : c_theme.text);
        clock_text(d, sizeof(d), now, i, 0);           /* its time right now: you see at once if it fits */
        c_text(&win, x + w - 16 - c_text_width(d, C_FONT_NORMAL), ry + 6, d, C_FONT_NORMAL, i == city ? c_theme.accent_text : c_theme.text_dim);
        if (hover && ui.clicked && i != city) {
            city = i;
            if (time_source != 1 && time_source != 2) fix = -(long long)city_offset(city, raw_now()) * 60;
        }
    }
    c_clip(&win, 0, 0, 0, 0);
    if (shown * row + 8 > list_h) {                      /* a scroll bar: you see there is more */
        int total = shown * row + 8, bh = list_h * list_h / total, by;
        if (bh < 24) bh = 24;
        by = list_y + 4 + (list_h - 8 - bh) * city_scroll / (total - list_h);
        c_round_rect(&win, x + w - 7, by, 4, bh, 2, c_theme.text_dim);
    }
    /* the clock of that city, big */
    y = list_y + list_h + 14;
    clock_text(t, sizeof(t), now, city, 0);
    clock_text(d, sizeof(d), now, city, 1);
    if (time_source == 1) {
        c_text(&win, x + 4, y, t, C_FONT_TITLE, c_theme.text);
        c_text(&win, x + 16 + c_text_width(t, C_FONT_TITLE), y + 6, d, C_FONT_BOLD, c_theme.text);
        c_text(&win, x + 16 + c_text_width(t, C_FONT_TITLE), y + 28, c_tr("exact time from the internet"), C_FONT_NORMAL, C_COLOR_GOOD);
    } else {                                            /* no internet: set the clock once, right here */
        static const struct { const char *label; long long step; } st[] = {{"Day", 86400}, {"Hour", 3600}, {"Minute", 60}};
        int sx = x + w - 3 * 112;
        c_text(&win, x + 4, y, t, C_FONT_TITLE, c_theme.text);
        c_text(&win, x + 4, y + 50, d, C_FONT_NORMAL, c_theme.text_dim);
        c_text(&win, x + 16 + c_text_width(t, C_FONT_TITLE), y + 14, c_tr("Right?"), C_FONT_BOLD, c_theme.text);
        for (i = 0; i < 3; i++) {
            int bx = sx + i * 112;
            c_text(&win, bx + (100 - c_text_width(c_tr(st[i].label), C_FONT_NORMAL)) / 2, y - 2, c_tr(st[i].label), C_FONT_NORMAL, c_theme.text_dim);
            if (c_button(&win, &ui, bx, y + 20, 46, 32, "-", 0)) { fix -= st[i].step; time_source = 2; }
            if (c_button(&win, &ui, bx + 54, y + 20, 46, 32, "+", 0)) { fix += st[i].step; time_source = 2; }
        }
    }
    if (main_button("Continue")) {
        long long utc = utc_now();
        c_pref_set_int("system.tz_minutes", C_PREF_INT, cities[city].minutes);
        c_pref_set_int("system.tz_dst", C_PREF_INT, cities[city].dst);
        snprintf(t, sizeof(t), "%s, %s", cities[city].city, cities[city].country);
        c_pref_set_text("system.timezone", t);
        c_pref_set_text("system.city", cities[city].city);
        c_pref_set_int("system.clock_fix", C_PREF_INT, utc - raw_now());
        c_pref_set_int("system.clock_utc", C_PREF_BOOL, 1);
        next_step(S_DEVICES);
        return;
    }
    if (back_button()) next_step(S_NET);
}

/* a small picture of the desktop: wallpaper colours, a window, the dock.
   Glass: the window lets the wallpaper shine through (you see the bird behind it). */
static void look_preview(int x, int y, int w, int h, int dark, int glass, CColor accent) {
    CColor win_c = dark ? (glass ? C_RGBA(30, 32, 40, 150) : C_RGB(44, 47, 58)) : (glass ? C_RGBA(255, 255, 255, 120) : C_RGB(250, 250, 252));
    CColor bar = dark ? (glass ? C_RGBA(20, 22, 28, 120) : C_RGB(36, 38, 46)) : (glass ? C_RGBA(255, 255, 255, 90) : C_RGB(238, 239, 243));
    CColor line = dark ? C_RGBA(255, 255, 255, 70) : C_RGBA(0, 0, 0, 45);
    int ww = w * 62 / 100, wh = h * 58 / 100, wx = x + w * 16 / 100, wy = y + h * 18 / 100;
    c_clip(&win, x, y, w, h);
    c_round_rect(&win, x, y, w, h, 12, dark ? C_RGB(34, 30, 78) : C_RGB(70, 86, 190));
    c_circle(&win, x + w / 5, y + h / 3, h / 2, dark ? C_RGBA(20, 120, 130, 150) : C_RGBA(40, 190, 200, 170));      /* colour clouds */
    c_circle(&win, x + w * 4 / 5, y + h * 4 / 5, h / 2, dark ? C_RGBA(140, 50, 120, 150) : C_RGBA(220, 90, 170, 170));
    {
        int bird = c_font("Colibri", h * 2 / 5);                       /* the bird behind the window */
        if (bird >= 0) c_text(&win, wx + ww * 55 / 100, wy - 2, C_CHAR_BIRD, bird, C_RGBA(255, 255, 255, 200));
    }
    c_round_rect(&win, wx, wy, ww, wh, 7, win_c);                       /* the window */
    c_fill(&win, wx + 7, wy + wh / 4, ww - 14, 1, line);
    c_circle(&win, wx + 8, wy + 6, 2, C_RGB(255, 95, 87));
    c_circle(&win, wx + 15, wy + 6, 2, C_RGB(254, 188, 46));
    c_circle(&win, wx + 22, wy + 6, 2, C_RGB(40, 200, 64));
    c_round_rect(&win, wx + 8, wy + wh - 14, ww / 3, 7, 3, accent);
    c_round_rect(&win, x + w / 4, y + h - 14, w / 2, 9, 4, bar);        /* the dock */
    c_clip(&win, 0, 0, 0, 0);
}

static void draw_look(void) {
    int y = card_y + 40, i, dark = c_theme.dark, glass = c_theme.glass;
    long long accent = c_pref_int("system.accent", 0x2EC4B6);
    center_text(y, "Choose Your Look", C_FONT_LARGE, c_theme.text);
    y += 64;
    if (ui.key == K_LEFT || ui.key == K_RIGHT) {         /* keys: light/dark, colour, glass */
        int to = ui.key == K_RIGHT;
        ui.key = 0;
        if (to != dark) c_pref_set_int("system.dark", C_PREF_BOOL, to);
    } else if ((ui.key == ' ' || ui.key == 'g' || ui.key == 'G') && !c_setting(SET_GLASS_LOCKED)) {
        ui.key = 0;
        c_pref_set_int("system.glass", C_PREF_BOOL, !glass);
    }
    for (i = 0; i < 2; i++) {               /* light / dark pictures (with glass, if it is on) */
        int cw = 200, ch = 112, cx = card_x + CARD_W / 2 - cw - 16 + i * (cw + 32), on = i == dark;
        if (on) c_round_rect(&win, cx - 4, y - 4, cw + 8, ch + 8, 16, c_theme.accent);
        look_preview(cx, y, cw, ch, i, glass, (CColor)accent | 0xFF000000u);
        c_text(&win, cx + (cw - c_text_width(c_tr(i ? "Dark" : "Light"), C_FONT_BOLD)) / 2, y + ch + 10, c_tr(i ? "Dark" : "Light"), C_FONT_BOLD, c_theme.text);
        if (c_ui_hover(&ui, cx, y, cw, ch) && ui.clicked && !on) c_pref_set_int("system.dark", C_PREF_BOOL, i);
    }
    y += 172;
    if (!c_setting(SET_GLASS_LOCKED)) {     /* a PC too slow for glass does not get the choice */
        for (i = 0; i < 2; i++) {           /* glass: the wallpaper shines through the windows / solid windows */
            int cw = 150, ch = 84, cx = card_x + CARD_W / 2 - cw - 16 + i * (cw + 32), on = (i == 0) == (glass != 0);
            const char *label = c_tr(i ? "Solid" : "Glass");
            if (on) c_round_rect(&win, cx - 4, y - 4, cw + 8, ch + 8, 14, c_theme.accent);
            look_preview(cx, y, cw, ch, dark, i == 0, (CColor)accent | 0xFF000000u);
            c_text(&win, cx + (cw - c_text_width(label, C_FONT_BOLD)) / 2, y + ch + 8, label, C_FONT_BOLD, c_theme.text);
            if (c_ui_hover(&ui, cx, y, cw, ch) && ui.clicked && !on) c_pref_set_int("system.glass", C_PREF_BOOL, i == 0);
        }
    }
    if (c_button(&win, &ui, card_x + CARD_W - PAD - 140, card_y + CARD_H - 80, 140, 36, "Continue", 1) || ui.key == K_ENTER) { ui.key = 0; next_step(S_NET); }
    key_hint(c_setting(SET_GLASS_LOCKED) ? "\xe2\x86\x90\xe2\x86\x92 light/dark"
                                         : "\xe2\x86\x90\xe2\x86\x92 light/dark   Space glass");
    if (c_button(&win, &ui, card_x + PAD, card_y + CARD_H - 80, 100, 36, "Back", 0) || ui.key == K_ESC) { ui.key = 0; next_step(S_ACCOUNT); }
}

/* the card's maker, from the kernel's one list (the device manager) */
static const char *card_maker(const CNetCard *c) {
    static CHwDevice hw[64];
    static int n = -1;
    if (n < 0) n = c_hardware(hw, 64);              /* (once: drawn every frame) */
    for (int i = 0; i < n; i++)
        if (hw[i].vendor == c->vendor && hw[i].device == c->device && hw[i].maker[0]) return hw[i].maker;
    return c_tr("Unknown maker");
}

static int again;                       /* something changed while drawing: draw once more */

/* Internet: a cable works by itself. Wi-Fi in two steps, like on a Mac:
   pick a network -> Continue -> its password -> Join (or go on offline) */
static CWifiNet nets[6];
static int net_count, net_pick = -1, net_scanned, net_phase;   /* net_phase: 0 the list, 1 the password */
static char net_pw[64], net_msg[96], net_name[33];
static uint64_t net_join_at;

static void net_join(void) {
    if (c_wifi_join(net_name, net_pw) < 0) snprintf(net_msg, sizeof(net_msg), "%s", c_tr("Could not start joining."));
    else { snprintf(net_msg, sizeof(net_msg), c_tr("Joining \"%s\" ..."), net_name); net_join_at = c_millis(); }
    memset(net_pw, 0, sizeof(net_pw));
}

static void draw_net(void) {
    CNetCard cards[8];
    CNetInfo ni;
    CWifiStatus ws;
    int n = c_net_cards(cards, 8), i, x = card_x + PAD, w = CARD_W - 2 * PAD, y = card_y + 40, gy, online, any_wifi = 0;
    int bx = card_x + CARD_W - PAD, by = card_y + CARD_H - 80;
    char line[96];
    c_net_info(&ni);
    if (c_wifi_status(&ws) < 0) memset(&ws, 0, sizeof(ws));
    for (i = 0; i < n; i++) if (cards[i].wireless) any_wifi = 1;
    online = ni.state == 3;
    if (net_join_at && ws.state != 4 && c_millis() - net_join_at > 25000) {      /* it did not work */
        snprintf(net_msg, sizeof(net_msg), c_tr("Could not join \"%s\". Wrong password?"), net_name);
        net_join_at = 0;
        net_phase = 1;
        ui.focus = 7;
    }
    center_text(y, "Internet", C_FONT_LARGE, c_theme.text);
    y += 50;

    if (online) {                                       /* done: a green tick */
        int cx = card_x + CARD_W / 2;
        snprintf(line, sizeof(line), c_tr(ni.wifi ? "Connected by Wi-Fi -- address %s" : "Connected by cable -- address %s"), c_ip_text(ni.ip));
        c_circle(&win, cx, y + 50, 30, C_COLOR_GOOD);
        for (int k = -1; k <= 1; k++) {
            c_line(&win, cx - 12, y + 50 + k, cx - 3, y + 59 + k, C_RGB(255, 255, 255));
            c_line(&win, cx - 3, y + 59 + k, cx + 14, y + 41 + k, C_RGB(255, 255, 255));
        }
        center_text(y + 98, line, C_FONT_BOLD, c_theme.text);
        if (ni.wifi && ws.ssid[0]) center_text(y + 124, ws.ssid, C_FONT_NORMAL, c_theme.text_dim);
        net_join_at = 0;
        if (c_button(&win, &ui, bx - 140, by, 140, 36, "Continue", 1) || ui.key == K_ENTER) { ui.key = 0; next_step(S_PLACE); return; }
    } else if (net_join_at) {                           /* joining: wait */
        center_text(y + 60, net_msg, C_FONT_BOLD, c_theme.text);
        center_text(y + 90, ws.state == 4 ? "Joined -- getting an address ..." : "This takes a few seconds.", C_FONT_NORMAL, c_theme.text_dim);
        if (c_button(&win, &ui, bx - 190, by, 190, 36, "Continue Offline", 0)) { net_join_at = 0; next_step(S_PLACE); return; }
    } else if (net_phase == 1) {                        /* step 2: the password */
        int enter;
        snprintf(line, sizeof(line), c_tr("Password for \"%s\""), net_name);
        center_text(y + 10, line, C_FONT_BOLD, c_theme.text);
        center_text(y + 36, "Colibri remembers it and joins by itself next time.", C_FONT_NORMAL, c_theme.text_dim);
        enter = c_password_field(&win, &ui, 7, x + 80, y + 76, w - 160, net_pw, sizeof(net_pw), "Wi-Fi password");
        if (net_msg[0]) center_text(y + 130, net_msg, C_FONT_BOLD, C_COLOR_BAD);
        if (c_button(&win, &ui, bx - 120, by, 120, 36, "Join", 1) || enter) {
            if (strlen(net_pw) < 8) { snprintf(net_msg, sizeof(net_msg), "%s", c_tr("A Wi-Fi password has at least 8 characters.")); again = 1; }
            else { net_msg[0] = 0; net_join(); again = 1; }
        }
        if (c_button(&win, &ui, bx - 120 - 12 - 190, by, 190, 36, "Continue Offline", 0)) { next_step(S_PLACE); return; }
        if (c_button(&win, &ui, card_x + PAD, by, 100, 36, "Back", 0) || ui.key == K_ESC) {
            ui.key = 0; net_phase = 0; net_msg[0] = 0; memset(net_pw, 0, sizeof(net_pw)); ui.focus = 0; again = 1;
        }
        return;
    } else if (ws.card == 2 || (ws.card == 1 && any_wifi)) {      /* step 1: the list */
        if (!net_scanned) {                             /* the first time here: switch the card on and look */
            char t[256];
            net_scanned = 1;
            center_text(y + 20, "Looking for Wi-Fi networks ...", C_FONT_NORMAL, c_theme.text_dim);
            c_present_rect(&win, card_x, card_y, CARD_W, CARD_H);
            c_wifi(1, t, sizeof(t));
        }
        net_count = c_wifi_networks(nets, 6);
        c_text(&win, x + 4, y, c_tr("Choose your Wi-Fi network:"), C_FONT_NORMAL, c_theme.text_dim);
        y += 26;
        if (!net_count) center_text(y + 20, ws.state == 2 ? "Looking ..." : "No networks found yet.", C_FONT_NORMAL, c_theme.text_dim);
        else {
            int rows = net_count > 5 ? 5 : net_count;
            gy = c_group(&win, x, y, w, 0, rows);
            for (i = 0; i < rows; i++) {
                int ry = gy + i * C_ROW_H, hover = c_ui_hover(&ui, x, ry, w, C_ROW_H), picked = net_pick >= 0 && !strcmp(net_name, nets[i].ssid);
                CColor fg = picked ? C_RGB(255, 255, 255) : c_theme.text;
                if (picked) c_round_rect(&win, x + 4, ry + 3, w - 8, C_ROW_H - 6, 9, c_theme.accent);
                else if (hover) c_round_rect(&win, x + 4, ry + 3, w - 8, C_ROW_H - 6, 9, c_theme.surface2);
                if (i > 0 && !picked) c_fill(&win, x + 16, ry, w - 32, 1, c_theme.line);
                c_draw_wifi(&win, x + 16, ry + 12, 20, nets[i].signal >= 66 ? 3 : nets[i].signal >= 40 ? 2 : 1, fg,
                            picked ? C_RGBA(255, 255, 255, 100) : c_theme.line);
                c_text(&win, x + 48, ry + 12, nets[i].ssid, C_FONT_NORMAL, fg);
                if (nets[i].secure) c_text(&win, x + w - 16 - c_text_width(c_tr("password"), C_FONT_NORMAL), ry + 12, c_tr("password"), C_FONT_NORMAL,
                                           picked ? fg : c_theme.text_dim);
                if (hover && ui.clicked) {
                    net_pick = i;
                    snprintf(net_name, sizeof(net_name), "%s", nets[i].ssid);
                    net_msg[0] = 0;
                    again = 1;
                }
            }
        }
        if (net_pick >= 0 && net_name[0] && (c_button(&win, &ui, bx - 140, by, 140, 36, "Continue", 1) || ui.key == K_ENTER)) {
            int secure = 1;
            ui.key = 0;
            for (i = 0; i < net_count; i++) if (!strcmp(nets[i].ssid, net_name)) secure = nets[i].secure;
            if (secure == 2) snprintf(net_msg, sizeof(net_msg), c_tr("\"%s\" uses WPA3 only -- not possible yet."), net_name);
            else if (secure) { net_phase = 1; memset(net_pw, 0, sizeof(net_pw)); ui.focus = 7; again = 1; }
            else { net_pw[0] = 0; net_join(); again = 1; }
            return;
        }
        if (net_msg[0]) center_text(by - 30, net_msg, C_FONT_BOLD, C_COLOR_BAD);
        if (c_button(&win, &ui, bx - (net_pick >= 0 ? 140 + 12 : 0) - 190, by, 190, 36, "Continue Offline", net_pick < 0)
            || (ui.key == K_ENTER && net_pick < 0)) { ui.key = 0; next_step(S_PLACE); return; }
    } else {                                            /* no Wi-Fi: a cable, or later */
        y += c_text_wrap(&win, x + 20, y, w - 40,
                         c_tr(n ? "Plug in a network cable, or go on without internet -- you can join a Wi-Fi network later "
                             "in the menu at the top right." : "No network card found. You can go on without internet."),
                         C_FONT_NORMAL, c_theme.text_dim) + 20;
        if (n) {
            gy = c_group(&win, x, y, w, 0, n > 3 ? 3 : n);
            for (i = 0; i < n && i < 3; i++) {
                char id[32];
                snprintf(line, sizeof(line), "%s %s", card_maker(&cards[i]), c_tr(cards[i].wireless ? "Wi-Fi" : "Ethernet (cable)"));
                snprintf(id, sizeof(id), "%04x:%04x", cards[i].vendor, cards[i].device);
                c_group_row(&win, x, gy + i * C_ROW_H, w, i, line, id);
            }
        }
        if (c_button(&win, &ui, bx - 190, by, 190, 36, "Continue Offline", 1) || ui.key == K_ENTER) { ui.key = 0; next_step(S_PLACE); return; }
    }
    if (c_button(&win, &ui, card_x + PAD, by, 100, 36, "Back", 0) || ui.key == K_ESC) { ui.key = 0; next_step(S_LOOK); }
}

/* Your keyboard and mouse: Colibri remembers them. A fake "keyboard" (a USB
   stick that pretends to be one) could type commands by itself in a split
   second -- a new keyboard or mouse must show this check first.
   Little to read: a moving picture shows what to do, the one line says why. */
static int dev_phase;                   /* 0 keyboard code, 1 mouse dot, 2 done */
static char dev_code[8], dev_typed[16], dev_kbd[48], dev_mouse[48];
static int dev_check_on = 1, kbd_ok, mouse_ok;

/* a little keyboard whose keys light up one after the other: the code */
static void draw_keyboard_picture(int cx, int y) {
    int kw = 26, gap = 5, cols = 10, w = cols * (kw + gap) - gap, x0 = cx - w / 2;
    int lit = dev_code[(c_millis() / 650) % 4] - '0';            /* the digit "typed" right now */
    c_round_rect(&win, x0 - 10, y - 10, w + 20, 3 * (kw + gap) + 14, 12, c_theme.surface2);
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < cols - (r == 2 ? 2 : 0); c++) {
            int kx = x0 + c * (kw + gap) + (r == 2 ? kw : 0), ky = y + r * (kw + gap), on = r == 0 && (c + 1) % 10 == lit;
            c_round_rect(&win, kx, ky, kw, kw, 6, on ? c_theme.accent : (c_theme.dark ? C_RGB(70, 74, 86) : C_RGB(255, 255, 255)));
            if (r == 0) {
                char d[2] = {(char)('0' + (c + 1) % 10), 0};
                c_text(&win, kx + (kw - c_text_width(d, C_FONT_NORMAL)) / 2, ky + 4, d, C_FONT_NORMAL, on ? c_theme.accent_text : c_theme.text_dim);
            }
        }
}

static void draw_devices(void) {
    int x = card_x + PAD, w = CARD_W - 2 * PAD, y = card_y + 36;
    char t[96];
    if (!dev_code[0]) {                                 /* a new code each time */
        uint64_t r = c_millis() * 2654435761u;
        for (int i = 0; i < 4; i++) { dev_code[i] = (char)('0' + r % 10); r /= 10; if (i == 0 && dev_code[0] == '0') dev_code[0] = '7'; }
        dev_code[4] = 0;
    }
    if (dev_phase == 0) {
        int tw, sx, n;
        center_text(y, "Type This Code", C_FONT_LARGE, c_theme.text);
        center_text(y + 40, "So only your own keyboard can type on this PC.", C_FONT_NORMAL, c_theme.text_dim);
        if (ui.key >= '0' && ui.key <= '9' && strlen(dev_typed) < 4) { size_t l = strlen(dev_typed); dev_typed[l] = (char)ui.key; dev_typed[l + 1] = 0; msg[0] = 0; ui.key = 0; }
        else if (ui.key == K_BACKSPACE && dev_typed[0]) { dev_typed[strlen(dev_typed) - 1] = 0; ui.key = 0; }
        n = (int)strlen(dev_typed);
        if (n == 4) {                                   /* all four there: check at once, no Enter needed */
            if (!strcmp(dev_typed, dev_code)) {
                if (c_devices(1, dev_kbd, sizeof(dev_kbd)) < 0) snprintf(dev_kbd, sizeof(dev_kbd), "%s", c_tr("Your keyboard"));
                kbd_ok = 1; dev_phase = 1; again = 1; msg[0] = 0;
                return;
            }
            snprintf(msg, sizeof(msg), "%s", c_tr("Not the code -- try again."));
            dev_typed[0] = 0; n = 0;
        }
        draw_keyboard_picture(card_x + CARD_W / 2, y + 86);
        {                                               /* the code, big and spaced */
            char big[16];
            snprintf(big, sizeof(big), "%c  %c  %c  %c", dev_code[0], dev_code[1], dev_code[2], dev_code[3]);
            center_text(y + 196, big, C_FONT_TITLE, c_theme.accent);
        }
        tw = 4 * 50 - 10;
        sx = card_x + (CARD_W - tw) / 2;
        for (int i = 0; i < 4; i++) {                   /* what you typed, one box per digit */
            char d[2] = {i < n ? dev_typed[i] : 0, 0};
            int bx = sx + i * 50, by = y + 262;
            c_round_rect(&win, bx, by, 40, 46, 9, c_theme.surface2);
            if (i == n) c_round_outline(&win, bx, by, 40, 46, 9, c_theme.accent);
            if (d[0]) c_text(&win, bx + (40 - c_text_width(d, C_FONT_LARGE)) / 2, by + 10, d, C_FONT_LARGE, c_theme.text);
        }
        if (msg[0]) center_text(y + 318, msg, C_FONT_BOLD, C_COLOR_BAD);
        if (side_button("Skip", 140)) { snprintf(dev_kbd, sizeof(dev_kbd), "%s", c_tr("not checked")); kbd_ok = 0; dev_phase = 1; dev_typed[0] = 0; msg[0] = 0; again = 1; return; }
        if (c_button(&win, &ui, card_x + CARD_W - PAD - 140, BTN_Y, 140, 36, "Continue", 1))
            snprintf(msg, sizeof(msg), "%s", c_tr("Type the 4 numbers first -- or Skip."));
        if (back_button()) { dev_typed[0] = 0; dev_code[0] = 0; msg[0] = 0; next_step(S_PLACE); }
    } else if (dev_phase == 1) {
        int cx = card_x + CARD_W / 2, cy = y + 190, pulse = (int)(c_millis() / 60 % 20), hover = c_ui_hover(&ui, cx - 40, cy - 40, 80, 80);
        center_text(y, "Click the Dot", C_FONT_LARGE, c_theme.text);
        center_text(y + 40, "So only your own mouse can click on this PC.", C_FONT_NORMAL, c_theme.text_dim);
        c_circle(&win, cx, cy, 26 + (pulse < 10 ? pulse : 20 - pulse) * 2, C_RGBA(0, 0, 0, 0) | (c_theme.accent & 0xFFFFFF) | 0x38000000u);   /* breathing ring */
        c_circle(&win, cx, cy, hover ? 22 : 18, c_theme.accent);
        if (hover && ui.clicked) {
            if (c_devices(2, dev_mouse, sizeof(dev_mouse)) < 0) snprintf(dev_mouse, sizeof(dev_mouse), "%s", c_tr("Your mouse"));
            mouse_ok = 1; dev_phase = 2; again = 1;
            return;
        }
        if (side_button("Skip", 140)) { snprintf(dev_mouse, sizeof(dev_mouse), "%s", c_tr("not checked")); mouse_ok = 0; dev_phase = 2; again = 1; return; }
        if (c_button(&win, &ui, card_x + CARD_W - PAD - 140, BTN_Y, 140, 36, "Continue", 1) || ui.key == K_ENTER) {
            ui.key = 0; snprintf(dev_mouse, sizeof(dev_mouse), "%s", c_tr("not checked")); mouse_ok = 0; dev_phase = 2; again = 1; return;
        }
        if (back_button()) { dev_phase = 0; dev_typed[0] = 0; dev_code[0] = 0; again = 1; }
    } else {
        int gy;
        center_text(y, "Keyboard and Mouse", C_FONT_LARGE, c_theme.text);
        y += 64;
        if (!kbd_ok) dev_check_on = 0;                  /* without your keyboard checked, "only checked ones" would lock you out */
        gy = c_group(&win, x, y, w, 0, 3);
        c_group_row(&win, x, gy, w, 0, "Keyboard", dev_kbd);
        c_group_row(&win, x, gy + C_ROW_H, w, 1, "Mouse", dev_mouse);
        c_group_row(&win, x, gy + 2 * C_ROW_H, w, 2, "Check new keyboards and mice", 0);
        if (kbd_ok) c_switch(&win, &ui, x + w - 16 - 52, gy + 2 * C_ROW_H + (C_ROW_H - 30) / 2, &dev_check_on);
        else c_text(&win, x + w - 16 - c_text_width(c_tr("needs your keyboard"), C_FONT_NORMAL), gy + 2 * C_ROW_H + 13, c_tr("needs your keyboard"), C_FONT_NORMAL, c_theme.text_dim);
        snprintf(t, sizeof(t), "%s", c_tr(dev_check_on ? "On: a new keyboard or mouse must show the check first."
                                                       : "Off: every keyboard and mouse works at once."));
        center_text(gy + 3 * C_ROW_H + 18, t, C_FONT_NORMAL, c_theme.text_dim);
        if (main_button("Continue")) {
            char t2[8];
            c_devices(dev_check_on ? 5 : 3, t2, sizeof(t2));        /* on: only remembered ones work */
            next_step(S_DONE);
            return;
        }
        if (back_button()) { dev_phase = 1; again = 1; }
    }
}

static void draw_done(void) {
    char t[96];
    int y = card_y + 90, cx = card_x + CARD_W / 2;
    c_circle(&win, cx, y + 40, 40, C_COLOR_GOOD);
    for (int k = -2; k <= 2; k++) {                     /* a thick tick */
        c_line(&win, cx - 18, y + 40 + k, cx - 6, y + 52 + k, C_RGB(255, 255, 255));
        c_line(&win, cx - 6, y + 52 + k, cx + 18, y + 28 + k, C_RGB(255, 255, 255));
    }
    snprintf(t, sizeof(t), c_tr("All set, %s!"), name);
    center_text(y + 110, t, C_FONT_TITLE, c_theme.text);
    center_text(y + 176, c_sudo(0, 0) == 1 ? "No password -- the screen does not lock."
                                           : "Lock the screen any time: Ctrl+Alt+L", C_FONT_NORMAL, c_theme.text_dim);
    if (c_button(&win, &ui, card_x + (CARD_W - 220) / 2, card_y + CARD_H - 96, 220, 40, "Start Using Colibri", 1) || ui.key == K_ENTER) {
        ui.key = 0;
        step = S_COUNT;                                 /* the little show (main runs it, then ends) */
    }
    if (back_button()) { dev_phase = 2; next_step(S_DEVICES); }
}

/* The little show after setting up: the card shrinks away, the hummingbird
   flies in, says hello, and everything fades into the wallpaper -- then the
   desktop takes over (it draws the same wallpaper, so there is no jump). */
static void finale(void) {
    uint64_t start = c_millis();
    int bird = c_font("Colibri", 140), sc = win.pw / (win.w ? win.w : 1);
    char hello[64];
    snprintf(hello, sizeof(hello), c_tr(name[0] ? "Hello, %s" : "Hello"), name);
    if (sc < 1) sc = 1;
    for (;;) {
        float t = (c_millis() - start) / 1000.0f, a, b, fade;
        int cw, ch;
        CEvent e;
        if (t > 2.6f) break;
        memcpy(win.pixels, wallpaper, (size_t)win.pw * win.ph * 4);
        a = c_ease(t / 0.45f);                          /* 0..0.45 s: the card shrinks and fades */
        if (a < 1) {
            cw = (int)(CARD_W * (1 - 0.35f * a)); ch = (int)(CARD_H * (1 - 0.35f * a));
            c_round_rect(&win, (win.w - cw) / 2, (win.h - ch) / 2, cw, ch, 20,
                         ((c_theme.dark ? C_RGB(36, 38, 46) : C_RGB(250, 250, 252)) & 0xFFFFFF) | (uint32_t)(245 * (1 - a)) << 24);
        }
        b = c_ease((t - 0.3f) / 0.9f);                  /* 0.3..1.2 s: the bird flies in from the left, in a little arc */
        fade = 1 - c_ease((t - 2.0f) / 0.6f);           /* 2.0..2.6 s: everything fades */
        if (b > 0 && bird >= 0) {
            int bw = c_text_width(C_CHAR_BIRD, bird), bx = (int)(-bw + (win.w / 2 + bw / 2) * b), by = win.h / 2 - 150 - (int)(60 * (1 - b) * b * 4);
            c_text(&win, bx, by, C_CHAR_BIRD, bird, C_RGBA(255, 255, 255, 0) | (uint32_t)(255 * fade) << 24);
        }
        if (t > 1.0f) {                                 /* 1.0 s on: hello */
            float h = c_ease((t - 1.0f) / 0.5f) * fade;
            int tw = c_text_width(hello, C_FONT_TITLE);
            c_text(&win, (win.w - tw) / 2, win.h / 2 + 20 + (int)(12 * (1 - h)), hello, C_FONT_TITLE, C_RGBA(255, 255, 255, 0) | (uint32_t)(255 * h) << 24);
        }
        c_present(&win);
        while (c_event(&e, 0)) ;                        /* keep the window answering */
        c_event(&e, 16);
    }
    memcpy(win.pixels, wallpaper, (size_t)win.pw * win.ph * 4);
    c_present(&win);
}

/* --- Where should Colibri live? (only when started from a USB stick) -------------------
   The kernel (install.c) says what is possible on the built-in drives. Choosing a drive
   takes three clicks on purpose -- Continue, "Erase and install", "Yes, erase it" -- and
   then 10 seconds in which Cancel still stops everything. */
enum { DK_CHOOSE, DK_CONFIRM, DK_SURE, DK_COUNT, DK_WORK, DK_DONE, DK_FAIL, DK_HELP, DK_UPDATE };
static struct { int nr, drive; char kind[12]; long long mb; char drive_name[48], parts[200]; } dk[8];
static int dk_n, dk_phase, dk_pick = -1, dk_help_row, dk_gb, dk_gb_max, dk_work;
static int dk_redraw;                   /* a step finished: show the page again without waiting for a key */
static uint64_t dk_count_from;
static char dk_error[120];
static CUpdate dk_update;               /* an older Colibri is on the SSD already: offered first, as the kind "update" */

/* the choices from the kernel; 0 = nothing to ask (not from a stick, or no drive to use) */
static int disk_load(void) {
    static char text[4096];
    int from_stick = 0, has_room = 0;
    dk_n = 0;
    if (c_install(C_INSTALL_LIST, 0, 0, text, sizeof(text)) <= 0) return 0;
    if (c_update_look(&dk_update) == 0 && dk_update.state == C_UPDATE_READY && dk_update.inside) {
        memset(&dk[0], 0, sizeof(dk[0]));
        snprintf(dk[0].kind, sizeof(dk[0].kind), "update");
        snprintf(dk[0].drive_name, sizeof(dk[0].drive_name), "%s", dk_update.drive);
        dk_n = 1;
        has_room = 1;
    }
    for (char *line = text, *next; *line; line = next) {
        char *f[6];
        int nf = 0;
        next = strchr(line, '\n');
        if (next) *next++ = 0; else next = line + strlen(line);
        for (char *p = line; nf < 6; ) {
            f[nf++] = p;
            p = strchr(p, '\t');
            if (!p) break;
            *p++ = 0;
        }
        if (nf >= 2 && !strcmp(f[0], "start")) { from_stick = !strcmp(f[1], "stick"); continue; }
        if (nf < 6 || dk_n >= 8) continue;
        dk[dk_n].nr = atoi(f[0]);
        snprintf(dk[dk_n].kind, sizeof(dk[0].kind), "%s", f[1]);
        dk[dk_n].drive = atoi(f[2]);
        dk[dk_n].mb = atoll(f[3]);
        snprintf(dk[dk_n].drive_name, sizeof(dk[0].drive_name), "%s", f[4]);
        snprintf(dk[dk_n].parts, sizeof(dk[0].parts), "%s", f[5]);
        if (strcmp(f[1], "windows")) has_room = 1;
        dk_n++;
    }
    dk_help_row = !has_room;                /* only Windows there: show how to make room */
    dk_phase = DK_CHOOSE;
    dk_pick = dk_n && !strcmp(dk[0].kind, "update") ? 0 : -1;
    return from_stick && dk_n > 0;
}

static void disk_title(const char *title, const char *line) {
    center_text(card_y + 36, title, C_FONT_LARGE, c_theme.text);
    if (line) center_text(card_y + 74, line, C_FONT_NORMAL, c_theme.text_dim);
}

/* one choice: a dot, a bold line and a dim line; returns 1 = clicked */
static int disk_row(int y, int picked, const char *head, const char *sub) {
    int x = card_x + PAD, w = CARD_W - 2 * PAD, h = 56, hover = c_ui_hover(&ui, x, y, w, h);
    if (picked) c_round_rect(&win, x, y, w, h, 12, C_RGBA(52, 120, 246, 40));
    else if (hover) c_round_rect(&win, x, y, w, h, 12, c_theme.surface2);
    c_circle(&win, x + 22, y + h / 2, 8, picked ? c_theme.accent : c_theme.line);
    if (!picked) c_circle(&win, x + 22, y + h / 2, 6, c_theme.dark ? C_RGB(36, 38, 46) : C_RGB(250, 250, 252));
    c_text(&win, x + 44, y + 9, c_tr(head), C_FONT_BOLD, c_theme.text);
    c_text(&win, x + 44, y + 31, c_tr(sub), C_FONT_NORMAL, c_theme.text_dim);
    return ui.clicked && hover;
}

static void disk_head(int i, char *head, int hmax, char *sub, int smax) {
    char size[24];
    if (!strcmp(dk[i].kind, "update")) {
        snprintf(head, hmax, c_tr("Update Colibri on %s"), dk[i].drive_name);
        if (dk_update.old_version[0]) snprintf(sub, smax, c_tr("From %s to %s. Your files and settings stay."), dk_update.old_version, dk_update.new_version);
        else snprintf(sub, smax, c_tr("To %s. Your account, files and settings stay."), dk_update.new_version);
        return;
    }
    if (dk[i].mb >= 10240) snprintf(size, sizeof(size), "%lld GB", dk[i].mb / 1024);
    else snprintf(size, sizeof(size), "%lld%c%lld GB", dk[i].mb / 1024, c_decimal_point(), dk[i].mb % 1024 * 10 / 1024);
    if (!strcmp(dk[i].kind, "linux")) {
        snprintf(head, hmax, c_tr("Replace Linux on %s (%s)"), dk[i].drive_name, size);
        snprintf(sub, smax, "%s", c_tr("Windows stays as it is."));
    } else if (!strcmp(dk[i].kind, "windows")) {
        snprintf(head, hmax, c_tr("Replace Windows on %s (%s)"), dk[i].drive_name, size);
        snprintf(sub, smax, "%s", c_tr("Windows and everything in it is erased."));
    } else if (!strcmp(dk[i].kind, "free")) {
        snprintf(head, hmax, c_tr("Use free space on %s"), dk[i].drive_name);
        snprintf(sub, smax, c_tr("Up to %s that no part uses -- you choose how much."), size);
    } else {
        snprintf(head, hmax, c_tr("Use the empty drive %s"), dk[i].drive_name);
        snprintf(sub, smax, c_tr("%s, nothing on it yet -- you choose how much."), size);
    }
}

static void disk_choose(void) {
    char head[120], sub[200];
    int y = card_y + 112, rows = 1 + dk_n + dk_help_row;
    disk_title("Where should Colibri live?", "On the PC it starts faster. You can still keep it on the stick.");
    if (disk_row(y, dk_pick == -1, "Keep Colibri on this USB stick", "Nothing on the PC changes.")) dk_pick = -1;
    for (int i = 0; i < dk_n; i++) {
        disk_head(i, head, sizeof(head), sub, sizeof(sub));
        if (disk_row(y + 62 * (i + 1), dk_pick == i, head, sub)) dk_pick = i;
    }
    if (dk_help_row && disk_row(y + 62 * (dk_n + 1), dk_pick == 99, "Make room in Windows first", "Shows how. Colibri never shrinks Windows itself."))
        dk_pick = 99;
    if (ui.key == K_DOWN || ui.key == K_UP) {                       /* keys: up / down */
        int at = dk_pick == -1 ? 0 : dk_pick == 99 ? rows - 1 : dk_pick + 1;
        at = (at + (ui.key == K_DOWN ? 1 : rows - 1)) % rows;
        dk_pick = at == 0 ? -1 : at == rows - 1 && dk_help_row ? 99 : at - 1;
        ui.key = 0;
    }
    if (back_button()) next_step(S_WELCOME);
    if (main_button("Continue")) {
        if (dk_pick == -1) next_step(S_ACCOUNT);
        else if (dk_pick == 99) dk_phase = DK_HELP;
        else if (!strcmp(dk[dk_pick].kind, "update")) dk_phase = DK_UPDATE;
        else {
            dk_gb_max = (int)(dk[dk_pick].mb / 1024);
            dk_gb = dk_gb_max < 64 ? dk_gb_max : dk_gb_max / 2 > 64 ? dk_gb_max / 2 : 64;   /* a sensible start */
            dk_phase = DK_CONFIRM;
        }
        again = 1;
    }
}

static int dk_slider(void) { return !strcmp(dk[dk_pick].kind, "free") || !strcmp(dk[dk_pick].kind, "empty"); }

static void disk_confirm(void) {
    char head[120], sub[200], line[96];
    int x = card_x + PAD, w = CARD_W - 2 * PAD, y = card_y + 112;
    disk_head(dk_pick, head, sizeof(head), sub, sizeof(sub));
    disk_title("Erase and install?", head);
    if (!strcmp(dk[dk_pick].kind, "linux") || !strcmp(dk[dk_pick].kind, "windows")) {
        c_text(&win, x, y, c_tr("These parts are erased and become Colibri:"), C_FONT_BOLD, c_theme.text);
        y += 26 + c_text_wrap(&win, x, y + 26, w, dk[dk_pick].parts, C_FONT_NORMAL, C_COLOR_BAD);
        c_text(&win, x, y + 14, sub, C_FONT_NORMAL, c_theme.text_dim);
    } else {
        snprintf(line, sizeof(line), c_tr("Colibri gets %d GB"), dk_gb);
        c_text(&win, x, y, line, C_FONT_BOLD, c_theme.text);
        if (dk_gb_max > 2) c_slider(&win, &ui, x + 10, y + 40, w - 20, &dk_gb, 2, dk_gb_max);
        if (ui.key == K_LEFT && dk_gb > 2) { dk_gb--; ui.key = 0; }
        if (ui.key == K_RIGHT && dk_gb < dk_gb_max) { dk_gb++; ui.key = 0; }
        snprintf(line, sizeof(line), c_tr("2 GB at least -- %d GB at most. The rest stays free."), dk_gb_max);
        c_text(&win, x, y + 84, line, C_FONT_NORMAL, c_theme.text_dim);
        c_text(&win, x, y + 110, c_tr("No other part of the drive is touched."), C_FONT_NORMAL, c_theme.text_dim);
    }
    if (back_button()) { dk_phase = DK_CHOOSE; again = 1; }
    if (main_button("Erase and install")) { dk_phase = DK_SURE; again = 1; }
}

static void disk_sure(void) {
    char head[120], sub[200];
    disk_head(dk_pick, head, sizeof(head), sub, sizeof(sub));
    disk_title("Are you sure?", head);
    center_text(card_y + 170, "This can not be undone.", C_FONT_LARGE, C_COLOR_BAD);
    center_text(card_y + 214, "After the next click you still have 10 seconds to stop it.", C_FONT_NORMAL, c_theme.text_dim);
    if (back_button()) { dk_phase = DK_CHOOSE; again = 1; }
    if (main_button("Yes, erase it")) { dk_phase = DK_COUNT; dk_count_from = c_millis(); again = 1; }
}

static void disk_count(void) {
    char t[48];
    int left = 10 - (int)((c_millis() - dk_count_from) / 1000);
    disk_title("Starting ...", "Changed your mind? Cancel now.");
    snprintf(t, sizeof(t), "%d", left > 0 ? left : 0);
    center_text(card_y + 150, t, C_FONT_TITLE, c_theme.accent);
    if (c_button(&win, &ui, card_x + (CARD_W - 200) / 2, card_y + 260, 200, 44, "Cancel", 1) || ui.key == K_ESC || ui.key == K_ENTER) {
        ui.key = 0;
        dk_phase = DK_CHOOSE;                                     /* nothing has happened yet */
        again = 1;
        return;
    }
    if (left <= 0) { dk_phase = DK_WORK; dk_work = 0; again = 1; }
}

static const char *const dk_steps[] = {"Making Colibri's part ...", "Preparing it ...", "Copying Colibri ...", "Adding it to the boot menu ...", 0};
static void disk_work_draw(void) {
    disk_title("Installing", C_TEXT_KEEP_ON);
    for (int i = 0; dk_steps[i]; i++)
        center_text(card_y + 140 + 34 * i, dk_steps[i], i == dk_work ? C_FONT_BOLD : C_FONT_NORMAL,
                    i < dk_work ? C_COLOR_GOOD : i == dk_work ? c_theme.text : c_theme.text_dim);
}

/* one step per turn of the main loop, so the page shows which one runs */
static void disk_work_step(void) {
    int r;
    if (dk_phase != DK_WORK) return;
    r = c_install(C_INSTALL_PART + dk_work, dk[dk_pick].nr, dk_slider() ? (unsigned long long)dk_gb * 1024 : 0, 0, 0);
    if (r < 0) {
        c_install(C_INSTALL_ERROR, 0, 0, dk_error, sizeof(dk_error));
        dk_phase = DK_FAIL;
    } else if (++dk_work == 4) dk_phase = DK_DONE;
    dk_redraw = 1;
}

static void disk_done(void) {
    disk_title("Colibri is on the PC", 0);
    center_text(card_y + 130, "Restart now and leave the stick in.", C_FONT_BOLD, c_theme.text);
    center_text(card_y + 160, "Colibri then puts itself into the PC's boot menu and starts from the SSD.", C_FONT_NORMAL, c_theme.text_dim);
    center_text(card_y + 184, "After that you can take the stick out.", C_FONT_NORMAL, c_theme.text_dim);
    center_text(card_y + 230, "If Windows starts instead: pick the stick once in the PC's boot menu.", C_FONT_NORMAL, c_theme.text_dim);
    if (main_button("Restart")) c_reboot();
}

static void disk_fail(void) {
    disk_title("That did not work", dk_error[0] ? dk_error : 0);
    center_text(card_y + 150, "Colibri still works from the stick.", C_FONT_NORMAL, c_theme.text_dim);
    if (back_button()) { dk_phase = DK_CHOOSE; again = 1; }
    if (main_button("Keep it on the stick")) next_step(S_ACCOUNT);
}

/* the Colibri on the SSD gets the version of this stick (kernel: update.c) */
static void disk_update(void) {
    char head[120], sub[200];
    disk_head(dk_pick, head, sizeof(head), sub, sizeof(sub));
    disk_title(head, sub);
    center_text(card_y + 150, "It takes about a minute. Then the PC restarts.", C_FONT_BOLD, c_theme.text);
    center_text(card_y + 180, "When the screen says \"Done\", pull out the stick.", C_FONT_NORMAL, c_theme.text_dim);
    if (back_button()) { dk_phase = DK_CHOOSE; again = 1; }
    if (main_button("Update")) {
        c_update_run(&dk_update);                                 /* does not come back when it worked */
        snprintf(dk_error, sizeof(dk_error), "%s", dk_update.error);
        dk_phase = DK_FAIL;
        again = 1;
    }
}

static void disk_help(void) {
    static const char *const lines[] = {
        "1.  Start Windows.",
        "2.  Right-click the Start button, open \"Disk Management\".",
        "3.  Right-click drive C:, choose \"Shrink Volume\".",
        "4.  Shrink it by at least 20 GB (20480 MB).",
        "5.  Start Colibri from the stick again: it offers the free space.", 0};
    disk_title("Make room in Windows", "Windows does this safely itself. It takes a minute.");
    for (int i = 0; lines[i]; i++) c_text(&win, card_x + PAD + 20, card_y + 130 + 32 * i, c_tr(lines[i]), C_FONT_NORMAL, c_theme.text);
    if (back_button()) { dk_phase = DK_CHOOSE; again = 1; }
    if (main_button("Keep it on the stick for now")) next_step(S_ACCOUNT);
}

static void draw_disk(void) {
    dk_redraw = 0;
    switch (dk_phase) {
    case DK_CHOOSE: disk_choose(); break;
    case DK_CONFIRM: disk_confirm(); break;
    case DK_SURE: disk_sure(); break;
    case DK_COUNT: disk_count(); break;
    case DK_WORK: disk_work_draw(); break;
    case DK_DONE: disk_done(); break;
    case DK_FAIL: disk_fail(); break;
    case DK_HELP: disk_help(); break;
    case DK_UPDATE: disk_update(); break;
    }
}

/* Only the card changes: paint the wallpaper back just there (a whole 4K
   screen for every key press made typing feel slow) */
static int full_redraw = 1;
static void draw(void) {
    int i, dots_x, sc = win.pw / (win.w ? win.w : 1);
    card_x = (win.w - CARD_W) / 2;
    card_y = (win.h - CARD_H) / 2 - 10;
    if (sc < 1) sc = 1;
    if (full_redraw) memcpy(win.pixels, wallpaper, (size_t)win.pw * win.ph * 4);
    else {
        int x0 = (card_x - 8) * sc, y0 = (card_y - 8) * sc, w = (CARD_W + 16) * sc, h = (CARD_H + 24) * sc;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x0 + w > win.pw) w = win.pw - x0;
        if (y0 + h > win.ph) h = win.ph - y0;
        for (int r = 0; r < h; r++) memcpy(win.pixels + (size_t)(y0 + r) * win.pw + x0, wallpaper + (size_t)(y0 + r) * win.pw + x0, (size_t)w * 4);
    }
    c_round_rect(&win, card_x - 2, card_y + 6, CARD_W + 4, CARD_H + 4, 22, C_RGBA(0, 0, 0, 50));     /* shadow */
    c_round_rect(&win, card_x, card_y, CARD_W, CARD_H, 20, c_theme.dark ? C_RGBA(36, 38, 46, 245) : C_RGBA(250, 250, 252, 245));
    switch (step) {
    case S_LANGUAGE: draw_language(); break;
    case S_WELCOME: draw_welcome(); break;
    case S_DISK: draw_disk(); break;
    case S_ACCOUNT: draw_account(); break;
    case S_PLACE: draw_place(); break;
    case S_LOOK: draw_look(); break;
    case S_NET: draw_net(); break;
    case S_DEVICES: draw_devices(); break;
    case S_DONE: draw_done(); break;
    }
    dots_x = card_x + (CARD_W - (S_COUNT * 16 - 8)) / 2;           /* where we are */
    for (i = 0; i < S_COUNT; i++)
        c_circle(&win, dots_x + i * 16 + 4, card_y + CARD_H - 24, 4, i == step ? c_theme.accent : c_theme.line);
}

int main(void) {
    CEvent e;
    CSysInfo info;
    c_sysinfo(&info);
    if (c_window_open(&win, info.screen_w, info.screen_h, "Setup", WINDOW_BACKGROUND) < 0) return 1;
    wallpaper = malloc((size_t)win.pw * win.ph * 4);
    if (!wallpaper) return 1;
    if (!c_load_wallpaper(wallpaper, win.pw, win.ph))
        for (long i = 0; i < (long)win.pw * win.ph; i++) wallpaper[i] = 0xFF1E2050;
    has_password = c_sudo(0, 0) != 1;           /* 1 = no password yet */
    c_pref_text("system.user_name", name, sizeof(name));
    draw();
    c_present(&win);
    for (;;) {
        if (c_event(&e, step == S_ACCOUNT ? 530 : step == S_PLACE ? 1000 : step == S_NET ? 1000 : step == S_DEVICES ? (dev_phase < 2 ? 60 : -1) :
                    step == S_DISK ? (dk_phase == DK_COUNT ? 200 : dk_phase == DK_WORK || dk_redraw ? 1 : -1) : -1)) {
            if (e.type == EV_KEY && e.key == K_TAB && step == S_ACCOUNT) {         /* next field */
                ui.focus = ui.focus >= (has_password ? 2 : 3) ? 1 : ui.focus + 1;
                e.key = 0;
            }
            if (e.type == EV_REDRAW) { c_theme_load(); full_redraw = 1; }
            c_ui_event(&ui, &e);
        }
        {
            int before = step, focus_before = ui.focus;
            draw();
            c_ui_end(&ui);
            if (step == S_COUNT) {                      /* "Start Using Colibri": the show, then the desktop */
                finale();
                c_pref_set_int("system.setup_done", C_PREF_BOOL, 1);
                exit(0);
            }
            if (step != before && step == S_PLACE) place_enter();
            if (step != before || again || ui.focus != focus_before) {   /* the new page / field right away (with no click left over) */
                again = 0;
                draw();
            }
        }
        if (full_redraw) c_present(&win);
        else c_present_rect(&win, card_x - 8, card_y - 8, CARD_W + 16, CARD_H + 24);
        full_redraw = 0;
        if (step == S_DISK) disk_work_step();           /* installing: the next step, now that the page shows it */
    }
}
