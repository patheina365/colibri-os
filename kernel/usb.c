/* Colibri OS -- our own USB driver (xHCI, the USB chip of every PC since ~2012).

   Until now Colibri relied on the firmware pretending USB keyboards were old
   PS/2 keyboards. That often stops working once the operating system takes
   over the PC -- so here Colibri talks to the USB chip itself:

     - finds the USB controllers on the PCI bus and takes them over from the firmware
     - gives every plugged-in device an address and reads what it is
     - keyboards and mice: reads their key/move reports ("boot protocol")
     - hubs (USB splitters, also inside many keyboards): looks behind them
     - USB sticks: reads and writes blocks (for fat.c)
     - devices plugged in LATER must first be trusted (see usb_trust_*)

   Everything works by polling, without interrupts: usb_poll() is called by
   the timer, by the compositor and by the crash screen. */
#include "kernel.h"

#define USB_SHOW_REPORTS 8      /* a new mouse's first messages in the log, to see what it sends */

/* --- Rings: lists of 16-byte commands the chip works through ----------------- */
typedef struct { u64 p; u32 s; u32 c; } Trb;
typedef struct { Trb *t; int n, i, cycle; } Ring;

#define TRB_NORMAL 1
#define TRB_SETUP 2
#define TRB_DATA 3
#define TRB_STATUS 4
#define TRB_LINK 6
#define TRB_ENABLE_SLOT 9
#define TRB_DISABLE_SLOT 10
#define TRB_ADDRESS 11
#define TRB_CONFIGURE 12
#define TRB_EVALUATE 13
#define TRB_RESET_EP 14
#define TRB_SET_DEQUEUE 16
#define EV_TRANSFER 32
#define EV_COMMAND 33
#define EV_PORT 34

#define barrier() __asm__ volatile("mfence" ::: "memory")

static void *dma_page(void) {
    u64 a = page_alloc();
    if (a) memset((void *)a, 0, PAGE_SIZE);
    return (void *)a;
}

static int ring_init(Ring *r) {
    r->t = dma_page();
    if (!r->t) return 0;
    r->n = PAGE_SIZE / sizeof(Trb);
    r->i = 0;
    r->cycle = 1;
    r->t[r->n - 1].p = (u64)r->t;
    r->t[r->n - 1].c = (TRB_LINK << 10) | 2;          /* toggle cycle */
    return 1;
}

static Trb *ring_push(Ring *r, u64 p, u32 s, u32 c) {
    Trb *t = &r->t[r->i];
    t->p = p;
    t->s = s;
    barrier();
    t->c = (c & ~1u) | (u32)r->cycle;
    if (++r->i == r->n - 1) {                         /* hand the link TRB over, wrap */
        r->t[r->i].c = (TRB_LINK << 10) | 2 | (u32)r->cycle;
        r->i = 0;
        r->cycle ^= 1;
    }
    return t;
}

/* --- Controller -------------------------------------------------------------- */
typedef struct {
    volatile u8 *cap, *op, *rt;
    volatile u32 *db;
    int slots, ports, csz;                            /* csz = context size, 32 or 64 */
    u64 *dcbaa;
    Ring cmd;
    Trb *ev;
    int ev_i, ev_cycle;
    u8 usb3[256];                                     /* port (1..) is a USB 3 port */
    /* last command completion */
    volatile int cmd_done;
    u32 cmd_code, cmd_slot;
    u64 cmd_trb;
    u8 port_changed[256];
} Xhci;

#define R32(b, o) (*(volatile u32 *)((b) + (o)))
#define R64(b, o) (*(volatile u64 *)((b) + (o)))
#define PORTSC(x, n) R32((x)->op, 0x400 + 0x10 * ((n) - 1))

#define MAX_HC 4
static Xhci hcs[MAX_HC];
static int hc_count;

/* --- Devices ------------------------------------------------------------------ */
#define USB_STICK "USB stick"          /* what it is called in the drive list (disk.c) */
volatile int usb_sticks_seen;          /* goes up with every stick plugged in (update.c looks at it) */
enum { DEV_NONE, DEV_KEYBOARD, DEV_MOUSE, DEV_DISK, DEV_HUB };

/* one keyboard/mouse/touchpad part of a device (a device can have several) */
#define MAX_PARTS 4
typedef struct HidPart {
    int iface, dci, mps, interval, rlen;
    int boot;                                         /* 1 = simple keyboard, 2 = simple mouse, 0 = full language */
    int kb, ms, cs;                                   /* what it does (cs: special keys, e.g. brightness) */
    int cs_key;                                       /* the special key held at the last message */
    Ring r;
    u8 *buf;                                          /* 4 places for messages, 1 KB each */
    u8 last[8];                                       /* keys held at the last message */
    int held;                                         /* pointer: buttons down at the last message */
    u64 held_since;                                   /* ... and when that message came */
    HidMap map;                                       /* where things sit in its messages */
    int tp_on;                                        /* a precision touchpad that was switched to fingers */
    Touchpad tp;                                      /* ... and its fingers (touchpad.c) */
} HidPart;

#include "usb_audio.h"
typedef struct {
    UaFormat fmt;
    Ring out, fb;
    int ready, next, queued, errors, fb_pending;
    u32 rate, phase;
    u64 fraction, until, progress;
    char name[48];
} UsbAudio;
static void ua_changed(void);                     /* the sound worker, in hda.c */

typedef struct UsbDev {
    UsbAudio audio;
    int used;
    Xhci *x;
    int slot, root_port, speed, route, depth;
    int parent, parent_port;                          /* index of the hub (-1 = root) */
    int tt_slot, tt_port;
    u8 *in_ctx, *out_ctx;
    Ring ep0;
    int mps0;
    int kind, iface, config, icls;                    /* icls: class of the first part (for the device manager) */
    u16 vid, pid;
    char name[48];
    /* keyboards, mice, touchpads: one or more parts. Gaming mice often say
       "keyboard" in a first part (extra buttons) and "mouse" in a second;
       the Surface Type Cover has keyboard and touchpad in one part. */
    HidPart part[MAX_PARTS];
    int parts;
    /* interrupt endpoint of a hub ("something changed at my ports") */
    int int_dci, int_mps, int_interval;
    Ring intr;
    u8 *ibuf;
    int trusted, blocked;
    /* bulk endpoints (USB stick) */
    int in_dci, out_dci, in_mps, out_mps;
    Ring bin, bout;
    u8 *xfer;                                         /* 64 KB bounce buffer, on a 64 KB line */
    u64 xfer_mem;                                     /* (what was allocated for it) */
    u32 tag;
    int failures, dead;                               /* a stick that never answers: stop asking */
    int asked;                                        /* how often it was asked for its size */
    u64 blocks;
    u32 block_size;
    /* hub */
    int hub_ports, hub_usb3;
    volatile int hub_changed;
    /* completions, by endpoint number (DCI) */
    volatile int done[32];
    u32 code[32], rest[32];
} UsbDev;

#define MAX_DEV 32
static UsbDev devs[MAX_DEV];
static int usb_ready, boot_done;
static u64 trust_until;                               /* devices showing up before this are trusted */
/* Who works with the USB chips right now. Only one at a time may touch them
   (rings, event lists, the devices' buffers); the others leave them alone.
   The holder usually has the kernel lock too -- except a worker saving to the
   stick (usb_free): its slow waits for the stick run WITHOUT the kernel lock, so
   the screen and the other cores go on meanwhile. It takes the lock only for
   the moments it reads the chip's messages (poll_wait), since those can be
   keys and mouse moves for the rest of Colibri. */
static DevLock usb_lock;
int usb_busy(void) { return usb_lock.held; }   /* (the emergency console waits until it is not) */
static int usb_free;                                  /* the holder runs without the kernel lock */
static int usb_try(void) { return devlock_try(&usb_lock); }
static int usb_take_wait(void) { return devlock_take(&usb_lock); }
static void usb_give(void) { usb_free = 0; devlock_give(&usb_lock); }
static volatile int service_needed, events_seen;

static UsbDev *dev_by_slot(Xhci *x, int slot) {
    for (int i = 0; i < MAX_DEV; i++) if (devs[i].used && devs[i].x == x && devs[i].slot == slot) return &devs[i];
    return 0;
}

static u32 *in_slot(UsbDev *d) { return (u32 *)(d->in_ctx + d->x->csz); }
static u32 *in_ep(UsbDev *d, int dci) { return (u32 *)(d->in_ctx + d->x->csz * (dci + 1)); }
static u32 *in_ctrl(UsbDev *d) { return (u32 *)d->in_ctx; }

/* --- Keyboard reports -> PS/2 scancodes (so the German layout etc. is shared) -- */
static const u16 hid_to_set1[0x66] = {
    0, 0, 0, 0, 0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26,      /* 00-0F: a..l */
    0x32, 0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C, 0x02, 0x03, /* m..z 1 2 */
    0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x1C, 0x01, 0x0E, 0x0F, 0x39, 0x0C, 0x0D, 0x1A, /* 3..0 ret esc bs tab space - = [ */
    0x1B, 0x2B, 0x2B, 0x27, 0x28, 0x29, 0x33, 0x34, 0x35, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, /* ] \ # ; ' ` , . / caps F1-F6 */
    0x41, 0x42, 0x43, 0x44, 0x57, 0x58, 0xE037, 0x46, 0, 0xE052, 0xE047, 0xE049, 0xE053, 0xE04F, 0xE051, 0xE04D, /* F7-F12 prt scr pause ins home pgup del end pgdn right */
    0xE04B, 0xE050, 0xE048, 0x45, 0xE035, 0x37, 0x4A, 0x4E, 0xE01C, 0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, /* left down up num kp/ * - + enter 1-7 */
    0x48, 0x49, 0x52, 0x53, 0x56, 0xE05D,                                                     /* kp8 9 0 . <> menu */
};
static const u16 mod_to_set1[8] = {0x1D, 0x2A, 0x38, 0xE05B, 0xE01D, 0x36, 0xE038, 0xE05C};

