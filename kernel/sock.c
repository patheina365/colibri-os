/* Colibri OS -- the network for Linux programs (Python, Java, pip ...): socket, connect, send, recv, poll.
   And local connections between programs (AF_UNIX): a program listens under a name, others connect to it
   (Wayland, X11, D-Bus work so); open files can be handed over with the bytes (SCM_RIGHTS).

   Every program asks the system, and the system does it: the kernel's own TCP (net.c) carries a
   socket's bytes. There is no UDP for programs (yet); but a question to a name server (UDP, port 53) is
   answered by the kernel itself with its own name lookup (net_dns), so getaddrinfo works. UDP to any other
   port is refused at once (connect, sendto: "network unreachable"), so programs fall back to TCP.

   Who may: the programs on the list /system/privacy/no-network.txt get no network at all, Colibri's
   own calls (tcp_connect, dns, ping) neither. One program or folder a line, "/apps/browser" or
   "/system/runtimes/python"; changing it needs sudo (Settings > Privacy, the command "privacy"). */

static Frame *lx_answer(Frame *f, i64 ret);               /* (linux.c) */

#define SOCK_MAX 1024                        /* sockets in the whole system (made when first needed) */
#define SOCK_BACKLOG 16
#define SOCK_PASS 64                         /* files sent along that wait for the reader, a connection */
#define SOCK_MSG_FDS 32                      /* ... at most so many in one message (Linux allows 253) */
#define NO_NETWORK "/system/privacy/no-network.txt"
enum { SK_NEW = 1, SK_CONNECTING, SK_OPEN, SK_FAILED };
enum { LX_EAFNOSUPPORT = 97, LX_EINPROGRESS = 115, LX_EALREADY = 114, LX_EISCONN = 106, LX_ENOTSOCK = 88, LX_EDESTADDRREQ = 89,
       LX_EADDRINUSE = 98, LX_EOPNOTSUPP = 95, LX_EINVAL = 22, LX_EMSGSIZE = 90 };

typedef struct Sock {
    int refs, stream, state, err, tcp, pid;
    Pipe *in, *out;                     /* a local pair (socketpair, connect/accept): two pipes, one each way; no network */
    int local;                          /* AF_UNIX: between programs on this PC */
    struct Sock *peer;                  /* local: the other end */
    int cred_pid;                       /* local: the program at the other end (SO_PEERCRED) */
    int listening, nback, bound;
    struct Sock *back[SOCK_BACKLOG];    /* listening: connections not taken yet (accept) */
    char name[110];                     /* bound name: a path, or abstract ("\0name") */
    int name_len;
    u64 put, got;                       /* local: bytes the peer wrote into in, bytes read from in */
    struct Passed { OpenFile f; u64 at, seq; int used; } pass[SOCK_PASS];   /* files sent along, waiting for the reader (seq: their order) */
    u64 pass_seq;
    u32 peer_ip;
    u16 peer_port;
    u64 deadline;                       /* connecting: give up then */
    struct Ask {                        /* questions to a name server (a C library asks for IPv4 and IPv6 at once) */
        u8 q[300], a[512];
        int qn, an;                     /* qn 0 = a free place */
        u32 ip;
        u16 port;
        u64 deadline;
    } ask[4];
} Sock;
static Sock *socks[SOCK_MAX];                   /* (a Sock is big: taken from kmalloc the first time a place is used) */

/* --- Who may use the network --------------------------------------------------------------- */
int net_allowed(const char *path) {
    Node *n = node_find(NO_NETWORK);
    u64 i = 0;
    if (!n || !path) return 1;
    while (i < n->size) {
        char line[160];
        int k = 0;
        while (i < n->size && n->data[i] != '\n' && n->data[i] != '\r' && k < 159) line[k++] = (char)n->data[i++];
        while (i < n->size && n->data[i] != '\n') i++;
        i++;
        while (k && line[k - 1] == ' ') k--;
        line[k] = 0;
        if (k && line[0] == '/') {
            int l = (int)strlen(line);
            if (lower_eq_n(path, line, l) && (path[l] == 0 || path[l] == '/' || line[l - 1] == '/')) return 0;
        }
    }
    return 1;
}

/* --- One socket -------------------------------------------------------------------------- */
static Sock *sock_new(int stream) {
    for (int i = 0; i < SOCK_MAX; i++)
        if (!socks[i] || !socks[i]->refs) {
            Sock *s = socks[i] ? socks[i] : (socks[i] = (Sock *)kmalloc(sizeof(Sock)));
            if (!s) return 0;
            memset(s, 0, sizeof(*s));
            s->refs = 1; s->stream = stream; s->state = SK_NEW; s->tcp = -1; s->pid = current->pid;
            return s;
        }
    return 0;
}
static void sock_ref(Sock *s) { if (s) s->refs++; }
static void sock_unref(Sock *s) {
    if (!s || --s->refs > 0) return;
    if (s->tcp >= 0) net_tcp_close(s->pid, s->tcp);
    if (s->in) pipe_unref(s->in, 0);
    if (s->out) pipe_unref(s->out, 1);
    if (s->peer && s->peer->peer == s) s->peer->peer = 0;
    for (int i = 0; i < SOCK_PASS; i++) if (s->pass[i].used) { s->pass[i].used = 0; file_close(&s->pass[i].f); }
    for (int i = 0; i < s->nback; i++) sock_unref(s->back[i]);      /* connections nobody took */
    memset(s, 0, sizeof(*s));
}

