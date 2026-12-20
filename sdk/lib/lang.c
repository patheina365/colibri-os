/* Colibri SDK -- texts in the system language (c_tr). The files: sdk/langtab.h */
#include "colibri.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../langtab.h"

typedef struct { LangPair *pairs; int slots; } LangTable;
static int lang = -1;                                   /* C_LANG_..., -1 = not asked yet */
static LangTable sys_table[C_LANG_COUNT], own_table[C_LANG_COUNT];
static char tried[C_LANG_COUNT];                        /* tables are loaded once and kept: c_tr's texts stay valid */
static const char *const codes[] = LANG_CODES, *const names[] = LANG_NAMES;

static void load(LangTable *t, const char *path) {
    size_t n;
    char *text = c_file_load(path, 4 << 20, &n, 0);     /* (a 0 behind it: lang_parse needs that byte) */
    if (!text) return;
    t->slots = lang_slots(text, n);
    t->pairs = calloc(t->slots, sizeof(LangPair));
    if (!t->pairs) { free(text); return; }
    lang_parse(text, n, t->pairs, t->slots);            /* the text stays: the pairs point into it */
}

static void load_language(int l) {
    char path[160];
    long n;
    if (l == C_LANG_EN || tried[l]) return;
    tried[l] = 1;
    snprintf(path, sizeof(path), "/system/lang/%s.txt", codes[l]);
    load(&sys_table[l], path);
    n = c_syscall(SYS_READLINK, (long)"/proc/self/exe", (long)path, sizeof(path) - 1, 0, 0);
    if (n <= 0) return;
    path[n] = 0;                                         /* "/apps/files/Files.app" -> "/apps/files/lang/de.txt" */
    while (n > 0 && path[n - 1] != '/') n--;
    if (n > 1 && (size_t)n + 12 < sizeof(path)) {
        snprintf(path + n, sizeof(path) - n, "lang/%s.txt", codes[l]);
        load(&own_table[l], path);
    }
}

int c_language(void) {
    if (lang < 0) {
        lang = c_setting(SET_LANGUAGE);
        if (lang < 0 || lang >= C_LANG_COUNT) lang = C_LANG_EN;
    }
    return lang;
}

int c_language_check(void) {
    int was = lang;
    lang = -1;
    return c_language() != was && was >= 0;
}

void c_language_set(int l) { c_setting_set(SET_LANGUAGE, l); }
const char *c_language_code(int l) { return l >= 0 && l < C_LANG_COUNT ? codes[l] : ""; }
const char *c_language_name(int l) { return l >= 0 && l < C_LANG_COUNT ? names[l] : ""; }

const char *c_tr(const char *s) {
    const char *t;
    int l = c_language();
    if (l == C_LANG_EN || !s || !*s) return s;
    load_language(l);
    t = lang_find(own_table[l].pairs, own_table[l].slots, s);       /* the program's own first */
    if (!t) t = lang_find(sys_table[l].pairs, sys_table[l].slots, s);
    return t ? t : s;
}

char c_decimal_point(void) { return c_language() == C_LANG_DE ? ',' : '.'; }

/* (c_app_title) s as the program in folder translates it: its own lang file, else the system's. -> out */
/* A text in the system language from a language file in memory (an app's lang/<code>.txt inside a
   package, before it is installed) -- else the system's word, else the English itself */
void c_tr_with(const char *lang_text, size_t n, const char *s, char *out, int max) {
    const char *t = 0;
    LangTable own = {0, 0};
    char *text = 0;
    if (lang_text && n && c_language() != C_LANG_EN && (text = malloc(n + 1))) {
        memcpy(text, lang_text, n);
        text[n] = 0;
        own.slots = lang_slots(text, n);
        if ((own.pairs = calloc(own.slots, sizeof(LangPair)))) {
            lang_parse(text, n, own.pairs, own.slots);
            t = lang_find(own.pairs, own.slots, s);
        }
    }
    snprintf(out, (size_t)max, "%s", t ? t : c_tr(s));
    free(own.pairs);
    free(text);
}

void lang_tr_in(const char *folder, const char *s, char *out, int max) {
    char path[200];
    const char *t = 0;
    LangTable own = {0, 0};
    char *text = 0;
    size_t n;
    int l = c_language();
    if (l != C_LANG_EN) {
        snprintf(path, sizeof(path), "%s/lang/%s.txt", folder, codes[l]);
        if ((text = c_file_load(path, 4 << 20, &n, 0))) {
            own.slots = lang_slots(text, n);
            if ((own.pairs = calloc(own.slots, sizeof(LangPair)))) {
                lang_parse(text, n, own.pairs, own.slots);
                t = lang_find(own.pairs, own.slots, s);
            }
        }
    }
    snprintf(out, (size_t)max, "%s", t ? t : c_tr(s));
    free(own.pairs);
    free(text);
}

const char *c_tr_keys(const char *keys, char *out, int max) {
    static const char *const names[] = {"Ctrl", "Shift", "Alt", "Del", "Esc", "Space", "Enter", 0};
    int n = 0;
    out[0] = 0;
    while (*keys && n < max - 1) {                      /* each part before a "+" (and the last one) */
        size_t k = strcspn(keys, "+");
        const char *word = 0;
        for (int i = 0; names[i] && !word; i++)
            if (strlen(names[i]) == k && !strncmp(keys, names[i], k)) word = c_tr(names[i]);
        n += snprintf(out + n, max - n, "%.*s%s", word ? (int)strlen(word) : (int)k, word ? word : keys, keys[k] ? "+" : "");
        if (n >= max) n = max - 1;
        keys += k + (keys[k] ? 1 : 0);
    }
    return out;
}
