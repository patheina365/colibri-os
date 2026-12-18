/* keyboard [LAYOUT] -- the keyboard layout: shows it, or sets it (the same as Settings → Keyboard)
     keyboard            which one it is, and which there are
     keyboard de         German (QWERTZ)
     keyboard us         English, US (QWERTY) */
#include "common.h"
#include <strings.h>

static const char *const codes[C_KEYS_COUNT] = { "de", "us" };

int main(int argc, char **argv) {
    int now, l = -1;
    cmd_start(argc, argv);
    now = c_setting(SET_KEYBOARD);
    if (argc < 2) {
        printf(c_tr("Keyboard: %s\n"), c_tr(c_keyboard_name(now)));
        printf("%s\n", c_tr("There are:"));
        for (int i = 0; i < C_KEYS_COUNT; i++)
            printf("  %s%-4s%s %s%s\n", col(C_OK), codes[i], col(C_OFF), c_tr(c_keyboard_name(i)), i == now ? c_tr("  (chosen)") : "");
        printf("%s\n", c_tr("Change it with: keyboard <code>, e.g. keyboard us"));
        return 0;
    }
    for (int i = 0; i < C_KEYS_COUNT; i++) if (!strcasecmp(argv[1], codes[i])) l = i;
    if (argc > 2 || l < 0) { fail(c_tr("which layout? e.g. %s de (%s shows all)"), prog, prog); return 2; }
    c_setting_set(SET_KEYBOARD, l);
    printf(c_tr("Keyboard: %s\n"), c_tr(c_keyboard_name(c_setting(SET_KEYBOARD))));
    return 0;
}