static void send_set1(u16 code, int release) {
    if (!code) return;
    if (code & 0xE000) input_scancode(0xE0);
    input_scancode((code & 0xFF) | (release ? 0x80 : 0));
}

/* key repeat (USB keyboards do not repeat by themselves) */
static int rep_key;
static u64 rep_next;

/* --- Remembered devices --------------------------------------------------------
   system.device_check: 0 = off, the default (every keyboard and mouse works at once),
   1 = usual (what is there at start works; one plugged in later must show the code),
   2 = strict (only remembered ones work -- a new one must show the code, even at start).
   system.devices: the remembered ones, one per line: "vvvv:pppp Name".
   Switched on in Settings (Devices); the setup no longer asks. */
static int last_key_dev = -1, last_click_dev = -1;   /* which USB device typed / clicked last (-1 = none: built-in) */

static void dev_id(UsbDev *d, char *out) { format(out, 12, "%04x:%04x", d->vid, d->pid); }

static int dev_known(UsbDev *d) {
    char list[1024], id[12];
    int t;
    if (prefs_get("system.devices", &t, list, sizeof(list) - 1) <= 0) return 0;
    list[sizeof(list) - 1] = 0;
    dev_id(d, id);
    for (char *l = list; *l; ) {
        if (!memcmp(l, id, 9)) return 1;
        while (*l && *l != '\n') l++;
        if (*l) l++;
    }
    return 0;
}

static void dev_remember(UsbDev *d) {
    char list[1024], line[80], id[12];
    int t, n;
    if (dev_known(d)) return;
    n = prefs_get("system.devices", &t, list, sizeof(list) - 1);
    if (n < 0) n = 0;
    list[n] = 0;
    while (n && !list[n - 1]) n--;
    dev_id(d, id);
    format(line, sizeof(line), "%s %s\n", id, d->name);
    if (n + (int)strlen(line) >= (int)sizeof(list)) return;
    memcpy(list + n, line, strlen(line) + 1);
    prefs_set("system.devices", C_PREF_TEXT, list, (int)strlen(list) + 1);
    klog("USB: %s remembered", d->name);
}

/* SYS_DEVICES: 0 = text: mode, then the remembered devices; 1 = remember the keyboard that typed last
   (its name back); 2 = the same for the mouse that clicked last; 3..5 = mode 0/1/2 (sudo or setup); 6 = forget all */
int usb_devices_syscall(int what, char *out, int max, int allowed) {
    int t, n = 0;
    out[0] = 0;
    if (what == 0) {
        char list[1024];
        n = format(out, max, "%d\n", (int)prefs_get_int("system.device_check", 0));
        if (prefs_get("system.devices", &t, list, sizeof(list) - 1) > 0) { list[sizeof(list) - 1] = 0; n += format(out + n, max - n, "%s", list); }
        return n;
    }
    if (what == 1 || what == 2) {
        int i = what == 1 ? last_key_dev : last_click_dev;
        if (!allowed) return -C_EPERM;
        if (i < 0 || !devs[i].used) return format(out, max, "%s", what == 1 ? "Built-in keyboard" : "Built-in touchpad or mouse");
        devs[i].trusted = 1;
        dev_remember(&devs[i]);
        return format(out, max, "%s", devs[i].name);
    }
    if (what >= 3 && what <= 5) {
        if (!allowed) return -C_EPERM;
        prefs_set_int("system.device_check", C_PREF_INT, what - 3);
        klog("USB: device check %s", what == 3 ? "off" : what == 4 ? "usual" : "strict");
        if (what == 3) for (int i = 0; i < MAX_DEV; i++) if (devs[i].used) devs[i].trusted = 1;   /* off: all work now */
        return 0;
    }
    if (what == 6) {
        if (!allowed) return -C_EPERM;
        prefs_set("system.devices", C_PREF_TEXT, "", 1);
        return 0;
    }
    return -C_EINVAL;
}

/* --- Trust: devices plugged in after start ------------------------------------- */
static int trust_dev = -1;                            /* device waiting to be trusted */
static void trust_next(void);
static char trust_code[8], trust_typed[8];
static int trust_len;

int usb_trust_pending(char *what, int max, char *code) {
    if (trust_dev < 0) return 0;
    format(what, max, "%s", devs[trust_dev].name);
    format(code, 8, "%s", devs[trust_dev].kind == DEV_KEYBOARD ? trust_code : "");
    return devs[trust_dev].kind == DEV_KEYBOARD ? 2 : 1;
}

void usb_trust_answer(int yes) {
    if (trust_dev < 0) return;
    if (yes) {
        devs[trust_dev].trusted = 1;
        klog("USB: %s trusted", devs[trust_dev].name);
        toast(tr("New USB device allowed"));
        if (prefs_get_int("system.device_check", 0) == 2) dev_remember(&devs[trust_dev]);
    }
    else { devs[trust_dev].blocked = 1; klog("USB: %s blocked", devs[trust_dev].name); toast(tr("New USB device blocked")); }
    trust_dev = -1;
    trust_next();
    compositor_redraw_all();
}

static void trust_ask(UsbDev *d);
static void trust_next(void) {                        /* the next device still waiting */
    for (int i = 0; i < MAX_DEV && trust_dev < 0; i++)
        if (devs[i].used && !devs[i].trusted && (devs[i].kind == DEV_KEYBOARD || devs[i].kind == DEV_MOUSE) && !devs[i].blocked)
            trust_ask(&devs[i]);
}

static void trust_ask(UsbDev *d) {
    u64 t = time_ms() ^ (u64)d * 2654435761u;
    if (d->kind != DEV_KEYBOARD && d->kind != DEV_MOUSE) { d->trusted = 1; return; }
    if (trust_dev >= 0) return;                       /* one at a time; others wait blocked */
    trust_dev = (int)(d - devs);
    for (int i = 0; i < 4; i++) { trust_code[i] = '0' + (char)((t >> (i * 5)) % 10); }
    trust_code[4] = 0;
    trust_len = 0;
    klog("USB: new %s -- waiting for trust", d->name);
    compositor_redraw_all();
}

/* a key pressed on a keyboard that is not trusted yet: only the code counts */
static void trust_key(UsbDev *d, int usage) {
    static const char digits[] = "1234567890";
    if (trust_dev != (int)(d - devs)) return;
    if (usage >= 0x1E && usage <= 0x27 && trust_len < 4) trust_typed[trust_len++] = digits[usage - 0x1E];
    else if (usage >= 0x59 && usage <= 0x62 && trust_len < 4) trust_typed[trust_len++] = digits[usage - 0x59];
    else if (usage == 0x2A && trust_len) trust_len--;
    else if (usage == 0x28 || usage == 0x58) {
        trust_typed[trust_len] = 0;
        if (!memcmp(trust_typed, trust_code, 5)) usb_trust_answer(1);
        else { trust_len = 0; toast(tr("Wrong number. Type it on the new keyboard.")); }
    }
    compositor_redraw_all();
}

static void keyboard_report(UsbDev *d, HidPart *p, const u8 *r) {
    int i, j;
    static int told;
    u8 *last = p->last;
    if (!told && r[2]) { told = 1; klog("USB: first key from %s (interval %d)", d->name, p->interval); }
    if (!d->trusted) {
        for (i = 2; i < 8; i++) {
            if (!r[i]) continue;
            for (j = 2; j < 8 && last[j] != r[i]; j++) ;
            if (j == 8) trust_key(d, r[i]);
        }
        memcpy(last, r, 8);
        return;
    }
    for (i = 0; i < 8; i++) {                         /* Ctrl, Shift, Alt, Windows */
        int now = (r[0] >> i) & 1, before = (last[0] >> i) & 1;
        if (now != before) send_set1(mod_to_set1[i], !now);
    }
    for (i = 2; i < 8; i++) {                         /* released keys */
        u8 k = last[i];
        if (k < 4 || k >= 0x66) continue;
        for (j = 2; j < 8 && r[j] != k; j++) ;
        if (j == 8) { send_set1(hid_to_set1[k], 1); if (rep_key == k) rep_key = 0; }
    }
    for (i = 2; i < 8; i++) {                         /* new keys */
        u8 k = r[i];
        if (k < 4 || k >= 0x66) continue;
        for (j = 2; j < 8 && last[j] != k; j++) ;
        if (j == 8) { send_set1(hid_to_set1[k], 0); rep_key = k; rep_next = time_ms() + 500; last_key_dev = (int)(d - devs); }
    }
    memcpy(last, r, 8);
}

static void mouse_report(UsbDev *d, const u8 *r, int len) {
    int wheel = len >= 4 ? (i8)r[3] : 0;
    if (!d->trusted) return;
    if (r[0] & 7) last_click_dev = (int)(d - devs);
    input_mouse_event((i8)r[1], (i8)r[2], r[0] & 7, wheel);          /* (several notches in one report: all of them) */
}

