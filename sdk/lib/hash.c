/* Colibri SDK -- checksums: MD5, SHA-1, SHA-256, SHA-512 (BearSSL's, crypto/bearssl, MIT licence).
   Downloads say which file is the right one with them (Mojang: SHA-1, Modrinth: SHA-512),
   so a program can check that nothing broke or was swapped on the way. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "colibri.h"
#include "../../crypto/bearssl/inc/bearssl_hash.h"

void c_md5(const void *data, size_t len, unsigned char out[16]) {      /* (old, not for security: names, version 3 UUIDs) */
    br_md5_context c;
    br_md5_init(&c);
    br_md5_update(&c, data, len);
    br_md5_out(&c, out);
}

void c_sha1(const void *data, size_t len, unsigned char out[20]) {
    br_sha1_context c;
    br_sha1_init(&c);
    br_sha1_update(&c, data, len);
    br_sha1_out(&c, out);
}

void c_sha256(const void *data, size_t len, unsigned char out[32]) {
    br_sha256_context c;
    br_sha256_init(&c);
    br_sha256_update(&c, data, len);
    br_sha256_out(&c, out);
}

void c_sha512(const void *data, size_t len, unsigned char out[64]) {
    br_sha512_context c;
    br_sha512_init(&c);
    br_sha512_update(&c, data, len);
    br_sha512_out(&c, out);
}

void c_hex(const void *bytes, size_t n, char *out) {
    static const char digits[] = "0123456789abcdef";
    const unsigned char *b = bytes;
    for (size_t i = 0; i < n; i++) { out[2 * i] = digits[b[i] >> 4]; out[2 * i + 1] = digits[b[i] & 15]; }
    out[2 * n] = 0;
}

/* Is data the file this hex checksum names? The kind follows from its length:
   40 hex digits = SHA-1, 64 = SHA-256, 128 = SHA-512. Capitals do not matter. */
int c_hash_matches(const void *data, size_t len, const char *hex) {
    unsigned char h[64];
    char mine[129];
    size_t n = hex ? strlen(hex) : 0;
    if (n == 40) c_sha1(data, len, h);
    else if (n == 64) c_sha256(data, len, h);
    else if (n == 128) c_sha512(data, len, h);
    else return 0;
    c_hex(h, n / 2, mine);
    return !strncasecmp(mine, hex, n);
}
