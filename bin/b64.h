/* base64 -- for keys written as text (control channel, SSH). Shared by every program that needs it;
   also builds on the Mac (tools: ctl). */
#pragma once
#include <stdint.h>
#include <string.h>

static const char b64_letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* out needs 4 * ((n + 2) / 3) + 1 bytes */
static void b64_encode(const uint8_t *in, int n, char *out) {
    int o = 0;
    for (int i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = b64_letters[v >> 18 & 63]; out[o++] = b64_letters[v >> 12 & 63];
        out[o++] = i + 1 < n ? b64_letters[v >> 6 & 63] : '=';
        out[o++] = i + 2 < n ? b64_letters[v & 63] : '=';
    }
    out[o] = 0;
}

/* -> how many bytes (at most max), or -1 (not base64, or too long). Stops at '=', a space or the end. */
static int b64_decode(const char *in, uint8_t *out, int max) {
    int got = 0, bits = 0;
    uint32_t acc = 0;
    for (; *in && *in != '=' && *in != ' ' && *in != '\n' && *in != '\r' && *in != '\t'; in++) {
        const char *p = strchr(b64_letters, *in);
        if (!p) return -1;
        acc = acc << 6 | (uint32_t)(p - b64_letters); bits += 6;
        if (bits >= 8) { bits -= 8; if (got >= max) return -1; out[got++] = (uint8_t)(acc >> bits); }
    }
    return got;
}
