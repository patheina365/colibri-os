/* Colibri OS -- the system language in the kernel.

   The kernel's own texts that people see (notifications, the lock screen, the boot and
   emergency screens) go through tr("English text"), the same way programs use c_tr. The
   translations are in /system/lang/<code>.txt (sdk/langtab.h says how the file looks).
   The choice is kept as "system.language" (the language's code, "de"); SET_LANGUAGE
   gives its number (C_LANG_...). */
#include "../sdk/langtab.h"

static int lang_now;                            /* C_LANG_... */
static struct { LangPair *pairs; int slots; } lang_table[C_LANG_COUNT];   /* loaded once per language, kept */
static const char *const lang_codes[] = LANG_CODES;

static void lang_load_table(int lang) {
    char path[40];
    Node *n;
    char *text;
    if (lang == C_LANG_EN || lang_table[lang].pairs) return;
    format(path, sizeof(path), "/system/lang/%s.txt", lang_codes[lang]);
    n = node_find(path);
    if (!n || n->is_dir || !n->size) { klog("Language: %s is missing", path); return; }
    text = kmalloc(n->size + 1);
    if (!text) return;
    memcpy(text, n->data, n->size);
    text[n->size] = 0;
    lang_table[lang].slots = lang_slots(text, n->size);
    lang_table[lang].pairs = kmalloc(sizeof(LangPair) * lang_table[lang].slots);
    if (!lang_table[lang].pairs) return;
    memset(lang_table[lang].pairs, 0, sizeof(LangPair) * lang_table[lang].slots);
    klog("Language: %d texts in %s", lang_parse(text, n->size, lang_table[lang].pairs, lang_table[lang].slots), path);
}

const char *tr(const char *s) {
    const char *t = lang_find(lang_table[lang_now].pairs, lang_table[lang_now].slots, s);
    return t ? t : s;
}

int lang_get(void) { return lang_now; }

/* The number of a code ("de"), -1 = not one Colibri knows */
int lang_by_code(const char *code) {
    for (int i = 0; i < C_LANG_COUNT; i++) if (!strcmp(code, lang_codes[i])) return i;
    return -1;
}

/* Takes effect at once and is kept; the caller tells the windows (compositor.c setting_set) */
int lang_set(int lang) {
    if (lang < 0 || lang >= C_LANG_COUNT) return 0;
    lang_load_table(lang);
    lang_now = lang;
    prefs_set("system.language", C_PREF_TEXT, lang_codes[lang], (int)strlen(lang_codes[lang]));
    return 1;
}

void lang_init(void) {                          /* after the settings are loaded */
    char code[8];
    int lang = 0;
    if (prefs_get("system.language", 0, code, sizeof(code)) > 0) lang = lang_by_code(code);
    lang_now = lang > 0 ? lang : C_LANG_EN;
    lang_load_table(lang_now);
}
