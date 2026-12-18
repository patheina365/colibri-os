/* Browser -- TLS for HTTPS, with BearSSL (bearssl/, MIT licence).

   Certificates are checked for real: the chain must lead to one of the root
   certificates in tls_anchors.c, must be valid today (system clock) and must
   be made out to the site's name. If not, the connection fails -- there is no
   "continue anyway".

   Everything is step by step (like net.c): the engine says what it wants
   (send bytes, receive bytes), we do what is possible right now and return. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "browser.h"
#include "net.h"
#include "bearssl/inc/bearssl.h"

extern const br_x509_trust_anchor tls_anchors[];
extern const size_t tls_anchors_count;

struct Tls {
    int sock;
    br_ssl_client_context sc;
    br_x509_minimal_context xc;
    unsigned char iobuf[BR_SSL_BUFSIZE_BIDI];
    char host[256];
    char error[200];
    int tcp_closed;
    int saved;                      /* session stored for resuming */
};

/* --- Resuming sessions: a second connection to a server skips the slow part ---- */
#define SESSIONS 16
static struct { char host[256]; br_ssl_session_parameters p; uint64_t when; } sessions[SESSIONS];

static void session_save(Tls *t) {
    int k = 0;
    for (int i = 0; i < SESSIONS; i++) {
        if (!strcmp(sessions[i].host, t->host)) { k = i; break; }
        if (sessions[i].when < sessions[k].when) k = i;
    }
    snprintf(sessions[k].host, sizeof(sessions[k].host), "%s", t->host);
    br_ssl_engine_get_session_parameters(&t->sc.eng, &sessions[k].p);
    sessions[k].when = c_millis();
}

/* --- Randomness: TLS needs unpredictable numbers ---------------------------------- */
#if defined(__x86_64__)
static void entropy(unsigned char *out, int n) { c_random_bytes(out, n); }     /* the kernel's random source */
#else
/* (only for testing on the Mac) */
#include <stdlib.h>
static void entropy(unsigned char *out, int n) { arc4random_buf(out, n); }
#endif

/* --- Making a connection ------------------------------------------------------------ */
Tls *tls_new(int sock, const char *host) {
    Tls *t = calloc(1, sizeof(Tls));
    if (!t) return 0;
    t->sock = sock;
    snprintf(t->host, sizeof(t->host), "%s", host);
    br_ssl_client_init_full(&t->sc, &t->xc, tls_anchors, tls_anchors_count);
    /* certificates are checked against today's date */
    time_t now = time(0);
    br_x509_minimal_set_time(&t->xc, (uint32_t)(now / 86400 + 719528), (uint32_t)(now % 86400));
    br_ssl_engine_set_buffer(&t->sc.eng, t->iobuf, sizeof(t->iobuf), 1);
    /* fresh randomness for every connection */
    unsigned char seed[64];
    entropy(seed, sizeof(seed));
    br_ssl_engine_inject_entropy(&t->sc.eng, seed, sizeof(seed));
    /* "http/1.1" for servers that ask */
    static const char *protos[] = {"http/1.1"};
    br_ssl_engine_set_protocol_names(&t->sc.eng, protos, 1);
    /* a session from before with this server? */
    int resume = 0;
    for (int i = 0; i < SESSIONS; i++)
        if (sessions[i].host[0] && !strcmp(sessions[i].host, host)) { br_ssl_engine_set_session_parameters(&t->sc.eng, &sessions[i].p); resume = 1; break; }
    if (!br_ssl_client_reset(&t->sc, host, resume)) { free(t); return 0; }
    return t;
}