/* --- Local connections (AF_UNIX) ----------------------------------------------------------- */
static Sock *local_find(const char *name, int len) {    /* the program listening under this name */
    for (int i = 0; i < SOCK_MAX; i++)
        if (socks[i] && socks[i]->refs && socks[i]->local && socks[i]->bound && socks[i]->name_len == len && len &&
            !memcmp(socks[i]->name, name, (u64)len)) return socks[i];
    return 0;
}
static int local_join(Sock *a, Sock *b) {               /* two pipes crosswise: a writes what b reads, and back */
    Pipe *p = pipe_new(PIPE_SIZE_SOCKET), *q = p ? pipe_new(PIPE_SIZE_SOCKET) : 0;
    if (!q) { if (p) { pipe_unref(p, 0); pipe_unref(p, 1); } return 0; }
    a->out = p; b->in = p;
    b->out = q; a->in = q;
    a->peer = b; b->peer = a;
    a->state = b->state = SK_OPEN;
    a->local = b->local = 1;
    return 1;
}
static int read_unix(u64 a, u64 len, char *name, int *n) {     /* struct sockaddr_un: family 1, then the name */
    const u8 *p = (const u8 *)a;
    if (!a || len < 2 || !user_ok(a, len)) return -C_EFAULT;
    if ((p[0] | p[1] << 8) != 1) return -LX_EAFNOSUPPORT;
    len -= 2;
    if (len > 108) len = 108;
    if (!len) return -LX_EINVAL;
    if (p[2]) { u64 k = 0; while (k < len && p[2 + k]) k++; len = k; }   /* a path ends at its 0 */
    memcpy(name, p + 2, len);
    *n = (int)len;
    return 0;
}
static void write_unix(u64 a, u64 lenp, const char *name, int n) {
    u8 sa[112];
    u32 len;
    if (!a || !lenp || !user_ok(lenp, 4)) return;
    memset(sa, 0, sizeof(sa));
    sa[0] = 1;
    memcpy(sa + 2, name, (u64)n);
    len = *(u32 *)lenp;
    if (len > (u32)n + 3) len = (u32)n + 3;
    if (user_ok(a, len)) memcpy((void *)a, sa, len);
    *(u32 *)lenp = (u32)n + 2 + (n && name[0] ? 1 : 0);
}
/* For the kernel (services.c): listening under a name, for programs that are not running yet */
static Sock *sock_listen_name(const char *name, int len) {
    Sock *s = sock_new(1);
    if (!s || len <= 0 || len > 108 || local_find(name, len)) { if (s) memset(s, 0, sizeof(*s)); return 0; }
    s->local = s->bound = s->listening = 1;
    s->pid = 0;
    memcpy(s->name, name, (u64)len);
    s->name_len = len;
    return s;
}
static int sock_waiting(Sock *s) { return s && s->nback > 0; }     /* someone knocked */

/* The files that came with bytes already read: hand them to this program (recvmsg), or drop them (read) */
static int local_take_files(Sock *s, int *fds, int max, int cloexec) {
    int n = 0;
    for (;;) {                                          /* in the order they were sent */
        struct Passed *q = 0;
        int fd;
        for (int i = 0; i < SOCK_PASS; i++)
            if (s->pass[i].used && s->pass[i].at < s->got && (!q || s->pass[i].seq < q->seq)) q = &s->pass[i];
        if (!q) break;
        if (n >= max || (fd = fd_free()) >= MAX_FILES) { q->used = 0; file_close(&q->f); continue; }
        current->files[fd] = q->f;                      /* (its references come along) */
        current->files[fd].used = 1;
        current->files[fd].flags = (q->f.flags & ~LX_O_CLOEXEC) | (cloexec ? LX_O_CLOEXEC : 0);
        q->used = 0;
        fds[n++] = fd;
    }
    return n;
}

static void sock_update(Sock *s) {                      /* connecting: has it worked? */
    int st;
    if (s->state != SK_CONNECTING) return;
    net_service();
    st = net_tcp_status(s->pid, s->tcp);
    if (st == 1) s->state = SK_OPEN;
    else if (st < 0) { s->state = SK_FAILED; s->err = -st; }
    else if (ticks >= s->deadline) { s->state = SK_FAILED; s->err = C_ETIMEDOUT; }
}

