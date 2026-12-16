/* Browser -- networking: HTTP (net.c) and TLS for HTTPS (tls.c) */
#pragma once
#include <stddef.h>

#define NET_USER_AGENT "Mozilla/5.0 (Colibri OS; x86_64) ColibriBrowser/1.1"

/* --- HTTP ----------------------------------------------------------------- */
typedef struct Fetch Fetch;
Fetch *fetch_start(const char *url);
Fetch *fetch_post(const char *url, const char *body, size_t len, const char *type);
int fetch_pump(Fetch *f);               /* does what can be done now; 1 = finished (ok or error) */
int fetch_done(const Fetch *f);
int fetch_ok(const Fetch *f);
int fetch_status(const Fetch *f);       /* HTTP status (200, 404, ...) */
const char *fetch_error(const Fetch *f);
const char *fetch_detail(const Fetch *f);     /* step, server, time, network, clock (for the error page) */
const char *fetch_url(const Fetch *f);  /* after redirects */
const char *fetch_type(const Fetch *f); /* Content-Type */
const char *fetch_host(const Fetch *f);
int fetch_connecting(const Fetch *f);
char *fetch_body(Fetch *f, size_t *len);
char *fetch_take_body(Fetch *f, size_t *len);
/* scripts: any method, extra headers ("Name: value\r\n..."), the answer's headers */
Fetch *fetch_request(const char *method, const char *url, const char *headers, const char *body, size_t len, const char *type);
const char *fetch_headers(const Fetch *f);
void fetch_no_cookies(Fetch *f);
void fetch_free(Fetch *f);
void net_close_idle(void);
void net_cookies_for_script(const char *url, char *out, int max);
void net_cookie_from_script(const char *url, const char *line);

/* --- TLS (tls.c) ------------------------------------------------------------ */
typedef struct Tls Tls;
Tls *tls_new(int sock, const char *host);
int tls_handshake(Tls *t);              /* 1 = done, 0 = not yet, < 0 = failed (tls_error) */
int tls_send(Tls *t, const void *buf, int len);   /* 0 ok, < 0 error */
int tls_recv(Tls *t, void *buf, int max);         /* > 0 bytes, 0 nothing yet, -1 closed, < -1 error */
const char *tls_error(Tls *t);
void tls_free(Tls *t);
