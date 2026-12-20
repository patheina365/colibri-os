/* Small things the kernel and the programs both need, written once: numbers stored as bytes (files, network
   packets, pictures), one UTF-8 character, and the soft edge of a circle. Plain C types only: the kernel
   (kernel/kernel.h) and the SDK (colibri.h) include it. */
#pragma once

/* little end first (Intel, zip, BMP, WAV ...) and big end first (network, PNG, MP4 ...) */
static inline unsigned c_le16(const void *v) { const unsigned char *p = v; return p[0] | (unsigned)p[1] << 8; }
static inline unsigned c_le32(const void *v) { const unsigned char *p = v; return p[0] | (unsigned)p[1] << 8 | (unsigned)p[2] << 16 | (unsigned)p[3] << 24; }
static inline unsigned long long c_le64(const void *v) { const unsigned char *p = v; return c_le32(p) | (unsigned long long)c_le32(p + 4) << 32; }
static inline unsigned c_be16(const void *v) { const unsigned char *p = v; return (unsigned)p[0] << 8 | p[1]; }
static inline unsigned c_be32(const void *v) { const unsigned char *p = v; return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; }
static inline unsigned long long c_be64(const void *v) { const unsigned char *p = v; return (unsigned long long)c_be32(p) << 32 | c_be32(p + 4); }

/* one character of UTF-8 text (1 to 4 bytes); *s moves past it. A broken sequence gives its first byte. */
static inline int c_utf8_step(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    int c = *p++;
    if (c >= 0xF0 && p[0] && p[1] && p[2]) { c = ((c & 7) << 18) | ((p[0] & 63) << 12) | ((p[1] & 63) << 6) | (p[2] & 63); p += 3; }
    else if (c >= 0xE0 && p[0] && p[1]) { c = ((c & 15) << 12) | ((p[0] & 63) << 6) | (p[1] & 63); p += 2; }
    else if (c >= 0xC0 && p[0]) { c = ((c & 31) << 6) | (p[0] & 63); p += 1; }
    *s = (const char *)p;
    return c;
}

/* the whole square root of n, without floating point */
static inline unsigned c_isqrt64(unsigned long long n) {
    unsigned long long r = 0, b = 1ull << 62;
    while (b > n) b >>= 2;
    while (b) {
        if (n >= r + b) { n -= r + b; r = (r >> 1) + b; }
        else r >>= 1;
        b >>= 2;
    }
    return (unsigned)r;
}

/* how much of the pixel (px, py) a circle around (cx, cy) with radius r covers: 0 (none) .. 256 (all) */
static inline int c_circle_coverage(int px, int py, int cx, int cy, int r) {
    long long dx = (long long)px * 256 + 128 - (long long)cx * 256, dy = (long long)py * 256 + 128 - (long long)cy * 256;
    long long d = (long long)r * 256 - c_isqrt64((unsigned long long)(dx * dx + dy * dy)) + 128;
    return d <= 0 ? 0 : d >= 256 ? 256 : (int)d;
}
