/* whoami -- who is signed in */
#include "common.h"

int main(int argc, char **argv) {
    char name[40];
    cmd_start(argc, argv);
    if (c_whoami(name, sizeof(name)) < 0) { printf("colibri\n"); return 0; }   /* no accounts yet */
    printf("%s\n", name);
    return 0;
}