static i64 sock_connect(Sock *s, u32 ip, u16 port, int nonblock) {
    if (!s->stream) {
        /* UDP: only name questions (port 53) for now. Say so at once, as Linux does when no way leads there: a
           program that gets "connected" and then loses every packet waits for minutes (Firefox's HTTP/3 to a CDN),
           one told "no way" takes TCP right away */
        if (port && port != 53) return -C_ENETUNREACH;
        s->peer_ip = ip; s->peer_port = port;
        return 0;
    }
    if (s->state == SK_NEW) {
        int h;
        net_service();
        h = net_tcp_open(s->pid, ip, port);
        if (h < 0) return h;
        s->tcp = h; s->peer_ip = ip; s->peer_port = port;
        s->state = SK_CONNECTING;
        s->deadline = ticks + 20000;
        if (nonblock) return -LX_EINPROGRESS;
    } else if (nonblock && s->state == SK_CONNECTING) return -LX_EALREADY;
    sock_update(s);
    if (s->state == SK_CONNECTING) return -C_EAGAIN;    /* (blocking: the call waits and comes again) */
    if (s->state == SK_FAILED) { int e = s->err; s->err = 0; return -(e ? e : C_ECONNREFUSED); }
    return nonblock ? -LX_EISCONN : 0;
}

/* A question to a name server: the kernel looks the name up and writes the answer a server would give */
static int dns_answer(struct Ask *q) {                  /* 1 = the answer is there, 0 = still looking */
    char name[256];
    int at = 12, k = 0, type, ok = 0, r = 0;
    u32 ip = 0;
    if (q->an) return 1;
    if (q->qn < 17) { q->qn = 0; return 0; }
    while (at < q->qn && q->q[at]) {                    /* the name, label by label */
        int l = q->q[at++];
        if (l > 63 || at + l > q->qn || k + l + 2 > (int)sizeof(name)) { q->qn = 0; return 0; }
        if (k) name[k++] = '.';
        memcpy(name + k, q->q + at, (u64)l);
        k += l; at += l;
    }
    name[k] = 0;
    if (at + 5 > q->qn) { q->qn = 0; return 0; }
    type = q->q[at + 1] << 8 | q->q[at + 2];
    if (type == 1) {                                    /* A: the IPv4 address */
        net_service();
        if (!q->deadline) q->deadline = ticks + 5000;
        r = net_dns(name, &ip);
        if (r == 0 && ticks < q->deadline) return 0;
        ok = r > 0;
    }
    memcpy(q->a, q->q, (u64)at + 5);                    /* the question back, with the answer after it */
    q->a[2] = 0x81; q->a[3] = type == 1 && !ok ? 0x83 : 0x80;   /* an answer; "no such name" when not found */
    q->a[4] = 0; q->a[5] = 1; q->a[6] = 0; q->a[7] = (u8)ok; q->a[8] = q->a[9] = q->a[10] = q->a[11] = 0;
    q->an = at + 5;
    if (ok) {
        static const u8 rr[] = {0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4};
        memcpy(q->a + q->an, rr, sizeof(rr));
        q->an += sizeof(rr);
        q->a[q->an++] = (u8)(ip >> 24); q->a[q->an++] = (u8)(ip >> 16); q->a[q->an++] = (u8)(ip >> 8); q->a[q->an++] = (u8)ip;
    }
    return 1;
}
static struct Ask *answered(Sock *s) {                  /* the first question with its answer ready, 0 = none yet */
    for (int i = 0; i < 4; i++) if (s->ask[i].qn && dns_answer(&s->ask[i])) return &s->ask[i];
    return 0;
}

static i64 sock_send(Sock *s, const u8 *buf, u64 n, u32 ip, u16 port, int have_to) {
    if (s->local || s->out) {                           /* a local connection */
        i64 r;
        if (!s->out) return s->listening || s->state == SK_NEW ? -C_ENOTCONN : -C_EPIPE;
        r = pipe_write(s->out, buf, n);
        if (r > 0 && s->peer) s->peer->put += (u64)r;
        return r;
    }
    if (!s->stream) {
        if (!have_to) { ip = s->peer_ip; port = s->peer_port; }
        if (!port) return -LX_EDESTADDRREQ;
        if (port != 53) return -C_ENETUNREACH;          /* (only name questions for now) */
        for (int i = 0; i < 4; i++)
            if (!s->ask[i].qn) {
                struct Ask *q = &s->ask[i];
                q->qn = n < sizeof(q->q) ? (int)n : (int)sizeof(q->q);
                memcpy(q->q, buf, (u64)q->qn);
                q->ip = ip; q->port = port; q->an = 0; q->deadline = 0;
                return (i64)n;
            }
        return -C_EAGAIN;                               /* four questions open: the answers first */
    }
    sock_update(s);
    if (s->state == SK_CONNECTING) return -C_EAGAIN;
    if (s->state != SK_OPEN) return s->state == SK_FAILED ? -C_ECONNRESET : -C_ENOTCONN;
    net_service();
    {
        int r = net_tcp_send(s->pid, s->tcp, buf, n > 65536 ? 65536 : (int)n);
        if (r == 0 && n) return -C_EAGAIN;              /* the buffer is full */
        return r == -C_ECONNRESET || r == -C_ENOTCONN ? -C_EPIPE : r;
    }
}