/* a message from a keyboard/mouse part */
static void part_report(UsbDev *d, HidPart *p, const u8 *r, int len) {
    static int told;
    if (!told) { told = 1; klog("USB: first message from %s (%d bytes: %02x %02x %02x %02x)", d->name, len, r[0], len > 1 ? r[1] : 0, len > 2 ? r[2] : 0, len > 3 ? r[3] : 0); }
    if (p->boot == 1) { if (len >= 8) keyboard_report(d, p, r); return; }
    if (p->boot == 2) { if (len >= 3) mouse_report(d, r, len); return; }
    {
        u8 k[8];
        int dx = 0, dy = 0, b = 0, w = 0, kind;
        static int shown;                             /* the first USB_SHOW_REPORTS messages go to the log, byte by byte */
        int special = hid_special(&p->map, r, len, &b);
        if (special && b != p->cs_key) {
            static int keys_shown;                    /* what a keyboard calls its special keys: the first ones go to the log */
            if (b && keys_shown < 24) { keys_shown++; klog("USB: %04x:%04x special key %x", d->vid, d->pid, b); }
            if (d->trusted && (b == HID_BRIGHTER || b == HID_DARKER)) brightness_key(b == HID_BRIGHTER ? 1 : -1, 1);
            else if (p->cs_key == HID_BRIGHTER || p->cs_key == HID_DARKER) brightness_key(0, 0);
            if (d->trusted && (b == HID_LOUDER || b == HID_QUIETER || b == HID_MUTE)) sound_key(b == HID_LOUDER ? 1 : b == HID_QUIETER ? -1 : 0, 1);
            else if (p->cs_key == HID_LOUDER || p->cs_key == HID_QUIETER) sound_key(0, 0);
            p->cs_key = b;
        }
        b = 0;
        if (p->tp_on) {                               /* fingers: moving, scrolling, tapping */
            HidFinger f[HID_FINGERS];
            int n = hid_touch(&p->map, r, len, f, &b);
            if (n >= 0) {
                TouchEvent ev[3];
                int k2 = touchpad_message(&p->tp, f, n, b, time_ms(), ev);
                static int fingers_shown;
                if (fingers_shown < 6) { fingers_shown++; klog("USB: touchpad: %d finger%s (first at %d,%d, %s), button %d", n, n == 1 ? "" : "s", n ? f[0].x : 0, n ? f[0].y : 0, n && f[0].down ? "down" : "up", b); }
                for (int i = 0; d->trusted && i < k2; i++) input_mouse_event(ev[i].dx, ev[i].dy, ev[i].buttons, ev[i].wheel);
                if (d->trusted && b) last_click_dev = (int)(d - devs);
                return;
            }
        }
        if (hid_keyboard(&p->map, r, len, k)) { keyboard_report(d, p, k); kind = 1; }
        else if (hid_pointer(&p->map, r, len, &dx, &dy, &b, &w)) {
            if (d->trusted) input_mouse_event(dx, dy, b, w > 0 ? 1 : w < 0 ? -1 : 0);
            if (d->trusted && b) last_click_dev = (int)(d - devs);
            p->held = b;
            p->held_since = time_ms();
            kind = 2;
        } else kind = special;
        if (kind != 1 && shown < USB_SHOW_REPORTS) {
            char hex[64];
            int n = 0;
            shown++;
            for (int i = 0; i < len && i < 16; i++) n += format(hex + n, sizeof(hex) - n, "%02x ", r[i]);
            if (kind == 2) klog("USB: part %d says %s-> move %d,%d buttons %d", p->iface, hex, dx, dy, b);
            else klog("USB: part %d says %s(not used)", p->iface, hex);
        }
    }
}

/* --- Events from the chip -------------------------------------------------------- */
static void queue_interrupt(UsbDev *d);
static void queue_interrupt_buf(UsbDev *d, u8 *buf);
static void queue_part(UsbDev *d, HidPart *p, u8 *buf);

static void ua_complete(UsbDev *d, int dci, const Trb *event);

static void poll_hc(Xhci *x) {
    for (int guard = 0; guard < 512; guard++) {
        events_seen = 1;
        Trb *e = &x->ev[x->ev_i];
        u32 c = e->c;
        int type, slot, dci;
        if ((c & 1) != (u32)x->ev_cycle) { events_seen = guard > 0; break; }
        type = (c >> 10) & 63;
        slot = c >> 24;
        dci = (c >> 16) & 31;
        if (type == EV_COMMAND) {
            x->cmd_code = e->s >> 24;
            x->cmd_slot = slot;
            x->cmd_trb = e->p;
            x->cmd_done = 1;
        } else if (type == EV_PORT) {
            int port = (int)((e->p >> 24) & 255);
            if (port > 0 && port < 256) { x->port_changed[port] = 1; service_needed = 1; }
        } else if (type == EV_TRANSFER) {
            UsbDev *d = dev_by_slot(x, slot);
            if (d) {
                if (d->audio.ready) ua_complete(d, dci, e);
                d->code[dci] = e->s >> 24;
                d->rest[dci] = e->s & 0xFFFFFF;
                d->done[dci] = 1;
                u32 code = e->s >> 24;
                HidPart *p = 0;
                for (int k = 0; k < d->parts; k++) if (d->part[k].dci == dci) p = &d->part[k];
                if (p) {                              /* keyboard / mouse / touchpad */
                    int got = p->mps - (int)(e->s & 0xFFFFFF);
                    u8 *buf = p->buf;                 /* which of the waiting places came back */
                    if (e->p >= (u64)p->r.t && e->p < (u64)p->r.t + PAGE_SIZE) buf = (u8 *)((Trb *)e->p)->p;
                    if (code == 1 || code == 13) {
                        if (got > 0) part_report(d, p, buf, got);
                        queue_part(d, p, buf);
                    }
                } else if (dci == d->int_dci && d->int_dci && d->kind == DEV_HUB) {
                    u8 *buf = d->ibuf;
                    if (e->p >= (u64)d->intr.t && e->p < (u64)d->intr.t + PAGE_SIZE) buf = (u8 *)((Trb *)e->p)->p;
                    if (code == 1 || code == 13) { d->hub_changed = 1; service_needed = 1; queue_interrupt_buf(d, buf); }
                }
            }
        }
        if (++x->ev_i == PAGE_SIZE / (int)sizeof(Trb)) { x->ev_i = 0; x->ev_cycle ^= 1; }
        R64(x->rt, 0x38) = (u64)&x->ev[x->ev_i] | 8;  /* tell the chip how far we read */
    }
}

/* 1 = something happened (keys, mouse, plugged in) */
int usb_poll(void) {
    u64 f;
    int any = 0, mine;
    if (!usb_ready) return 0;
    mine = usb_try();
    /* someone else works with the chips: they read the messages themselves. On the
       crash screen the holder stands still for good: read the keys anyway. */
    if (!mine && !panic_active) return 0;
    f = irq_save();
    for (int i = 0; i < hc_count; i++) { poll_hc(&hcs[i]); any |= events_seen; }
    /* Touchpads (Surface Type Cover): after a TAP they say "pressed" but
       "released" only when the finger moves again. A pressed button with
       no message for 250 ms counts as released -- else every tap is
       half a click and the next one completes it. */
    for (int i = 0; i < MAX_DEV; i++) {
        UsbDev *d = &devs[i];
        /* only the Surface cover (Microsoft, keyboard + touchpad): a real
           mouse may hold its button still for a long time (dragging) */
        if (!d->used || !d->trusted || d->vid != 0x045E || d->kind != DEV_KEYBOARD) continue;
        for (int k = 0; k < d->parts; k++) {
            HidPart *p = &d->part[k];
            if (!p->boot && p->held && time_ms() - p->held_since > 250) {
                p->held = 0;
                input_mouse_event(0, 0, 0, 0);
                any = 1;
            }
        }
    }
    /* key repeat: held key again every 33 ms after half a second */
    if (rep_key && time_ms() >= rep_next) {
        send_set1(hid_to_set1[rep_key], 0);
        rep_next = time_ms() + 33;
        any = 1;
    }
    irq_restore(f);
    if (mine) usb_give();
    return any || service_needed;
}

/* While waiting for the chip: read its messages. Without the kernel lock (usb_free)
   take it only for that moment, then wait 20 us without it. A block of the stick takes
   milliseconds anyway; a few pauses only made the saving worker grab the kernel lock
   hundreds of thousands of times a second -- on a PC with few cores (a Surface, whose
   keyboard and touchpad hang on the same USB chip) everything else stuttered. */
static void poll_wait(Xhci *x) {
    if (!usb_free) { poll_hc(x); return; }
    u64 f = irq_save();
    poll_hc(x);
    irq_restore(f);
    delay_us(20);
}

/* --- Commands and control transfers (waiting for the answer) ---------------------- */
static int command(Xhci *x, u64 p, u32 s, u32 c, int *slot_out) {
    Trb *t;
    u64 end = time_ms() + 2000;
    x->cmd_done = 0;
    t = ring_push(&x->cmd, p, s, c);
    barrier();
    x->db[0] = 0;
    while (!x->cmd_done || x->cmd_trb != (u64)t) {
        poll_wait(x);
        if (time_ms() > end) { klog("USB: command %d gets no answer", (c >> 10) & 63); return -1; }
    }
    if (slot_out) *slot_out = (int)x->cmd_slot;
    return x->cmd_code == 1 ? 0 : -(int)x->cmd_code;
}

