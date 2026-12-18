/* Colibri SDK -- text is UTF-8: one character can be up to 4 bytes */
#include "colibri.h"

int c_utf8_decode(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    int c = *p++;
    if (c >= 0xF0 && p[0] && p[1] && p[2]) { c = ((c & 7) << 18) | ((p[0] & 63) << 12) | ((p[1] & 63) << 6) | (p[2] & 63); p += 3; }
    else if (c >= 0xE0 && p[0] && p[1]) { c = ((c & 15) << 12) | ((p[0] & 63) << 6) | (p[1] & 63); p += 2; }
    else if (c >= 0xC0 && p[0]) { c = ((c & 31) << 6) | (p[0] & 63); p += 1; }
    *s = (const char *)p;
    return c;
}
int c_utf8_encode(char *dst, int c) {
    if (c < 0x80) { dst[0] = (char)c; return 1; }
    if (c < 0x800) { dst[0] = (char)(0xC0 | (c >> 6)); dst[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c >= 0x10000) {
        dst[0] = (char)(0xF0 | (c >> 18 & 7)); dst[1] = (char)(0x80 | (c >> 12 & 63)); dst[2] = (char)(0x80 | (c >> 6 & 63)); dst[3] = (char)(0x80 | (c & 63));
        return 4;
    }
    dst[0] = (char)(0xE0 | (c >> 12)); dst[1] = (char)(0x80 | ((c >> 6) & 63)); dst[2] = (char)(0x80 | (c & 63));
    return 3;
}

#define UTF8_MORE(c) (((unsigned char)(c) & 0xC0) == 0x80)     /* a byte inside a character, not its start */
int c_utf8_next(const char *s, int n, int i) {
    if (n < 0 ? !s[i] : i >= n) return n < 0 ? i : n;
    do i++; while ((n < 0 || i < n) && UTF8_MORE(s[i]));       /* (the 0 at the end is no UTF8_MORE) */
    return i;
}
int c_utf8_prev(const char *s, int i) {
    if (i <= 0) return 0;
    do i--; while (i > 0 && UTF8_MORE(s[i]));
    return i;
}
int c_utf8_count(const char *s, int n) {
    int k = 0;
    for (int i = 0; n < 0 ? s[i] != 0 : i < n; i++) if (!UTF8_MORE(s[i])) k++;
    return k;
}

int c_char_lower(int c) {
    if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c;
    if ((c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3AB && c != 0x3A2) || (c >= 0x410 && c <= 0x42F)) return c + 32;
    if (c == 0x130) return 'i';                                             /* İ */
    if (c == 0x1E9E) return 0xDF;                                           /* ẞ */
    if (c >= 0x400 && c <= 0x40F) return c + 80;                              /* Ѐ ... Џ */
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177) || (c >= 0x460 && c <= 0x481) || (c >= 0x48A && c <= 0x4BF) || (c >= 0x1E00 && c <= 0x1E95) || (c >= 0x1EA0 && c <= 0x1EFF))
        return c | 1;                                                       /* pairs: the big one even */
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return c & 1 ? c + 1 : c;   /* pairs: the big one odd */
    if (c == 0x178) return 0xFF;                                            /* Ÿ */
    if (c == 0x386) return 0x3AC;
    if (c >= 0x388 && c <= 0x38A) return c + 37;
    if (c == 0x38C) return 0x3CC;
    if (c == 0x38E || c == 0x38F) return c + 63;
    return c;
}

/* where "what" is in "text", big and small letters alike (c_char_lower); 0 = not there */
const char *c_text_find(const char *text, const char *what) {
    if (!*what) return text;
    for (const char *s = text; *s; s++) {
        const char *a = s, *b = what;
        int same = 1;
        if (((unsigned char)*s & 0xC0) == 0x80) continue;          /* (only where a letter begins) */
        while (*b) {
            if (!*a || c_char_lower(c_utf8_decode(&a)) != c_char_lower(c_utf8_decode(&b))) { same = 0; break; }
        }
        if (same) return s;
    }
    return 0;
}
