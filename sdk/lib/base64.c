/* Colibri SDK -- base64: bytes as letters (data: links in web pages and glTF models, e-mail, keys).
   (bin/b64.h is the same for the commands that are also built on the Mac.) */
#include <stdlib.h>
#include "colibri.h"

static const char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* Everything that is not one of the letters is passed over (line ends, =, and %0A ... of links);
   both kinds: + / and the one for links, - _. 0 = no memory */
unsigned char *c_base64_decode(const char *s, size_t n, size_t *out_n) {
    unsigned char *out = malloc(n / 4 * 3 + 4), *o = out;
    unsigned v = 0;
    int bits = 0;
    if (!out) return 0;
    for (size_t i = 0; i < n; i++) {
        int c = (unsigned char)s[i], d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
                                     : c == '+' || c == '-' ? 62 : c == '/' || c == '_' ? 63 : -1;
        if (c == '%' && i + 2 < n) { i += 2; continue; }     /* (%0A in a link) */
        if (d < 0) continue;
        v = v << 6 | (unsigned)d;
        if ((bits += 6) >= 8) { bits -= 8; *o++ = (unsigned char)(v >> bits); }
    }
    *out_n = (size_t)(o - out);
    return out;
}

char *c_base64_encode(const void *data, size_t n) {
    const unsigned char *in = data;
    char *out = malloc((n + 2) / 3 * 4 + 1), *o = out;
    if (!out) return 0;
    for (size_t i = 0; i < n; i += 3) {
        unsigned v = (unsigned)in[i] << 16 | (i + 1 < n ? (unsigned)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        *o++ = letters[v >> 18 & 63];
        *o++ = letters[v >> 12 & 63];
        *o++ = i + 1 < n ? letters[v >> 6 & 63] : '=';
        *o++ = i + 2 < n ? letters[v & 63] : '=';
    }
    *o = 0;
    return out;
}