static int wait_ep(UsbDev *d, int dci, u64 ms) {
    u64 end = time_ms() + ms;
    while (!d->done[dci]) {
        poll_wait(d->x);
        if (time_ms() > end) return -1;
    }
    return d->code[dci] == 1 || d->code[dci] == 13 ? 0 : -(int)d->code[dci];
}

/* request type, request, value, index, length, buffer (direction from the type) */
static int control(UsbDev *d, u8 rt, u8 req, u16 val, u16 idx, u16 len, void *buf) {
    u64 setup = rt | (u64)req << 8 | (u64)val << 16 | (u64)idx << 32 | (u64)len << 48;
    int in = (rt & 0x80) != 0, r;
    u8 *bounce = d->xfer;
    if (len > 4096) return -1;
    if (!in && len) memcpy(bounce, buf, len);
    d->done[1] = 0;
    ring_push(&d->ep0, setup, 8, (TRB_SETUP << 10) | (1 << 6) | ((len ? (in ? 3u : 2u) : 0u) << 16));
    if (len) ring_push(&d->ep0, (u64)bounce, len, (TRB_DATA << 10) | (in ? 1u << 16 : 0));
    ring_push(&d->ep0, 0, 0, (TRB_STATUS << 10) | (1 << 5) | ((len && in) ? 0 : 1u << 16));
    barrier();
    d->x->db[d->slot] = 1;
    r = wait_ep(d, 1, 1000);
    if (r == 0 && in && len) memcpy(buf, bounce, len);
    else if (r == -6) {                               /* "stall" = the device does not know this request.
                                                         The chip then stops ep0: start it again. */
        command(d->x, 0, 0, (TRB_RESET_EP << 10) | (1u << 16) | ((u32)d->slot << 24), 0);
        command(d->x, (u64)&d->ep0.t[d->ep0.i] | (u64)d->ep0.cycle, 0, (TRB_SET_DEQUEUE << 10) | (1u << 16) | ((u32)d->slot << 24), 0);
    }
    return r;
}

/* --- Transfers on bulk / interrupt endpoints ---------------------------------------- */
static void queue_interrupt_buf(UsbDev *d, u8 *buf) {
    ring_push(&d->intr, (u64)buf, (u32)d->int_mps, (TRB_NORMAL << 10) | (1 << 5) | (1 << 2));
    barrier();
    d->x->db[d->slot] = (u32)d->int_dci;
}
static void queue_interrupt(UsbDev *d) { queue_interrupt_buf(d, d->ibuf); }
static void queue_part(UsbDev *d, HidPart *p, u8 *buf) {
    ring_push(&p->r, (u64)buf, (u32)p->mps, (TRB_NORMAL << 10) | (1 << 5) | (1 << 2));
    barrier();
    d->x->db[d->slot] = (u32)p->dci;
}

/* An endpoint that said "stall" stays stopped until we start it again:
   reset it in the chip, skip what was still queued, clear it in the device.
   (Real sticks do this now and then -- QEMU never does.) */
static void ep_unhalt(UsbDev *d, int dci, Ring *r) {
    int addr = (dci / 2) | ((dci & 1) ? 0x80 : 0);
    command(d->x, 0, 0, (TRB_RESET_EP << 10) | ((u32)dci << 16) | ((u32)d->slot << 24), 0);
    command(d->x, (u64)&r->t[r->i] | (u64)r->cycle, 0, (TRB_SET_DEQUEUE << 10) | ((u32)dci << 16) | ((u32)d->slot << 24), 0);
    control(d, 0x02, 1, 0, (u16)addr, 0, 0);          /* CLEAR_FEATURE(ENDPOINT_HALT) */
}

/* data in pieces that never cross a 64 KB line (the chip's rule) */
static int bulk(UsbDev *d, int in, void *buf, u32 len, u64 ms) {
    Ring *r = in ? &d->bin : &d->bout;
    int dci = in ? d->in_dci : d->out_dci;
    u64 a = (u64)buf;
    u32 left = len;
    d->done[dci] = 0;
    while (left) {
        u32 piece = 0x10000 - (u32)(a & 0xFFFF), mps = (u32)(in ? d->in_mps : d->out_mps), td;
        if (piece > left) piece = left;
        left -= piece;
        td = mps ? (left + mps - 1) / mps : 0;        /* "TD size": packets still to come after this piece */
        if (td > 31) td = 31;
        ring_push(r, a, piece | (td << 17), (TRB_NORMAL << 10) | (left ? (1 << 4) : (1 << 5)) | (in ? (1 << 2) : 0));
        a += piece;
    }
    barrier();
    d->x->db[d->slot] = (u32)dci;
    {
        int res = wait_ep(d, dci, ms);
        if (res == -1) {                              /* no answer: stop it, skip what is queued */
            command(d->x, 0, 0, (15u << 10) | ((u32)dci << 16) | ((u32)d->slot << 24), 0);
            command(d->x, (u64)&r->t[r->i] | (u64)r->cycle, 0, (TRB_SET_DEQUEUE << 10) | ((u32)dci << 16) | ((u32)d->slot << 24), 0);
        } else if (res < 0) ep_unhalt(d, dci, r);     /* stalled: get it going again */
        return res;
    }
}

/* --- Setting up a new device ---------------------------------------------------------- */
static int configure_endpoint(UsbDev *d, int dci, int type, int mps, int interval, Ring *r) {
    u32 *ep;
    int max_dci = 1;
    if (!ring_init(r)) return -1;
    memset(d->in_ctx, 0, PAGE_SIZE);
    memcpy(in_slot(d), d->out_ctx, d->x->csz);           /* current slot context */
    for (int i = 2; i < 32; i++) if (((u32 *)(d->out_ctx + d->x->csz * i))[0] & 7) max_dci = i;
    if (dci > max_dci) max_dci = dci;
    in_slot(d)[0] = (in_slot(d)[0] & ~(31u << 27)) | ((u32)max_dci << 27);
    in_slot(d)[3] = 0;
    in_ctrl(d)[1] = 1 | (1u << dci);
    ep = in_ep(d, dci);
    ep[0] = (u32)interval << 16;
    ep[1] = ((type == 1 || type == 5) ? 0 : (3 << 1)) | ((u32)type << 3) | ((u32)mps << 16);
    ep[2] = (u32)(u64)r->t | 1;
    ep[3] = (u32)((u64)r->t >> 32);
    ep[4] = (u32)((type & 1) ? mps | (mps << 16) : 1024);
    return command(d->x, (u64)d->in_ctx, 0, (TRB_CONFIGURE << 10) | ((u32)d->slot << 24), 0);
}

static int xhci_interval(UsbDev *d, int b) {
    int v = 0;
    if (d->speed == 1 || d->speed == 2) {             /* full/low speed: b in ms -> 2^v * 125 us */
        int frames = b < 1 ? 1 : b;
        while ((1 << v) < frames * 8 && v < 10) v++;
        return v < 3 ? 3 : v;
    }
    return b > 0 ? (b > 16 ? 15 : b - 1) : 0;
}

#include "usb_audio.c"

static void dev_free(UsbDev *d) {
    if (d->audio.ready) { d->audio.ready = 0; ua_changed(); }
    if (d->audio.out.t) pages_free((u64)d->audio.out.t, 1);
    if (d->audio.fb.t) pages_free((u64)d->audio.fb.t, 1);
    if (d->in_ctx) pages_free((u64)d->in_ctx, 1);
    if (d->out_ctx) pages_free((u64)d->out_ctx, 1);
    if (d->xfer_mem) pages_free(d->xfer_mem, 32);
    if (d->ep0.t) pages_free((u64)d->ep0.t, 1);
    if (d->intr.t) pages_free((u64)d->intr.t, 1);
    if (d->ibuf) pages_free((u64)d->ibuf, 1);
    for (int k = 0; k < MAX_PARTS; k++) {
        if (d->part[k].r.t) pages_free((u64)d->part[k].r.t, 1);
        if (d->part[k].buf) pages_free((u64)d->part[k].buf, 1);
    }
    if (d->bin.t) pages_free((u64)d->bin.t, 1);
    if (d->bout.t) pages_free((u64)d->bout.t, 1);
    memset(d, 0, sizeof(*d));
}

static void hub_scan(int hub_index);

static const char *speed_name(int s) {
    return s == 1 ? "full speed" : s == 2 ? "low speed" : s == 3 ? "high speed" : s >= 4 ? "SuperSpeed" : "?";
}

/* A device is on this port (root port, or port of a hub): give it an address
   and find out what it is. */
/* a device that keeps coming and going must not fill the whole log */
static u32 flap_id;
static int flap_n;
static int flap_quiet(UsbDev *d) { return ((u32)d->vid << 16 | d->pid) == flap_id && flap_n > 3; }

