/* ip -- the network connection: address, router, name server
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_ip(void) {
    CNetInfo n;
    static const char *st[] = { "no network card with a driver", "no cable (or the other end is off)",
                                "asking the router for an address ...", "connected" };
    c_net_info(&n);
    out(COL_YELLOW, "Network: %s", st[n.state & 3]);
    if (!n.state) { out(COL_DIM, "(the setup and 'gpu' style details: see the kernel log)"); return; }
    out(COL_TEXT, "  card      %s", n.card);
    out(COL_TEXT, "  MAC       %02x:%02x:%02x:%02x:%02x:%02x", n.mac[0], n.mac[1], n.mac[2], n.mac[3], n.mac[4], n.mac[5]);
    if (n.state == 3) {
        out(COL_TEXT, "  address   %s", c_ip_text(n.ip));
        out(COL_TEXT, "  mask      %s", c_ip_text(n.mask));
        out(COL_TEXT, "  router    %s", c_ip_text(n.gateway));
        out(COL_TEXT, "  DNS       %s", c_ip_text(n.dns));
    }
    out(COL_DIM, "  packets   %llu in, %llu out", n.rx, n.tx);
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_ip();
    return out_failed;
}
