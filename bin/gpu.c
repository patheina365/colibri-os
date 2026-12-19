/* gpu -- the graphics cards; sudo gpu nvidia: the Nvidia driver test
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void out_lines(char *text) {
    char *line, *end;
    for (line = text; *line; line = end + 1) {
        end = strchr(line, '\n');
        if (end) *end = 0;
        out(strstr(line, "not ") || strstr(line, "No ") || strstr(line, "stopped") ? COL_ERROR :
            strstr(line, "ready") || strstr(line, "connected --") ? COL_GREEN : COL_TEXT, "%s", line);
        if (!end) break;
    }
}

static void gpu_line(const char *line) {
    out(strstr(line, "failed") || strstr(line, "stop") || strstr(line, "crash") || strstr(line, "hang") ? COL_ERROR :
        strstr(line, "done") ? COL_GREEN : COL_TEXT, "%s", line);
}

static int gpu_on, gpu_shown;
static void gpu_step(void) {
    static char text[16384];
    int state = c_gpu(C_GPU_STATE, text, sizeof(text)), n = c_gpu(C_GPU_REPORT, text, sizeof(text));   /* (in this order: nothing is missed) */
    char *end;
    while (gpu_shown < n && (end = strchr(text + gpu_shown, '\n')) != 0) {
        *end = 0;
        gpu_line(text + gpu_shown);
        gpu_shown = (int)(end - text) + 1;
    }
    if (state == C_GPU_WORKING && n >= 0) return;
    gpu_on = 0;
    out(COL_DIM, "The whole report is also in /system/nvidia-report.txt");
}

static void b_gpu(void) {
    static const struct { const char *name; int what; } jobs[] = {
        {"", C_GPU_NVIDIA}, {"start", C_GPU_NVIDIA_START}, {"screens", C_GPU_NVIDIA_SCREENS},
        {"hangtest", C_GPU_NVIDIA_HANG}, {"crashtest", C_GPU_NVIDIA_CRASH}, {"show", C_GPU_NVIDIA_SHOW}};
    static char text[2048];
    int nvidia = argc_ > 1 && !strcmp(argv_[1], "nvidia"), what = nvidia ? -1 : C_GPU_LIST, n;
    for (int i = 0; nvidia && i < (int)(sizeof(jobs) / sizeof(jobs[0])); i++) if (!strcmp(argc_ > 2 ? argv_[2] : "", jobs[i].name)) what = jobs[i].what;
    if (what < 0) { out(COL_ERROR, "gpu nvidia: start, screens or show?"); return; }
    n = c_gpu(what, text, sizeof(text));
    if (n == -C_EPERM) { out(COL_ERROR, "gpu: the Nvidia driver test needs the password -- sudo gpu nvidia"); return; }
    if (n == -C_EBUSY) out(COL_YELLOW, "The driver is still at work. This is what it says:");
    else if (n < 0) { out(COL_ERROR, "gpu: failed (%d)", n); return; }
    if (!nvidia) {
        out_lines(text);
        out(COL_DIM, "sudo gpu nvidia: recognise the card  --  ... start: also start it  --  ... screens: list its screens  --  ... show: the picture through the card");
        return;
    }
    if (what != C_GPU_NVIDIA) out(COL_DIM, "This can take a minute. The picture may stand still for a few seconds; you can go on working here.");
    gpu_on = 1;
    gpu_shown = 0;
    gpu_step();
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_gpu();
    return out_failed;
}
