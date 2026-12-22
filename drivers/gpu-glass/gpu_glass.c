/* gpu-glass: Colibri's frosted glass on the graphics card. A glibc program for Colibri's Linux layer that talks to
   a Vulkan driver directly (Nvidia's ICD, libGLX_nvidia, without the Vulkan loader).

     gpu-glass [folder]        (sudo) hands the kernel memory the card reaches: the screen is drawn there from now on,
                               and the screen's core asks for each glass through a mailbox at its end (sdk/abi.h,
                               CGpuGlass / CGlassMail; kernel/gfx.c). The card does it (glass.comp, the same integer
                               maths as the processor's pgfx_glass) without one system call, so it works while the
                               screen's core holds the kernel lock. Ends: the kernel draws on the processor again.
     gpu-glass test [folder]   the card against the processor (pgfx_glass, copied below) on a test picture: the same
                               to the pixel? how fast? how many system calls (ioctl, poll, raw syscall are counted)?
   folder: where the card maker's Vulkan libraries are (default /documents/nvtest); glass.spv is taken from there
   or else from /drivers/gpu-glass.

   No Vulkan or glibc headers here: the few types are written out (x86-64 layout).
   Build (<glibc> = extern.nosync/linux-dl/glibc/root/usr/lib/x86_64-linux-gnu):
     glslangValidator -V --target-env vulkan1.1 glass.comp -o glass.spv
     clang -target x86_64-linux-gnu -O2 -fPIC -ffreestanding -fno-stack-protector -c gpu_glass.c
     ld.lld -pie --export-dynamic --dynamic-linker=/lib64/ld-linux-x86-64.so.2 gpu_glass.o <glibc>/libc.so.6 -o gpu-glass */

typedef unsigned long size_t;
typedef unsigned long long u64;
typedef unsigned int u32;
typedef int i32;
typedef unsigned char u8;

int printf(const char *, ...);
int snprintf(char *, size_t, const char *, ...);
void *malloc(size_t);
void free(void *);
void *memcpy(void *, const void *, size_t);
void *memset(void *, int, size_t);
int strcmp(const char *, const char *);
void *dlopen(const char *, int);
void *dlsym(void *, const char *);
char *dlerror(void);
int setenv(const char *, const char *, int);
int unsetenv(const char *);
typedef struct FILE FILE;
FILE *fopen(const char *, const char *);
size_t fread(void *, size_t, size_t, FILE *);
int fclose(FILE *);
int fflush(FILE *);
int setvbuf(FILE *, char *, int, size_t);
extern FILE *stdout;
struct timespec { long tv_sec, tv_nsec; };
int clock_gettime(int, struct timespec *);
void exit(int);
#define RTLD_NOW 2
#define RTLD_GLOBAL 0x100

