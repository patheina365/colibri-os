/* Colibri's file reader -- MD5, RC4, SHA-2 and AES, as the PDF format uses them (pdf.c). Many PDF files
   are encrypted with an empty password (one may read, but not print ...): they need this to
   be read at all. */
#include <string.h>
#include <stdlib.h>
#include "crypt.h"

/* --- MD5 --- */
void crypt_md5(const void *data, size_t n, unsigned char out[16]) {
    static const unsigned char turn[16] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};
    static uint32_t k[64];
    uint32_t h[4] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476};
    const unsigned char *d = data;
    size_t whole = (n + 8) / 64 + 1;
    if (!k[0]) {                                            /* |sin(i)| * 2^32, worked out exactly enough with a series */
        for (int i = 0; i < 64; i++) {
            double x = i + 1, s, t;
            while (x > 3.14159265358979323846) x -= 3.14159265358979323846;          /* the sign does not count */
            s = t = x;
            for (int j = 1; j < 16; j++) { t *= -x * x / ((2 * j) * (2 * j + 1)); s += t; }
            k[i] = (uint32_t)((s < 0 ? -s : s) * 4294967296.0);
        }
    }
    for (size_t b = 0; b < whole; b++) {
        unsigned char m[64];
        uint32_t w[16], a = h[0], c1 = h[1], c = h[2], e = h[3];
        for (int i = 0; i < 64; i++) { size_t p = b * 64 + (size_t)i; m[i] = p < n ? d[p] : p == n ? 0x80 : 0; }
        if (b == whole - 1) for (int i = 0; i < 8; i++) m[56 + i] = (unsigned char)((uint64_t)n * 8 >> (8 * i));
        for (int i = 0; i < 16; i++) w[i] = m[4 * i] | (uint32_t)m[4 * i + 1] << 8 | (uint32_t)m[4 * i + 2] << 16 | (uint32_t)m[4 * i + 3] << 24;
        for (int i = 0; i < 64; i++) {
            uint32_t f, t;
            int g, r = turn[i / 16 * 4 + i % 4];
            if (i < 16) { f = (c1 & c) | (~c1 & e); g = i; }
            else if (i < 32) { f = (e & c1) | (~e & c); g = (5 * i + 1) % 16; }
            else if (i < 48) { f = c1 ^ c ^ e; g = (3 * i + 5) % 16; }
            else { f = c ^ (c1 | ~e); g = 7 * i % 16; }
            t = e; e = c; c = c1;
            f += a + k[i] + w[g];
            c1 += f << r | f >> (32 - r);
            a = t;
        }
        h[0] += a; h[1] += c1; h[2] += c; h[3] += e;
    }
    for (int i = 0; i < 16; i++) out[i] = (unsigned char)(h[i / 4] >> (8 * (i % 4)));
}

/* --- RC4 --- */
void crypt_rc4(const unsigned char *key, int key_n, unsigned char *data, size_t n) {
    unsigned char s[256], t;
    int i, j = 0;
    if (key_n < 1) return;
    for (i = 0; i < 256; i++) s[i] = (unsigned char)i;
    for (i = 0; i < 256; i++) { j = (j + s[i] + key[i % key_n]) & 255; t = s[i]; s[i] = s[j]; s[j] = t; }
    i = j = 0;
    for (size_t p = 0; p < n; p++) {
        i = (i + 1) & 255;
        j = (j + s[i]) & 255;
        t = s[i]; s[i] = s[j]; s[j] = t;
        data[p] ^= s[(s[i] + s[j]) & 255];
    }
}