/* enumerate, step 1: fill in the new device, give the chip its contexts and give it an address */
static int dev_address(UsbDev *d, Xhci *x, int slot, int root_port, int speed, int parent, int parent_port) {
    u32 *sl, *ep;
    int r;
    memset(d, 0, sizeof(*d));
    d->used = 1;
    d->x = x;
    d->slot = slot;
    d->root_port = root_port;
    d->speed = speed;
    d->parent = parent;
    d->parent_port = parent_port;
    d->in_ctx = dma_page();
    d->out_ctx = dma_page();
    /* 64 KB that start on a 64 KB line: then a transfer never has to be cut
       in pieces (the chip may not cross such a line inside one piece, and
       pieces in a row are where real chips get picky) */
    d->xfer_mem = pages_alloc(32);
    d->xfer = d->xfer_mem ? (u8 *)((d->xfer_mem + 0xFFFF) & ~0xFFFFull) : 0;
    if (!d->in_ctx || !d->out_ctx || !d->xfer || !ring_init(&d->ep0)) return -1;
    if (parent >= 0) {
        UsbDev *h = &devs[parent];
        int p = parent_port > 15 ? 15 : parent_port;
        d->depth = h->depth + 1;
        d->route = h->route | (p << (4 * h->depth));
        if ((speed == 1 || speed == 2) && h->speed == 3) { d->tt_slot = h->slot; d->tt_port = parent_port; }
        else { d->tt_slot = h->tt_slot; d->tt_port = h->tt_port; }
    }
    x->dcbaa[slot] = (u64)d->out_ctx;
    d->mps0 = speed >= 4 ? 512 : speed == 3 ? 64 : 8;
    in_ctrl(d)[1] = 3;
    sl = in_slot(d);
    sl[0] = (u32)d->route | ((u32)speed << 20) | (1u << 27);
    sl[1] = (u32)root_port << 16;
    sl[2] = (u32)d->tt_slot | ((u32)d->tt_port << 8);
    ep = in_ep(d, 1);
    ep[1] = (3 << 1) | (4 << 3) | ((u32)d->mps0 << 16);
    ep[2] = (u32)(u64)d->ep0.t | 1;
    ep[3] = (u32)((u64)d->ep0.t >> 32);
    ep[4] = 8;
    if ((r = command(x, (u64)d->in_ctx, 0, (TRB_ADDRESS << 10) | ((u32)slot << 24), 0)) < 0) {
        klog("USB: port %d: address failed (%d)", root_port, r);
        return -1;
    }
    return 0;
}

/* enumerate, step 2: read its device description and its whole configuration into cfg. -> its length, -1 failed */
static int dev_read_config(UsbDev *d, int root_port, int speed, int parent, u8 *cfg, int max) {
    u8 desc[18];
    u32 *ep;
    int total, r;
    delay_ms(10);
    if ((r = control(d, 0x80, 6, 0x100, 0, 8, desc)) < 0) { klog("USB: port %d%s: no answer (%d)", root_port, parent >= 0 ? " (behind hub)" : "", r); return -1; }
    if (speed < 3 && desc[7] && desc[7] != d->mps0) {   /* full speed: the real packet size */
        d->mps0 = desc[7];
        memset(d->in_ctx, 0, PAGE_SIZE);
        in_ctrl(d)[1] = 2;
        ep = in_ep(d, 1);
        ep[1] = (3 << 1) | (4 << 3) | ((u32)d->mps0 << 16);
        command(d->x, (u64)d->in_ctx, 0, (TRB_EVALUATE << 10) | ((u32)d->slot << 24), 0);
    }
    if ((r = control(d, 0x80, 6, 0x100, 0, 18, desc)) < 0) { klog("USB: port %d: no device description (%d)", root_port, r); return -1; }
    d->vid = (u16)(desc[8] | desc[9] << 8);
    d->pid = (u16)(desc[10] | desc[11] << 8);
    if (control(d, 0x80, 6, 0x200, 0, 9, cfg) < 0) return -1;
    total = cfg[2] | cfg[3] << 8;
    if (total > max) total = max;
    if (control(d, 0x80, 6, 0x200, 0, (u16)total, cfg) < 0) return -1;
    d->config = cfg[5];
    return total;
}

/* enumerate, step 3: what is it? walk through interfaces ("parts") and their endpoints */
static void dev_parse_config(UsbDev *d, const u8 *cfg, int total) {
    int cur = 0;                                  /* 0 = not ours, 1 = keyboard/mouse part, 2 = stick/hub */
    HidPart *hp = 0;
    for (int i = 0; i + 1 < total && cfg[i]; i += cfg[i]) {
        int type = cfg[i + 1];
        if (type == 4 && i + 8 < total) {         /* interface */
            int cls = cfg[i + 5], sub = cfg[i + 6], proto = cfg[i + 7];
            cur = 0; hp = 0;
            if (d->kind == DEV_DISK || d->kind == DEV_HUB) break;
            if (cfg[i + 3]) continue;             /* an alternative setting: keep the first */
            if (!d->icls) d->icls = cls;
            if (cls == 8 && proto == 0x50 && !d->parts) { d->kind = DEV_DISK; d->iface = cfg[i + 2]; cur = 2; }
            else if (cls == 9 && !d->parts) { d->kind = DEV_HUB; d->iface = cfg[i + 2]; cur = 2; }
            else if (cls == 3 && d->parts < MAX_PARTS) {
                hp = &d->part[d->parts];
                memset(hp, 0, sizeof(*hp));
                hp->iface = cfg[i + 2];
                hp->boot = sub == 1 && (proto == 1 || proto == 2) ? proto : 0;
                cur = 1;
            }
        } else if (type == 0x21 && cur == 1 && i + 8 < total) {   /* HID: how long its description is */
            if (cfg[i + 6] == 0x22) hp->rlen = cfg[i + 7] | cfg[i + 8] << 8;
        } else if (type == 5 && cur && i + 6 < total) {   /* endpoint */
            int addr = cfg[i + 2], attr = cfg[i + 3] & 3, mps = (cfg[i + 4] | cfg[i + 5] << 8) & 0x7FF;
            int dci = (addr & 15) * 2 + ((addr & 0x80) ? 1 : 0);
            if (cur == 1) {
                if (attr == 3 && (addr & 0x80) && !hp->dci) { hp->dci = dci; hp->mps = mps; hp->interval = cfg[i + 6]; d->parts++; }
                continue;
            }
            if (attr == 3 && (addr & 0x80) && !d->int_dci) { d->int_dci = dci; d->int_mps = mps; d->int_interval = cfg[i + 6]; }
            if (attr == 2 && (addr & 0x80) && !d->in_dci) { d->in_dci = dci; d->in_mps = mps; }
            if (attr == 2 && !(addr & 0x80) && !d->out_dci) { d->out_dci = dci; d->out_mps = mps; }
        }
    }
}

/* A boot mouse: the simple language has no wheel on many mice (3 bytes).
   If its full description has a wheel, use the full language. */
static void hid_mouse_wheel(UsbDev *d, HidPart *p, u8 *rd) {
    int len = p->rlen > 0 && p->rlen <= 4096 ? p->rlen : 1024;
    int r;
    memset(rd, 0, PAGE_SIZE);
    r = control(d, 0x81, 6, 0x2200, (u16)p->iface, (u16)len, rd);
    if (r == 0 && hid_parse(rd, len, &p->map) && p->map.ms && p->map.w_pos >= 0 && !p->map.kb) {
        control(d, 0x21, 0x0B, 1, (u16)p->iface, 0, 0);   /* SET_PROTOCOL: the full language */
        p->boot = 0;
        p->ms = 1;
        klog("USB: %04x:%04x part %d: mouse with wheel -- full language (buttons bit %d, x bit %d, wheel bit %d)",
             d->vid, d->pid, p->iface, p->map.btn_pos, p->map.x_pos, p->map.w_pos);
    }
}

/* A precision touchpad: ask it for the fingers */
static void hid_touchpad_on(UsbDev *d, HidPart *p) {
    static u8 fb[64];
    int fl = hid_touch_switch(&p->map, 0, fb, 64);
    int ok = fl && control(d, 0x21, 0x09, (u16)(0x0300 | p->map.mode_id), (u16)p->iface, (u16)fl, fb) == 0;
    if (ok && (fl = hid_touch_switch(&p->map, 1, fb, 64)))
        control(d, 0x21, 0x09, (u16)(0x0300 | p->map.sel_id), (u16)p->iface, (u16)fl, fb);
    if (ok) {
        memset(&p->tp, 0, sizeof(p->tp));
        p->tp.xmax = p->map.tp_xmax;
        p->tp.ymax = p->map.tp_ymax;
        p->tp_on = 1;
    }
    klog("USB: %04x:%04x part %d: precision touchpad, %d fingers, %d x %d, message %d%s", d->vid, d->pid, p->iface,
         p->map.tp_n, p->map.tp_xmax, p->map.tp_ymax, p->map.tp_id, ok ? " -- switched to fingers" : " -- could not be switched (stays a mouse)");
}

/* A part in the full language: read its description and find out what it is */
static void hid_part_full(UsbDev *d, HidPart *p, u8 *rd) {
    int len = p->rlen > 0 && p->rlen <= 4096 ? p->rlen : 1024;
    int r;
    memset(rd, 0, PAGE_SIZE);
    r = control(d, 0x81, 6, 0x2200, (u16)p->iface, (u16)len, rd);   /* its description */
    if (r == 0 && hid_parse(rd, len, &p->map)) { p->kb = p->map.kb; p->ms = p->map.ms; p->cs = p->map.cs; }
    if (r == 0 && (p->map.tp || p->map.ms)) {   /* pointers: the description to the log (what a real one can do) */
        char hex[100];
        for (int at = 0; at < len && at < 1024; at += 32) {
            int hn = 0;
            for (int q = at; q < len && q < at + 32; q++) hn += format(hex + hn, sizeof(hex) - hn, "%02x", rd[q]);
            klog("USB: %04x:%04x part %d description %d: %s", d->vid, d->pid, p->iface, at, hex);
        }
    }
    if (r == 0 && p->map.tp) hid_touchpad_on(d, p);
    if (p->kb || p->ms)
        klog("USB: part %d: numbers %d, keys in %d, pointer in %d (buttons bit %d x%d, x bit %d, y bit %d)", p->iface,
             p->map.ids, p->map.kb_id, p->map.ms_id, p->map.btn_pos, p->map.btn_n, p->map.x_pos, p->map.y_pos);
    if (!flap_quiet(d)) klog("USB: %04x:%04x part %d: full language, %d byte description%s%s%s%s", d->vid, d->pid, p->iface, len,
         r < 0 ? " -- could not be read" : "", p->kb ? ", keyboard" : "", p->ms ? ", pointer" : "",
         p->cs ? ", special keys" : r == 0 && !p->kb && !p->ms ? ", nothing for us" : "");
}

