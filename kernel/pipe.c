/* Colibri OS -- pipes: a pipe carries bytes from one program to another
   ("ls | grep x", and a command's output to the Terminal window).

   A pipe is a ring in the kernel (64 KB like Linux; a local connection's 256 KB: an X11 program sends
   whole pictures through it, and a small ring made every picture wait many times) with two ends: programs write into
   one end and read from the other. Reading an empty pipe waits until bytes
   come; when every writer has closed its end, reading gives 0 = "the end".
   Writing into a full pipe waits until the reader took some; when nobody
   reads any more, the writer is ended (like SIGPIPE on Linux) -- otherwise
   "yes | head" would run forever. A program that ignores that signal gets -C_EPIPE.

   A pipe made by the Terminal for a command is marked as a terminal ("tty"):
   then the program can ask its window size and switch the echo off (sudo
   does that for the password) -- the Linux calls ioctl TCGETS/TCSETS and
   TIOCGWINSZ work on it. */

#define PIPE_SIZE (64 * 1024)                 /* a pipe (|, pipe()) */
#define PIPE_SIZE_SOCKET (256 * 1024)         /* a local connection (sock.c) */
#define MAX_PIPES 1024                  /* (every local connection takes two; the buffer comes when used) */

typedef struct Pipe {
    int used, readers, writers;
    u8 *buf;
    u32 head, count;                /* bytes start at head, count of them */
    u32 size;                       /* of buf */
    int tty;                        /* made by the Terminal for a command */
    u32 lflag;                      /* termios c_lflag: ECHO 0x8, ICANON 0x2 */
    u16 rows, cols;                 /* the Terminal window, in characters */
} Pipe;

static Pipe pipes[MAX_PIPES];

Pipe *pipe_new(u32 size) {
    u64 f = irq_save();
    for (int i = 0; i < MAX_PIPES; i++) {
        Pipe *p = &pipes[i];
        if (p->used) continue;
        memset(p, 0, sizeof(*p));
        p->buf = (u8 *)pages_alloc(size / PAGE_SIZE);
        if (!p->buf) break;
        p->size = size;
        p->used = 1;
        p->readers = p->writers = 1;
        p->lflag = 0x8 | 0x2;       /* echo on, line by line */
        p->rows = 24;
        p->cols = 80;
        irq_restore(f);
        return p;
    }
    irq_restore(f);
    return 0;
}

/* one more owner of an end (a copy into a new program, dup) */
void pipe_ref(Pipe *p, int write_end) {
    if (write_end) p->writers++; else p->readers++;
}

/* an end closed (close, or its program ended) */
void pipe_unref(Pipe *p, int write_end) {
    u64 f = irq_save();
    if (write_end) p->writers--; else p->readers--;
    if (p->readers <= 0 && p->writers <= 0) {
        pages_free((u64)p->buf, p->size / PAGE_SIZE);
        p->buf = 0;
        p->used = 0;
    }
    irq_restore(f);
}

/* ready for ev (POLLIN 1, POLLOUT 4)? Read end: bytes there; POLLHUP 0x10 when no writer is left.
   Write end: room left; POLLERR 8 when nobody reads any more (poll, epoll: epoll.c) */
int pipe_ready(Pipe *p, int write_end, int ev) {
    int r = 0;
    if (write_end) {
        if (p->readers <= 0) r |= 8;
        else if (p->count < p->size) r |= 4;
    } else {
        if (p->count) r |= 1;
        if (p->writers <= 0) r |= 0x10;
    }
    return r & (ev | 8 | 0x10);
}

/* bytes read; 0 = the end (no writer left); -C_EAGAIN = empty, wait */
i64 pipe_read(Pipe *p, u8 *dst, u64 n) {
    u64 got = 0;
    if (!p->count) return p->writers > 0 ? -C_EAGAIN : 0;
    while (got < n && p->count) {
        u64 run = p->size - p->head;
        if (run > p->count) run = p->count;
        if (run > n - got) run = n - got;
        memcpy(dst + got, p->buf + p->head, run);
        p->head = (p->head + run) % p->size;
        p->count -= run;
        got += run;
    }
    return got;
}

/* bytes written (maybe fewer than n); -C_EAGAIN = full, wait;
   -C_EPIPE = nobody reads any more */
i64 pipe_write(Pipe *p, const u8 *src, u64 n) {
    u64 put = 0;
    if (p->readers <= 0) return -C_EPIPE;
    if (p->count == p->size) return -C_EAGAIN;
    while (put < n && p->count < p->size) {
        u32 tail = (p->head + p->count) % p->size;
        u64 run = tail >= p->head ? p->size - tail : p->head - tail;    /* to the end, or up to the unread bytes */
        if (run > n - put) run = n - put;
        memcpy(p->buf + tail, src + put, run);
        p->count += run;
        put += run;
    }
    return put;
}