/* --- SHA-256, -384, -512: the constants are the fractions of roots of the first primes --- */
static uint64_t root(int prime, int cube) {                 /* the first 64 bits behind the point of its square or cube root */
    uint64_t whole = 0, bits = 0;
    while (cube ? (whole + 1) * (whole + 1) * (whole + 1) <= (uint64_t)prime : (whole + 1) * (whole + 1) <= (uint64_t)prime) whole++;
    /* x = whole + bits / 2^64; found bit by bit with big numbers: x^2 (or x^3) <= prime */
    for (int b = 63; b >= 0; b--) {
        uint64_t t = bits | 1ull << b;
        unsigned __int128 x = (unsigned __int128)whole << 64 | t;               /* 68 bits at most */
        uint32_t a[3] = {(uint32_t)x, (uint32_t)(x >> 32), (uint32_t)(x >> 64)}, r[9] = {1}, s[9];
        int n = 1, fits;
        for (int k = 0; k < (cube ? 3 : 2); k++) {
            memset(s, 0, sizeof(s));
            for (int i = 0; i < n; i++) {
                uint64_t carry = 0;
                for (int j = 0; j < 3; j++) { carry += (uint64_t)r[i] * a[j] + s[i + j]; s[i + j] = (uint32_t)carry; carry >>= 32; }
                for (int j = i + 3; carry && j < 9; j++) { carry += s[j]; s[j] = (uint32_t)carry; carry >>= 32; }
            }
            memcpy(r, s, sizeof(r));
            n = n + 3 > 9 ? 9 : n + 3;
        }
        fits = cube ? (r[7] == 0 && r[8] == 0 && r[6] < (uint32_t)prime) : (r[5] == 0 && r[4] < (uint32_t)prime);
        if (fits) bits = t;
    }
    return bits;
}
static uint64_t sha_k[80], sha_h[16];                       /* sha_h: square roots of the first 16 primes */
static void sha_start(void) {
    int p = 2, n = 0;
    if (sha_k[0]) return;
    for (; n < 80; p++) {
        int prime = 1;
        for (int q = 2; q * q <= p; q++) if (p % q == 0) prime = 0;
        if (!prime) continue;
        if (n < 16) sha_h[n] = root(p, 0);
        sha_k[n++] = root(p, 1);
    }
}
#define ROR(x, n, w) ((x) >> (n) | (x) << ((w) - (n)))
void crypt_sha2(int bits, const void *data, size_t n, unsigned char *out) {
    const unsigned char *d = data;
    int big = bits > 256, block = big ? 128 : 64, rounds = big ? 80 : 64, word = big ? 8 : 4, len = big ? 16 : 8;
    uint64_t h[8];
    size_t whole = (n + (size_t)len) / (size_t)block + 1;
    sha_start();
    for (int i = 0; i < 8; i++) h[i] = big ? sha_h[bits == 384 ? 8 + i : i] : sha_h[i] >> 32;
    for (size_t b = 0; b < whole; b++) {
        uint64_t w[80], v[8];
        for (int i = 0; i < 16; i++) {
            w[i] = 0;
            for (int j = 0; j < word; j++) {
                size_t p = b * (size_t)block + (size_t)(i * word + j);
                unsigned c = p < n ? d[p] : p == n ? 0x80 : 0;
                if (b == whole - 1 && i * word + j >= block - 8) c = (unsigned)((uint64_t)n * 8 >> (8 * (block - 1 - i * word - j)) & 255);
                w[i] = w[i] << 8 | c;
            }
        }
        memcpy(v, h, sizeof(v));
        for (int i = 0; i < rounds; i++) {
            uint64_t s0, s1, t1, t2;
            if (big) {
                if (i >= 16) {
                    s0 = ROR(w[i - 15], 1, 64) ^ ROR(w[i - 15], 8, 64) ^ w[i - 15] >> 7;
                    s1 = ROR(w[i - 2], 19, 64) ^ ROR(w[i - 2], 61, 64) ^ w[i - 2] >> 6;
                    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
                }
                s1 = ROR(v[4], 14, 64) ^ ROR(v[4], 18, 64) ^ ROR(v[4], 41, 64);
                s0 = ROR(v[0], 28, 64) ^ ROR(v[0], 34, 64) ^ ROR(v[0], 39, 64);
                t1 = v[7] + s1 + ((v[4] & v[5]) ^ (~v[4] & v[6])) + sha_k[i] + w[i];
                t2 = s0 + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            } else {
                uint32_t x, y, e = (uint32_t)v[4], a = (uint32_t)v[0];
                if (i >= 16) {
                    x = (uint32_t)w[i - 15]; y = (uint32_t)w[i - 2];
                    w[i] = (uint32_t)(w[i - 16] + (ROR(x, 7, 32) ^ ROR(x, 18, 32) ^ x >> 3) + w[i - 7] + (ROR(y, 17, 32) ^ ROR(y, 19, 32) ^ y >> 10));
                }
                t1 = v[7] + (ROR(e, 6, 32) ^ ROR(e, 11, 32) ^ ROR(e, 25, 32)) + ((v[4] & v[5]) ^ (~v[4] & v[6] & 0xFFFFFFFF)) + (sha_k[i] >> 32) + w[i];
                t2 = (uint64_t)(ROR(a, 2, 32) ^ ROR(a, 13, 32) ^ ROR(a, 22, 32)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
                t1 &= 0xFFFFFFFF;
            }
            v[7] = v[6]; v[6] = v[5]; v[5] = v[4]; v[4] = v[3] + t1; v[3] = v[2]; v[2] = v[1]; v[1] = v[0]; v[0] = t1 + t2;
            if (!big) { v[4] &= 0xFFFFFFFF; v[0] &= 0xFFFFFFFF; }
        }
        for (int i = 0; i < 8; i++) { h[i] += v[i]; if (!big) h[i] &= 0xFFFFFFFF; }
    }
    for (int i = 0; i < bits / 8; i++) out[i] = (unsigned char)(h[i / word] >> (8 * (word - 1 - i % word)));
}

/* --- AES (its tables are worked out once) --- */
static unsigned char box[256], unbox[256];
static unsigned char mul(unsigned char a, unsigned char b) { unsigned char r = 0; while (b) { if (b & 1) r ^= a; a = (unsigned char)(a << 1 ^ (a & 128 ? 0x1B : 0)); b >>= 1; } return r; }
static void aes_start(void) {
    if (box[0]) return;
    for (int i = 0; i < 256; i++) {
        unsigned char x = 0, r;
        if (i) for (int j = 1; j < 256; j++) if (mul((unsigned char)i, (unsigned char)j) == 1) { x = (unsigned char)j; break; }
        r = (unsigned char)(x ^ (x << 1 | x >> 7) ^ (x << 2 | x >> 6) ^ (x << 3 | x >> 5) ^ (x << 4 | x >> 4) ^ 0x63);
        box[i] = r;
        unbox[r] = (unsigned char)i;
    }
}
static int key_rounds(const unsigned char *key, int bits, unsigned char w[240]) {
    int n = bits / 32, rounds = n + 6;
    unsigned char rc = 1;
    memcpy(w, key, (size_t)n * 4);
    for (int i = n; i < 4 * (rounds + 1); i++) {
        unsigned char t[4];
        memcpy(t, w + 4 * (i - 1), 4);
        if (i % n == 0) { unsigned char x = t[0]; t[0] = box[t[1]] ^ rc; t[1] = box[t[2]]; t[2] = box[t[3]]; t[3] = box[x]; rc = mul(rc, 2); }
        else if (n > 6 && i % n == 4) for (int j = 0; j < 4; j++) t[j] = box[t[j]];
        for (int j = 0; j < 4; j++) w[4 * i + j] = w[4 * (i - n) + j] ^ t[j];
    }
    return rounds;
}
size_t crypt_aes_decrypt(const unsigned char *key, int bits, const unsigned char iv[16], unsigned char *d, size_t n, int padded) {
    static unsigned char m9[256], m11[256], m13[256], m14[256];
    unsigned char w[240], last[16], was[16];
    int rounds;
    aes_start();
    if (!m9[1]) for (int i = 0; i < 256; i++) { m9[i] = mul((unsigned char)i, 9); m11[i] = mul((unsigned char)i, 11); m13[i] = mul((unsigned char)i, 13); m14[i] = mul((unsigned char)i, 14); }
    rounds = key_rounds(key, bits, w);
    memcpy(last, iv, 16);
    n &= ~(size_t)15;
    for (size_t p = 0; p < n; p += 16) {
        unsigned char *s = d + p, t[16];
        memcpy(was, s, 16);
        for (int i = 0; i < 16; i++) s[i] ^= w[16 * rounds + i];
        for (int r = rounds - 1; r >= 0; r--) {
            for (int i = 0; i < 16; i++) t[(i + 4 * (i % 4)) % 16] = unbox[s[i]];
            for (int i = 0; i < 16; i++) t[i] ^= w[16 * r + i];
            if (r) for (int c = 0; c < 16; c += 4) {
                s[c] = m14[t[c]] ^ m11[t[c + 1]] ^ m13[t[c + 2]] ^ m9[t[c + 3]];
                s[c + 1] = m9[t[c]] ^ m14[t[c + 1]] ^ m11[t[c + 2]] ^ m13[t[c + 3]];
                s[c + 2] = m13[t[c]] ^ m9[t[c + 1]] ^ m14[t[c + 2]] ^ m11[t[c + 3]];
                s[c + 3] = m11[t[c]] ^ m13[t[c + 1]] ^ m9[t[c + 2]] ^ m14[t[c + 3]];
            } else memcpy(s, t, 16);
        }
        for (int i = 0; i < 16; i++) s[i] ^= last[i];
        memcpy(last, was, 16);
    }
    return padded && n && d[n - 1] >= 1 && d[n - 1] <= 16 ? n - d[n - 1] : n;
}
void crypt_aes_encrypt(const unsigned char *key, int bits, const unsigned char iv[16], unsigned char *d, size_t n) {
    unsigned char w[240];
    const unsigned char *last = iv;
    int rounds;
    aes_start();
    rounds = key_rounds(key, bits, w);
    for (size_t p = 0; p + 16 <= n; p += 16) {
        unsigned char *s = d + p, t[16];
        for (int i = 0; i < 16; i++) s[i] ^= last[i] ^ w[i];
        for (int r = 1; r <= rounds; r++) {
            for (int i = 0; i < 16; i++) t[i] = box[s[(i + 4 * (i % 4)) % 16]];
            if (r < rounds) for (int c = 0; c < 16; c += 4) {
                unsigned char a = t[c], b = t[c + 1], e = t[c + 2], f = t[c + 3], x = a ^ b ^ e ^ f;
                t[c] ^= x ^ mul(a ^ b, 2); t[c + 1] ^= x ^ mul(b ^ e, 2); t[c + 2] ^= x ^ mul(e ^ f, 2); t[c + 3] ^= x ^ mul(f ^ a, 2);
            }
            for (int i = 0; i < 16; i++) s[i] = t[i] ^ w[16 * r + i];
        }
        last = s;
    }
}