static i64 sock_recv(Sock *s, u8 *buf, u64 n, u32 *from_ip, u16 *from_port) {
    if (s->local || s->in) {                            /* a local connection */
        i64 r;
        int none[1];
        if (!s->in) return -C_ENOTCONN;
        r = pipe_read(s->in, buf, n);
        if (r > 0) { s->got += (u64)r; local_take_files(s, none, 0, 0); }   /* (read, not recvmsg: files sent along are dropped) */
        return r;
    }
    if (!s->stream) {
        struct Ask *q = answered(s);
        int k;
        if (!q) return -C_EAGAIN;
        k = n < (u64)q->an ? (int)n : q->an;
        memcpy(buf, q->a, (u64)k);
        if (from_ip) { *from_ip = q->ip; *from_port = q->port; }
        q->qn = q->an = 0;
        return k;
    }
    sock_update(s);
    if (s->state == SK_CONNECTING) return -C_EAGAIN;
    if (s->state != SK_OPEN) return s->state == SK_FAILED ? -C_ECONNRESET : -C_ENOTCONN;
    net_service();
    {
        int r = net_tcp_recv(s->pid, s->tcp, buf, n > 65536 ? 65536 : (int)n);
        if (r == 0) return n ? -C_EAGAIN : 0;
        if (from_ip) { *from_ip = s->peer_ip; *from_port = s->peer_port; }
        return r == -1 ? 0 : r;                         /* -1: the other side has finished: the end */
    }
}

/* for poll: 1 can be read, 4 written, 8 error, 16 the other side hung up */
static int sock_ready(Sock *s, int want) {
    int r = 0;
    if (s->listening) return s->nback ? want & 1 : 0;   /* a connection to take */
    if (s->in) {                                        /* a local connection: may write while the bytes and */
        int r = pipe_ready(s->in, 0, want & 1) | pipe_ready(s->out, 1, want & 4), free = 0;   /* the files of one message fit */
        if ((r & 4) && s->peer) {
            for (int i = 0; i < SOCK_PASS; i++) free += !s->peer->pass[i].used;
            if (free < SOCK_MSG_FDS) r &= ~4;
        }
        return r;
    }
    if (s->local) return 0;
    if (!s->stream) return (want & 4) | (answered(s) ? want & 1 : 0);
    sock_update(s);
    if (s->state == SK_FAILED) return 8 | (want & 5);
    if (s->state != SK_OPEN) return 0;
    net_service();
    {
        int st = net_tcp_readable(s->pid, s->tcp);      /* 1 bytes, -1 finished, 0 nothing */
        if (st) r |= want & 1;
        if (st < 0) r |= 16;
    }
    return r | (want & 4);
}

/* ioctl on a socket (process.c's ioctl hands it over): FIONREAD = SIOCINQ, how many bytes can be read now;
   SIOCOUTQ, how many are not sent yet (always 0: sending is done at once). Event loops and proxies size
   their reads with it (Firefox's Wayland proxy, Qt, libuv ...). */
static i64 sock_ioctl(Sock *s, u64 cmd, u64 arg) {
    u64 n = 0;
    if (cmd != 0x541B && cmd != 0x5411) return -C_ENOTTY;
    if (!user_ok(arg, 4)) return -C_EFAULT;
    if (cmd == 0x541B) {
        if (s->in) n = s->in->count;                    /* a local connection: what the other side wrote */
        else if (!s->stream && !s->local) {             /* UDP (a name server's answer): the size of the next one, as on Linux
                                                           (glibc asks this before it reads an answer: 0 made it think empty) */
            struct Ask *q = answered(s);
            n = q ? (u64)q->an : 0;
        }
        else if (s->stream && !s->local && s->state == SK_OPEN) {
            Tcp *c = tcp_get(s->pid, s->tcp);
            n = c ? c->rlen : 0;
        }
    }
    *(int *)arg = (int)n;
    return 0;
}