/* --- counting the system calls Nvidia's library makes (these win over glibc's: --export-dynamic) --- */
static volatile long n_ioctl, n_poll, n_syscall, last_req, last_nr, in_call;   /* in_call: 1 ioctl, 2 poll, 3 syscall */
static long raw6(long nr, long a, long b, long c, long d, long e, long f) {
    long r;
    register long r10 __asm__("r10") = d, r8 __asm__("r8") = e, r9 __asm__("r9") = f;
    __asm__ volatile("syscall" : "=a"(r) : "a"(nr), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
    return r;
}
static int *errno_at(void) { extern int *__errno_location(void); return __errno_location(); }
static long answer(long r) { if (r < 0 && r > -4096) { *errno_at() = (int)-r; return -1; } return r; }
int ioctl(int fd, unsigned long req, void *arg) {
    long r;
    n_ioctl++; last_req = (long)req; in_call = 1;
    r = raw6(16, fd, (long)req, (long)arg, 0, 0, 0);
    in_call = 0;
    return (int)answer(r);
}
struct pollfd;
int poll(struct pollfd *p, unsigned long n, int ms) {
    long r;
    n_poll++; in_call = 2; last_nr = ms;
    r = raw6(7, (long)p, (long)n, ms, 0, 0, 0);
    in_call = 0;
    return (int)answer(r);
}
long syscall(long nr, long a, long b, long c, long d, long e, long f) {
    long r;
    n_syscall++; in_call = 3; last_nr = nr;
    r = raw6(nr, a, b, c, d, e, f);
    in_call = 0;
    return answer(r);
}
/* the quiet ones a driver library makes all the time (time, yield, who am I): counted too */
static volatile long n_clock, n_yield, n_misc;
struct timespec;
int clock_gettime(int clk, struct timespec *t) { n_clock++; return (int)answer(raw6(228, clk, (long)t, 0, 0, 0, 0)); }
int sched_yield(void) { n_yield++; return (int)answer(raw6(24, 0, 0, 0, 0, 0, 0)); }
int getpid(void) { n_misc++; return (int)raw6(39, 0, 0, 0, 0, 0, 0); }
int gettid(void) { n_misc++; return (int)raw6(186, 0, 0, 0, 0, 0, 0); }
struct timeval;
int gettimeofday(struct timeval *tv, void *tz) { n_clock++; return (int)answer(raw6(96, (long)tv, (long)tz, 0, 0, 0, 0)); }
/* a watchdog: every 5 s, where the program is (when a step hangs) */
typedef unsigned long pthread_t;
int pthread_create(pthread_t *, const void *, void *(*)(void *), void *);
unsigned int sleep(unsigned int);
int printf(const char *, ...);
static void *watchdog(void *arg) {
    (void)arg;
    for (;;) {
        sleep(5);
        printf("  (watchdog: %ld ioctl, last %lx; %ld poll; %ld syscall, last nr/ms %ld; now in %s)\n", n_ioctl, last_req, n_poll,
               n_syscall, last_nr, in_call == 1 ? "ioctl" : in_call == 2 ? "poll" : in_call == 3 ? "syscall" : "none of these");
    }
    return 0;
}

static double now_ms(void) { struct timespec t; clock_gettime(1, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }

/* --- the glass on the processor: kernel/gfx.c's pgfx_glass, one core, no clipping beyond the screen --- */
static int PW, PH;
static u32 gfx_blend(u32 d, u32 s, u32 a) {
    u32 rb, g;
    if (a >= 255) return s;
    if (a == 0) return d;
    rb = (s & 0xFF00FF) * a + (d & 0xFF00FF) * (255 - a);
    rb = ((rb + 0x800080 + ((rb >> 8) & 0xFF00FF)) >> 8) & 0xFF00FF;
    g = (s & 0xFF00) * a + (d & 0xFF00) * (255 - a);
    g = ((g + 0x8000 + ((g >> 8) & 0xFF00)) >> 8) & 0xFF00;
    return rb | g;
}
static u32 gfx_saturate(u32 p, int amount) {
    int r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
    int l = (r * 77 + g * 150 + b * 29) >> 8;
    r = l + (r - l) * amount / 256; g = l + (g - l) * amount / 256; b = l + (b - l) * amount / 256;
    if (r < 0) r = 0; if (g < 0) g = 0; if (b < 0) b = 0;
    if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255;
    return (u32)(r << 16 | g << 8 | b);
}
static u32 gfx_lerp(u32 a, u32 b, int f) {
    u32 rb = ((a & 0xFF00FF) * (256 - f) + (b & 0xFF00FF) * f) >> 8;
    u32 g = ((a & 0xFF00) * (256 - f) + (b & 0xFF00) * f) >> 8;
    return (rb & 0xFF00FF) | (g & 0xFF00);
}
static unsigned long long isqrt64(unsigned long long v) {
    unsigned long long r = 0, bit = 1ull << 62;
    while (bit > v) bit >>= 2;
    while (bit) { if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; } else r >>= 1; bit >>= 2; }
    return r;
}
static int circle_coverage(int px, int py, int cx, int cy, int r) {
    long long dx = (long long)px * 256 + 128 - (long long)cx * 256, dy = (long long)py * 256 + 128 - (long long)cy * 256;
    long long d = (long long)r * 256 - (long long)isqrt64((unsigned long long)(dx * dx + dy * dy)) + 128;
    return d <= 0 ? 0 : d >= 256 ? 256 : (int)d;
}
static int round_rect_coverage(int lx, int ly, int w, int h, int r) {
    if (r <= 0) return 256;
    if (lx < r && ly < r) return circle_coverage(lx, ly, r, r, r);
    if (lx >= w - r && ly < r) return circle_coverage(w - 1 - lx, ly, r, r, r);
    if (lx < r && ly >= h - r) return circle_coverage(lx, h - 1 - ly, r, r, r);
    if (lx >= w - r && ly >= h - r) return circle_coverage(w - 1 - lx, h - 1 - ly, r, r, r);
    return 256;
}
static void box_rows(u32 *b, int w, int h, int r) {
    static u32 line[4096];
    int n = 2 * r + 1, inv = 65536 / n;
    for (int y = 0; y < h; y++) {
        u32 *row = b + (u64)y * w, sr = 0, sg = 0, sb = 0;
        for (int x = -r; x <= r; x++) { u32 p = row[x < 0 ? 0 : x >= w ? w - 1 : x]; sr += (p >> 16) & 255; sg += (p >> 8) & 255; sb += p & 255; }
        for (int x = 0; x < w; x++) {
            u32 p, q;
            line[x] = ((sr * inv >> 16) << 16) | ((sg * inv >> 16) << 8) | (sb * inv >> 16);
            p = row[x + r + 1 >= w ? w - 1 : x + r + 1];
            q = row[x - r < 0 ? 0 : x - r];
            sr += ((p >> 16) & 255) - ((q >> 16) & 255); sg += ((p >> 8) & 255) - ((q >> 8) & 255); sb += (p & 255) - (q & 255);
        }
        memcpy(row, line, (size_t)w * 4);
    }
}
static void box_cols(u32 *b, int w, int h, int r) {
    static u32 col[4096];
    int n = 2 * r + 1, inv = 65536 / n;
    for (int x = 0; x < w; x++) {
        u32 sr = 0, sg = 0, sb = 0;
        for (int y = -r; y <= r; y++) { u32 p = b[(u64)(y < 0 ? 0 : y >= h ? h - 1 : y) * w + x]; sr += (p >> 16) & 255; sg += (p >> 8) & 255; sb += p & 255; }
        for (int y = 0; y < h; y++) {
            u32 p, q;
            col[y] = ((sr * inv >> 16) << 16) | ((sg * inv >> 16) << 8) | (sb * inv >> 16);
            p = b[(u64)(y + r + 1 >= h ? h - 1 : y + r + 1) * w + x];
            q = b[(u64)(y - r < 0 ? 0 : y - r) * w + x];
            sr += ((p >> 16) & 255) - ((q >> 16) & 255); sg += ((p >> 8) & 255) - ((q >> 8) & 255); sb += (p & 255) - (q & 255);
        }
        for (int y = 0; y < h; y++) b[(u64)y * w + x] = col[y];
    }
}

typedef struct { i32 x, y, w, h, r, rx, ry, rw, rh, ex, ey, ew, eh, sw, sh, gs, lg, pw, k; u32 tint; i32 pass; } Job;

static void job_make(Job *g, int x, int y, int w, int h, int r, u32 tint, int blur, int scale) {
    int margin = blur + blur / 2;
    memset(g, 0, sizeof(*g));
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    g->x = x; g->y = y; g->w = w; g->h = h; g->r = r;
    g->rx = x < 0 ? 0 : x; g->ry = y < 0 ? 0 : y;
    g->rw = (x + w > PW ? PW : x + w) - g->rx; g->rh = (y + h > PH ? PH : y + h) - g->ry;
    g->gs = 4 * scale; g->lg = g->gs == 8 ? 3 : g->gs == 16 ? 4 : 2;
    g->ex = (g->rx - margin) & ~(g->gs - 1); g->ey = (g->ry - margin) & ~(g->gs - 1);
    if (g->ex < 0) g->ex = 0;
    if (g->ey < 0) g->ey = 0;
    g->ew = g->rx + g->rw + margin - g->ex; g->eh = g->ry + g->rh + margin - g->ey;
    if (g->ex + g->ew > PW) g->ew = PW - g->ex;
    if (g->ey + g->eh > PH) g->eh = PH - g->ey;
    g->sw = (g->ew + g->gs - 1) >> g->lg; g->sh = (g->eh + g->gs - 1) >> g->lg;
    g->pw = PW;
    g->k = blur > 0 ? (blur / (2 * g->gs) > 0 ? blur / (2 * g->gs) : 1) : 0;
    g->tint = tint;
}

static void cpu_glass(u32 *back, const Job *g, int blur) {
    u32 *small = malloc((size_t)g->sw * g->sh * 4), *mixed = malloc((size_t)g->sw * 4);
    u32 ta = g->tint >> 24, tc = g->tint & 0xFFFFFF;
    for (int j = 0; j < g->sh; j++) {
        int y0 = g->ey + (j << g->lg), y1 = y0 + g->gs < g->ey + g->eh ? y0 + g->gs : g->ey + g->eh;
        for (int i = 0; i < g->sw; i++) {
            int x0 = g->ex + (i << g->lg), x1 = x0 + g->gs < g->ex + g->ew ? x0 + g->gs : g->ex + g->ew;
            u32 sr = 0, sg = 0, sb = 0, n = (u32)((x1 - x0) * (y1 - y0));
            for (int py = y0; py < y1; py++)
                for (int px = x0; px < x1; px++) { u32 p = back[(u64)py * PW + px]; sr += (p >> 16) & 255; sg += (p >> 8) & 255; sb += p & 255; }
            small[j * g->sw + i] = n ? ((sr / n) << 16) | ((sg / n) << 8) | (sb / n) : 0;
        }
    }
    if (blur > 0) for (int i = 0; i < 3; i++) { box_rows(small, g->sw, g->sh, g->k); box_cols(small, g->sw, g->sh, g->k); }
    for (int i = 0; i < g->sw * g->sh; i++) small[i] = gfx_blend(gfx_saturate(small[i], 400), tc, ta) & 0xFFFFFF;
    for (int j = 0; j < g->rh; j++) {
        u32 *row = back + (u64)(g->ry + j) * PW;
        int fy = (((g->ry + j - g->ey) * 256 + 128) >> g->lg) - 128, y0, y1, wy, ly = g->ry + j - g->y;
        int corner_row = ly < g->r || ly >= g->h - g->r;
        if (fy < 0) fy = 0;
        y0 = fy >> 8; wy = fy & 255;
        if (y0 >= g->sh) y0 = g->sh - 1;
        y1 = y0 + 1 < g->sh ? y0 + 1 : y0;
        for (int i = 0; i < g->sw; i++) mixed[i] = gfx_lerp(small[y0 * g->sw + i], small[y1 * g->sw + i], wy);
        for (int i = g->rx; i < g->rx + g->rw; i++) {
            int fx = (((i - g->ex) * 256 + 128) >> g->lg) - 128, x0, x1, d = 256;
            u32 p;
            if (corner_row && (d = round_rect_coverage(i - g->x, ly, g->w, g->h, g->r)) == 0) continue;
            if (fx < 0) fx = 0;
            x0 = fx >> 8;
            if (x0 >= g->sw) x0 = g->sw - 1;
            x1 = x0 + 1 < g->sw ? x0 + 1 : x0;
            p = gfx_lerp(mixed[x0], mixed[x1], fx & 255);
            row[i] = d >= 256 ? p : gfx_blend(row[i], p, (u32)d);
        }
    }
    free(small); free(mixed);
}

/* --- Vulkan, the part used here --- */
typedef void *VkInstance, *VkPhysicalDevice, *VkDevice, *VkQueue, *VkCommandBuffer;
typedef u64 VkBuffer, VkDeviceMemory, VkShaderModule, VkDescriptorSetLayout, VkPipelineLayout, VkPipeline,
            VkDescriptorPool, VkDescriptorSet, VkCommandPool, VkFence;
typedef void (*PFN)(void);
typedef struct { i32 sType; const void *pNext; const char *app; u32 appv; const char *eng; u32 engv; u32 api; } AppInfo;
typedef struct { i32 sType; const void *pNext; u32 flags; const AppInfo *app; u32 nl; const char *const *l; u32 ne; const char *const *e; } InstInfo;
typedef struct { i32 sType; const void *pNext; u32 flags, family, count; const float *prio; } QueueInfo;
typedef struct { i32 sType; const void *pNext; u32 flags, nq; const QueueInfo *q; u32 nl; const char *const *l; u32 ne; const char *const *e; const void *feat; } DevInfo;
typedef struct { u32 flags, count, ts_bits, gx, gy, gz; } QueueFamily;
typedef struct { u32 count; struct { u32 flags, heap; } type[32]; u32 nheaps; struct { u64 size; u32 flags; } heap[16]; } MemProps;
typedef struct { u32 api, driver, vendor, device; i32 type; char name[256]; u8 uuid[16]; u8 rest[1024]; } Props;
typedef struct { i32 sType; const void *pNext; u32 flags; u64 size; u32 usage, sharing, nf; const u32 *f; } BufInfo;
typedef struct { u64 size, align; u32 bits; } MemReq;
typedef struct { i32 sType; const void *pNext; u64 size; u32 type; } AllocInfo;
typedef struct { i32 sType; const void *pNext; u32 flags; size_t size; const u32 *code; } ShaderInfo;
typedef struct { u32 binding, type, count, stages; const void *samplers; } SetBinding;
typedef struct { i32 sType; const void *pNext; u32 flags, n; const SetBinding *b; } SetLayoutInfo;
typedef struct { u32 stages, offset, size; } PushRange;
typedef struct { i32 sType; const void *pNext; u32 flags, nsets; const VkDescriptorSetLayout *sets; u32 npush; const PushRange *push; } LayoutInfo;
typedef struct { i32 sType; const void *pNext; u32 flags, stage; VkShaderModule module; const char *name; const void *spec; } StageInfo;
typedef struct { i32 sType; const void *pNext; u32 flags; StageInfo stage; VkPipelineLayout layout; VkPipeline base; i32 base_index; } PipeInfo;
typedef struct { u32 type, count; } PoolSize;
typedef struct { i32 sType; const void *pNext; u32 flags, max, n; const PoolSize *sizes; } PoolInfo;
typedef struct { i32 sType; const void *pNext; VkDescriptorPool pool; u32 n; const VkDescriptorSetLayout *layouts; } SetAllocInfo;
typedef struct { VkBuffer buf; u64 offset, range; } BufRef;
typedef struct { i32 sType; const void *pNext; VkDescriptorSet set; u32 binding, elem, count, type; const void *img; const BufRef *buf; const void *view; } WriteSet;
typedef struct { i32 sType; const void *pNext; u32 flags, family; } CmdPoolInfo;
typedef struct { i32 sType; const void *pNext; VkCommandPool pool; u32 level, count; } CmdAllocInfo;
typedef struct { i32 sType; const void *pNext; u32 flags; const void *inherit; } BeginInfo;
typedef struct { i32 sType; const void *pNext; u32 src, dst; } Barrier;
typedef struct { i32 sType; const void *pNext; u32 nwait; const void *wait; const u32 *stages; u32 ncmd; const VkCommandBuffer *cmd; u32 nsig; const void *sig; } SubmitInfo;
typedef struct { i32 sType; const void *pNext; u32 flags; } FenceInfo;

static PFN (*gipa)(VkInstance, const char *);
static PFN (*gdpa)(VkDevice, const char *);
static VkInstance inst;
static VkDevice dev;
#define IF(name) ((void *)gipa(inst, name))
#define DF(name) ((void *)gdpa(dev, name))
#define CHECK(what, call) do { int r_ = (call); if (r_) { printf("%s failed: %d\n", what, r_); exit(1); } } while (0)

static VkBuffer make_buffer(VkPhysicalDevice pd, u64 size, u32 want, u32 avoid, VkDeviceMemory *mem, void **map) {
    int (*createBuffer)(VkDevice, const BufInfo *, const void *, VkBuffer *) = DF("vkCreateBuffer");
    void (*getReq)(VkDevice, VkBuffer, MemReq *) = DF("vkGetBufferMemoryRequirements");
    int (*alloc)(VkDevice, const AllocInfo *, const void *, VkDeviceMemory *) = DF("vkAllocateMemory");
    int (*bind)(VkDevice, VkBuffer, VkDeviceMemory, u64) = DF("vkBindBufferMemory");
    int (*mapMem)(VkDevice, VkDeviceMemory, u64, u64, u32, void **) = DF("vkMapMemory");
    void (*memProps)(VkPhysicalDevice, MemProps *) = IF("vkGetPhysicalDeviceMemoryProperties");
    static MemProps mp;
    BufInfo bi = {12, 0, 0, size, 0x20, 0, 0, 0};
    VkBuffer b;
    MemReq req;
    u32 t;
    CHECK("vkCreateBuffer", createBuffer(dev, &bi, 0, &b));
    getReq(dev, b, &req);
    memProps(pd, &mp);
    for (t = 0; t < mp.count; t++)
        if ((req.bits >> t & 1) && (mp.type[t].flags & want) == want && !(mp.type[t].flags & avoid)) break;
    if (t == mp.count) for (t = 0; t < mp.count; t++) if ((req.bits >> t & 1) && (mp.type[t].flags & want) == want) break;
    if (t == mp.count) { printf("no memory type with flags %x\n", want); exit(1); }
    printf("  buffer of %llu KB in memory type %u (flags %x)\n", size >> 10, t, mp.type[t].flags);
    AllocInfo ai = {5, 0, req.size, t};
    CHECK("vkAllocateMemory", alloc(dev, &ai, 0, mem));
    CHECK("vkBindBufferMemory", bind(dev, b, *mem, 0));
    if (map) CHECK("vkMapMemory", mapMem(dev, *mem, 0, ~0ull, 0, map));
    return b;
}

/* --- the card, set up once --- */
static VkPhysicalDevice pd;
static VkQueue queue;
static VkPipeline pipe;
static VkPipelineLayout pl;
static VkDescriptorSet set;
static VkCommandBuffer cmd;
static VkFence fence;
static int (*begin)(VkCommandBuffer, const BeginInfo *);
static int (*end)(VkCommandBuffer);
static void (*bindPipe)(VkCommandBuffer, u32, VkPipeline);
static void (*bindSets)(VkCommandBuffer, u32, VkPipelineLayout, u32, u32, const VkDescriptorSet *, u32, const u32 *);
static void (*push)(VkCommandBuffer, VkPipelineLayout, u32, u32, u32, const void *);
static void (*dispatch)(VkCommandBuffer, u32, u32, u32);
static void (*barrier)(VkCommandBuffer, u32, u32, u32, u32, const Barrier *, u32, const void *, u32, const void *);
static int (*submit)(VkQueue, u32, const SubmitInfo *, VkFence);
static int (*fenceStatus)(VkDevice, VkFence);
static int (*resetFences)(VkDevice, u32, const VkFence *);
static int (*resetCmd)(VkCommandBuffer, u32);

/* Nvidia's Vulkan (the ICD in dir), a device with one compute queue; 0 = ready */
static int card_open(const char *dir) {
    char path[512];
    static const char *deps[] = {"libnvidia-tls.so.620.85.02", "libnvidia-glsi.so.620.85.02", "libnvidia-gpucomp.so.620.85.02",
                                 "libnvidia-glvkspirv.so.620.85.02", "libnvidia-glcore.so.620.85.02", "libnvidia-eglcore.so.620.85.02", 0};
    unsetenv("DISPLAY"); unsetenv("WAYLAND_DISPLAY");
    snprintf(path, sizeof(path), "%s/10_nvidia.json", dir);
    setenv("__EGL_VENDOR_LIBRARY_FILENAMES", path, 1);
    if (!dlopen("libGLdispatch.so.0", RTLD_NOW | RTLD_GLOBAL) || !dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL)) { printf("no libEGL: %s\n", dlerror()); return -1; }
    for (int i = 0; deps[i]; i++) {
        snprintf(path, sizeof(path), "%s/%s", dir, deps[i]);
        if (!dlopen(path, RTLD_NOW | RTLD_GLOBAL)) { printf("%s: %s\n", deps[i], dlerror()); return -1; }
    }
    snprintf(path, sizeof(path), "%s/libGLX_nvidia.so.0", dir);
    void *icd = dlopen(path, RTLD_NOW | RTLD_GLOBAL);
    if (!icd) { printf("libGLX_nvidia: %s\n", dlerror()); return -1; }
    int (*negotiate)(u32 *) = dlsym(icd, "vk_icdNegotiateLoaderICDInterfaceVersion");
    gipa = dlsym(icd, "vk_icdGetInstanceProcAddr");
    u32 ver = 5;
    CHECK("negotiate", negotiate(&ver));
    AppInfo app = {0, 0, "colibri-glass", 1, "colibri", 1, (1u << 22) | (3u << 12)};
    InstInfo ii = {1, 0, 0, &app, 0, 0, 0, 0};
    int (*createInstance)(const InstInfo *, const void *, VkInstance *) = (void *)gipa(0, "vkCreateInstance");
    CHECK("vkCreateInstance", createInstance(&ii, 0, &inst));
    int (*enumDev)(VkInstance, u32 *, VkPhysicalDevice *) = IF("vkEnumeratePhysicalDevices");
    u32 n = 1;
    CHECK("vkEnumeratePhysicalDevices", enumDev(inst, &n, &pd) < 0);
    static Props props;
    ((void (*)(VkPhysicalDevice, Props *))IF("vkGetPhysicalDeviceProperties"))(pd, &props);
    printf("card: %s\n", props.name);
    static QueueFamily fam[16];
    u32 nf = 16, qf;
    ((void (*)(VkPhysicalDevice, u32 *, QueueFamily *))IF("vkGetPhysicalDeviceQueueFamilyProperties"))(pd, &nf, fam);
    for (qf = 0; qf < nf; qf++) if (fam[qf].flags & 2) break;           /* compute */
    float prio = 1.0f;
    QueueInfo qi = {2, 0, 0, qf, 1, &prio};
    DevInfo di = {3, 0, 0, 1, &qi, 0, 0, 0, 0, 0};
    CHECK("vkCreateDevice", ((int (*)(VkPhysicalDevice, const DevInfo *, const void *, VkDevice *))IF("vkCreateDevice"))(pd, &di, 0, &dev));
    gdpa = (void *)gipa(inst, "vkGetDeviceProcAddr");
    ((void (*)(VkDevice, u32, u32, VkQueue *))DF("vkGetDeviceQueue"))(dev, qf, 0, &queue);
    CmdPoolInfo cpi = {39, 0, 2, qf};                                   /* (2: the buffer is recorded again for each job) */
    VkCommandPool cpool;
    CHECK("vkCreateCommandPool", ((int (*)(VkDevice, const CmdPoolInfo *, const void *, VkCommandPool *))DF("vkCreateCommandPool"))(dev, &cpi, 0, &cpool));
    CmdAllocInfo cai = {40, 0, cpool, 0, 1};
    CHECK("vkAllocateCommandBuffers", ((int (*)(VkDevice, const CmdAllocInfo *, VkCommandBuffer *))DF("vkAllocateCommandBuffers"))(dev, &cai, &cmd));
    FenceInfo fi = {8, 0, 0};
    CHECK("vkCreateFence", ((int (*)(VkDevice, const FenceInfo *, const void *, VkFence *))DF("vkCreateFence"))(dev, &fi, 0, &fence));
    begin = DF("vkBeginCommandBuffer"); end = DF("vkEndCommandBuffer"); bindPipe = DF("vkCmdBindPipeline");
    bindSets = DF("vkCmdBindDescriptorSets"); push = DF("vkCmdPushConstants"); dispatch = DF("vkCmdDispatch");
    barrier = DF("vkCmdPipelineBarrier"); submit = DF("vkQueueSubmit"); fenceStatus = DF("vkGetFenceStatus");
    resetFences = DF("vkResetFences"); resetCmd = DF("vkResetCommandBuffer");
    return 0;
}

