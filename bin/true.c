/* true -- does nothing, went fine (false: went wrong). For scripts: a && b */
#include "common.h"
int main(int argc, char **argv) { cmd_start(argc, argv); return !strcmp(prog, "false"); }
