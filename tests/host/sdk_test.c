/* The SDK's parts that only compute, on the Mac: time zones and summer time (region.c), the connection
   test (nettest.c), accent colours, folder sizes and app versions (appinfo.c), UTF-8 (utf8.c), base64,
   packing (pack.c), the symbols drawn with smooth edges (symbols.c on paint.c) and the hummingbird's journey (journey.c).
   clang -I tests/host tests/host/sdk_test.c sdk/lib/region.c sdk/lib/nettest.c sdk/lib/appinfo.c sdk/lib/utf8.c sdk/lib/base64.c sdk/lib/pack.c sdk/lib/paint.c sdk/lib/raster.c sdk/lib/symbols.c sdk/lib/journey.c -lm && /tmp/sdk */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "colibri.h"
#include "check.h"

/* --- What the parts ask the system: answered here ---------------------------------------- */
CTheme c_theme;
static char pref_key[8][64], pref_val[8][64];
static long long pref_num[8];
static int prefs;
static int pref_at(const char *k) { for (int i = 0; i < prefs; i++) if (!strcmp(pref_key[i], k)) return i; return -1; }
int c_pref_text(const char *key, char *out, int size) {
    int i = pref_at(key);
    if (i < 0 || !pref_val[i][0]) return -1;
    snprintf(out, (size_t)size, "%s", pref_val[i]);
    return 0;
}
static int pref_slot(const char *key) { int i = pref_at(key); if (i < 0 && prefs < 8) { i = prefs++; snprintf(pref_key[i], 64, "%s", key); } return i; }
int c_pref_set_text(const char *key, const char *v) { int i = pref_slot(key); if (i < 0) return -1; snprintf(pref_val[i], 64, "%s", v); return 0; }
int c_pref_set_int(const char *key, int type, long long v) { int i = pref_slot(key); (void)type; if (i < 0) return -1; pref_num[i] = v; return 0; }
const char *c_tr(const char *t) { return t; }
uint64_t c_millis(void) { static uint64_t t; return t += 7; }

static CNetInfo net;
static int pings[64], ping_at, dns_ok = 1;
int c_net_info(CNetInfo *out) { *out = net; return 0; }
int c_ping(unsigned ip, int timeout_ms) { (void)ip; (void)timeout_ms; return ping_at < 64 ? pings[ping_at++] : -1; }
int c_dns_lookup(const char *name, unsigned *ip, int timeout_ms) { (void)name; (void)timeout_ms; *ip = 0x5DB8D822; return dns_ok ? 0 : -1; }

#include "crc32.h"
int c_save_file(const char *path, const void *d, size_t n) { (void)path; (void)d; (void)n; return -1; }

static int texts;               /* (the "Aa" symbol is a font's letters) */
int c_text(CWindow *w, int x, int y, const char *t, int f, CColor c) { (void)w; (void)x; (void)y; (void)t; (void)f; (void)c; texts++; return 10; }
int c_text_width(const char *t, int f) { (void)f; return 8 * (int)strlen(t); }
int c_font_height(int f) { (void)f; return 18; }

/* --- Time zones -------------------------------------------------------------------------- */
static long long utc(int y, int m, int d, int h, int min, int s) { return c_days(y, m, d) * 86400 + h * 3600 + min * 60 + s; }