/* The shader (glass.spv in dir) on the screen buffer b0 and two small ones on the card; 0 = ready */
static int glass_ready(const char *dir, VkBuffer b0) {
    char path[512];
    VkDeviceMemory m1, m2;
    VkBuffer b1 = make_buffer(pd, (u64)(PW / 4 + 2) * (PH / 4 + 2) * 4, 1, 2, &m1, 0);
    VkBuffer b2 = make_buffer(pd, (u64)(PW / 4 + 2) * (PH / 4 + 2) * 4, 1, 2, &m2, 0);
    snprintf(path, sizeof(path), "%s/glass.spv", dir);
    FILE *f = fopen(path, "rb");
    if (!f) f = fopen("/drivers/gpu-glass/glass.spv", "rb");          /* (Colibri's own, from the stick) */
    if (!f) { printf("no %s\n", path); return -1; }
    static u32 code[65536];
    size_t code_size = fread(code, 1, sizeof(code), f);
    fclose(f);
    ShaderInfo si = {16, 0, 0, code_size, code};
    VkShaderModule mod;
    CHECK("vkCreateShaderModule", ((int (*)(VkDevice, const ShaderInfo *, const void *, VkShaderModule *))DF("vkCreateShaderModule"))(dev, &si, 0, &mod));
    SetBinding sb[3] = {{0, 7, 1, 0x20, 0}, {1, 7, 1, 0x20, 0}, {2, 7, 1, 0x20, 0}};
    SetLayoutInfo sli = {32, 0, 0, 3, sb};
    VkDescriptorSetLayout sl;
    CHECK("vkCreateDescriptorSetLayout", ((int (*)(VkDevice, const SetLayoutInfo *, const void *, VkDescriptorSetLayout *))DF("vkCreateDescriptorSetLayout"))(dev, &sli, 0, &sl));
    PushRange pr = {0x20, 0, sizeof(Job)};
    LayoutInfo li = {30, 0, 0, 1, &sl, 1, &pr};
    CHECK("vkCreatePipelineLayout", ((int (*)(VkDevice, const LayoutInfo *, const void *, VkPipelineLayout *))DF("vkCreatePipelineLayout"))(dev, &li, 0, &pl));
    PipeInfo pi = {29, 0, 0, {18, 0, 0, 0x20, mod, "main", 0}, pl, 0, -1};
    CHECK("vkCreateComputePipelines", ((int (*)(VkDevice, u64, u32, const PipeInfo *, const void *, VkPipeline *))DF("vkCreateComputePipelines"))(dev, 0, 1, &pi, 0, &pipe));
    PoolSize ps = {7, 3};
    PoolInfo poi = {33, 0, 0, 1, 1, &ps};
    VkDescriptorPool pool;
    CHECK("vkCreateDescriptorPool", ((int (*)(VkDevice, const PoolInfo *, const void *, VkDescriptorPool *))DF("vkCreateDescriptorPool"))(dev, &poi, 0, &pool));
    SetAllocInfo sai = {34, 0, pool, 1, &sl};
    CHECK("vkAllocateDescriptorSets", ((int (*)(VkDevice, const SetAllocInfo *, VkDescriptorSet *))DF("vkAllocateDescriptorSets"))(dev, &sai, &set));
    BufRef br[3] = {{b0, 0, ~0ull}, {b1, 0, ~0ull}, {b2, 0, ~0ull}};
    WriteSet ws[3];
    for (int i = 0; i < 3; i++) { WriteSet w = {35, 0, set, (u32)i, 0, 1, 7, 0, &br[i], 0}; ws[i] = w; }
    ((void (*)(VkDevice, u32, const WriteSet *, u32, const void *))DF("vkUpdateDescriptorSets"))(dev, 3, ws, 0, 0);
    return 0;
}

