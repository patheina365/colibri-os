/* See stream.h. How it stays quick on every line: the viewer says which picture it shows.
   Only AHEAD pictures (and not more data than the line carries in a moment) are on their way at
   a time; what changes meanwhile goes into the next one together. So nothing piles up, pictures
   are left out instead. When the way gets long, the quality goes down, then slowly up again;
   when the screen stands still, the blurry parts are made sharp, piece by piece. Nothing changes: nothing is sent. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <colibri.h>
#include "stream.h"

#define AHEAD       3           /* pictures on their way */
#define AHEAD_MS    150         /* ... and data for so long */
#define PICTURE_MS  16          /* at most 60 a second */
#define SLOW_MS     150         /* so much longer than the best: the line is full */
#define STILL_MS    300         /* nothing new for so long: make it sharp */
#define LITTLE      40          /* less than 1/40 of the picture is new: as good as it stands still (a clock, typing) */
#define PIECE_MIN   4000        /* ... in pieces: bytes */
#define PIECE_MAX   60000
#define SILENT_MS   12000       /* no sign of life from the viewer */

StreamInfo stream;

static char question[64];
static int capture = -1, most, quality, paused, over;
static CVideo *video;
static uint32_t *pixels;
static int need_key, mouse_x, mouse_y;
static int blurry;                                      /* the viewer has parts in a lower quality than "most" */
static uint32_t number;                                 /* of the last picture */
static struct { uint32_t number; int bytes, fills; uint64_t at; } way[AHEAD];      /* on their way, oldest first */
static int way_n;
static int best_delay, delay, line_rate, slow_n;               /* ms; bytes a second, 0 = not known */
static uint64_t next_picture, last_change, last_heard, last_seen, slow_at, good_since, second;
static int pictures, bytes;

/* --- The connection -------------------------------------------------------------------- */
static uint8_t *out;                                    /* what waits for it */
static int out_n, out_at, out_max;

static void put(const void *p, int n) {
    if (out_at == out_n) out_at = out_n = 0;
    if (out_n + n > out_max) {
        uint8_t *more = realloc(out, (size_t)(out_n + n) * 2);
        if (!more) { over = 1; return; }
        out = more;
        out_max = (out_n + n) * 2;
    }
    memcpy(out + out_n, p, (size_t)n);
    out_n += n;
}
static void packet(char kind, const void *head, int head_n, const void *data, int n) {
    unsigned all = (unsigned)(1 + head_n + n);
    uint8_t h[5] = {(uint8_t)(all >> 24), (uint8_t)(all >> 16), (uint8_t)(all >> 8), (uint8_t)all, (uint8_t)kind};
    put(h, 5);
    put(head, head_n);
    put(data, n);
    bytes += 5 + head_n + n;
}
static void say(const char *text) { packet('s', text, (int)strlen(text), "", 0); }
static void flush(void) {
    while (out_at < out_n) {
        int n = (int)write(1, out + out_at, (size_t)(out_n - out_at));
        if (n <= 0) return;                             /* (it takes no more right now) */
        out_at += n;
    }
}

/* --- What the viewer says ------------------------------------------------------------------- */
static void picture_seen(uint32_t n) {
    uint64_t now = c_millis();
    int k = 0, size = 0, fills = 0, ms, way_ms;
    for (; k < way_n && way[k].number <= n; k++) { size += way[k].bytes; fills |= way[k].fills; }
    if (!k) return;
    ms = (int)(now - way[k - 1].at);
    way_ms = (int)(now - (last_seen > way[0].at ? last_seen : way[0].at));
    last_seen = now;
    way_n -= k;
    memmove(way, way + k, (size_t)way_n * sizeof(way[0]));
    delay = delay < 0 ? ms : (delay * 3 + ms) / 4;
    if (best_delay < 0 || ms < best_delay) best_delay = ms;
    if (size > 8000) {                                  /* (small ones say nothing about how much goes through) */
        int rate = (int)((long long)size * 1000 / (way_ms > 0 ? way_ms : 1));
        line_rate = line_rate ? (line_rate * 3 + rate) / 4 : rate;
    }
    if (fills) return;                                  /* (it takes its time on every line) */
    if (ms - best_delay > SLOW_MS) {
        good_since = now;
        if (slow_n++ && now - slow_at > 300 && quality > STREAM_QUALITY_MIN) {
            slow_at = now;
            quality = quality * 85 / 100 < STREAM_QUALITY_MIN ? STREAM_QUALITY_MIN : quality * 85 / 100;
        }
    } else {
        slow_n = 0;                                     /* (a single late one says nothing: the first, for example) */
        if (now - good_since > 1000 && quality < most) {
            good_since = now;
            quality = quality + 5 > most ? most : quality + 5;
        }
    }
}
static void listen(void) {
    static char line[40];
    static int n;
    char in[256];
    int got;
    while ((got = (int)read(0, in, sizeof(in))) > 0) {
        last_heard = c_millis();
        for (int i = 0; i < got; i++) {
            if (in[i] != '\n') { if (n < (int)sizeof(line) - 1) line[n++] = in[i]; continue; }
            line[n] = 0;
            n = 0;
            if (line[0] == 'a') picture_seen((uint32_t)strtoul(line + 1, 0, 10));
            if (line[0] == 'g') stream.watched = 1;
            if (line[0] == 'p') stream.watched = 0;
            if (line[0] == 'k') { need_key = 1; way_n = 0; mouse_x = -2; }
        }
    }
    if (got == 0 || c_millis() - last_heard > SILENT_MS) over = 1;      /* the connection is gone */
}