static void region(void) {
    int berlin = c_city_find("berlin"), ny = c_city_find("New York"), tokyo = c_city_find("Tok"), london = c_city_find("London");
    int sydney_like = c_city_find("Brisbane");
    char t[64];
    must_int("1 January 1970 is day 0", c_days(1970, 1, 1), 0);
    must_int("31 December 1969 is day -1", c_days(1969, 12, 31), -1);
    must_int("1 March 2000 (after a leap day of a 400 year)", c_days(2000, 3, 1), 11017);
    must_int("29 February 2024", c_days(2024, 2, 29), 19782);
    must_int("18 December 2026", c_days(2026, 12, 18), 20805);
    must_int("1 January 2100 (no leap day in 2100)", c_days(2100, 3, 1) - c_days(2100, 2, 28), 1);
    must("Berlin is found by its name, small letters too", berlin >= 0 && !strcmp(c_city(berlin)->city, "Berlin"));
    must("\"Tok\" finds Tokyo (the start of a name)", tokyo >= 0 && !strcmp(c_city(tokyo)->city, "Tokyo"));
    must("New York is found with its space", ny >= 0 && !strcmp(c_city(ny)->country, "USA"));
    must_int("a city that is not there", c_city_find("Atlantis"), -1);
    must_int("an empty name finds nothing", c_city_find(""), -1);
    must("no city outside the list", c_city(-1) == 0 && c_city(c_city_count()) == 0);
    /* Europe: summer time from the last Sunday of March, 1:00 UTC, to the last Sunday of October, 1:00 UTC */
    must_int("Berlin in winter", c_city_offset(berlin, utc(2026, 1, 15, 12, 0, 0)), 60);
    must_int("Berlin a second before summer time (29 March 2026)", c_city_offset(berlin, utc(2026, 3, 29, 0, 59, 59)), 60);
    must_int("Berlin when summer time starts", c_city_offset(berlin, utc(2026, 3, 29, 1, 0, 0)), 120);
    must_int("Berlin in summer", c_city_offset(berlin, utc(2026, 7, 1, 12, 0, 0)), 120);
    must_int("Berlin a second before winter time (25 October 2026)", c_city_offset(berlin, utc(2026, 10, 25, 0, 59, 59)), 120);
    must_int("Berlin when winter time starts", c_city_offset(berlin, utc(2026, 10, 25, 1, 0, 0)), 60);
    must_int("Berlin, 2027: summer time starts 28 March", c_city_offset(berlin, utc(2027, 3, 28, 1, 0, 0)), 120);
    must_int("Berlin, 2027: not yet on 27 March", c_city_offset(berlin, utc(2027, 3, 27, 12, 0, 0)), 60);
    must_int("London in summer", c_city_offset(london, utc(2026, 7, 1, 12, 0, 0)), 60);
    must_int("London in winter", c_city_offset(london, utc(2026, 12, 1, 12, 0, 0)), 0);
    /* North America: from the second Sunday of March, 2:00 local, to the first Sunday of November, 2:00 local */
    must_int("New York a second before summer time (8 March 2026, 6:59:59 UTC)", c_city_offset(ny, utc(2026, 3, 8, 6, 59, 59)), -300);
    must_int("New York when summer time starts (7:00 UTC)", c_city_offset(ny, utc(2026, 3, 8, 7, 0, 0)), -240);
    must_int("New York a second before winter time (1 November 2026, 5:59:59 UTC)", c_city_offset(ny, utc(2026, 11, 1, 5, 59, 59)), -240);
    must_int("New York when winter time starts (6:00 UTC)", c_city_offset(ny, utc(2026, 11, 1, 6, 0, 0)), -300);
    must_int("Tokyo has no summer time", c_city_offset(tokyo, utc(2026, 7, 1, 0, 0, 0)), 540);
    must_int("Brisbane has no summer time", c_city_offset(sydney_like, utc(2026, 1, 1, 0, 0, 0)), 600);
    must_int("Delhi: half an hour", c_city_offset(c_city_find("Delhi"), utc(2026, 5, 5, 5, 5, 5)), 330);
    for (int i = 0; i < c_city_count(); i++) {           /* every city: a sensible zone, and found by its own name */
        const CCity *k = c_city(i);
        snprintf(t, sizeof(t), "%s: a zone between UTC-12 and UTC+14, summer time 0..2", k->city);
        if (k->minutes < -720 || k->minutes > 840 || k->dst < 0 || k->dst > 2) must(t, 0);
        if (c_city_find(k->city) != i && strcmp(k->city, "Washington")) {
            snprintf(t, sizeof(t), "%s is found by its own name", k->city);
            must(t, 0);
        }
    }
    must_int("no time zone chosen yet", c_time_zone(), -1);
    must_int("choosing Tokyo works", c_time_zone_set(tokyo), 0);
    must_int("... and it is the one now", c_time_zone(), tokyo);
    must_int("... the minutes are kept", pref_num[pref_at("system.tz_minutes")], 540);
    must_str("... the name for people too", pref_val[pref_at("system.timezone")], "Tokyo, Japan");
    must("a city that is not there cannot be chosen", c_time_zone_set(9999) < 0 && c_time_zone() == tokyo);
    must_str("keyboard layout: German", c_keyboard_name(C_KEYS_DE), "German (QWERTZ)");
    must_str("keyboard layout: US", c_keyboard_name(C_KEYS_US), "English, US (QWERTY)");
    must_str("no such keyboard layout", c_keyboard_name(7), "");
}

