/* hardware -- the device manager: every part of the PC and its driver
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

static void b_hardware(void) {
        static CHwDevice list[64];
        static const char *state[] = {"", "runs", "partly", "ready", "PROBLEM", "blocked", "no driver", "-"};
        static const char *kinds[] = {"", "graphics", "network", "wifi", "usb", "input", "disk", "sound", "bluetooth", "camera", "other", "system"};
        int n = c_hardware(list, 64), all = argc_ > 1 && !strcmp(argv_[1], "all"), hidden = 0;
        if (n <= 0) { out(COL_ERROR, "hardware: the device manager did not answer"); return; }
        out(COL_YELLOW, "%-10s %-10s %-34s %s", "kind", "state", "device", "driver");
        for (int i = 0; i < n; i++) {
            CHwDevice *d = &list[i];
            if (d->kind == C_HW_SYSTEM && !all) { hidden++; continue; }
            out(d->state == C_HW_WORKS ? COL_GREEN : d->state == C_HW_NO_DRIVER || d->state == C_HW_NOT_NEEDED ? COL_TEXT : COL_YELLOW,
                "%-10s %-10s %-34.34s %s", d->kind > 0 && d->kind < 12 ? kinds[d->kind] : "?",
                d->state > 0 && d->state < 8 ? state[d->state] : "?", d->name, d->driver);
        }
        if (hidden) out(COL_TEXT, "(%d mainboard parts that need no driver -- hardware all shows them)", hidden);
        show_sensors();
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_hardware();
    return out_failed;
}
