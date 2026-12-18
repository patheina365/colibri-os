/* settings -- the stored settings: settings list | get KEY | set KEY VALUE | delete KEY
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void show_pref(const char *key, int type) {
    char text[256];
    long long v = c_pref_int(key, 0);
    if (type == C_PREF_BOOL) out(COL_TEXT, "  %-30s %s", key, v ? "on" : "off");
    else if (type == C_PREF_INT) out(COL_TEXT, "  %-30s %lld", key, v);
    else if (type == C_PREF_COLOR) out(COL_TEXT, "  %-30s #%06llX", key, v & 0xFFFFFF);
    else if (c_pref_text(key, text, sizeof(text)) == 0) out(COL_TEXT, "  %-30s \"%s\"", key, text);
}

static void b_settings(void) {
    char key[48];
    const char *what = argc_ > 1 ? argv_[1] : "list";
    if (!strcmp(what, "list")) {
        int n = 0, t;
        for (int i = 0; (t = c_pref_list(i, key)) > 0; i++, n++) show_pref(key, t);
        if (!n) out(COL_DIM, "  (nothing stored yet -- everything is at its start value)");
    } else if (!strcmp(what, "get") && argc_ > 2) {
        int found = 0, t;
        for (int i = 0; (t = c_pref_list(i, key)) > 0; i++)
            if (!strcmp(key, argv_[2]) || (strchr(argv_[2], '.') == 0 && !strncmp(key, "terminal.", 9) && !strcmp(key + 9, argv_[2]))) {
                show_pref(key, t);
                found = 1;
            }
        if (!found) out(COL_ERROR, "settings: %s is not set", argv_[2]);
    } else if (!strcmp(what, "set") && argc_ > 3) {
        const char *v = argv_[3];
        char *end;
        long long num = strtoll(v, &end, 0);
        int r, type = C_PREF_TEXT;
        if (!strcmp(v, "on") || !strcmp(v, "true") || !strcmp(v, "yes")) { type = C_PREF_BOOL; num = 1; }
        else if (!strcmp(v, "off") || !strcmp(v, "false") || !strcmp(v, "no")) { type = C_PREF_BOOL; num = 0; }
        else if (v[0] == '#' && strlen(v) == 7) { type = C_PREF_COLOR; num = strtoll(v + 1, 0, 16); }
        else if (*v && !*end) type = C_PREF_INT;
        r = type == C_PREF_TEXT ? c_pref_set_text(argv_[2], v) : c_pref_set_int(argv_[2], type, num);
        if (r == -C_EPERM) out(COL_ERROR, "settings: %s belongs to someone else -- use sudo settings set ...", argv_[2]);
        else if (r == -C_EINVAL) out(COL_ERROR, "settings: %s needs on/off, a number or a colour like #FF6B9A", argv_[2]);
        else if (r < 0) out(COL_ERROR, "settings: could not set %s", argv_[2]);
        else out(COL_GREEN, "  saved");
    } else if (!strcmp(what, "delete") && argc_ > 2) {
        int r = c_pref_delete(argv_[2]);
        if (r == -C_EPERM) out(COL_ERROR, "settings: %s belongs to someone else -- use sudo", argv_[2]);
        else out(COL_GREEN, "  deleted (back to its start value at the next start)");
    } else {
        out(COL_TEXT, "settings                     list everything");
        out(COL_TEXT, "settings get KEY             one value");
        out(COL_TEXT, "settings set KEY VALUE       on/off, a number, #RRGGBB or text");
        out(COL_TEXT, "settings delete KEY          forget it");
    }
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_settings();
    return out_failed;
}