/* --- The connection test --------------------------------------------------------------- */
static void run_test(CNetTest *t, int count) { c_net_test_start(t, count); while (c_net_test_step(t)) ; }

static void nettest(void) {
    CNetTest t;
    memset(&net, 0, sizeof(net));
    c_net_test_start(&t, 5);
    must_int("no network: it says so at once", t.state, C_NETTEST_NO_NETWORK);
    must_str("... in plain words", c_net_test_verdict(&t), "Not connected to a network.");
    must_int("... and there is nothing to do", c_net_test_step(&t), 0);
    net.state = 3; net.gateway = 0xC0A80001;
    for (int i = 0; i < 64; i++) pings[i] = i < 5 ? 2 + i : 20 + i % 3;     /* router 2..6 ms, internet 20..22 ms */
    ping_at = 0; dns_ok = 1;
    c_net_test_start(&t, 5);
    must_int("connected: it runs", t.state, C_NETTEST_RUNNING);
    must_str("... and says so while it runs", c_net_test_verdict(&t), "Testing ...");
    while (c_net_test_step(&t)) ;
    must_int("it is done", t.state, C_NETTEST_DONE);
    must_int("5 pings to the router", t.sent[0], 5);
    must_int("5 pings to the internet", t.sent[1], 5);
    must_int("router: the average", c_net_test_average(&t, 0), 4);
    must_int("router: the least", t.least[0], 2);
    must_int("router: the most", t.most[0], 6);
    must_int("router: nothing lost", c_net_test_lost(&t, 0), 0);
    must_int("internet: the average (22 20 21 22 20)", c_net_test_average(&t, 1), 21);
    must("names were found", t.dns_ms > 0);
    must_str("all fine", c_net_test_verdict(&t), "Everything is fine.");
    for (int i = 0; i < 64; i++) pings[i] = -1;          /* the router does not answer */
    ping_at = 0;
    run_test(&t, 3);
    must_int("no answer: no average", c_net_test_average(&t, 0), -1);
    must_int("... all lost", c_net_test_lost(&t, 0), 100);
    must_str("... the router is named", c_net_test_verdict(&t), "The router does not answer. Is the Wi-Fi signal too weak?");
    for (int i = 0; i < 64; i++) pings[i] = i < 4 ? 3 : -1;     /* the router answers, the internet does not */
    ping_at = 0;
    run_test(&t, 4);
    must_str("router yes, internet no", c_net_test_verdict(&t), "The router answers, but the internet does not. The problem is the router or the line behind it.");
    for (int i = 0; i < 64; i++) pings[i] = 3;
    ping_at = 0; dns_ok = 0;
    run_test(&t, 4);
    must_int("names not found: -1", t.dns_ms, -1);
    must_str("... and it says DNS", c_net_test_verdict(&t), "The internet answers, but names (like example.com) are not found. Check the DNS server.");
    dns_ok = 1;
    for (int i = 0; i < 64; i++) pings[i] = i < 10 ? (i % 2 ? -1 : 4) : 15;   /* half of the router's answers lost */
    ping_at = 0;
    run_test(&t, 10);
    must_int("router: half lost", c_net_test_lost(&t, 0), 50);
    must_str("... an unsteady router", c_net_test_verdict(&t), "The connection to the router is unsteady. Move closer to it, or use a cable.");
    for (int i = 0; i < 64; i++) pings[i] = i < 5 ? 3 : 300;          /* a slow internet */
    ping_at = 0;
    run_test(&t, 5);
    must_str("a slow internet, a good router", c_net_test_verdict(&t), "The internet is slow or unsteady right now. The way to the router is fine.");
    c_net_test_start(&t, 0);
    must_int("at least one ping", t.count, 1);
    c_net_test_start(&t, 1000);
    must_int("at most 50 pings", t.count, 50);
    net.gateway = 0;                                    /* no router known: only the internet */
    for (int i = 0; i < 64; i++) pings[i] = 9;
    ping_at = 0;
    run_test(&t, 3);
    must_int("no router: nothing sent to it really", ping_at, 3);
}