/* One glass on the card, waited for (no system call: the card's fence is memory); 0 = done */
static int glass_run(Job job) {
    Barrier mb = {46, 0, 0x40, 0x20 | 0x40}, hb = {46, 0, 0x40, 0x2000};
    int order[16], no = 0;                                              /* shrink, 3 x (rows, columns), colour, grow */
    order[no++] = 0;
    for (int rep = 0; rep < (job.k > 0 ? 3 : 0); rep++) { order[no++] = 1; order[no++] = 2; }
    order[no++] = 3;
    order[no++] = 4;
    resetCmd(cmd, 0);
    BeginInfo bi = {42, 0, 1, 0};
    begin(cmd, &bi);
    bindPipe(cmd, 1, pipe);
    bindSets(cmd, 1, pl, 0, 1, &set, 0, 0);
    for (int o = 0; o < no; o++) {
        job.pass = order[o];
        push(cmd, pl, 0x20, 0, sizeof(job), &job);
        if (job.pass == 4) dispatch(cmd, (u32)(job.rw + 15) / 16, (u32)(job.rh + 15) / 16, 1);
        else dispatch(cmd, (u32)(job.sw + 15) / 16, (u32)(job.sh + 15) / 16, 1);
        barrier(cmd, 0x800, 0x800, 0, 1, &mb, 0, 0, 0, 0);
    }
    barrier(cmd, 0x800, 0x4000, 0, 1, &hb, 0, 0, 0, 0);                 /* (the processor reads it next) */
    end(cmd);
    resetFences(dev, 1, &fence);
    SubmitInfo sub = {4, 0, 0, 0, 0, 1, &cmd, 0, 0};
    if (submit(queue, 1, &sub, fence)) return -1;
    for (int st; (st = fenceStatus(dev, fence)) != 0; ) if (st < 0) return st;
    return 0;
}

