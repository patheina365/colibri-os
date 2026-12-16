/* sleep SECONDS -- wait (0.5 works too) */
#include "common.h"
int main(int argc, char **argv) {
    double s;
    cmd_start(argc, argv);
    if (argc < 2 || (s = atof(argv[1])) < 0) { fail("how long? e.g. sleep 2"); return 2; }
    usleep((unsigned)(s * 1000000));
    return 0;
}