/* --- Apps and folders ---------------------------------------------------------------------- */
static void appinfo(void) {
    char dir[] = "/tmp/colibri-sdk-test-XXXXXX", p[200], v[32];
    int n = c_accent_count();
    must_int("12 accent colours", n, 12);
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (!strcmp(c_accent(i)->name, c_accent(j)->name) || c_accent(i)->rgb == c_accent(j)->rgb) must("accent colours differ", 0);
    must("no accent colour outside the list", !c_accent(-1) && !c_accent(n));
    must_str("the first accent is Colibri's teal", c_accent(0)->name, "teal");
    if (!mkdtemp(dir)) { must("a folder for the test", 0); return; }
    snprintf(p, sizeof(p), "%s/a.txt", dir);
    { FILE *f = fopen(p, "w"); fputs("12345", f); fclose(f); }
    snprintf(p, sizeof(p), "%s/inner", dir); mkdir(p, 0700);
    snprintf(p, sizeof(p), "%s/inner/b.bin", dir);
    { FILE *f = fopen(p, "w"); for (int i = 0; i < 1000; i++) fputc(i, f); fclose(f); }
    must_int("a folder's size counts what is inside folders too", c_folder_size(dir), 1005);
    must_int("a file's size", c_folder_size(p), 1000);
    must_int("nothing there: 0", c_folder_size("/tmp/colibri-sdk-test-not-there"), 0);
    remove(p); snprintf(p, sizeof(p), "%s/inner", dir); rmdir(p); snprintf(p, sizeof(p), "%s/a.txt", dir); remove(p); rmdir(dir);
    must_int("an app the installer did not bring: no version", c_app_version("files", v, sizeof(v)), 0);
    must_str("... and nothing in it", v, "");
    c_pref_set_text("installer.powerbird_version", "2.7");
    must_int("an installed app has its version", c_app_version("powerbird", v, sizeof(v)), 1);
    must_str("... the one the installer kept", v, "2.7");
}

/* --- UTF-8 ------------------------------------------------------------------------------------- */
static void utf8(void) {
    static const struct { int c; const char *s; } k[] = { {'A', "A"}, {0xE4, "\xC3\xA4"}, {0x20AC, "\xE2\x82\xAC"}, {0x1F426, "\xF0\x9F\x90\xA6"} };
    char b[8];
    for (int i = 0; i < 4; i++) {
        const char *s = k[i].s;
        int n = c_utf8_encode(b, k[i].c);
        b[n] = 0;
        must_str("a letter into UTF-8", b, k[i].s);
        must_int("... and back", c_utf8_decode(&s), k[i].c);
        must("... to its end", *s == 0);
    }
    must_int("letters, not bytes: \"Grüße 🐦\"", c_utf8_count("Gr\xC3\xBC\xC3\x9F" "e \xF0\x9F\x90\xA6", -1), 7);
    must_int("the next letter after ü", c_utf8_next("\xC3\xBCx", 3, 0), 2);
    must_int("the letter before x", c_utf8_prev("\xC3\xBCx", 2), 0);
    must_int("Ä small", c_char_lower(0xC4), 0xE4);
    must_int("× stays (no letter)", c_char_lower(0xD7), 0xD7);
    must_int("big ẞ small", c_char_lower(0x1E9E), 0xDF);
    must_int("Greek Σ small", c_char_lower(0x3A3), 0x3C3);
    must_int("Cyrillic Ж small", c_char_lower(0x416), 0x436);
    must("finding \"STRASSE\" in \"die Straße\" is not the same word", c_text_find("die Stra\xC3\x9F" "e", "STRASSE") == 0);
    must("finding \"ÜBER\" in \"Gegenüber\"", c_text_find("Gegen\xC3\xBC" "ber", "\xC3\x9C" "BER") != 0);
    must("finding nothing is at the start", !strcmp(c_text_find("abc", ""), "abc"));
}