/* --- gpu-glass test: the card against the processor, on a test picture --- */
static int test(const char *dir) {
    VkDeviceMemory m0;
    void *screen_map;
    int scale = 2, blur = 36 * scale;
    static const struct { const char *what; int x, y, w, h, r; } cases[] = {
        {"whole screen", 0, 0, 2560, 1440, 0},
        {"window 1200 x 800, corners 40", 600, 300, 1200, 800, 40},
        {"dock 1400 x 150, corners 48", 580, 1270, 1400, 150, 48},
    };
    { pthread_t t; pthread_create(&t, 0, watchdog, 0); }
    PW = 2560; PH = 1440;                                               /* (a fine screen: gfx_scale 2) */
    if (card_open(dir)) return 1;
    VkBuffer b0 = make_buffer(pd, (u64)PW * PH * 4, 2 | 4 | 8, 0, &m0, &screen_map);   /* the processor's memory, cached */
    if (glass_ready(dir, b0)) return 1;
    u32 *screen = screen_map, *ref = malloc((size_t)PW * PH * 4), *orig = malloc((size_t)PW * PH * 4);
    for (int y = 0; y < PH; y++)                                        /* a test picture: stripes, rings, noise */
        for (int x = 0; x < PW; x++) {
            u32 h = (u32)(x * 2654435761u) ^ (u32)(y * 40503u);
            u32 r = (u32)((x * 255) / PW), g = (u32)((y * 255) / PH), b = ((x / 40 + y / 40) & 1) ? 230 : 30;
            orig[(u64)y * PW + x] = ((r ^ (h & 15)) << 16) | ((g ^ (h >> 8 & 15)) << 8) | (b ^ (h >> 16 & 31));
        }
    for (int c = 0; c < 3; c++) {
        Job job;
        job_make(&job, cases[c].x, cases[c].y, cases[c].w, cases[c].h, cases[c].r, 0x6CFAFBFFu, blur, scale);
        memcpy(ref, orig, (size_t)PW * PH * 4);
        double t0 = now_ms();
        cpu_glass(ref, &job, blur);
        double cpu_ms = now_ms() - t0, best = 1e9, sum = 0;
        long io = 0, po = 0, sc = 0;
        int runs = 20;
        for (int run = 0; run < runs; run++) {
            memcpy(screen, orig, (size_t)PW * PH * 4);
            long a = n_ioctl, p0 = n_poll, s0 = n_syscall;
            double s = now_ms();
            if (glass_run(job)) { printf("the card failed\n"); return 1; }
            double t = now_ms() - s;
            if (run) { sum += t; if (t < best) best = t; }
            io += n_ioctl - a; po += n_poll - p0; sc += n_syscall - s0;
        }
        long diff = 0, worst = 0;
        for (u64 i = 0; i < (u64)PW * PH; i++)
            if (screen[i] != ref[i]) {
                diff++;
                for (int ch = 0; ch < 24; ch += 8) {
                    long d = (long)((screen[i] >> ch) & 255) - (long)((ref[i] >> ch) & 255);
                    if (d < 0) d = -d;
                    if (d > worst) worst = d;
                }
            }
        printf("%s: processor (1 core) %.2f ms, card best %.2f ms, average %.2f ms; pixels different: %ld (at most %ld steps)\n",
               cases[c].what, cpu_ms, best, sum / (runs - 1), diff, worst);
        printf("  system calls per job: %.1f ioctl, %.1f poll, %.1f raw syscall\n", (double)io / runs, (double)po / runs, (double)sc / runs);
    }
    return 0;
}