/* --- The system calls -------------------------------------------------------------------------- */
static Sock *sock_of(int fd, i64 *err) {
    OpenFile *o = fd_get(fd);
    if (!o) { *err = -C_EBADF; return 0; }
    if (!o->sock) { *err = -LX_ENOTSOCK; return 0; }
    return o->sock;
}
static int read_addr(u64 a, u64 len, u32 *ip, u16 *port) {     /* struct sockaddr_in */
    const u8 *p = (const u8 *)a;
    if (!a || len < 8 || !user_ok(a, 8)) return -C_EFAULT;
    if ((p[0] | p[1] << 8) != 2) return -LX_EAFNOSUPPORT;
    *port = (u16)(p[2] << 8 | p[3]);
    *ip = (u32)p[4] << 24 | (u32)p[5] << 16 | (u32)p[6] << 8 | p[7];
    return 0;
}
static void write_addr(u64 a, u64 lenp, u32 ip, u16 port) {
    u8 sa[16] = {2, 0};
    u32 len;
    if (!a || !lenp || !user_ok(lenp, 4)) return;
    len = *(u32 *)lenp;
    sa[2] = (u8)(port >> 8); sa[3] = (u8)port;
    sa[4] = (u8)(ip >> 24); sa[5] = (u8)(ip >> 16); sa[6] = (u8)(ip >> 8); sa[7] = (u8)ip;
    if (len > 16) len = 16;
    if (user_ok(a, len)) memcpy((void *)a, sa, len);
    *(u32 *)lenp = 16;
}

/* socketpair(AF_UNIX, type, 0, fds): two sockets joined to each other, as two pipes crosswise (asyncio wakes
   itself up this way, programs talk to their helpers). Stays in the program: no network, no Privacy list.
   (SOCK_DGRAM's message borders are not kept: bytes as in a stream.) */
static i64 sock_pair(int family, int type, u64 fds) {
    Sock *s[2] = {0, 0};
    Pipe *p[2] = {0, 0};
    int fd[2] = {-1, -1};
    if (family != 1) return -LX_EAFNOSUPPORT;
    if ((type & 0xF) != 1 && (type & 0xF) != 2 && (type & 0xF) != 5) return -LX_EAFNOSUPPORT;
    if (!user_ok(fds, 8)) return -C_EFAULT;
    for (int k = 0; k < 2; k++) {
        if ((fd[k] = fd_free()) >= MAX_FILES || !(s[k] = sock_new(1)) || !(p[k] = pipe_new(PIPE_SIZE_SOCKET))) break;
        current->files[fd[k]].used = 1;                 /* (taken, so the second fd_free finds another) */
    }
    if (!p[1]) {                                        /* something ran out: give back what was taken */
        for (int k = 0; k < 2; k++) {
            if (fd[k] >= 0 && fd[k] < MAX_FILES && current->files[fd[k]].used && !current->files[fd[k]].sock) current->files[fd[k]].used = 0;
            if (s[k]) memset(s[k], 0, sizeof(*s[k]));
            if (p[k]) { pipe_unref(p[k], 0); pipe_unref(p[k], 1); }
        }
        return -C_EMFILE;
    }
    for (int k = 0; k < 2; k++) {
        OpenFile *o = &current->files[fd[k]];
        s[k]->in = p[k];                                /* reads what the other one writes */
        s[k]->out = p[1 - k];
        s[k]->state = SK_OPEN;
        s[k]->local = 1;
        s[k]->peer = s[1 - k];
        s[k]->cred_pid = current->pid;
        memset(o, 0, sizeof(*o));
        o->used = 1; o->sock = s[k];
        o->flags = type & O_NONBLOCK_;
        if (type & 0x80000) o->flags |= LX_O_CLOEXEC;
        ((int *)fds)[k] = fd[k];
    }
    return 0;
}