static const struct { short code; const char *name; } tls_err_names[] = {
    {0, "OK"},
    {1, "BAD_PARAM"},
    {2, "BAD_STATE"},
    {3, "UNSUPPORTED_VERSION"},
    {4, "BAD_VERSION"},
    {5, "BAD_LENGTH"},
    {6, "TOO_LARGE"},
    {7, "BAD_MAC"},
    {8, "NO_RANDOM"},
    {9, "UNKNOWN_TYPE"},
    {10, "UNEXPECTED"},
    {12, "BAD_CCS"},
    {13, "BAD_ALERT"},
    {14, "BAD_HANDSHAKE"},
    {15, "OVERSIZED_ID"},
    {16, "BAD_CIPHER_SUITE"},
    {17, "BAD_COMPRESSION"},
    {18, "BAD_FRAGLEN"},
    {19, "BAD_SECRENEG"},
    {20, "EXTRA_EXTENSION"},
    {21, "BAD_SNI"},
    {22, "BAD_HELLO_DONE"},
    {23, "LIMIT_EXCEEDED"},
    {24, "BAD_FINISHED"},
    {25, "RESUME_MISMATCH"},
    {26, "INVALID_ALGORITHM"},
    {27, "BAD_SIGNATURE"},
    {28, "WRONG_KEY_USAGE"},
    {29, "NO_CLIENT_AUTH"},
    {31, "IO"},
    {32, "X509_OK"},
    {33, "X509_INVALID_VALUE"},
    {34, "X509_TRUNCATED"},
    {35, "X509_EMPTY_CHAIN"},
    {36, "X509_INNER_TRUNC"},
    {37, "X509_BAD_TAG_CLASS"},
    {38, "X509_BAD_TAG_VALUE"},
    {39, "X509_INDEFINITE_LENGTH"},
    {40, "X509_EXTRA_ELEMENT"},
    {41, "X509_UNEXPECTED"},
    {42, "X509_NOT_CONSTRUCTED"},
    {43, "X509_NOT_PRIMITIVE"},
    {44, "X509_PARTIAL_BYTE"},
    {45, "X509_BAD_BOOLEAN"},
    {46, "X509_OVERFLOW"},
    {47, "X509_BAD_DN"},
    {48, "X509_BAD_TIME"},
    {49, "X509_UNSUPPORTED"},
    {50, "X509_LIMIT_EXCEEDED"},
    {51, "X509_WRONG_KEY_TYPE"},
    {52, "X509_BAD_SIGNATURE"},
    {53, "X509_TIME_UNKNOWN"},
    {54, "X509_EXPIRED"},
    {55, "X509_DN_MISMATCH"},
    {56, "X509_BAD_SERVER_NAME"},
    {57, "X509_CRITICAL_EXTENSION"},
    {58, "X509_NOT_CA"},
    {59, "X509_FORBIDDEN_KEY_USAGE"},
    {60, "X509_WEAK_PUBLIC_KEY"},
    {62, "X509_NOT_TRUSTED"},
    {256, "RECV_FATAL_ALERT"},
    {512, "SEND_FATAL_ALERT"},
};

static const char *err_name(int err) {
    for (unsigned i = 0; i < sizeof(tls_err_names) / sizeof(tls_err_names[0]); i++)
        if (tls_err_names[i].code == err) return tls_err_names[i].name;
    return "?";
}

/* TLS alerts by number (what the server complained about) */
static const char *alert_name(int a) {
    switch (a) {
    case 0: return "close_notify"; case 10: return "unexpected_message"; case 20: return "bad_record_mac";
    case 40: return "handshake_failure"; case 42: return "bad_certificate"; case 43: return "unsupported_certificate";
    case 46: return "certificate_unknown"; case 47: return "illegal_parameter"; case 48: return "unknown_ca";
    case 50: return "decode_error"; case 51: return "decrypt_error"; case 70: return "protocol_version";
    case 71: return "insufficient_security"; case 80: return "internal_error"; case 86: return "inappropriate_fallback";
    case 109: return "missing_extension"; case 110: return "unsupported_extension"; case 112: return "unrecognized_name";
    case 120: return "no_application_protocol";
    default: return "?";
    }
}

static const char *error_text(int err) {
    switch (err) {
    case BR_ERR_X509_EXPIRED: return c_tr("The site's certificate is expired or not valid yet (is the computer's clock right?)");
    case BR_ERR_X509_NOT_TRUSTED: return c_tr("The site's certificate is not from a trusted authority");
    case BR_ERR_X509_BAD_SERVER_NAME: return c_tr("The site's certificate is made out to a different name");
    case BR_ERR_X509_NOT_CA: case BR_ERR_X509_FORBIDDEN_KEY_USAGE: case BR_ERR_X509_WEAK_PUBLIC_KEY:
    case BR_ERR_X509_UNSUPPORTED: case BR_ERR_X509_CRITICAL_EXTENSION:
        return c_tr("The site's certificate could not be accepted");
    case BR_ERR_BAD_VERSION: case BR_ERR_BAD_CIPHER_SUITE: case BR_ERR_UNSUPPORTED_VERSION:
        return c_tr("The site uses an encryption this browser does not support");
    default: return 0;
    }
}

static void set_error(Tls *t) {
    int err = br_ssl_engine_last_error(&t->sc.eng);
    const char *e = error_text(err);
    if (err >= BR_ERR_SEND_FATAL_ALERT && err < BR_ERR_SEND_FATAL_ALERT + 256)
        snprintf(t->error, sizeof(t->error), c_tr("TLS handshake failed: we sent alert %d (%s)"), err - BR_ERR_SEND_FATAL_ALERT, alert_name(err - BR_ERR_SEND_FATAL_ALERT));
    else if (err >= BR_ERR_RECV_FATAL_ALERT && err < BR_ERR_RECV_FATAL_ALERT + 256)
        snprintf(t->error, sizeof(t->error), c_tr("TLS handshake failed: the server sent alert %d (%s)"), err - BR_ERR_RECV_FATAL_ALERT, alert_name(err - BR_ERR_RECV_FATAL_ALERT));
    else if (e) snprintf(t->error, sizeof(t->error), c_tr("%s (TLS error %d, %s)"), e, err, err_name(err));
    else if (err) snprintf(t->error, sizeof(t->error), c_tr("TLS failed: error %d (%s)"), err, err_name(err));
    else snprintf(t->error, sizeof(t->error), c_tr("The server closed the secure connection."));
}

