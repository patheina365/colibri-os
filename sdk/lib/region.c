/* Region: the cities to choose a time zone by (Setup, Settings, the command "timezone")
   and the keyboard layouts. One list for all of them. */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <colibri.h>

static const CCity cities[] = {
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

int c_city_count(void) { return CITIES; }
const CCity *c_city(int i) { return i >= 0 && i < CITIES ? &cities[i] : 0; }

int c_city_find(const char *name) {
    size_t n = strlen(name);
    if (!n) return -1;
    for (int i = 0; i < CITIES; i++) if (!strcasecmp(cities[i].city, name) || !strcasecmp(c_tr(cities[i].city), name)) return i;
    for (int i = 0; i < CITIES; i++) if (!strncasecmp(cities[i].city, name, n) || !strncasecmp(c_tr(cities[i].city), name, n)) return i;
    return -1;
}

long long c_days(int y, int m, int d) {                     /* days since 1970-01-01: counted, not mktime (that one */
    long long era, yoe, doy, doe;                           /* would use the local time of wherever it runs) */
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static int last_sunday(int y, int m) {                      /* the last Sunday of March or October */
    int days = m == 3 || m == 10 ? 31 : 30;
    return days - (int)((c_days(y, m, days) + 4) % 7);
}
static int nth_sunday(int y, int m, int n) {
    return 1 + (int)((7 - (c_days(y, m, 1) + 4) % 7) % 7) + 7 * (n - 1);
}

int c_city_offset(int c, long long utc) {
    const CCity *k = c_city(c);
    struct tm *t;
    time_t tt = (time_t)utc;
    int off, y;
    if (!k) return 0;
    off = k->minutes;
    t = gmtime(&tt);
    y = t->tm_year + 1900;
    if (k->dst == 1) {                                      /* Europe: last Sunday of March to the last of October, 1:00 UTC */
        long long a = c_days(y, 3, last_sunday(y, 3)) * 86400 + 3600, b = c_days(y, 10, last_sunday(y, 10)) * 86400 + 3600;
        if (utc >= a && utc < b) off += 60;
    } else if (k->dst == 2) {                               /* North America: second Sunday of March to the first of November */
        long long local = utc + off * 60;
        long long a = c_days(y, 3, nth_sunday(y, 3, 2)) * 86400 + 7200, b = c_days(y, 11, nth_sunday(y, 11, 1)) * 86400 + 3600;
        if (local >= a && local < b) off += 60;
    }
    return off;
}

int c_time_zone(void) {
    char city[48];
    if (c_pref_text("system.city", city, sizeof(city)) != 0) return -1;
    for (int i = 0; i < CITIES; i++) if (!strcmp(cities[i].city, city)) return i;
    return -1;
}

int c_time_zone_set(int c) {
    const CCity *k = c_city(c);
    char t[96];
    if (!k) return -C_EINVAL;
    snprintf(t, sizeof(t), "%s, %s", k->city, k->country);
    if (c_pref_set_int("system.tz_minutes", C_PREF_INT, k->minutes) < 0 || c_pref_set_int("system.tz_dst", C_PREF_INT, k->dst) < 0)
        return -C_EPERM;
    c_pref_set_text("system.timezone", t);
    c_pref_set_text("system.city", k->city);
    return 0;
}

const char *c_keyboard_name(int layout) {
    return layout == C_KEYS_DE ? "German (QWERTZ)" : layout == C_KEYS_US ? "English, US (QWERTY)" : "";
}
