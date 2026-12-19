/* Host test for the SDK's downloads (sdk/lib/fetch.c + tls.c): nettest URL... (SAVE=file keeps the last body).
   The Colibri network calls on BSD sockets; needs the internet. Build from the top folder:
     clang -O1 -g -w -DHOST_TEST -I<inc with colibri.h + abi.h> -o /tmp/nettest apps/browser/hosttest/nettest.c \
           sdk/lib/fetch.c sdk/lib/tls.c sdk/lib/url.c sdk/lib/pack.c <stubs: c_tr, c_ip_text> crypto/bearssl-part*.c
     COLIBRI_ROOTS=system/certs/roots.pem /tmp/nettest https://example.com/ https://expired.badssl.com/ */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <time.h>
#include "../browser.h"

uint64_t c_millis(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000ull + t.tv_nsec / 1000000; }
int c_dns_lookup(const char *name, unsigned *ip, int timeout_ms) {
    (void)timeout_ms;
    struct addrinfo hints = {0}, *r;
    hints.ai_family = AF_INET;
    if (getaddrinfo(name, 0, &hints, &r)) return -1;
    *ip = ntohl(((struct sockaddr_in *)r->ai_addr)->sin_addr.s_addr);
    freeaddrinfo(r);
    return 0;
}
int c_tcp_connect(unsigned ip, int port, int timeout_ms) {
    (void)timeout_ms;
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = htonl(ip);
    if (connect(s, (struct sockaddr *)&a, sizeof a)) { close(s); return -1; }
    return s;
}
int c_tcp_send(int h, const void *buf, int len) { const char *p = buf; while (len > 0) { ssize_t n = send(h, p, len, 0); if (n <= 0) return -1; p += n; len -= n; } return 0; }
int c_tcp_recv(int h, void *buf, int max, int timeout_ms) {
    struct pollfd p = {h, POLLIN, 0};
    if (poll(&p, 1, timeout_ms) <= 0) return 0;
    if (max == 0) return 0;
    ssize_t n = recv(h, buf, max, 0);
    return n > 0 ? (int)n : n == 0 ? -1 : -2;
}
void c_tcp_close(int h) { close(h); }

int main(int argc, char **argv) {
    for (int a = 1; a < argc; a++) {
        uint64_t t0 = c_millis();
        CFetch *f = c_fetch_start(argv[a]);
        while (!c_fetch_pump(f)) usleep(2000);
        size_t n;
        const char *body = c_fetch_body(f, &n);
        if (getenv("SAVE") && body) { FILE *o = fopen(getenv("SAVE"), "wb"); if (o) { fwrite(body, 1, n, o); fclose(o); } }
        printf("%-50s %s status=%d len=%zu type=%s %llums %s\n", argv[a], c_fetch_ok(f) ? "OK " : "ERR", c_fetch_status(f), n,
               c_fetch_type(f), (unsigned long long)(c_millis() - t0), c_fetch_ok(f) ? c_fetch_url(f) : c_fetch_error(f));
        c_fetch_free(f);
    }
    return 0;
}