/* move records between the engine and the network. 0 = fine (maybe waiting), -1 closed, -2 failed */
static int pump_io(Tls *t, int wait_ms) {
    br_ssl_engine_context *e = &t->sc.eng;
    for (int rounds = 0; rounds < 64; rounds++) {
        unsigned st = br_ssl_engine_current_state(e);
        if (st & BR_SSL_CLOSED) {
            int err = br_ssl_engine_last_error(e);
            if (err) { set_error(t); return -2; }
            return -1;
        }
        if (st & BR_SSL_SENDREC) {
            size_t len;
            unsigned char *buf = br_ssl_engine_sendrec_buf(e, &len);
            if (c_tcp_send(t->sock, buf, (int)len) < 0) { snprintf(t->error, sizeof(t->error), "%s", c_tr("The connection broke.")); return -2; }
            br_ssl_engine_sendrec_ack(e, len);
            continue;
        }
        if ((st & BR_SSL_RECVREC) && !t->tcp_closed) {
            size_t len;
            unsigned char *buf = br_ssl_engine_recvrec_buf(e, &len);
            int n = c_tcp_recv(t->sock, buf, (int)len, wait_ms);
            if (n > 0) { br_ssl_engine_recvrec_ack(e, n); wait_ms = 0; continue; }
            if (n == 0) return 0;
            t->tcp_closed = 1;
            /* closed without a TLS goodbye: many servers do that */
            return -1;
        }
        return 0;
    }
    return 0;
}

int tls_handshake(Tls *t) {
    int r = pump_io(t, 0);
    unsigned st = br_ssl_engine_current_state(&t->sc.eng);
    if (st & (BR_SSL_SENDAPP | BR_SSL_RECVAPP)) {
        if (!t->saved) { session_save(t); t->saved = 1; }
        return 1;
    }
    if (r == -2) return -1;
    if (r == -1 || (st & BR_SSL_CLOSED)) {
        if (!t->error[0]) set_error(t);
        return -1;
    }
    return 0;
}

int tls_send(Tls *t, const void *data, int len) {
    const unsigned char *p = data;
    br_ssl_engine_context *e = &t->sc.eng;
    uint64_t start = c_millis();
    while (len > 0) {
        unsigned st = br_ssl_engine_current_state(e);
        if (st & BR_SSL_CLOSED) { set_error(t); return -1; }
        if (st & BR_SSL_SENDAPP) {
            size_t room;
            unsigned char *buf = br_ssl_engine_sendapp_buf(e, &room);
            size_t n = room < (size_t)len ? room : (size_t)len;
            memcpy(buf, p, n);
            br_ssl_engine_sendapp_ack(e, n);
            p += n;
            len -= (int)n;
            continue;
        }
        if (pump_io(t, 50) < 0) return -1;
        if (c_millis() - start > 20000) { snprintf(t->error, sizeof(t->error), "%s", c_tr("Sending took too long.")); return -1; }
    }
    br_ssl_engine_flush(e, 0);
    return pump_io(t, 0) == -2 ? -1 : 0;
}

int tls_recv(Tls *t, void *out, int max) {
    br_ssl_engine_context *e = &t->sc.eng;
    for (int k = 0; k < 2; k++) {
        unsigned st = br_ssl_engine_current_state(e);
        if (st & BR_SSL_RECVAPP) {
            size_t len;
            unsigned char *buf = br_ssl_engine_recvapp_buf(e, &len);
            size_t n = len < (size_t)max ? len : (size_t)max;
            memcpy(out, buf, n);
            br_ssl_engine_recvapp_ack(e, n);
            return (int)n;
        }
        int r = pump_io(t, 0);
        if (r == -2) return -2;
        if (r == -1) {
            /* data still inside the engine? */
            st = br_ssl_engine_current_state(e);
            if (st & BR_SSL_RECVAPP) continue;
            return -1;
        }
    }
    return 0;
}

const char *tls_error(Tls *t) {
    if (!t) return c_tr("HTTPS is not available");
    if (!t->error[0]) set_error(t);
    return t->error;
}

void tls_free(Tls *t) {
    free(t);
}