/* enumerate, step 4 for keyboard / mouse / touchpad: what can each part do? Keeps only useful parts */
static void hid_setup_parts(UsbDev *d) {
    int kb = 0, ms = 0, n = 0;
    u8 *rd = dma_page();
    for (int k = 0; k < d->parts; k++) {
        HidPart *p = &d->part[k];
        if (p->boot == 2 && rd) hid_mouse_wheel(d, p, rd);
        if (p->boot) {
            control(d, 0x21, 0x0B, 0, (u16)p->iface, 0, 0);   /* SET_PROTOCOL: the simple language */
            p->kb = p->boot == 1; p->ms = p->boot == 2;
        } else if (rd && !p->ms) hid_part_full(d, p, rd);
        control(d, 0x21, 0x0A, 0, (u16)p->iface, 0, 0);       /* SET_IDLE: report only changes */
        kb |= p->kb; ms |= p->ms;
        if (p->kb || p->ms || p->cs || p->tp_on) d->part[n++] = *p;    /* keep only useful parts */
    }
    for (int k = 0; k < n; k++) ms |= d->part[k].tp_on;
    if (!kb && !ms) n = 0;                        /* only special keys (a headset ...): not a keyboard */
    if (rd) pages_free((u64)rd, 1);
    d->parts = n;
    if (kb) d->kind = DEV_KEYBOARD;
    else if (ms) d->kind = DEV_MOUSE;
    format(d->name, sizeof(d->name), "%s %04x:%04x", kb && ms ? "keyboard+mouse" : kb ? "keyboard" : ms ? "mouse" : "device", d->vid, d->pid);
}

/* enumerate, step 5 for a keyboard or mouse: its endpoints, may it type?, then wait for its messages */
static void hid_start(UsbDev *d) {
    for (int k = 0; k < d->parts; k++) {
        HidPart *p = &d->part[k];
        p->buf = dma_page();
        if (p->mps > 1024) p->mps = 1024;
        if (!p->buf || configure_endpoint(d, p->dci, 7, p->mps, xhci_interval(d, p->interval), &p->r) < 0) {
            klog("USB: %s: part %d could not be set up", d->name, p->iface);
            p->dci = -1;
        }
    }
    {
        int mode = (int)prefs_get_int("system.device_check", 0);
        if (mode == 0) d->trusted = 1;                                   /* check off */
        else if (mode == 2) d->trusted = dev_known(d);                   /* strict: only remembered ones */
        else {
            d->trusted = !boot_done || time_ms() < trust_until || dev_known(d);   /* there at start = trusted */
            if (d->trusted && boot_done) klog("USB: %s came late, still counts as there at start", d->name);
        }
    }
    if (!d->trusted) trust_ask(d);
    for (int k = 0; k < d->parts; k++)
        if (d->part[k].dci > 0)
            for (int j = 0; j < 4; j++) queue_part(d, &d->part[k], d->part[k].buf + j * 1024);   /* 4 messages can wait */
}

/* enumerate, step 5 for a hub: tell the chip, power its ports, listen for changes, look behind it. -1 failed */
static int hub_start(UsbDev *d) {
    Xhci *x = d->x;
    u8 hd[16];
    int r;
    d->hub_usb3 = d->speed >= 4;
    if (control(d, 0xA0, 6, d->hub_usb3 ? 0x2A00 : 0x2900, 0, sizeof(hd), hd) < 0) return -1;
    d->hub_ports = hd[2];
    /* tell the chip it is a hub. Real chips take this ONLY with
       "configure endpoint" (QEMU also took "evaluate context") --
       without it slow devices behind the hub (keyboards, mice) fail. */
    memset(d->in_ctx, 0, PAGE_SIZE);
    memcpy(in_slot(d), d->out_ctx, x->csz);
    in_slot(d)[0] |= 1u << 26;
    in_slot(d)[1] = (in_slot(d)[1] & 0x00FFFFFF) | ((u32)d->hub_ports << 24);
    if (!d->hub_usb3 && d->speed == 3) in_slot(d)[2] = (in_slot(d)[2] & ~(3u << 16)) | ((u32)((hd[3] >> 5) & 3) << 16);   /* TT think time */
    in_slot(d)[3] = 0;
    in_ctrl(d)[1] = 1;
    if ((r = command(x, (u64)d->in_ctx, 0, (TRB_CONFIGURE << 10) | ((u32)d->slot << 24), 0)) < 0) klog("USB: hub setup refused (%d)", r);
    if (d->hub_usb3) control(d, 0x20, 12, (u16)d->depth, 0, 0, 0);   /* SET_HUB_DEPTH */
    for (int i = 1; i <= d->hub_ports; i++) control(d, 0x23, 3, 8, (u16)i, 0, 0);   /* port power */
    delay_ms(hd[5] * 2 + 50);
    if (d->int_dci) {
        d->ibuf = dma_page();
        if (d->int_mps > 8) d->int_mps = 8;
        if (configure_endpoint(d, d->int_dci, 7, d->int_mps, xhci_interval(d, d->int_interval), &d->intr) == 0)
            queue_interrupt(d);
    }
    hub_scan((int)(d - devs));
    return 0;
}

static int enumerate(Xhci *x, int root_port, int speed, int parent, int parent_port) {
    UsbDev *d = 0;
    u8 cfg[2048];
    int slot, i, total;
    for (i = 0; i < MAX_DEV; i++) if (!devs[i].used) { d = &devs[i]; break; }
    if (!d) return -1;
    if (command(x, 0, 0, TRB_ENABLE_SLOT << 10, &slot) < 0 || slot <= 0) { klog("USB: no free slot"); return -1; }
    if (dev_address(d, x, slot, root_port, speed, parent, parent_port) < 0) goto fail;
    if ((total = dev_read_config(d, root_port, speed, parent, cfg, (int)sizeof(cfg))) < 0) goto fail;
    dev_parse_config(d, cfg, total);
    /* switch it on (every system does this, also for devices it does not use:
       some -- like the Surface Type Cover -- start over again and again otherwise) */
    int configured = d->config && control(d, 0x00, 9, (u16)d->config, 0, 0, 0) >= 0;
    if (!configured && (d->kind || d->parts)) goto fail;

    if (d->parts) hid_setup_parts(d);                 /* keyboard / mouse / touchpad: what can each part do? */
    else
        format(d->name, sizeof(d->name), "%s %04x:%04x",
               d->kind == DEV_DISK ? "USB stick" : d->kind == DEV_HUB ? "hub" : "device", d->vid, d->pid);
    if (flap_quiet(d)) ;
    else if (parent >= 0) klog("USB: port %d / hub port %d: %s (%s)", root_port, parent_port, d->name, speed_name(speed));
    else klog("USB: port %d: %s (%s)", root_port, d->name, speed_name(speed));
    if (configured && d->kind != DEV_DISK && d->kind != DEV_HUB) ua_setup(d, cfg, total);
    if (!d->kind) return 0;                           /* something we do not know: leave it */

    if (d->kind == DEV_KEYBOARD || d->kind == DEV_MOUSE) hid_start(d);
    else if (d->kind == DEV_DISK) {
        if (!d->in_dci || !d->out_dci) goto fail;
        if (configure_endpoint(d, d->in_dci, 6, d->in_mps, 0, &d->bin) < 0) goto fail;
        if (configure_endpoint(d, d->out_dci, 2, d->out_mps, 0, &d->bout) < 0) goto fail;
        usb_sticks_seen++;
    } else if (d->kind == DEV_HUB) {
        if (hub_start(d) < 0) goto fail;
    }
    return 0;
fail:
    klog("USB: port %d: setup failed", root_port);
    if (d->slot) { x->dcbaa[d->slot] = 0; command(x, 0, 0, (TRB_DISABLE_SLOT << 10) | ((u32)d->slot << 24), 0); }
    dev_free(d);
    return -1;
}

static void remove_device(int i) {
    UsbDev *d = &devs[i];
    u32 id = (u32)d->vid << 16 | d->pid;
    if (id == flap_id) flap_n++; else { flap_id = id; flap_n = 1; }
    if (flap_n == 4) klog("USB: %s keeps coming and going -- not written down any more", d->name);
    for (int k = 0; k < MAX_DEV; k++)                 /* first whatever hangs behind it */
        if (devs[k].used && devs[k].parent == i && devs[k].x == d->x) remove_device(k);
    if (!flap_quiet(d)) klog("USB: %s removed", d->name);
    if (trust_dev == i) { trust_dev = -1; compositor_redraw_all(); }
    command(d->x, 0, 0, (TRB_DISABLE_SLOT << 10) | ((u32)d->slot << 24), 0);
    d->x->dcbaa[d->slot] = 0;
    if (d->kind == DEV_KEYBOARD) rep_key = 0;
    if (d->kind == DEV_DISK) drive_gone(USB_STICK, i);
    dev_free(d);
    trust_next();
}

