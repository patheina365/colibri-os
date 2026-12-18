/* Colibri OS -- reading a language file (shared by the kernel and the SDK, like abi.h).

   The texts of a language live in plain text files, one per language:
     /system/lang/de.txt                  the system's texts (the SDK's, the kernel's, the commands')
     <program's folder>/lang/de.txt       a program's own (apps, packages, viewers)
   They are built from lang/de/ and apps/<x>/lang/de.txt by build.py, which checks them.

   The file: the English text on one line, the translation on the next line after "= ".
   Empty lines and lines starting with "#" are left out. \n is a line break, \t a tab, \\ a "\";
   a text that starts with "#" or "= " gets a "\" in front (\# ...).
       # Files
       Open
       = Öffnen
       %d files
       = %d Dateien
   A printf text keeps its placeholders (%d, %s ...) in the same order: build.py checks that. */
#pragma once

#define LANG_CODES { "en", "de" }               /* index = C_LANG_... (abi.h) */
#define LANG_NAMES { "English", "Deutsch" }     /* each in its own language */

typedef struct { unsigned hash; const char *from, *to; } LangPair;

static unsigned lang_hash(const char *s) {     /* FNV-1a */
    unsigned h = 2166136261u;
    while (*s) h = (h ^ (unsigned char)*s++) * 16777619u;
    return h;
}

/* How many slots lang_parse needs for this file: a power of two, at least twice the pairs */
static int lang_slots(const char *text, unsigned long n) {
    int pairs = 0, slots = 16;
    for (unsigned long i = 0; i + 1 < n; i++)
        if ((i == 0 || text[i - 1] == '\n') && text[i] == '=' && text[i + 1] == ' ') pairs++;
    while (slots < pairs * 2) slots *= 2;
    return slots;
}

/* The line at text[*at] (ends at "\n" or n), escapes undone, closed with a 0 in place. -> the line */
static char *lang_line(char *text, unsigned long n, unsigned long *at) {
    char *line = text + *at, *out = line;
    unsigned long i = *at;
    for (; i < n && text[i] != '\n'; i++) {
        char c = text[i];
        if (c == '\\' && i + 1 < n && text[i + 1] != '\n') {
            c = text[++i];
            c = c == 'n' ? '\n' : c == 't' ? '\t' : c;
        }
        *out++ = c;
    }
    if (out > line && out[-1] == '\r') out--;
    *at = i + 1;
    *out = 0;                                   /* (at most text[n]: the caller keeps a byte behind the text) */
    return line;
}

/* Fills pairs[slots] (from lang_slots, all 0) from the text, which is changed in place and must have
   one byte more behind it. -> how many pairs */
static int lang_parse(char *text, unsigned long n, LangPair *pairs, int slots) {
    unsigned long at = 0;
    const char *from = 0;
    int count = 0;
    while (at < n) {
        int comment = text[at] == '#', answer = text[at] == '=' && at + 1 < n && text[at + 1] == ' ';   /* (before "\#" is undone) */
        char *line = lang_line(text, n, &at);
        if (answer) {
            if (from && count < slots / 2) {
                unsigned h = lang_hash(from);
                int k = (int)(h & (unsigned)(slots - 1));
                while (pairs[k].from) {
                    const char *a = pairs[k].from, *b = from;
                    while (*a && *a == *b) a++, b++;
                    if (*a == *b) break;            /* the same text twice: the later one wins */
                    k = (k + 1) & (slots - 1);
                }
                if (!pairs[k].from) count++;
                pairs[k].hash = h;
                pairs[k].from = from;
                pairs[k].to = line + 2;
            }
            from = 0;
        } else if (line[0] && !comment) from = line;
    }
    return count;
}

/* The translation of s, 0 = there is none */
static const char *lang_find(const LangPair *pairs, int slots, const char *s) {
    unsigned h;
    int k;
    if (!pairs || !s) return 0;
    h = lang_hash(s);
    for (k = (int)(h & (unsigned)(slots - 1)); pairs[k].from; k = (k + 1) & (slots - 1)) {
        const char *a = pairs[k].from, *b = s;
        if (pairs[k].hash != h) continue;
        while (*a && *a == *b) a++, b++;
        if (*a == *b) return pairs[k].to;
    }
    return 0;
}