/* --- The picture ---------------------------------------------------------------------------------- */
static int room_on_the_line(void) {
    int size = 0;
    if (out_at < out_n || way_n == AHEAD) return 0;
    for (int i = 0; i < way_n; i++) size += way[i].bytes;
    return !way_n || !line_rate || size < (int)((long long)line_rate * AHEAD_MS / 1000);
}

/* fills: a whole picture or a piece of sharpening. It is as large as the line can carry, so it does not say that the line is slow */
static void send_picture(const uint8_t *data, int size, int key, int fills, uint64_t start) {
    int cost = (int)(c_millis() - start);
    uint8_t head[5];
    number++;
    head[0] = (uint8_t)(number >> 24); head[1] = (uint8_t)(number >> 16); head[2] = (uint8_t)(number >> 8); head[3] = (uint8_t)number;
    head[4] = (uint8_t)key;
    packet('v', head, 5, data, size);
    way[way_n].number = number;
    way[way_n].bytes = size;
    way[way_n].fills = fills;
    way[way_n++].at = start;
    next_picture = start + (uint64_t)(cost * 3 / 2 > PICTURE_MS ? cost * 3 / 2 : PICTURE_MS);     /* (two thirds of a core at most) */
}

static void sharpen(uint64_t start) {
    const uint8_t *data;
    int piece = line_rate ? (int)((long long)line_rate * AHEAD_MS / 1000) : PIECE_MAX, size;
    c_video_quality(video, most);
    size = c_video_sharpen(video, piece < PIECE_MIN ? PIECE_MIN : piece > PIECE_MAX ? PIECE_MAX : piece, &data);
    if (size > 0) send_picture(data, size, 0, 1, start);
    else blurry = 0;                                    /* (or no memory: the next picture tells) */
}

static void picture(CCapture *c) {
    uint64_t start = c_millis();
    const uint8_t *data;
    int key = need_key, use = quality, area = 0, n, size;
    n = c_capture_frame(capture, c, pixels, key);
    if (n < 0) return;                                  /* (it has ended: the next look at its state says so) */
    if (!n && !key) {
        if (blurry && start - last_change >= STILL_MS) sharpen(start);
        return;
    }
    for (int i = 0; i < n; i++) area += c->changed[i].w * c->changed[i].h;
    if (area < c->w * c->h / LITTLE) use = most;        /* (typing, a clock: cheap, and sharp at once) */
    else last_change = start;
    c_video_quality(video, use);
    size = c_video_frame(video, pixels, c->changed, n, key, &data);
    if (size < 0) { say("error The video could not be made."); over = 1; }
    if (size <= 0) return;
    need_key = 0;
    if (use < most) blurry = 1;
    pictures++;
    send_picture(data, size, key, key, start);
}

static void pointer(const CCapture *c) {
    uint8_t p[4] = {(uint8_t)(c->mouse_x >> 8), (uint8_t)c->mouse_x, (uint8_t)(c->mouse_y >> 8), (uint8_t)c->mouse_y};
    if (c->mouse_x == mouse_x && c->mouse_y == mouse_y) return;
    mouse_x = c->mouse_x;
    mouse_y = c->mouse_y;
    packet('m', p, 4, "", 0);
}

