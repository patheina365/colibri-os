#pragma once

/* FAT long names and UEFI use UTF-16. Keep names distinct: never truncate
   a character or turn an unrepresentable name into another file's name.
   The result is a byte count (without the terminating zero), or -1. */
static int fat_name_utf8(char *out, int room, const u16 *name, int units) {
    int n = 0;
    for (int i = 0; i < units && name[i] && name[i] != 0xFFFF; i++) {
        u32 c = name[i];
        if (c >= 0xD800 && c <= 0xDBFF) {
            if (++i >= units || name[i] < 0xDC00 || name[i] > 0xDFFF) return -1;
            c = 0x10000 + ((c - 0xD800) << 10) + (name[i] - 0xDC00);
        } else if (c >= 0xDC00 && c <= 0xDFFF) return -1;
        int bytes = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
        if (n + bytes >= room) return -1;
        if (bytes == 1) out[n++] = (char)c;
        else {
            if (bytes == 4) out[n++] = (char)(0xF0 | (c >> 18));
            if (bytes >= 3) out[n++] = (char)((bytes == 3 ? 0xE0 : 0x80) | ((c >> 12) & 63));
            out[n++] = (char)((bytes == 2 ? 0xC0 : 0x80) | ((c >> 6) & 63));
            out[n++] = (char)(0x80 | (c & 63));
        }
    }
    if (room <= n) return -1;
    out[n] = 0;
    return n;
}

/* Return the number of UTF-16 units, without padding or terminator. */
static int fat_name_utf16(const char *s, u16 *out, int max) {
    const u8 *p = (const u8 *)s;
    int n = 0;
    while (*p) {
        u32 c = *p++;
        if (c >= 0x80) {
            if (c < 0xC2 || c > 0xF4) return -1;
            int extra = c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
            c &= 0x3F >> extra;
            for (int j = 0; j < extra; j++) {
                if ((*p & 0xC0) != 0x80) return -1;
                c = (c << 6) | (*p++ & 63);
            }
            if ((extra == 2 && c < 0x800) || (extra == 3 && c < 0x10000) ||
                (c >= 0xD800 && c <= 0xDFFF) || c == 0xFFFF || c > 0x10FFFF) return -1;
        }
        if (n >= max) return -1;
        if (c >= 0x10000) {
            if (n + 1 >= max) return -1;
            c -= 0x10000;
            out[n++] = (u16)(0xD800 + (c >> 10));
            c = 0xDC00 + (c & 1023);
        }
        out[n++] = (u16)c;
    }
    return n;
}
