/* wifi -- the WiFi: state, networks, joining, the counters for finding faults
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static char wifi_name[40];              /* the network "wifi connect" asks the password for */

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

static void wifi_show_networks(int wait_ms) {
    static char text[8192];
    uint64_t t0 = c_millis();
    int n = 0;
    do {
        usleep(400000);
        n = c_wifi(2, text, sizeof(text));
    } while (n <= 0 && c_millis() - t0 < (uint64_t)wait_ms);
    if (n <= 0) { out(COL_YELLOW, "  no networks found (yet) -- try \"wifi list\" in a few seconds"); return; }
    out(COL_DIM, "  signal  name                              lock      channel");
    out_lines(text);
    out(COL_DIM, "wifi connect NAME: join one (names with spaces in \"quotes\")");
}

static void wifi_password_entered(const char *pw) {
    static char text[1024];
    uint64_t t0;
    snprintf(text, sizeof(text), "%s\n%s", wifi_name, pw);
    if (c_wifi(3, text, sizeof(text)) < 0) { out(COL_ERROR, "wifi: failed"); return; }
    out_lines(text);
    if (!strstr(text, "Connecting")) return;
    fflush(stdout);
    t0 = c_millis();                                 /* wait for it (up to 20 s) */
    while (c_millis() - t0 < 20000) {
        CNetInfo ni;
        usleep(500000);
        c_wifi(0, text, sizeof(text));
        if (strstr(text, "WiFi: connected")) {
            out(COL_GREEN, "Connected to %s.", wifi_name);
            fflush(stdout);
            t0 = c_millis();
            while (c_millis() - t0 < 10000 && (c_net_info(&ni), ni.state != 3)) usleep(300000);
            if (ni.state == 3) out(COL_GREEN, "Internet address %s -- try: ping google.com", c_ip_text(ni.ip));
            else out(COL_YELLOW, "No address from the router yet -- \"ip\" shows it later.");
            return;
        }
    }
    out(COL_ERROR, "Not connected after 20 s (wrong password? \"wifi\" shows the state).");
}

static void b_wifi(void) {
    static char text[8192];
    const char *what = argc_ > 1 ? argv_[1] : "";
    int n;
    if (!*what) {
        if (c_wifi(0, text, sizeof(text)) < 0) { out(COL_ERROR, "wifi: failed"); return; }
        out_lines(text);
        out(COL_DIM, "wifi scan   wifi list   wifi connect NAME   wifi off");
    } else if (!strcmp(what, "scan")) {
        out(COL_DIM, "Switching the WiFi card on and looking for networks ...");
        fflush(stdout);
        n = c_wifi(1, text, sizeof(text));
        if (n < 0) { out(COL_ERROR, "wifi: failed (%d)", n); return; }
        {
            int ok = !strstr(text, "did not") && !strstr(text, "No WiFi") && !strstr(text, "crashed");
            out_lines(text);                            /* (cuts text into lines: decide before) */
            fflush(stdout);
            if (ok) wifi_show_networks(10000);
        }
    } else if (!strcmp(what, "list")) {
        wifi_show_networks(0);
    } else if (!strcmp(what, "connect") || !strcmp(what, "join")) {
        if (argc_ < 3) { out(COL_TEXT, "wifi connect NAME -- \"wifi scan\" shows the names"); return; }
        snprintf(wifi_name, sizeof(wifi_name), "%s", argv_[2]);
        for (int i = 3; i < argc_; i++) {             /* a name with spaces, typed without quotes */
            size_t l = strlen(wifi_name);
            snprintf(wifi_name + l, sizeof(wifi_name) - l, " %s", argv_[i]);
        }
        {
            char pw[130], q[96];
            out(COL_DIM, "Leave the password empty for an open network.");
            snprintf(q, sizeof(q), "WiFi password for %s: ", wifi_name);
            if (read_secret(q, pw, sizeof(pw)) == 0) wifi_password_entered(pw);
            memset(pw, 0, sizeof(pw));
        }
    } else if (!strcmp(what, "test")) {                 /* (for testing: the driver without a card) */
        c_wifi(5, text, sizeof(text));
        out_lines(text);
    } else if (!strcmp(what, "debug")) {                /* counters: where packets get lost */
        c_wifi(10, text, sizeof(text));
        out_lines(text);
    } else if (!strcmp(what, "crashtest")) {            /* (for testing: the safety net for driver crashes) */
        c_wifi(6, text, sizeof(text));
        out_lines(text);
    } else if (!strcmp(what, "off") || !strcmp(what, "disconnect")) {
        c_wifi(4, text, sizeof(text));
        out_lines(text);
    } else out(COL_TEXT, "wifi, wifi scan, wifi list, wifi connect NAME, wifi off");
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_wifi();
    return out_failed;
}