/* --- Hub ports ------------------------------------------------------------------------- */
static int child_on(int hub, int port) {
    for (int k = 0; k < MAX_DEV; k++) if (devs[k].used && devs[k].parent == hub && devs[k].parent_port == port) return k;
    return -1;
}

static void hub_scan(int hi) {
    UsbDev *h = &devs[hi];
    for (int p = 1; p <= h->hub_ports; p++) {
        u8 st[4];
        int status, change, child = child_on(hi, p);
        if (control(h, 0xA3, 0, 0, (u16)p, 4, st) < 0) continue;
        status = st[0] | st[1] << 8;
        change = st[2] | st[3] << 8;
        if (change & 1) control(h, 0x23, 1, 16, (u16)p, 0, 0);     /* clear C_PORT_CONNECTION */
        if (!(status & 1)) {
            if (child >= 0) remove_device(child);
            continue;
        }
        if (child >= 0) continue;
        if (!h->hub_usb3) {
            control(h, 0x23, 3, 4, (u16)p, 0, 0);                    /* PORT_RESET */
            for (int w = 0; w < 50; w++) {
                delay_ms(10);
                if (control(h, 0xA3, 0, 0, (u16)p, 4, st) == 0 && ((st[2] | st[3] << 8) & 16)) break;
            }
            control(h, 0x23, 1, 20, (u16)p, 0, 0);                   /* clear C_PORT_RESET */
            status = st[0] | st[1] << 8;
            if (!(status & 2)) continue;                             /* not enabled */
            delay_ms(20);
            enumerate(h->x, h->root_port, (status & 0x200) ? 2 : (status & 0x400) ? 3 : 1, hi, p);
        } else {
            if (!(status & 2)) {
                control(h, 0x23, 3, 4, (u16)p, 0, 0);
                delay_ms(100);
            }
            enumerate(h->x, h->root_port, 4, hi, p);
        }
    }
}

/* --- Root ports -------------------------------------------------------------------------- */
static int dev_on_root(Xhci *x, int port) {
    for (int k = 0; k < MAX_DEV; k++) if (devs[k].used && devs[k].x == x && devs[k].parent < 0 && devs[k].root_port == port) return k;
    return -1;
}

static void root_port_check(Xhci *x, int port) {
    u32 sc = PORTSC(x, port);
    int have = dev_on_root(x, port);
    PORTSC(x, port) = (sc & 0x0E00C3E0u & ~2u) | (sc & 0x00FE0000u);   /* clear the change bits */
    if (!(sc & 1)) {                                  /* nothing there (any more) */
        if (have >= 0) remove_device(have);
        return;
    }
    if (have >= 0) return;
    if (!x->usb3[port] || !(sc & 2)) {                /* USB 2: a reset switches the port on */
        PORTSC(x, port) = (sc & 0x0E00C3E0u & ~2u) | (1u << 4);
        for (int w = 0; w < 100 && !(PORTSC(x, port) & (1u << 21)); w++) delay_ms(2);
        sc = PORTSC(x, port);
        PORTSC(x, port) = (sc & 0x0E00C3E0u & ~2u) | (sc & 0x00FE0000u);
        if (!(sc & 2)) return;
    }
    delay_ms(20);
    enumerate(x, port, (int)((PORTSC(x, port) >> 10) & 15), -1, 0);
}

/* Plugged in / pulled out: called often by the kernel (not in an interrupt) */
void usb_service(void) {
    u64 f;
    if (!usb_ready || !service_needed) return;
    if (!usb_try()) return;                           /* busy (saving to the stick): next round */
    f = irq_save();
    service_needed = 0;
    for (int i = 0; i < hc_count; i++) {
        Xhci *x = &hcs[i];
        poll_hc(x);
        for (int p = 1; p <= x->ports && p < 256; p++)
            if (x->port_changed[p]) { x->port_changed[p] = 0; root_port_check(x, p); }
    }
    for (int k = 0; k < MAX_DEV; k++)
        if (devs[k].used && devs[k].kind == DEV_HUB && devs[k].hub_changed) { devs[k].hub_changed = 0; hub_scan(k); }
    irq_restore(f);
    usb_give();
}

/* --- Taking over a controller -------------------------------------------------------- */
static void hc_init(Xhci *x, u64 bar) {
    u32 hcs1, hcs2, hcc;
    int sp, ecp;
    map_range(bar, 0x200000, 2);
    x->cap = (volatile u8 *)bar;
    x->op = x->cap + x->cap[0];
    x->rt = x->cap + (R32(x->cap, 0x18) & ~0x1Fu);
    x->db = (volatile u32 *)(x->cap + (R32(x->cap, 0x14) & ~3u));
    hcs1 = R32(x->cap, 4);
    hcs2 = R32(x->cap, 8);
    hcc = R32(x->cap, 0x10);
    x->slots = hcs1 & 255;
    x->ports = (hcs1 >> 24) & 255;
    x->csz = (hcc & 4) ? 64 : 32;

    /* extended capabilities: take it from the firmware, learn which ports are USB 3 */
    for (ecp = (int)((hcc >> 16) << 2); ecp; ) {
        u32 v = R32(x->cap, ecp);
        if ((v & 255) == 1) {                         /* legacy support: firmware owns it */
            R32(x->cap, ecp) = v | (1u << 24);
            for (int w = 0; w < 100 && (R32(x->cap, ecp) & (1u << 16)); w++) delay_ms(10);
            R32(x->cap, ecp) &= ~(1u << 16);
            R32(x->cap, ecp + 4) = (R32(x->cap, ecp + 4) & 0xFFFF0000u & ~0x1Fu) | 0xE0000000u;   /* no SMIs */
        } else if ((v & 255) == 2) {                  /* supported protocol */
            int major = (int)(v >> 24), first = (int)(R32(x->cap, ecp + 8) & 255), n = (int)((R32(x->cap, ecp + 8) >> 8) & 255);
            for (int p = first; p < first + n && p < 256; p++) x->usb3[p] = major >= 3;
        }
        ecp = ((v >> 8) & 255) ? ecp + (int)(((v >> 8) & 255) << 2) : 0;
    }

    /* stop, reset */
    R32(x->op, 0) &= ~1u;
    for (int w = 0; w < 100 && !(R32(x->op, 4) & 1); w++) delay_ms(1);
    R32(x->op, 0) |= 2;
    for (int w = 0; w < 500 && ((R32(x->op, 0) & 2) || (R32(x->op, 4) & (1u << 11))); w++) delay_ms(1);
    R32(x->op, 0x38) = (u32)x->slots;

    x->dcbaa = dma_page();
    sp = (int)(((hcs2 >> 21) & 31) << 5 | ((hcs2 >> 27) & 31));
    if (sp) {                                         /* scratch memory the chip wants for itself */
        u64 *arr = dma_page();
        for (int i = 0; i < sp && i < 512; i++) arr[i] = (u64)dma_page();
        x->dcbaa[0] = (u64)arr;
    }
    R64(x->op, 0x30) = (u64)x->dcbaa;
    ring_init(&x->cmd);
    R64(x->op, 0x18) = (u64)x->cmd.t | 1;

    /* event ring: one segment */
    {
        u64 *erst = dma_page();
        x->ev = dma_page();
        x->ev_cycle = 1;
        erst[0] = (u64)x->ev;
        erst[1] = PAGE_SIZE / sizeof(Trb);
        R32(x->rt, 0x28) = 1;                         /* ERSTSZ */
        R64(x->rt, 0x38) = (u64)x->ev;                /* ERDP */
        R64(x->rt, 0x30) = (u64)erst;                 /* ERSTBA */
        R32(x->rt, 0x20) = 0;                         /* no interrupts: we poll */
    }
    R32(x->op, 0) = (R32(x->op, 0) & ~4u) | 1;        /* run */
    for (int w = 0; w < 100 && (R32(x->op, 4) & 1); w++) delay_ms(1);
    for (int p = 1; p <= x->ports; p++)               /* power on */
        if (!(PORTSC(x, p) & (1u << 9))) PORTSC(x, p) = (PORTSC(x, p) & 0x0E00C3E0u & ~2u) | (1u << 9);
    klog("USB: controller with %d ports, %d slots", x->ports, x->slots);
}

/* The device manager (hardware.c) hands over each USB 3 controller it finds */
void usb_add_controller(const HwPci *p) {
    int bus = p->bus, dev = p->dev, fn = p->fn;
    u64 bar;
    if (hc_count >= MAX_HC) return;
    bar = pci_bar(bus, dev, fn, 0);
    pci_write(bus, dev, fn, PCI_COMMAND, pci_read(bus, dev, fn, PCI_COMMAND) | PCI_CMD_DMA | PCI_CMD_NO_INTX);   /* memory + bus master, no INTx */
    {   /* Intel 7/8/9 series: the ports start out on the OLD USB chip (EHCI) -- move them over */
        u32 did = p->device;
        if (p->vendor == PCI_VENDOR_INTEL && (did == 0x1E31 || did == 0x8C31 || did == 0x9C31 || did == 0x9CB1 || did == 0x8CB1 || did == 0x8D31)) {
            pci_write(bus, dev, fn, 0xD8, pci_read(bus, dev, fn, 0xDC));   /* USB 3 on */
            pci_write(bus, dev, fn, 0xD0, pci_read(bus, dev, fn, 0xD4));   /* USB 2 ports to xHCI */
            klog("USB: Intel ports switched over to xHCI");
        }
    }
    klog("USB: controller %04x:%04x", p->vendor, p->device);
    if (bar) hc_init(&hcs[hc_count++], bar);
}

