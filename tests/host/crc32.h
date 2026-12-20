/* The zip/PNG checksum for the host tests (the SDK's own c_crc32 lives with the drawing code, which the
   tests do not build): one copy, for every test that needs it. */
#pragma once
#include <stdint.h>
#include <stddef.h>
uint32_t c_crc32(const void *data, size_t len) {
    const unsigned char *p = data;
    uint32_t c = ~0u;
    while (len--) { c ^= *p++; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320 & -(c & 1)); }
    return ~c;
}
