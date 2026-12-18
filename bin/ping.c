/* ping -- does a computer answer, and how fast
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_ping(void) {
    unsigned ip;
    int ok = 0, total = 0, n = 4, most = 0, least = 0;
    const char *host = 0;
    for (int i = 1; i < argc_; i++) {
        if (!strcmp(argv_[i], "-c") && i + 1 < argc_) n = atoi(argv_[++i]);
        else host = argv_[i];
    }
    if (n < 1) n = 1;
    if (n > 1000) n = 1000;
    if (!host) { out(COL_ERROR, "ping: which computer? e.g. ping google.com   (ping -c 10 router: 10 times)"); return; }
    if (!strcmp(host, "router")) {                      /* "ping router": the own router, whatever its address */
        CNetInfo ni;
        if (c_net_info(&ni) < 0 || ni.state != 3 || !ni.gateway) { out(COL_ERROR, "ping: no router known (ip shows why)"); return; }
        ip = ni.gateway;
    } else if (!net_resolve(host, &ip)) return;
    out(COL_TEXT, "PING %s (%s)", host, c_ip_text(ip));
    for (int i = 0; i < n; i++) {
        int ms;
        unsigned long long t0 = c_millis();
        fflush(stdout);
        ms = c_ping(ip, 2000);
        if (ms >= 0) {
            out(COL_TEXT, "answer from %s: time %d ms", c_ip_text(ip), ms);
            if (!ok || ms > most) most = ms;
            if (!ok || ms < least) least = ms;
            ok++;
            total += ms;
        }
        else out(COL_ERROR, "no answer (seq %d)", i + 1);
        while (i < n - 1 && c_millis() - t0 < 1000) usleep(20000);
    }
    if (ok) out(ok == n ? COL_GREEN : COL_YELLOW, "%d of %d answered (%d %% lost), %d ms on average (%d to %d)", ok, n, (n - ok) * 100 / n, total / ok, least, most);
    else out(COL_ERROR, "no answers (some servers ignore ping)");
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_ping();
    return out_failed;
}
