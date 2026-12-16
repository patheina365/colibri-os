/* pwd -- the folder you are in */
#include "common.h"

int main(int argc, char **argv) {
    char p[256];
    cmd_start(argc, argv);
    printf("%s\n", getcwd(p, sizeof(p)) ? p : "/");
    return 0;
}