/* sendmsg / recvmsg on a local connection: all pieces (iovec), and open files along (SCM_RIGHTS) */
static i64 local_msg(Sock *s, int sending, u64 *m, u64 flags) {
    u64 *iov = (u64 *)m[2], n = m[3], done = 0;
    if (n > 1024) return -LX_EMSGSIZE;                         /* (Linux: at most UIO_MAXIOV = 1024 pieces) */
    if (n && !user_ok((u64)iov, n * 16)) return -C_EFAULT;
    for (u64 i = 0; i < n; i++) if (iov[2 * i + 1] && !user_ok(iov[2 * i], iov[2 * i + 1])) return -C_EFAULT;
    if (sending) {
        int fds[SOCK_MSG_FDS], nf = 0;
        u64 at;
        if (m[4] && m[5]) {                                     /* the extra data: which files go along */
            u64 c = m[4], end = m[4] + m[5];
            if (!user_ok(m[4], m[5])) return -C_EFAULT;
            while (c + 16 <= end) {
                u64 len = *(u64 *)c;
                int level = *(int *)(c + 8), type = *(int *)(c + 12);
                if (len < 16 || c + len > end) break;
                if (level == 1 && type == 1)                    /* SOL_SOCKET, SCM_RIGHTS */
                    for (u64 k = 16; k + 4 <= len; k += 4) {
                        int fd = *(int *)(c + k);
                        if (nf == SOCK_MSG_FDS) return -C_EINVAL;       /* more than one message may carry */
                        if (!fd_get(fd)) return -C_EBADF;
                        fds[nf++] = fd;
                    }
                c += (len + 7) & ~7ull;
            }
        }
        if (!s->out || !s->peer) return s->state == SK_OPEN ? -C_EPIPE : -C_ENOTCONN;
        if (nf) {                                               /* room for them at the reader? */
            int room = 0;
            for (int i = 0; i < SOCK_PASS; i++) room += !s->peer->pass[i].used;
            if (room < nf) return -C_EAGAIN;
        }
        at = s->peer->put;                                      /* the files belong to the bytes from here on */
        for (u64 i = 0; i < n; i++) {
            i64 r;
            if (!iov[2 * i + 1]) continue;
            r = sock_send(s, (const u8 *)iov[2 * i], iov[2 * i + 1], 0, 0, 0);
            if (r < 0) { if (!done) return r; break; }
            done += (u64)r;
            if ((u64)r < iov[2 * i + 1]) break;                 /* the pipe is full: the rest later */
        }
        if (done && s->peer)
            for (int k = 0; k < nf; k++)
                for (int i = 0; i < SOCK_PASS; i++)
                    if (!s->peer->pass[i].used) {
                        struct Passed *q = &s->peer->pass[i];
                        q->f = current->files[fds[k]];
                        file_ref(&q->f);
                        q->at = at;
                        q->seq = s->peer->pass_seq++;
                        q->used = 1;
                        break;
                    }
        return (i64)done;
    }
    for (u64 i = 0; i < n; i++) {                               /* receiving */
        i64 r;
        if (!iov[2 * i + 1]) continue;
        if (!s->in) return -C_ENOTCONN;
        r = pipe_read(s->in, (u8 *)iov[2 * i], iov[2 * i + 1]);
        if (r < 0) { if (!done) return r; break; }
        s->got += (u64)r;
        done += (u64)r;
        if ((u64)r < iov[2 * i + 1]) break;
    }
    {
        int fds[SOCK_MSG_FDS], nf = 0, room = 0, waiting = 0;
        int cloexec = (flags & 0x40000000) != 0;                /* MSG_CMSG_CLOEXEC */
        if (m[4] && m[5] >= 20 && user_ok(m[4], m[5])) room = (int)((m[5] - 16) / 4);
        if (room > SOCK_MSG_FDS) room = SOCK_MSG_FDS;
        for (int i = 0; i < SOCK_PASS; i++) waiting += s->pass[i].used && s->pass[i].at < s->got;
        nf = local_take_files(s, fds, room, cloexec);
        *(int *)&m[6] = waiting > nf ? 8 : 0;                   /* MSG_CTRUNC: no room for them all (the rest is closed) */
        if (nf) {
            u64 c = m[4];
            *(u64 *)c = 16 + 4 * (u64)nf;
            *(int *)(c + 8) = 1; *(int *)(c + 12) = 1;
            memcpy((void *)(c + 16), fds, 4 * (u64)nf);
            m[5] = (16 + 4 * (u64)nf + 7) & ~7ull;
        } else m[5] = 0;
        if (m[0] && user_ok((u64)&m[1], 4)) write_unix(m[0], (u64)&m[1], s->peer ? s->peer->name : "", s->peer ? s->peer->name_len : 0);
    }
    return (i64)done;
}

/* socket and friends; 0 if it is none of these. Calls that would wait (and may) come again later */
/* One message of sendmsg / recvmsg (msghdr at m): its first piece of data (what programs send to the network
   is one piece); local connections take all pieces and files (local_msg) */
static i64 one_msg(Sock *s, int send, u64 b, int flags) {
    u64 *m = (u64 *)b, *iov;
    u32 ip = 0;
    u16 port = 0;
    i64 ret;
    if (!user_ok(b, 56)) return -C_EFAULT;
    if (s->local) return local_msg(s, send, m, flags);
    iov = (u64 *)m[2];
    if (!m[3] || !user_ok((u64)iov, 16) || (iov[1] && !user_ok(iov[0], iov[1]))) return -C_EFAULT;
    if (send) {
        if (m[0] && (ret = read_addr(m[0], (u32)m[1], &ip, &port))) return ret;
        return sock_send(s, (const u8 *)iov[0], iov[1], ip, port, m[0] != 0);
    }
    ret = sock_recv(s, (u8 *)iov[0], iov[1], &ip, &port);
    if (ret >= 0 && m[0] && user_ok((u64)&m[1], 4)) write_addr(m[0], (u64)&m[1], ip, port);
    if (ret >= 0) { m[5] = 0; *(int *)&m[6] = 0; }                             /* no extra data, no flags */
    return ret;
}