/* --- base64 and packing ------------------------------------------------------------------------ */
static void base64(void) {
    static const char *plain[] = {"", "f", "fo", "foo", "foob", "fooba", "foobar"};
    static const char *coded[] = {"", "Zg==", "Zm8=", "Zm9v", "Zm9vYg==", "Zm9vYmE=", "Zm9vYmFy"};
    for (int i = 0; i < 7; i++) {
        char *e = c_base64_encode(plain[i], strlen(plain[i]));
        size_t n = 0;
        unsigned char *d = c_base64_decode(coded[i], strlen(coded[i]), &n);
        must_str("base64 as in RFC 4648", e, coded[i]);
        must("... and back", d && n == strlen(plain[i]) && !memcmp(d, plain[i], n));
        free(e); free(d);
    }
}

static void pack(void) {
    static const unsigned char hello_zlib[] = {0x78, 0x9c, 0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x07, 0x00, 0x06, 0x2c, 0x02, 0x15};
    static const unsigned char hello_gzip[] = {0x1f, 0x8b, 0x08, 0, 0, 0, 0, 0, 0x02, 0xff, 0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x07, 0x00,
                                               0x86, 0xa6, 0x10, 0x36, 0x05, 0, 0, 0};
    size_t sizes[] = {1, 100, 65535, 65536, 300000};
    size_t n;
    unsigned char *o = c_inflate_zlib(hello_zlib, sizeof(hello_zlib), &n);
    must("unpacking zlib from Python", o && n == 5 && !memcmp(o, "hello", 5));
    free(o);
    o = c_inflate_gzip(hello_gzip, sizeof(hello_gzip), &n);
    must("unpacking gzip from Python", o && n == 5 && !memcmp(o, "hello", 5));
    free(o);
    { unsigned char broken[sizeof(hello_zlib)]; memcpy(broken, hello_zlib, sizeof(broken)); broken[9] ^= 1;
      o = c_inflate_zlib(broken, sizeof(broken), &n); must("forgiving: a wrong check sum still gives the text", o && n == 5 && !memcmp(o, "hello", 5)); free(o); }
    o = c_inflate_zlib(hello_zlib, 6, &n);
    must("forgiving: a cut stream gives what could be read", o && n <= 5 && !memcmp(o, "hello", n));
    free(o);
    o = c_inflate_zlib((const unsigned char *)"\x78\x9c", 2, &n);
    must("nothing after the header: nothing", o == 0);
    free(o);
    o = c_inflate_gzip((const unsigned char *)"not gzip at all, really", 23, &n);
    must("not gzip: nothing", o == 0);
    free(o);
    for (int k = 0; k < 2; k++)
        for (unsigned s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
            size_t len = sizes[s], pn = 0, un = 0;
            unsigned char *in = malloc(len), *packed, *back;
            char what[120];
            unsigned r = 12345;
            for (size_t i = 0; i < len; i++) { r = r * 1103515245 + 12345; in[i] = k ? (unsigned char)(r >> 16) : (unsigned char)("Colibri flies. "[i % 15]); }
            packed = c_deflate_zlib(in, len, &pn);
            back = packed ? c_inflate_zlib(packed, pn, &un) : 0;
            snprintf(what, sizeof(what), "%zu bytes of %s, packed and unpacked", len, k ? "noise" : "text");
            must(what, back && un == len && !memcmp(back, in, len));
            if (!k && len >= 1000) { snprintf(what, sizeof(what), "%zu bytes of text get much smaller (%zu)", len, pn); must(what, pn < len / 20); }
            if (k && len >= 1000) { snprintf(what, sizeof(what), "%zu bytes of noise get hardly bigger (%zu)", len, pn); must(what, pn <= len + 5 * (len / 65535 + 1) + 6); }
            free(in); free(packed); free(back);
        }
    o = c_inflate_most(hello_zlib + 2, sizeof(hello_zlib) - 6, &n, 4);
    must("more than allowed: nothing", o == 0);
    free(o);
}

