/* USB audio playback descriptors and the conversion from the kernel mixer.
   clang -I tests/host tests/host/usb_audio_test.c -o /tmp/usb_audio_test && /tmp/usb_audio_test */
#include "check.h"
#include <stdint.h>
typedef uint8_t u8;
typedef int16_t i16;
#include "../../kernel/usb_audio.h"

int main(void) {
    CHECKS_START();
    UaFormat f;
    u8 one[] = {
        9,4,0,0,0,1,1,0,0, 9,4,1,0,0,1,2,0,0,
        9,4,1,1,1,1,2,0,0, 7,0x24,1,1,1,1,0,
        11,0x24,2,1,2,2,16,1,0x80,0xbb,0,
        9,5,1,9,192,0,1,0,0, 7,0x25,1,1,0,0,0,
        9,4,2,0,1,3,0,0,0, 7,5,0x82,3,8,0,8
    };
    must("UAC1 playback on composite device", ua_find(one, sizeof(one), 1, &f));
    must("stereo at 48 kHz, rate control", f.rate == 48000 && f.channels == 2 && f.rate_control && f.interval == 3);
    must("correct alternate setting", f.iface == 1 && f.alt == 1 && f.addr == 1 && !f.feedback);
    must("low speed unsupported", !ua_find(one, sizeof(one), 2, &f));
    one[47] = 0x81;
    must("microphone only", !ua_find(one, sizeof(one), 1, &f));
    one[47] = 1;
    one[48] = 5;
    must("no implicit feedback", !ua_find(one, sizeof(one), 1, &f));
    one[48] = 9;
    one[49] = 180;
    must("short endpoint", !ua_find(one, sizeof(one), 1, &f));
    one[42] = 0x44; one[43] = 0xac;
    must("44.1 kHz only", ua_find(one, sizeof(one), 1, &f) && f.rate == 44100);
    one[41] = 2;
    must("truncated rate table", !ua_find(one, sizeof(one), 1, &f));
    one[41] = 1;
    one[45] = 0;
    must("zero length descriptor", !ua_find(one, sizeof(one), 1, &f));
    u8 two[] = {
        9,4,3,0,0,1,1,0x20,0, 8,0x24,10,7,1,1,0,0,
        17,0x24,2,9,1,1,0,7,2,3,0,0,0,0,0,0,0,
        9,4,4,2,2,1,2,0x20,0,
        16,0x24,1,9,0,1,1,0,0,0,2,3,0,0,0,0,
        6,0x24,2,1,3,24, 7,5,3,5,42,0,1, 7,5,0x84,0x11,4,0,4
    };
    must("UAC2 high speed", ua_find(two, sizeof(two), 3, &f));
    must("direct clock", f.clock == 7 && f.control == 3 && f.protocol == 0x20);
    must("24 bit, feedback", f.bits == 24 && f.bytes == 3 && f.feedback == 0x84 && f.fb_interval == 3);
    int partial = 0;
    for (int i = 0; i < (int)sizeof(two); i++) partial |= ua_find(two, i, 3, &f);
    must("all incomplete prefixes rejected", !partial);
    two[24] = 8;
    must("unknown clock", !ua_find(two, sizeof(two), 3, &f));
    unsigned phase = 0;
    u8 buf[512];
    i16 mix[128] = {0x1234, -2};
    f.rate = 48000;
    must("24-bit stereo", ua_pack(&f, buf, mix, 1, &phase) == 6 && !memcmp(buf, "\0\x34\x12\0\xfe\xff", 6));
    f.channels = 1; f.bytes = 2;
    must("mono downmix", ua_pack(&f, buf, mix, 1, &phase) == 2 && ua_le(buf, 2) == 2329);
    f.rate = 44100;
    int total = 0;
    for (int i = 0; i < 10; i++) {
        int n = i == 9 ? 45 : 44;
        total += (phase + n * 48000u) / f.rate;
        ua_pack(&f, buf, mix, n, &phase);
    }
    must("441 output frames consume exactly 480 mixer frames", total == 480 && !phase);
    return checks_done();
}