static Frame *lx_sockets(Frame *f) {
    u64 nr = f->rax, a = f->rdi, b = f->rsi, c = f->rdx, d = f->r10, e = f->r8, g = f->r9;
    i64 ret = -C_ENOSYS;
    int may_wait = 0;
    Sock *s = 0;
    switch (nr) {
    case 41: {                                                                  /* socket(family, type, protocol) */
        int type = (int)b & 0xF, fd;
        OpenFile *o;
        if (a != 2 && a != 1) { ret = -LX_EAFNOSUPPORT; break; }                /* IPv4 and local only: others fall back to them */
        if (type != 1 && type != 2 && !(a == 1 && type == 5)) { ret = -LX_EAFNOSUPPORT; break; }
        if (a == 2 && !net_allowed(current->path)) { ret = -C_EACCES; break; } /* Privacy: no network for it (local is no network) */
        if ((fd = fd_free()) >= MAX_FILES) { ret = -C_EMFILE; break; }
        if (!(s = sock_new(type != 2))) { ret = -C_EMFILE; break; }
        if (a == 1) { s->local = 1; s->cred_pid = current->pid; }
        o = &current->files[fd];
        memset(o, 0, sizeof(*o));
        o->used = 1; o->sock = s;
        o->flags = (int)b & O_NONBLOCK_;
        if (b & 0x80000) o->flags |= LX_O_CLOEXEC;
        ret = fd;
        break;
    }
    case 42: {                                                                  /* connect(fd, addr, len) */
        u32 ip; u16 port;
        if (!(s = sock_of((int)a, &ret))) break;
        if (s->local) {                                                         /* to a program listening under a name */
            char name[110];
            int n;
            Sock *l, *t;
            if ((ret = read_unix(b, c, name, &n))) break;
            if (s->state == SK_OPEN) { ret = -LX_EISCONN; break; }
            l = local_find(name, n);
            if (!l || !l->listening || !s->stream) { ret = name[0] ? -C_ENOENT : -C_ECONNREFUSED; break; }
            if (l->nback >= SOCK_BACKLOG) { ret = -C_EAGAIN; may_wait = 1; break; }
            if (!(t = sock_new(1))) { ret = -C_ENOMEM; break; }
            if (!local_join(s, t)) { memset(t, 0, sizeof(*t)); ret = -C_ENOMEM; break; }
            s->cred_pid = l->cred_pid;                                          /* each knows who is at the other end */
            t->cred_pid = current->pid;
            memcpy(t->name, l->name, (u64)l->name_len);                         /* (getsockname on the server's side) */
            t->name_len = l->name_len;
            l->back[l->nback++] = t;
            ret = 0;
            break;
        }
        if ((ret = read_addr(b, c, &ip, &port))) break;
        ret = sock_connect(s, ip, port, fd_nonblock((int)a));
        may_wait = 1;
        break;
    }
    case 44: {                                                                  /* sendto(fd, buf, n, flags, addr, len) */
        u32 ip = 0; u16 port = 0;
        if (!(s = sock_of((int)a, &ret))) break;
        if (c && !user_ok(b, c)) { ret = -C_EFAULT; break; }
        if (e && (ret = read_addr(e, g, &ip, &port))) break;
        ret = sock_send(s, (const u8 *)b, c, ip, port, e != 0);
        may_wait = !(d & 0x40);                                                 /* MSG_DONTWAIT */
        break;
    }
    case 45: {                                                                  /* recvfrom(fd, buf, n, flags, addr, len*) */
        u32 ip = 0; u16 port = 0;
        if (!(s = sock_of((int)a, &ret))) break;
        if (c && !user_ok(b, c)) { ret = -C_EFAULT; break; }                   /* (length 0, no buffer: fine, as on Linux) */
        ret = sock_recv(s, (u8 *)b, c, &ip, &port);
        if (ret >= 0 && e) write_addr(e, g, ip, port);
        may_wait = !(d & 0x40);
        break;
    }
    case 46: case 47:                                                           /* sendmsg / recvmsg(fd, msghdr, flags) */
        if (!(s = sock_of((int)a, &ret))) break;
        ret = one_msg(s, nr == 46, b, c);
        may_wait = !(c & 0x40);
        break;
    case 307: case 299: {                                                       /* sendmmsg / recvmmsg(fd, mmsghdr[], n, flags, ..):
                                                                                   several at once -- glibc asks a name server for the IPv4 and
                                                                                   the IPv6 address together so */
        u64 n = c < 64 ? c : 64, done = 0;
        if (!(s = sock_of((int)a, &ret))) break;
        if (!n || !user_ok(b, n * 64)) { ret = n ? -C_EFAULT : 0; break; }
        for (; done < n; done++) {
            i64 r = one_msg(s, nr == 307, b + done * 64, (int)d);
            if (r < 0) { if (!done) ret = r; break; }                           /* (an error after the first: those that went count) */
            *(u32 *)(b + done * 64 + 56) = (u32)r;                              /* msg_len */
        }
        if (done) ret = (i64)done;
        may_wait = !done && !(d & 0x40);                                        /* (nothing yet: wait for the first) */
        break;
    }
    case 48: if ((s = sock_of((int)a, &ret))) ret = 0; break;                   /* shutdown: closing does it */
    case 49:                                                                    /* bind(fd, addr, len) */
        if (!(s = sock_of((int)a, &ret))) break;
        ret = 0;                                                                /* the network: any address is fine for a client */
        if (s->local) {                                                         /* local: take the name */
            char name[110];
            int n;
            if ((ret = read_unix(b, c, name, &n))) break;
            if (s->name_len) { ret = -LX_EINVAL; break; }
            if (local_find(name, n)) { ret = -LX_EADDRINUSE; break; }
            memcpy(s->name, name, (u64)n);
            s->name_len = n;
            s->bound = 1;
        }
        break;
    case 50:                                                                    /* listen(fd, backlog) */
        if (!(s = sock_of((int)a, &ret))) break;
        if (!s->local) { ret = -C_EACCES; break; }                              /* servers on the network: not for programs yet */
        if (!s->name_len || !s->stream || s->state == SK_OPEN) { ret = -LX_EINVAL; break; }
        s->listening = 1;
        ret = 0;
        break;
    case 43: case 288: {                                                        /* accept(fd, addr, len*), accept4(.., flags) */
        int fd, fl = nr == 288 ? (int)d : 0;
        Sock *t;
        if (!(s = sock_of((int)a, &ret))) break;
        if (!s->local) { ret = -C_EACCES; break; }
        if (!s->listening) { ret = -LX_EINVAL; break; }
        if (!s->nback) { ret = -C_EAGAIN; may_wait = 1; break; }
        if ((fd = fd_free()) >= MAX_FILES) { ret = -C_EMFILE; break; }
        t = s->back[0];
        memmove(s->back, s->back + 1, (u64)(--s->nback) * sizeof(Sock *));
        {
            OpenFile *o = &current->files[fd];
            memset(o, 0, sizeof(*o));
            o->used = 1; o->sock = t;                                           /* (the reference the list held) */
            o->flags = fl & O_NONBLOCK_;
            if (fl & 0x80000) o->flags |= LX_O_CLOEXEC;
        }
        if (b && c) write_unix(b, c, "", 0);
        ret = fd;
        break;
    }
    case 51: case 52: {                                                         /* getsockname, getpeername */
        CNetInfo n;
        if (!(s = sock_of((int)a, &ret))) break;
        if (s->local) {
            if (nr == 52 && !s->peer) { ret = -C_ENOTCONN; break; }
            if (nr == 51) write_unix(b, c, s->name, s->name_len);
            else write_unix(b, c, s->peer->name, s->peer->name_len);
            ret = 0;
            break;
        }
        net_info(&n);
        if (nr == 51) write_addr(b, c, n.ip, 0);
        else if (s->state == SK_OPEN || !s->stream) write_addr(b, c, s->peer_ip, s->peer_port);
        else { ret = -C_ENOTCONN; break; }
        ret = 0;
        break;
    }
    case 53: ret = sock_pair((int)a, (int)b, d); break;                         /* socketpair(family, type, protocol, fds[2]) */
    case 54: if ((s = sock_of((int)a, &ret))) ret = 0; break;                   /* setsockopt: taken as said */
    case 55: {                                                                  /* getsockopt(fd, level, name, value, len*) */
        int v = 0;
        if (!(s = sock_of((int)a, &ret))) break;
        if (!user_ok(d, 4) || !user_ok(e, 4)) { ret = -C_EFAULT; break; }
        if (b == 1 && c == 17 && s->local) {                                    /* SO_PEERCRED: who is at the other end */
            if (!user_ok(d, 12)) { ret = -C_EFAULT; break; }
            ((int *)d)[0] = s->cred_pid; ((int *)d)[1] = 1000; ((int *)d)[2] = 1000;
            *(u32 *)e = 12;
            ret = 0;
            break;
        }
        if (b == 1 && c == 30) v = s->listening;                               /* SO_ACCEPTCONN */
        else if (b == 1 && c == 4) { sock_update(s); v = s->err; s->err = 0; } /* SO_ERROR: how connecting went */
        else if (b == 1 && c == 3) v = s->stream ? 1 : 2;                      /* SO_TYPE */
        else if (b == 1 && (c == 7 || c == 8)) v = 65536;                      /* SO_SNDBUF, SO_RCVBUF */
        *(int *)d = v;
        *(u32 *)e = 4;
        ret = 0;
        break;
    }
    default:
        return 0;
    }
    if (ret == -C_EAGAIN && may_wait && !fd_nonblock((int)a)) return net_wait(f, nr);   /* blocking: wait, then once more */
    return lx_answer(f, ret);
}