/* --- Symbols ---------------------------------------------------------------------------------- */
#define BG 0xFF808080u
static void canvas(CWindow *c, uint32_t *px, int w, int h) {
    memset(c, 0, sizeof(*c));
    c->w = c->pw = c->cx1 = w;
    c->h = c->ph = c->cy1 = h;
    c->scale = 1;
    c->pixels = px;
    for (int i = 0; i < w * h; i++) px[i] = BG;
}
static void symbols(void) {
    static uint32_t px[96 * 96];
    static const int syms[] = { C_SYM_INFO, C_SYM_APPEARANCE, C_SYM_APPS, C_SYM_KEYBOARD, C_SYM_FOLDER, C_SYM_DESKTOP, C_SYM_DOCUMENTS,
        C_SYM_SYSTEM, C_SYM_COMPUTER, C_SYM_DOWNLOADS, C_SYM_NETWORK, C_SYM_USERS, C_SYM_GLOBE, C_SYM_GEAR, C_SYM_BATTERY, C_SYM_REMOTE, C_SYM_LOCK, C_SYM_SHIELD };
    CWindow c;
    char what[120];
    for (unsigned k = 0; k < sizeof(syms) / sizeof(syms[0]); k++)
        for (int style = C_ICON_TILE; style <= C_ICON_PLAIN; style++) {
            int outside = 0, white = 0, tinted = 0, coloured = 0;
            canvas(&c, px, 96, 96);
            c_draw_icon(&c, 24, 24, 48, syms[k], style, C_RGB(10, 132, 255));
            for (int y = 0; y < 96; y++)
                for (int x = 0; x < 96; x++) {
                    uint32_t p = px[y * 96 + x];
                    int in = x >= 24 && x < 72 && y >= 24 && y < 72;
                    if (!in && p != BG) outside++;
                    if (in && p == 0xFFFFFFFFu) white++;
                    if (in && p != BG) tinted++;
                    if (in && (p & 255) > 200 && ((p >> 16) & 255) < 60) coloured++;
                }
            snprintf(what, sizeof(what), "symbol %d, kind %d: nothing drawn outside its room", syms[k], style);
            if (outside) must(what, 0);
            if (style == C_ICON_TILE || style == C_ICON_CIRCLE) {
                snprintf(what, sizeof(what), "symbol %d, kind %d: a white drawing on the tile (%d white pixels)", syms[k], style, white);
                if (white < 40) must(what, 0);
                snprintf(what, sizeof(what), "symbol %d, kind %d: the corner stays free (round)", syms[k], style);
                if (px[24 * 96 + 24] != BG) must(what, 0);
            } else {
                snprintf(what, sizeof(what), "symbol %d, kind %d: drawn in the colour (%d pixels)", syms[k], style, coloured);
                if (coloured < 30) must(what, 0);
                snprintf(what, sizeof(what), "symbol %d, kind %d: no white", syms[k], style);
                if (white) must(what, 0);
            }
            snprintf(what, sizeof(what), "symbol %d, kind %d: smooth edges (more than 2 shades)", syms[k], style);
            {
                uint32_t seen[8]; int ns = 0;
                for (int i = 0; i < 96 * 96 && ns < 8; i++) {
                    int j;
                    for (j = 0; j < ns && seen[j] != px[i]; j++) ;
                    if (j == ns) seen[ns++] = px[i];
                }
                if (ns < 4) must(what, 0);
            }
            (void)tinted;
        }
    must("every symbol in every kind was looked at", 1);
    canvas(&c, px, 96, 96);
    c_clip(&c, 0, 0, 40, 96);
    c_draw_symbol(&c, 24, 24, 48, C_SYM_GEAR, C_RGB(142, 146, 160));
    {
        int right = 0;
        for (int y = 0; y < 96; y++) for (int x = 40; x < 96; x++) right += px[y * 96 + x] != BG;
        must_int("the clip is kept: nothing right of it", right, 0);
    }
    texts = 0;
    canvas(&c, px, 96, 96);
    c_draw_symbol(&c, 24, 24, 48, C_SYM_FONTS, C_RGB(175, 82, 222));
    must_int("\"Aa\" is written with the font", texts, 1);
    canvas(&c, px, 96, 96);
    c.scale = 2;
    c.w = c.h = 48;
    c_draw_symbol(&c, 12, 12, 24, C_SYM_APPS, C_RGB(255, 149, 0));
    must("on Retina it is drawn in real pixels (24 points = 48 pixels)", px[30 * 96 + 30] != BG && px[23 * 96 + 23] == BG && px[73 * 96 + 73] == BG);
}
void c_clip(CWindow *w, int x, int y, int a, int b) { if (a <= 0 || b <= 0) { w->cx0 = w->cy0 = 0; w->cx1 = w->pw / (w->scale ? w->scale : 1); w->cy1 = w->ph / (w->scale ? w->scale : 1); return; } w->cx0 = x; w->cy0 = y; w->cx1 = x + a; w->cy1 = y + b; }

