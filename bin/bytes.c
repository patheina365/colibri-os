/* bytes file [from] [how many] -- the raw bytes of a file: where, 16 bytes in hex, the same as text.
   (Preview shows what a file means; this shows what is really in it.) Without "how many": 4096 bytes,
   "all" for the whole file. "from" may be 0x... */
#include "common.h"

int main(int argc, char **argv) {
    FILE *f;
    unsigned char b[16];
    unsigned long long at = 0, left = 4096, size;
    int all = 0;
    struct stat st;
    cmd_start(argc, argv);
    if (argc < 2) { fail(c_tr("which file? bytes file [from] [how many | all]")); return 1; }
    if (argc > 2) at = strtoull(argv[2], 0, 0);
    if (argc > 3) { if (!strcmp(argv[3], "all")) all = 1; else left = strtoull(argv[3], 0, 0); }
    if (!(f = fopen(argv[1], "rb"))) { fail_missing(argv[1]); return 1; }
    size = stat(argv[1], &st) == 0 ? (unsigned long long)st.st_size : 0;
    if (at && fseek(f, (long)at, SEEK_SET) != 0) { fail(c_tr("%s: cannot go to %llu"), argv[1], at); fclose(f); return 1; }
    while (all || left) {
        size_t want = all || left >= 16 ? 16 : (size_t)left, got = fread(b, 1, want, f);
        if (!got) break;
        printf("%08llx  ", at);
        for (size_t i = 0; i < 16; i++) {
            if (i < got) printf("%02x ", b[i]); else printf("   ");
            if (i == 7) printf(" ");
        }
        printf(" ");
        for (size_t i = 0; i < got; i++) putchar(b[i] >= 32 && b[i] < 127 ? b[i] : '.');
        printf("\n");
        at += got;
        if (!all) left -= got;
    }
    if (!all && at < size) printf(c_tr("... %llu more bytes (bytes %s %llu shows the next ones, \"all\" the whole file)\n"), size - at, argv[1], at);
    fclose(f);
    return 0;
}
