/* Colibri OS -- epoll for Linux programs: wait for many files at once (Python's asyncio and pip, Java's NIO,
   servers ...). An epoll is a file of its own (epoll_create1); epoll_ctl says which files it watches and for
   what, epoll_wait gives the ones that are ready. Whether a file is ready, file_ready says -- poll asks the
   same (linux.c). Watched by number in the program that made it; a closed number drops out by itself.
   Level-triggered; EPOLLET is taken as that too (a program that reads until "empty" is fine with it),
   EPOLLONESHOT switches an entry off after it was reported once. */

#define EP_MAX 128                      /* epolls in the whole system */
#define EP_WATCH 256                    /* files one epoll watches */
enum { EPOLLIN = 0x1, EPOLLOUT = 0x4, EPOLLERR = 0x8, EPOLLHUP = 0x10, EPOLLONESHOT = 1u << 30 };

typedef struct Epoll {
    int refs, n;
    struct { int fd; u32 events; u64 data; } w[EP_WATCH];
} Epoll;
static Epoll epolls[EP_MAX];

static int chardev_poll(struct CharOpen *c, int want);      /* (chardev.c) */
int pipe_ready(Pipe *p, int write_end, int ev);              /* (pipe.c) */

static void ep_ref(Epoll *e) { e->refs++; }
static void ep_unref(Epoll *e) { if (--e->refs <= 0) memset(e, 0, sizeof(*e)); }

/* Is this file ready for ev (POLLIN 1, POLLOUT 4)? The answer has POLLERR 8 / POLLHUP 0x10 too, when so */
static short file_ready(OpenFile *o, short ev) {
    if (!o) return 0x20;                                    /* POLLNVAL */
    if (o->pipe) return (short)pipe_ready(o->pipe, o->wend, ev);
    if (o->chr) return (short)chardev_poll(o->chr, ev);     /* a driver's device: it says */
    if (o->sock) return (short)sock_ready(o->sock, ev);     /* a socket: bytes there, connected ... */
    if (o->ep) return 0;                                    /* (an epoll in an epoll: never ready here) */
    if (o->events) return current->q_head != current->q_tail ? ev & EPOLLIN : 0;   /* a window event waits (SYS_EVENT_FD) */
    return ev & (EPOLLIN | EPOLLOUT);                       /* a file on the disk: always */
}

/* epoll_create1(flags): a new epoll as a file number */
static i64 ep_create(int cloexec) {
    int fd = fd_free();
    Epoll *e = 0;
    if (fd >= MAX_FILES) return -C_EMFILE;
    for (int i = 0; i < EP_MAX && !e; i++) if (!epolls[i].refs) e = &epolls[i];
    if (!e) return -C_ENOMEM;
    memset(e, 0, sizeof(*e));
    e->refs = 1;
    memset(&current->files[fd], 0, sizeof(OpenFile));
    current->files[fd].used = 1;
    current->files[fd].ep = e;
    current->files[fd].flags = cloexec ? 0x80000 : 0;       /* (close-at-exec, loader.c) */
    return fd;
}

static int ep_find(Epoll *e, int fd) { for (int i = 0; i < e->n; i++) if (e->w[i].fd == fd) return i; return -1; }

/* epoll_ctl(epfd, op, fd, event): 1 add, 2 take out, 3 change. event: u32 events, u64 data (12 bytes, packed) */
static i64 ep_ctl(int epfd, int op, int fd, u64 ev) {
    OpenFile *o = fd_get(epfd);
    int at;
    if (!o) return -C_EBADF;
    if (!o->ep || fd == epfd) return -C_EINVAL;
    if (!fd_get(fd)) return -C_EBADF;
    if (op != 2 && !user_ok(ev, 12)) return -C_EFAULT;
    at = ep_find(o->ep, fd);
    if (op == 1) {
        if (at >= 0) return -C_EEXIST;
        if (o->ep->n >= EP_WATCH) return -C_ENOSPC;
        at = o->ep->n++;
        o->ep->w[at].fd = fd;
    } else if (op != 2 && op != 3) return -C_EINVAL;
    else if (at < 0) return -C_ENOENT;
    if (op == 2) { o->ep->w[at] = o->ep->w[--o->ep->n]; return 0; }
    o->ep->w[at].events = *(u32 *)ev;
    o->ep->w[at].data = *(u64 *)(ev + 4);
    return 0;
}

/* epoll_wait: the ready ones into evs (max of them). *wait = 1: none yet, but time left (look again soon) */
static i64 ep_wait(int epfd, u64 evs, int max, i64 ms, int *wait) {
    OpenFile *o = fd_get(epfd);
    Epoll *e;
    int got = 0;
    *wait = 0;
    if (!o) return -C_EBADF;
    if (!(e = o->ep) || max <= 0) return -C_EINVAL;
    if (!user_ok(evs, (u64)max * 12)) return -C_EFAULT;
    for (int i = 0; i < e->n && got < max; i++) {
        OpenFile *t = fd_get(e->w[i].fd);
        u32 want = e->w[i].events, rev;
        if (!t) { e->w[i--] = e->w[--e->n]; continue; }    /* closed: no longer watched */
        rev = (u32)(u16)file_ready(t, (short)(want & (EPOLLIN | EPOLLOUT))) & (want | EPOLLERR | EPOLLHUP);
        if (!rev || !(want & 0xFFFF)) continue;
        *(u32 *)(evs + got * 12) = rev;
        *(u64 *)(evs + got * 12 + 4) = e->w[i].data;
        got++;
        if (want & EPOLLONESHOT) e->w[i].events = 0;         /* reported: off until epoll_ctl changes it */
    }
    if (!got && ms) {
        if (!current->net_deadline) current->net_deadline = ticks + (ms < 0 ? (u64)1 << 62 : (u64)ms);
        if (ticks < current->net_deadline) { *wait = 1; return 0; }
    }
    current->net_deadline = 0;
    return got;
}
