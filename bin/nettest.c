/* nettest [COUNT] -- tests the connection, the same as Settings → Network → Test:
   how fast the router and the internet answer, how much gets lost, whether names are found */
#include "common.h"

static void line(const CNetTest *t, int which, const char *label) {
    int avg = c_net_test_average(t, which);
    if (avg < 0) { out(COL_ERROR, "  %-10s %s", c_tr(label), c_tr("no answer")); return; }
    out(avg >= (which ? 150 : 50) || c_net_test_lost(t, which) >= 10 ? COL_YELLOW : COL_GREEN,
        c_tr("  %-10s %d ms on average (%d to %d), %d %% lost"), c_tr(label), avg, t->least[which], t->most[which], c_net_test_lost(t, which));
}

int main(int argc, char **argv) {
    CNetTest t;
    int count = argc > 1 ? atoi(argv[1]) : 5;
    cmd_start(argc, argv);
    c_net_test_start(&t, count > 0 ? count : 5);
    if (t.state == C_NETTEST_NO_NETWORK) { fail("%s", c_tr("Not connected to a network.")); return 1; }
    out(COL_DIM, c_tr("Testing the connection (%d pings each) ..."), t.count);
    while (c_net_test_step(&t)) ;
    line(&t, 0, "Router");
    line(&t, 1, "Internet");
    if (t.dns_ms > 0) out(COL_GREEN, c_tr("  %-10s found in %d ms"), c_tr("Names"), t.dns_ms);
    else out(COL_ERROR, "  %-10s %s", c_tr("Names"), c_tr("not found"));
    out(COL_TEXT, "%s", c_tr(c_net_test_verdict(&t)));
    return 0;
}