/* After the device manager handed over the controllers: wait for the devices */
int usb_init(void) {
    if (!hc_count) { klog("USB: no xHCI controller"); return 0; }
    usb_try();                                        /* (nobody else is there yet) */
    usb_ready = 1;
    /* After the reset the devices need a moment to show up again (real PCs:
       100 ms .. 1 s, more behind a hub). Wait until nothing new has turned up
       for a while -- QEMU is instant, a real keyboard is not. */
    {
        u64 start = time_ms(), last_new = start;
        int seen = 0;
        while (time_ms() - start < 3000) {
            int now = 0;
            for (int i = 0; i < hc_count; i++) {
                poll_hc(&hcs[i]);
                for (int p = 1; p <= hcs[i].ports; p++)
                    if ((PORTSC(&hcs[i], p) & 1) && dev_on_root(&hcs[i], p) < 0) { hcs[i].port_changed[p] = 0; root_port_check(&hcs[i], p); }
            }
            for (int k = 0; k < MAX_DEV; k++) if (devs[k].used) now++;
            if (now != seen) { seen = now; last_new = time_ms(); }
            if (time_ms() - start > 800 && time_ms() - last_new > 600) break;
            delay_ms(20);
        }
        klog("USB: %d device(s) after %lu ms", seen, time_ms() - start);
    }
    trust_until = time_ms() + 15000;                  /* still "there at start" */
    boot_done = 1;
    usb_give();
    return 1;
}

int usb_keyboards(void) {
    int n = 0;
    for (int k = 0; k < MAX_DEV; k++) if (devs[k].used && devs[k].kind == DEV_KEYBOARD && devs[k].trusted) n++;
    return n;
}

/* What is connected (for "usb" in the console and Settings) */
int usb_list(char *out, int max) {
    int n = 0;
    out[0] = 0;
    for (int i = 0; i < MAX_DEV && n < max - 80; i++)
        if (devs[i].used) n += format(out + n, max - n, "%s%s, %s\n", devs[i].name, devs[i].trusted || devs[i].kind == DEV_DISK || devs[i].kind == DEV_HUB ? "" : " (not trusted)", speed_name(devs[i].speed));
    return n;
}

/* --- USB sticks: blocks (SCSI commands over "bulk only transport") -------------------- */
static int scsi(UsbDev *d, const u8 *cb, int cblen, void *data, u32 len, int in) {
    u8 *cbw = d->xfer, *csw = d->xfer + 64;
    u8 *buf = d->xfer + 4096;
    int r;
    if (len > 60 * 1024) return -1;
    memset(cbw, 0, 31);
    cbw[0] = 'U'; cbw[1] = 'S'; cbw[2] = 'B'; cbw[3] = 'C';
    d->tag++;
    memcpy(cbw + 4, &d->tag, 4);
    memcpy(cbw + 8, &len, 4);
    cbw[12] = in ? 0x80 : 0;
    cbw[14] = (u8)cblen;
    memcpy(cbw + 15, cb, cblen);
    static int told;                                  /* the first few problems go into the log */
    if ((r = bulk(d, 0, cbw, 31, 1000)) < 0) {
        if (told++ < 6) klog("USB: stick command %02x: sending failed (%d)", cb[0], r);
        return -1;
    }
    if (len) {
        if (!in) memcpy(buf, data, len);
        r = bulk(d, in, buf, len, len <= 4096 ? 1500 : 4000);
        if (r < 0 && told++ < 6) klog("USB: stick command %02x: data (%u bytes) failed (%d, %u left)", cb[0], len, r, d->rest[in ? d->in_dci : d->out_dci]);
        if (r < 0 && r != -6) return -1;
        if (in) memcpy(data, buf, len);
    }
    if ((r = bulk(d, 1, csw, 13, 1500)) < 0 && (r = bulk(d, 1, csw, 13, 1500)) < 0) {   /* the rules: try the status twice */
        if (told++ < 6) klog("USB: stick command %02x: no status (%d)", cb[0], r);
        return -1;
    }
    if (csw[12] != 0 || csw[0] != 'U' || csw[3] != 'S') {
        if (told++ < 6) klog("USB: stick command %02x: status says %d", cb[0], csw[12]);
        return -1;
    }
    return 0;
}

/* a command with retries: after a failure ask the stick what is wrong
   (REQUEST SENSE -- that also clears "I was just reset" messages) */
static int scsi_retry(UsbDev *d, const u8 *cb, int cblen, void *data, u32 len, int in) {
    if (d->dead) return -1;
    for (int t = 0; t < 2; t++) {
        u8 sense[18], rs[16] = {0x03, 0, 0, 0, 18};
        if (scsi(d, cb, cblen, data, len, in) == 0) return 0;
        if (scsi(d, rs, 6, sense, 18, 1) == 0 && t == 0)
            klog("USB: stick said no (key %x, code %x/%x) -- trying again", sense[2] & 15, sense[12], sense[13]);
        delay_ms(50 + 100 * t);
    }
    klog("USB: stick command %02x failed for good", cb[0]);
    if (++d->failures >= 1) { d->dead = 1; klog("USB: the stick does not answer -- saving is off"); }
    return -1;
}

static int disk_find(int nth);
int usb_disk_find(int nth) {
    u64 f = irq_save();
    int r = -1;
    if (usb_take_wait()) { r = disk_find(nth); usb_give(); }
    irq_restore(f);
    return r;
}
static int disk_find(int nth) {
    for (int i = 0; i < MAX_DEV; i++) {
        UsbDev *d = &devs[i];
        if (!d->used || d->kind != DEV_DISK) continue;
        if (!d->blocks && d->asked < 3) {             /* (a card reader without a card never has one) */
            u8 cb[16] = {0}, cap[8], inq[36];
            d->asked++;
            cb[0] = 0x12; cb[4] = 36;                 /* INQUIRY */
            scsi(d, cb, 6, inq, 36, 1);
            for (int t = 0; t < 5 && !d->blocks; t++) {
                memset(cb, 0, 16);
                cb[0] = 0x25;                         /* READ CAPACITY (10) */
                if (scsi(d, cb, 10, cap, 8, 1) == 0) {
                    d->blocks = ((u64)cap[0] << 24 | cap[1] << 16 | cap[2] << 8 | cap[3]) + 1;
                    d->block_size = (u32)cap[4] << 24 | cap[5] << 16 | cap[6] << 8 | cap[7];
                } else {
                    memset(cb, 0, 16);                /* TEST UNIT READY, then try again */
                    scsi(d, cb, 6, 0, 0, 1);
                    delay_ms(100);
                }
            }
            if (d->blocks) {
                Drive dr;
                memset(&dr, 0, sizeof(dr));
                format(dr.name, sizeof(dr.name), "%04x:%04x", d->vid, d->pid);
                dr.kind = USB_STICK;
                dr.block = d->block_size; dr.blocks = d->blocks; dr.unit = i;
                dr.read = usb_disk_read; dr.write = usb_disk_write; dr.write_all = 1;
                drive_add(&dr);
            }
        }
        if (d->blocks && nth-- == 0) return i;
    }
    return -1;
}

static int disk_rw(int id, u64 lba, u32 count, void *buf, int write) {
    UsbDev *d = &devs[id];
    u8 cb[16];
    u8 *p = buf;
    if (id < 0 || id >= MAX_DEV || !d->used || d->kind != DEV_DISK || !d->block_size) return -1;
    while (count) {
        u32 n = (48 * 1024) / d->block_size;
        if (n > count) n = count;
        memset(cb, 0, 16);
        cb[0] = write ? 0x2A : 0x28;                  /* WRITE (10) / READ (10) */
        cb[2] = (u8)(lba >> 24); cb[3] = (u8)(lba >> 16); cb[4] = (u8)(lba >> 8); cb[5] = (u8)lba;
        cb[7] = (u8)(n >> 8); cb[8] = (u8)n;
        if (scsi_retry(d, cb, 10, p, n * d->block_size, !write) < 0) return -1;
        p += n * d->block_size;
        lba += n;
        count -= n;
    }
    return 0;
}

/* Reading and writing blocks. Called with the kernel lock (a system call, the kernel
   loop): as always, all of it with the lock. Called without it (interrupts on: a
   driver's worker, e.g. the one saving to the stick, fat.c): the waits for the
   stick happen without the lock (usb_free) -- the slow part no longer stops the
   screen and the other cores. */
static int disk_locked(int id, u64 lba, u32 count, void *buf, int write) {
    int r = -1, free = irq_enabled();
    if (!usb_take_wait()) return -1;
    usb_free = free;
    r = disk_rw(id, lba, count, buf, write);
    usb_give();
    return r;
}
int usb_disk_read(int id, u64 lba, u32 count, void *buf) { return disk_locked(id, lba, count, buf, 0); }
int usb_disk_write(int id, u64 lba, u32 count, const void *buf) { return disk_locked(id, lba, count, (void *)buf, 1); }
