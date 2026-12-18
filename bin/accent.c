/* accent -- the accent colour
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;


static void b_accent(void) {
    unsigned v = 0;
    int ok = 0, n = c_accent_count();
    if (argc_ < 2) {
        unsigned cur = (unsigned)c_setting(SET_ACCENT) & 0xFFFFFF;
        const char *name = 0;
        for (int i = 0; i < n; i++) if (c_accent(i)->rgb == cur) name = c_accent(i)->name;
        out(COL_TEXT, "Accent colour: #%06X%s%s", cur, name ? "  " : "", name ? name : "");
        out(COL_DIM, "Change it: accent red  /  accent #FF8800");
        {
            char names[200] = "";
            for (int i = 0; i < n; i++) { strcat(names, " "); strcat(names, c_accent(i)->name); }
            out(COL_DIM, "Names:%s", names);
        }
        return;
    }
    const char *a = argv_[1];
    for (int i = 0; i < n; i++) if (!strcasecmp(a, c_accent(i)->name)) { v = c_accent(i)->rgb; ok = 1; }
    if (!ok) {
        const char *h = a;
        int len;
        if (*h == '#') h++;
        else if (h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h += 2;
        len = (int)strlen(h);
        if ((len == 3 || len == 6) && c_color_hex(h, &v) == len) { ok = 1; v &= 0xFFFFFF; }     /* (the SDK's) */
    }
    if (!ok) { out(COL_ERROR, "accent: %s is not a colour (e.g. red or #FF8800)", a); return; }
    c_setting_set(SET_ACCENT, (int)v);
    out(COL_GREEN, "Accent colour is now #%06X.", v);
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_accent();
    return out_failed;
}
