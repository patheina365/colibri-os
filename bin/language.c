/* language [LANGUAGE] -- the system language: shows it, or sets it for everyone at once (alias: lang)
     language            which one it is, and which there are
     language de         German  (the code, or the name: Deutsch, German)
     language en         English */
#include "common.h"
#include <strings.h>

static const char *const other_names[C_LANG_COUNT] = { "Englisch", "German" };    /* what the other language calls it */

static int find(const char *s) {
    for (int i = 0; i < C_LANG_COUNT; i++)
        if (!strcasecmp(s, c_language_code(i)) || !strcasecmp(s, c_language_name(i)) || !strcasecmp(s, other_names[i])) return i;
    return -1;
}

static void list(void) {
    int now = c_language();
    printf(c_tr("Language: %s\n"), c_language_name(now));
    printf("%s\n", c_tr("There are:"));
    for (int i = 0; i < C_LANG_COUNT; i++)
        printf("  %s%-4s%s %s%s\n", col(C_OK), c_language_code(i), col(C_OFF), c_language_name(i), i == now ? c_tr("  (chosen)") : "");
    printf("%s\n", c_tr("Change it with: language <code>, e.g. language de"));
}

int main(int argc, char **argv) {
    int l;
    cmd_start(argc, argv);
    if (argc < 2) { list(); return 0; }
    if (argc > 2 || (l = find(argv[1])) < 0) { fail(c_tr("which language? e.g. %s de (%s shows all)"), prog, prog); return 2; }
    if (l != c_language()) c_language_set(l);
    c_language_check();                         /* (this program's own texts follow at once) */
    printf(c_tr("Language: %s\n"), c_language_name(l));
    return 0;
}
