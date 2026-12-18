/* timezone [CITY] -- the time zone: shows it, or the clock follows another city (the same as Settings)
     timezone            the city now, and the time there
     timezone list       all cities to choose from
     timezone Tokyo      from now on (also the start of the name: timezone mün) */
#include "common.h"
#include <time.h>

static void now_line(void) {
    char t[64];
    time_t j = time(0);
    int c = c_time_zone();
    strftime(t, sizeof(t), "%H:%M", localtime(&j));
    if (c < 0) printf(c_tr("Time zone: not chosen yet (it is %s)\n"), t);
    else {
        int off = c_city_offset(c, (long long)j);
        printf(c_tr("Time zone: %s, %s  (UTC%c%d:%02d, it is %s)\n"), c_tr(c_city(c)->city), c_tr(c_city(c)->country),
               off < 0 ? '-' : '+', (off < 0 ? -off : off) / 60, (off < 0 ? -off : off) % 60, t);
    }
}

int main(int argc, char **argv) {
    int c;
    cmd_start(argc, argv);
    if (argc < 2) { now_line(); printf("%s\n", c_tr("Change it with: timezone <city> (timezone list shows all)")); return 0; }
    if (!strcmp(argv[1], "list")) {
        long long j = (long long)time(0);
        for (int i = 0; i < c_city_count(); i++) {
            int off = c_city_offset(i, j);
            printf("  %-16s %-22s UTC%c%d:%02d\n", c_tr(c_city(i)->city), c_tr(c_city(i)->country),
                   off < 0 ? '-' : '+', (off < 0 ? -off : off) / 60, (off < 0 ? -off : off) % 60);
        }
        return 0;
    }
    {
        char name[96] = "";
        for (int i = 1; i < argc; i++) { if (i > 1) strcat(name, " "); strncat(name, argv[i], sizeof(name) - strlen(name) - 2); }
        if ((c = c_city_find(name)) < 0) { fail(c_tr("%s is not in the list (%s list shows all)"), name, prog); return 2; }
    }
    if (c_time_zone_set(c) < 0) { fail("%s", c_tr("could not change the time zone")); return 1; }
    now_line();
    return 0;
}
