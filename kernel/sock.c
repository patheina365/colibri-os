/* Colibri OS -- the network for Linux programs (Python, Java, pip ...): socket, connect, send, recv, poll.

   Every program asks the system, and the system does it: the kernel's own TCP (net.c) carries a
   socket's bytes. There is no UDP for programs (yet); but a question to a name server (UDP, port 53) is
   answered by the kernel itself with its own name lookup (net_dns), so getaddrinfo works.

   Who may: the programs on the list /system/privacy/no-network.txt get no network at all, Colibri's
   own calls (tcp_connect, dns, ping) neither. One program or folder a line, "/apps/browser" or
   "/system/runtimes/python"; changing it needs sudo (Settings > Privacy, the command "privacy"). */

static Frame *lx_answer(Frame *f, i64 ret);               /* (linux.c) */

#define SOCK_MAX 64
#define NO_NETWORK "/system/privacy/no-network.txt"
enum { SK_NEW = 1, SK_CONNECTING, SK_OPEN, SK_FAILED };
enum { LX_EAFNOSUPPORT = 97, LX_EINPROGRESS = 115, LX_EALREADY = 114, LX_EISCONN = 106, LX_ENOTSOCK = 88, LX_EDESTADDRREQ = 89 };

typedef struct Sock {
    int refs, stream, state, err, tcp, pid;
    Pipe *in, *out;                     /* a local pair (socketpair): two pipes, one each way; no network */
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
static Sock socks[SOCK_MAX];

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
        if (!socks[i].refs) {
            Sock *s = &socks[i];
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
    memset(s, 0, sizeof(*s));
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
    if (!s->stream) { s->peer_ip = ip; s->peer_port = port; return 0; }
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
    if (s->out) return pipe_write(s->out, buf, n);       /* a local pair */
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
    if (s->in) return pipe_read(s->in, buf, n);           /* a local pair */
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
    if (s->in) return pipe_ready(s->in, 0, want & 1) | pipe_ready(s->out, 1, want & 4);   /* a local pair */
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
        if ((fd[k] = fd_free()) >= MAX_FILES || !(s[k] = sock_new(1)) || !(p[k] = pipe_new())) break;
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
        memset(o, 0, sizeof(*o));
        o->used = 1; o->sock = s[k];
        o->flags = type & O_NONBLOCK_;
        if (type & 0x80000) o->flags |= LX_O_CLOEXEC;
        ((int *)fds)[k] = fd[k];
    }
    return 0;
}

/* socket and friends; 0 if it is none of these. Calls that would wait (and may) come again later */
static Frame *lx_sockets(Frame *f) {
    u64 nr = f->rax, a = f->rdi, b = f->rsi, c = f->rdx, d = f->r10, e = f->r8, g = f->r9;
    i64 ret = -C_ENOSYS;
    int may_wait = 0;
    Sock *s = 0;
    switch (nr) {
    case 41: {                                                                  /* socket(family, type, protocol) */
        int type = (int)b & 0xF, fd;
        OpenFile *o;
        if (a != 2) { ret = -LX_EAFNOSUPPORT; break; }                          /* IPv4 only: others fall back to it */
        if (type != 1 && type != 2) { ret = -LX_EAFNOSUPPORT; break; }
        if (!net_allowed(current->path)) { ret = -C_EACCES; break; }            /* Privacy: no network for it */
        if ((fd = fd_free()) >= MAX_FILES) { ret = -C_EMFILE; break; }
        if (!(s = sock_new(type == 1))) { ret = -C_EMFILE; break; }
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
        if ((ret = read_addr(b, c, &ip, &port))) break;
        ret = sock_connect(s, ip, port, fd_nonblock((int)a));
        may_wait = 1;
        break;
    }
    case 44: {                                                                  /* sendto(fd, buf, n, flags, addr, len) */
        u32 ip = 0; u16 port = 0;
        if (!(s = sock_of((int)a, &ret))) break;
        if (!user_ok(b, c)) { ret = -C_EFAULT; break; }
        if (e && (ret = read_addr(e, g, &ip, &port))) break;
        ret = sock_send(s, (const u8 *)b, c, ip, port, e != 0);
        may_wait = !(d & 0x40);                                                 /* MSG_DONTWAIT */
        break;
    }
    case 45: {                                                                  /* recvfrom(fd, buf, n, flags, addr, len*) */
        u32 ip = 0; u16 port = 0;
        if (!(s = sock_of((int)a, &ret))) break;
        if (!user_ok(b, c)) { ret = -C_EFAULT; break; }
        ret = sock_recv(s, (u8 *)b, c, &ip, &port);
        if (ret >= 0 && e) write_addr(e, g, ip, port);
        may_wait = !(d & 0x40);
        break;
    }
    case 46: case 47: {                                                         /* sendmsg / recvmsg(fd, msghdr, flags): the first piece */
        u64 *m = (u64 *)b, *iov;
        if (!(s = sock_of((int)a, &ret))) break;
        if (!user_ok(b, 56)) { ret = -C_EFAULT; break; }
        iov = (u64 *)m[2];
        if (!m[3] || !user_ok((u64)iov, 16) || !user_ok(iov[0], iov[1])) { ret = -C_EFAULT; break; }
        if (nr == 46) {
            u32 ip = 0; u16 port = 0;
            if (m[0] && (ret = read_addr(m[0], (u32)m[1], &ip, &port))) break;
            ret = sock_send(s, (const u8 *)iov[0], iov[1], ip, port, m[0] != 0);
        } else {
            u32 ip = 0; u16 port = 0;
            ret = sock_recv(s, (u8 *)iov[0], iov[1], &ip, &port);
            if (ret >= 0 && m[0] && user_ok((u64)&m[1], 4)) write_addr(m[0], (u64)&m[1], ip, port);
            if (ret >= 0) { m[5] = 0; *(int *)&m[6] = 0; }                     /* no extra data, no flags */
        }
        may_wait = !(c & 0x40);
        break;
    }
    case 48: if ((s = sock_of((int)a, &ret))) ret = 0; break;                   /* shutdown: closing does it */
    case 49: if ((s = sock_of((int)a, &ret))) ret = 0; break;                   /* bind: any address is fine for a client */
    case 50: case 43: case 288:                                                 /* listen, accept, accept4: not for programs yet */
        if ((s = sock_of((int)a, &ret))) ret = -C_EACCES;
        break;
    case 51: case 52: {                                                         /* getsockname, getpeername */
        CNetInfo n;
        if (!(s = sock_of((int)a, &ret))) break;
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
        if (b == 1 && c == 4) { sock_update(s); v = s->err; s->err = 0; }       /* SO_ERROR: how connecting went */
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
