/* sensors -- temperatures, fans and the battery
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void show_sensors(void) {
    CHwSensor l[8];
    int n = c_sensors(l, 8);
    if (n <= 0) { out(COL_DIM, "No sensors known on this PC yet (temperature: AMD Ryzen and Intel Core)."); return; }
    out(COL_YELLOW, "%-12s %-10s %s", "sensor", "value", "device");
    for (int i = 0; i < n; i++) {
        char v[24];
        int col = COL_GREEN;
        if (l[i].kind == C_SENSOR_TEMP) {
            snprintf(v, sizeof(v), "%d.%d C", l[i].value / 10, l[i].value % 10);
            if (l[i].hot && l[i].value >= l[i].hot) col = COL_ERROR;
            else if (l[i].hot && l[i].value >= l[i].hot - 150) col = COL_YELLOW;
        } else if (l[i].kind == C_SENSOR_BATTERY) {
            CBattery b;
            char t[100];
            snprintf(v, sizeof(v), "%d %%", l[i].value);
            if (c_battery(&b) == 0) {
                c_battery_text(&b, t, sizeof(t));
                out(b.state == C_BATTERY_DISCHARGING && b.percent <= C_BATTERY_LOW ? COL_ERROR : col, "%-12s %-10s %s  (%s)", l[i].name, v, l[i].device, t);
                continue;
            }
        } else snprintf(v, sizeof(v), "%d rpm", l[i].value);
        out(col, "%-12s %-10s %s", l[i].name, v, l[i].device);
    }
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    show_sensors();
    return out_failed;
}