static void each_second(uint64_t now) {
    uint8_t p[3];
    if (now - second < 1000) return;
    /* (our window is in the picture, too: so few are only its own numbers and the clock, and then they stand still) */
    stream.fps = pictures > 2 ? pictures : 0;
    if (stream.fps || stream.delay < 0) stream.delay = delay;
    stream.rate = stream.fps ? (long long)bytes * 1000 / (long long)(now - second) : 0;
    stream.quality = quality;
    second = now;
    pictures = bytes = 0;
    p[0] = (uint8_t)stream.quality;
    p[1] = (uint8_t)(delay >> 8);
    p[2] = (uint8_t)delay;
    packet('i', p, 3, "", 0);
}

static void say_on(void) {
    char t[40];
    if (stream.locked) { say("locked"); return; }
    snprintf(t, sizeof(t), "on %d %d", stream.w, stream.h);
    say(t);
}

/* --- From outside ------------------------------------------------------------------------------------- */
/* The question at the PC. While it is locked nobody can answer: it comes as soon as somebody is back */
static void ask(uint64_t now) {
    static uint64_t next;
    if (now < next) return;
    next = now + 500;
    if ((capture = c_capture_ask(question)) >= 0) say("asking");
    else if (capture != -C_EAGAIN) { say("error The PC cannot show its screen right now."); over = 1; }
    else if (!stream.locked) { stream.locked = 1; say("locked"); }
}

void stream_start(const char *to, int q) {
    fcntl(0, F_SETFL, O_NONBLOCK);
    fcntl(1, F_SETFL, O_NONBLOCK);
    put("COLIBRI-STREAM 1\n", 17);
    last_heard = second = c_millis();
    stream.delay = delay = best_delay = -1;
    stream.state = C_CAPTURE_ASKING;
    most = quality = stream.quality = q;
    mouse_x = -2;
    snprintf(question, sizeof(question), "Show the screen on “%s”", to);
}

static int begin(const CCapture *c) {
    stream.w = c->w;
    stream.h = c->h;
    pixels = malloc((size_t)c->w * (size_t)c->h * 4);
    video = c_video_new(c->w, c->h, quality);
    if (!pixels || !video) { say("error The PC has not enough memory for this."); return 0; }
    need_key = 1;
    stream.locked = c->paused;
    say_on();
    return 1;
}

int stream_step(void) {
    CCapture c;
    uint64_t now = c_millis();
    int was = stream.state;
    listen();
    if (over) return -1;
    memset(&c, 0, sizeof(c));
    if (capture < 0) ask(now);
    if (capture >= 0) stream.state = c_capture_state(capture, &c);
    if (stream.state == C_CAPTURE_REFUSED) say("refused");
    else if (stream.state != C_CAPTURE_ASKING && stream.state != C_CAPTURE_ON) say("ended");
    if (stream.state != C_CAPTURE_ASKING && stream.state != C_CAPTURE_ON) { stream_end(); return -1; }
    if (stream.state == C_CAPTURE_ON) {
        if (was != C_CAPTURE_ON && !begin(&c)) { stream_end(); return -1; }
        if (c.paused != stream.locked) { stream.locked = c.paused; say_on(); }
        if (stream.watched && !paused && !c.paused) {
            flush();
            if (out_at == out_n) { pointer(&c); flush(); }
            if (now >= next_picture && room_on_the_line()) picture(&c);
        }
    }
    each_second(now);
    flush();
    if (over) { stream_end(); return -1; }
    return out_at < out_n ? 1 : way_n ? 4 : stream.state == C_CAPTURE_ON && stream.watched && !paused ? PICTURE_MS : 50;
}

void stream_quality(int q) {
    most = q;
    blurry = 1;                                         /* (perhaps: sharpen finds out) */
    if (quality > most) quality = most;
}
void stream_pause(int on) { paused = on; }

void stream_end(void) {
    uint64_t until = c_millis() + 1000;
    if (!over && (stream.state == C_CAPTURE_ON || stream.state == C_CAPTURE_ASKING)) say("ended");
    if (capture >= 0) c_capture_end(capture);
    capture = -1;
    while (out_at < out_n && c_millis() < until) { flush(); usleep(2000); }
    if (video) c_video_free(video);
    video = 0;
    free(pixels);
    pixels = 0;
    over = 1;
}
