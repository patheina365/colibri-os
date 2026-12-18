/* Colibri SDK -- whole files into memory, and text in other encodings than UTF-8 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include "colibri.h"

static const char *const enc_names[] = {"UTF-8", "UTF-8 with mark", "UTF-16", "UTF-16 (big endian)", "Latin 1"};
const char *c_text_code_name(int code) { return code >= 0 && code <= C_ENC_LATIN1 ? c_tr(enc_names[code]) : ""; }

void c_name_free(char *p, int max) {
    struct stat st;
    char stem[700], ext[64] = "";
    const char *slash, *dot;
    if (stat(p, &st) < 0) return;
    slash = strrchr(p, '/');
    dot = strrchr(p, '.');
    if (dot && (!slash || dot > slash + 1) && strlen(dot) < sizeof(ext)) { snprintf(ext, sizeof(ext), "%s", dot); snprintf(stem, sizeof(stem), "%.*s", (int)(dot - p), p); }
    else snprintf(stem, sizeof(stem), "%s", p);
    for (int i = 2; i < 100000; i++) { snprintf(p, (size_t)max, "%s %d%s", stem, i, ext); if (stat(p, &st) < 0) return; }
}

int c_make_folders(const char *path) {
    char p[1024];
    snprintf(p, sizeof(p), "%s", path);
    for (char *s = p + 1; *s; s++)
        if (*s == '/') {
            struct stat st;
            *s = 0;
            if (stat(p, &st) < 0 && mkdir(p, 0755) < 0) return -1;
            *s = '/';
        }
    return 0;
}

void c_path_folder(const char *path, char *out, int max) {
    char *s;
    snprintf(out, (size_t)max, "%s", path);
    if ((s = strrchr(out, '/'))) s[s == out] = 0; else snprintf(out, (size_t)max, ".");
}

void *c_file_load(const char *path, size_t most, size_t *n, int *cut) {
    int fd = open(path, O_RDONLY);
    long size, got = 0;
    char *d;
    if (cut) *cut = 0;
    if (fd < 0) return 0;
    size = (long)lseek(fd, 0, SEEK_END);
    lseek(fd, 0, SEEK_SET);
    if (size < 0) { close(fd); return 0; }
    if ((size_t)size > most) {
        if (!cut) { close(fd); return 0; }
        size = (long)most;
        *cut = 1;
    }
    d = malloc((size_t)size + 1);
    while (d && got < size) {
        long r = (long)read(fd, d + got, (size_t)(size - got));
        if (r <= 0) break;
        got += r;
    }
    close(fd);
    if (!d) return 0;
    d[got] = 0;
    *n = (size_t)got;
    return d;
}

static int more_bytes(unsigned char c) { return c < 0x80 ? 0 : c >= 0xF0 && c < 0xF5 ? 3 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xC2 && c < 0xE0 ? 1 : -1; }
/* a whole UTF-8 character at i? -> its bytes, 0 = no */
static int utf8_at(const unsigned char *d, size_t n, size_t i) {
    int more = more_bytes(d[i]), j = 0;
    while (more > 0 && j < more && i + (size_t)j + 1 < n && (d[i + (size_t)j + 1] & 0xC0) == 0x80) j++;
    return more >= 0 && j == more ? more + 1 : 0;
}

char *c_text_decode(const void *data, size_t n, size_t *out_n, int *code) {
    const unsigned char *d = data;
    char *out;
    size_t k = 0, i = 0;
    *code = C_ENC_UTF8;
    if (n > (size_t)1 << 30) return 0;
    if (n >= 2 && ((d[0] == 0xFF && d[1] == 0xFE) || (d[0] == 0xFE && d[1] == 0xFF))) {
        int big = d[0] == 0xFE;
        *code = big ? C_ENC_UTF16BE : C_ENC_UTF16LE;
        if (!(out = malloc(n / 2 * 3 + 4))) return 0;
        for (i = 2; i + 1 < n; i += 2) {
            int c = big ? d[i] << 8 | d[i + 1] : d[i + 1] << 8 | d[i];
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
                int c2 = big ? d[i + 2] << 8 | d[i + 3] : d[i + 3] << 8 | d[i + 2];
                if (c2 >= 0xDC00 && c2 < 0xE000) { c = 0x10000 + ((c & 0x3FF) << 10) + (c2 & 0x3FF); i += 2; }
            }
            k += (size_t)c_utf8_encode(out + k, c ? c : 0xFFFD);
        }
    } else {
        int latin = 0;
        if (!(out = malloc(n * 2 + 4))) return 0;
        if (n >= 3 && !memcmp(d, "\xEF\xBB\xBF", 3)) { i = 3; *code = C_ENC_UTF8_BOM; }
        for (size_t j = i; j < n; j += (size_t)utf8_at(d, n, j)) if (!utf8_at(d, n, j)) { latin = 1; break; }
        if (latin && *code == C_ENC_UTF8) *code = C_ENC_LATIN1;         /* old text: each byte is a letter */
        while (i < n) {
            int len = *code == C_ENC_LATIN1 ? 0 : utf8_at(d, n, i);
            if (len) { memcpy(out + k, d + i, (size_t)len); k += (size_t)len; i += (size_t)len; }
            else k += (size_t)c_utf8_encode(out + k, d[i++]);
            if (!out[k - 1]) out[k - 1] = ' ';
        }
    }
    out[k] = 0;
    *out_n = k;
    return out;
}

char *c_text_encode(const char *t, size_t n, int code, int crlf, size_t *out_n) {
    size_t lines = 0, k = 0;
    char *out;
    const char *p = t, *end = t + n;
    for (size_t i = 0; i < n; i++) lines += t[i] == '\n';
    out = malloc((n + lines) * 2 + 8);
    if (!out) return 0;
    if (code == C_ENC_UTF8_BOM) { memcpy(out, "\xEF\xBB\xBF", 3); k = 3; }
    if (code == C_ENC_UTF16LE) { memcpy(out, "\xFF\xFE", 2); k = 2; }
    if (code == C_ENC_UTF16BE) { memcpy(out, "\xFE\xFF", 2); k = 2; }
    while (p < end) {
        const char *was = p;
        int cr = *p == '\n' && crlf, c, u[3], m = 0;
        if (code <= C_ENC_UTF8_BOM) { if (cr) out[k++] = '\r'; out[k++] = *p++; continue; }
        c = c_utf8_decode(&p);
        if (p > end || p == was) p = end;
        if (cr) u[m++] = '\r';
        if (c >= 0x10000) { u[m++] = 0xD800 + ((c - 0x10000) >> 10); u[m++] = 0xDC00 + ((c - 0x10000) & 0x3FF); }
        else u[m++] = c;
        for (int i = 0; i < m; i++) {
            if (code == C_ENC_LATIN1) { if (u[i] > 255) { free(out); return 0; } out[k++] = (char)u[i]; }
            else if (code == C_ENC_UTF16LE) { out[k++] = (char)u[i]; out[k++] = (char)(u[i] >> 8); }
            else { out[k++] = (char)(u[i] >> 8); out[k++] = (char)u[i]; }
        }
    }
    *out_n = k;
    return out;
}

char *c_text_to_utf8(const void *data, size_t n, size_t *out_n) {
    int code;
    return c_text_decode(data, n, out_n, &code);
}
