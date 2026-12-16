/* echo [-n] words ... -- write the words */
#include "common.h"

int main(int argc, char **argv) {
    int i = 1, nl = 1;
    cmd_start(argc, argv);
    if (argc > 1 && !strcmp(argv[1], "-n")) { nl = 0; i = 2; }
    for (int k = i; k < argc; k++) printf("%s%s", k > i ? " " : "", argv[k]);
    if (nl) printf("\n");
    return 0;
}
