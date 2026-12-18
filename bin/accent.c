/* accent -- the accent colour
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static const struct { const char *name; unsigned rgb; } colours[] = {
    {"teal", 0x2EC4B6}, {"blue", 0x0A84FF}, {"indigo", 0x5E5CE6}, {"purple", 0xBF5AF2}, {"pink", 0xFF375F},
    {"red", 0xFF3B30}, {"orange", 0xFF9F0A}, {"yellow", 0xFFCC00}, {"green", 0x30D158}, {"mint", 0x00C7BE},
    {"brown", 0xA2845E}, {"graphite", 0x8E8E93},
};

static void b_accent(void) {
    unsigned v = 0;
    int ok = 0, n = (int)(sizeof(colours) / sizeof(colours[0]));
    if (argc_ < 2) {
        unsigned cur = (unsigned)c_setting(SET_ACCENT) & 0xFFFFFF;
        const char *name = 0;
        for (int i = 0; i < n; i++) if (colours[i].rgb == cur) name = colours[i].name;
        out(COL_TEXT, "Accent colour: #%06X%s%s", cur, name ? "  " : "", name ? name : "");
        out(COL_DIM, "Change it: accent red  /  accent #FF8800");
        out(COL_DIM, "Names: teal blue indigo purple pink red orange yellow green mint brown graphite");
        return;
    }
    const char *a = argv_[1];
    for (int i = 0; i < n; i++) if (!strcasecmp(a, colours[i].name)) { v = colours[i].rgb; ok = 1; }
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