/* the hummingbird's journey (journey.c): where one round ends and the next begins, nothing jumps
   (it changes no more than between two pictures anywhere else); all of it is drawn */
static long journey_change(CWindow *c, uint32_t *a, uint32_t *b, float t0, float t1) {
    long differ = 0;
    c->pixels = a; c_journey_frame(c, t0);
    c->pixels = b; c_journey_frame(c, t1);
    for (int i = 0; i < 320 * 200; i++) {
        int d = 0;
        for (int k = 0; k < 24; k += 8) { int x = (int)(a[i] >> k & 255) - (int)(b[i] >> k & 255); d += x < 0 ? -x : x; }
        differ += d > 24;
    }
    return differ;
}
static void journey(void) {
    static uint32_t a[320 * 200], b[320 * 200];
    CWindow c;
    long seam, elsewhere, open = 0, other = 0;
    float len = c_journey_length();
    memset(&c, 0, sizeof(c));
    c.w = c.pw = c.cx1 = 320; c.h = c.ph = c.cy1 = 200; c.scale = 1;
    must("one round lasts a while", len > 20 && len < 120);
    seam = journey_change(&c, a, b, len - 0.03f, len + 0.03f);
    elsewhere = journey_change(&c, a, b, 7 - 0.03f, 7 + 0.03f);
    must("where a round ends nothing jumps", seam < elsewhere * 2 + 320 * 200 / 100);
    for (int i = 0; i < 320 * 200; i++) open += (b[i] >> 24) != 255;
    must("every pixel is drawn (nothing see-through)", open == 0);
    c.pixels = b; c_journey_frame(&c, 7 + len / 3);
    for (int i = 0; i < 320 * 200; i++) other += a[i] != b[i];
    must("a third of a round later it is another landscape", other > 320 * 200 / 2);
}

int main(void) {
    CHECKS_START();
    journey();
    region();
    nettest();
    appinfo();
    utf8();
    base64();
    pack();
    symbols();
    return checks_done();
}
