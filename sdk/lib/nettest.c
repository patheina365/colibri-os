/* The connection test: how fast the router and the internet answer, how many answers get lost,
   whether names are found. One step at a time (one ping each), so a window stays alive while it
   runs: Settings → Network, and the command "nettest", use the same. */
#include <string.h>
#include <colibri.h>

#define INTERNET ((1u << 24) | (1u << 16) | (1u << 8) | 1u)    /* 1.1.1.1: answers pings almost everywhere */
#define WAIT_MS 1000

void c_net_test_start(CNetTest *t, int count) {
    CNetInfo n;
    memset(t, 0, sizeof(*t));
    t->count = count < 1 ? 1 : count > 50 ? 50 : count;
    c_net_info(&n);
    if (n.state != 3) { t->state = C_NETTEST_NO_NETWORK; return; }
    t->target[0] = n.gateway;
    t->target[1] = INTERNET;
    t->state = C_NETTEST_RUNNING;
    for (int i = 0; i < 2; i++) t->least[i] = 1 << 30;
}

int c_net_test_step(CNetTest *t) {
    int i, ms;
    if (t->state != C_NETTEST_RUNNING) return 0;
    i = t->sent[0] < t->count ? 0 : t->sent[1] < t->count ? 1 : 2;
    if (i == 2) {                                           /* last: is a name found (DNS)? */
        unsigned ip;
        uint64_t at = c_millis();
        t->dns_ms = c_dns_lookup("example.com", &ip, 3000) == 0 ? (int)(c_millis() - at) + 1 : -1;
        t->state = C_NETTEST_DONE;
        return 0;
    }
    t->sent[i]++;
    if (!t->target[i]) return 1;                            /* (no router known) */
    ms = c_ping(t->target[i], WAIT_MS);
    if (ms >= 0) {
        t->got[i]++;
        t->total_ms[i] += ms;
        if (ms < t->least[i]) t->least[i] = ms;
        if (ms > t->most[i]) t->most[i] = ms;
    }
    return 1;
}

int c_net_test_average(const CNetTest *t, int which) { return t->got[which] ? t->total_ms[which] / t->got[which] : -1; }
int c_net_test_lost(const CNetTest *t, int which) { return t->sent[which] ? (t->sent[which] - t->got[which]) * 100 / t->sent[which] : 0; }

const char *c_net_test_verdict(const CNetTest *t) {
    int r = c_net_test_average(t, 0), w = c_net_test_average(t, 1), lost = c_net_test_lost(t, 0) + c_net_test_lost(t, 1);
    if (t->state == C_NETTEST_NO_NETWORK) return "Not connected to a network.";
    if (t->state != C_NETTEST_DONE) return "Testing ...";
    if (r < 0) return "The router does not answer. Is the Wi-Fi signal too weak?";
    if (w < 0) return "The router answers, but the internet does not. The problem is the router or the line behind it.";
    if (t->dns_ms < 0) return "The internet answers, but names (like example.com) are not found. Check the DNS server.";
    if (c_net_test_lost(t, 0) >= 10 || r >= 50) return "The connection to the router is unsteady. Move closer to it, or use a cable.";
    if (lost >= 10 || w >= 150) return "The internet is slow or unsteady right now. The way to the router is fine.";
    return "Everything is fine.";
}