/* --- gpu-glass: the screen's glass on the card (sudo) --- */
typedef struct {                                /* sdk/abi.h: CGpuGlass */
    unsigned long long buffer, bytes;
    unsigned int width, height, screen_bytes, reserved;
} CGpuGlass;
typedef struct {                                /* sdk/abi.h: CGlassMail */
    volatile unsigned int awake, wanted, seq, done, failed, cancel, alive, reserved;
    int job[24];
} CGlassMail;
#define SYS_GPU 524
#define SYS_CORES 568
#define C_GPU_GLASS 9
#define IDLE_MS 500                             /* no glass for so long: the helper sleeps (looks every few ms) */
static long gpu_glass_call(CGpuGlass *q) { return raw6(SYS_GPU, C_GPU_GLASS, (long)q, sizeof(*q), 0, 0, 0); }
static inline u64 rdtsc(void) { u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return (u64)hi << 32 | lo; }
int nanosleep(const struct timespec *, struct timespec *);

static int serve(const char *dir) {
    CGpuGlass q;
    VkDeviceMemory m0;
    void *map;
    long r;
    memset(&q, 0, sizeof(q));
    if ((r = gpu_glass_call(&q)) < 0) { printf("gpu-glass: the kernel says no (%ld) -- start it with sudo\n", -r); return 1; }
    PW = (int)q.width; PH = (int)q.height;
    if (card_open(dir)) return 1;
    VkBuffer b0 = make_buffer(pd, q.bytes, 2 | 4 | 8, 0, &m0, &map);    /* screen + mailbox: the processor's memory, cached */
    if (glass_ready(dir, b0)) return 1;
    memset(map, 0, q.bytes);                                            /* (every page there, before the kernel looks) */
    q.buffer = (unsigned long long)map;
    if ((r = gpu_glass_call(&q)) < 0) { printf("gpu-glass: the kernel did not take the memory (%ld)\n", -r); return 1; }
    printf("gpu-glass: the screen's glass is drawn on the card now (%u x %u)\n", q.width, q.height);
    /* A core of its own: the screen's core waits for it, so it must not wait for other programs. It lives on the
       lowest one it gets: the drivers' workers are pinned from the last core down (the busiest first). */
    long cores = raw6(SYS_CORES, 1, 3, 0, 0, 0, 0);
    printf("gpu-glass: %ld core(s) of its own\n", cores);
    CGlassMail *m = (CGlassMail *)((char *)map + q.screen_bytes);
    /* the processor's clock, for "idle so long" without a system call */
    struct timespec t0, t1;
    u64 c0 = rdtsc();
    clock_gettime(1, &t0);
    struct timespec nap = {0, 20000000};
    nanosleep(&nap, 0);
    u64 c1 = rdtsc();
    clock_gettime(1, &t1);
    double ns = (t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec);
    u64 per_ms = ns > 0 ? (u64)((c1 - c0) / (ns / 1e6)) : 3000000;
    u32 last = m->seq;
    u64 idle_since = rdtsc(), loop_at = rdtsc(), report_at = rdtsc();
    /* what it saw, said every 5 s while it works: did it run all the time (the longest gap in its own loop),
       how long a glass took on the card, how many came too late (the screen had given up already) */
    u64 gap_max = 0, job_max = 0, seen_max = 0;
    u32 jobs = 0, late = 0;
    long calls[6] = {0};                                                /* ioctl poll syscall clock yield misc, in jobs */
    for (;;) {
        u64 now = rdtsc();
        if (m->awake && now - loop_at > gap_max) gap_max = now - loop_at;
        loop_at = now;
        if (jobs && now - report_at > per_ms * 5000) {
            printf("gpu-glass: %u glass in 5 s, %u too late; longest on the card %.2f ms, longest gap in its loop %.2f ms\n",
                   jobs, late, (double)job_max / per_ms, (double)gap_max / per_ms);
            printf("  system calls in those jobs: %ld ioctl, %ld poll, %ld syscall, %ld clock, %ld yield, %ld other\n",
                   calls[0], calls[1], calls[2], calls[3], calls[4], calls[5]);
            for (int i = 0; i < 6; i++) calls[i] = 0;
            jobs = late = 0; job_max = gap_max = seen_max = 0;
            report_at = rdtsc();
            loop_at = rdtsc();
        }
        if (!m->awake) {                                                /* asleep: look every few ms whether glass is wanted */
            struct timespec nap2 = {0, 3000000};
            if (!m->wanted) { nanosleep(&nap2, 0); continue; }
            m->wanted = 0;
            m->awake = 1;
            idle_since = rdtsc();
        }
        u32 seq = __atomic_load_n(&m->seq, __ATOMIC_ACQUIRE);
        if (seq != last) {
            Job job;
            memcpy(&job, m->job, 20 * sizeof(int));
            job.pass = 0;
            u64 t0 = rdtsc();
            long c0[6] = {n_ioctl, n_poll, n_syscall, n_clock, n_yield, n_misc};
            int st = m->cancel == seq ? -1 : glass_run(job);
            long c1[6] = {n_ioctl, n_poll, n_syscall, n_clock, n_yield, n_misc};
            for (int i = 0; i < 6; i++) calls[i] += c1[i] - c0[i];
            u64 took = rdtsc() - t0;
            jobs++;
            if (m->cancel == seq) late++;
            if (took > job_max) job_max = took;
            (void)seen_max;
            m->failed = st != 0;
            __atomic_store_n(&m->done, seq, __ATOMIC_RELEASE);
            last = seq;
            idle_since = rdtsc();
            if (st < -1) { printf("gpu-glass: the card failed (%d) -- back to the processor\n", st); return 1; }
            continue;
        }
        m->alive++;
        if (rdtsc() - idle_since > per_ms * IDLE_MS) {                  /* nothing for a while: sleep */
            m->awake = 0;
            if (__atomic_load_n(&m->seq, __ATOMIC_ACQUIRE) != last) m->awake = 1;   /* (one came just now) */
            continue;
        }
        __asm__ volatile("pause");
    }
}

int main(int argc, char **argv) {
    setvbuf(stdout, 0, 2, 0);                                           /* (unbuffered: each line shows at once) */
    if (argc > 1 && !strcmp(argv[1], "test")) return test(argc > 2 ? argv[2] : "/documents/nvtest");
    return serve(argc > 1 ? argv[1] : "/documents/nvtest");
}

/* where the program starts (as glibc's Scrt1.o does it) */
int __libc_start_main(int (*)(int, char **, char **), int, char **, void (*)(void), void (*)(void), void (*)(void), void *);
__asm__(".globl _start\n"
        "_start:\n"
        "    xor %ebp, %ebp\n"
        "    mov %rdx, %r9\n"
        "    pop %rsi\n"
        "    mov %rsp, %rdx\n"
        "    and $-16, %rsp\n"
        "    push %rax\n"
        "    push %rsp\n"
        "    xor %r8d, %r8d\n"
        "    xor %ecx, %ecx\n"
        "    lea main(%rip), %rdi\n"
        "    call *__libc_start_main@GOTPCREL(%rip)\n"
        "    hlt\n");
