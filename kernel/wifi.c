/* WiFi: Intel cards (AX200, AX210, AX201 ...) with OpenBSD's iwx driver,
   built as a module (drivers/wifi, loaded with module.c).
   The card is taken only when asked ("wifi scan" / "wifi connect"), never
   at start: a driver problem cannot stop Colibri from starting.
   Stage 1: load Intel's firmware into the card, read its MAC.
   Stage 2: look for networks. Stage 3: join one (WPA2 password); then the
   WiFi becomes the network card for net.c (DHCP, ping, curl, browser).

   The driver works in a worker of its own, like the Nvidia driver (nvidia.c).
   While it waits for the card it checks it over and over (DELAY and tsleep in
   drivers/wifi/glue.c), up to 10 s for one answer. It used to do that holding
   the kernel lock, and every core and the screen stood still (switching the
   WiFi off froze Colibri for a moment). Now ONLY the worker calls the module,
   without the kernel lock and with interrupts on. Everyone else talks to it:
     - a system call hands it a job and comes back until the answer is there
       (wifi_syscall's *wait: the program sleeps, nobody holds the lock)
     - net.c puts frames to send into a ring (wfn_send); the worker sends them
     - the status and the list of networks are copies the worker keeps fresh
   What the worker needs from the kernel (the log, memory, files, the copies
   above) it does between irq_save and irq_restore, a moment each time.
   If the driver waits for the card forever, the shared watchdog (module.c,
   module_hangs) stops the worker after WF_HANG_MS: the WiFi is off then, and
   whoever waited for an answer gets one (wifi_service). */
#include "kernel.h"
#include "../drivers/wifi/bridge.h"

static const WfModule *wf_mod;
static u8 *wf_stack;
#define WF_STACK_PAGES 64                   /* 256 KB */
#define WF_HANG_MS     30000                /* one call without a sign of life (the driver waits 10 s at most per answer) */
static WfCard wf_card;
static int wf_found = -1;                   /* -1 not looked yet, 0 no card, 1 Intel card, 2 other card */
static volatile int wf_ready, wf_failed;    /* (set by the worker) */
static int wf_is_net;
static const char *wf_why;                  /* why it could not start */
static struct Thread *wf_worker;

/* Frames from the WiFi, waiting for net.c: the worker adds, net.c takes.
   One writer and one reader, each moving only its own end of the ring. */
#define WF_RING 512                 /* (32 overflowed at a few MB/s: a lost packet makes the sender slow down) */
static u8 wf_ring[WF_RING][1600];
static u16 wf_ring_len[WF_RING];
static volatile int wf_head, wf_tail;
/* Frames from net.c, waiting to be sent: net.c adds (with the lock), the worker takes */
#define WF_TX 128
static u8 wf_tx[WF_TX][1600];
static u16 wf_tx_len[WF_TX];
static volatile int wf_tx_head, wf_tx_tail;

/* The copies the worker keeps fresh (written and read only with the lock) */
static WfStatus wf_st;
static WfNetwork wf_nets[48];
static int wf_nets_n;
static int wf_connected;

/* --- What Colibri offers the module (bridge.h) ------------------------------
   The module runs in the worker, so these are called without the kernel lock. */
/* what the driver said during the current job (shown in the terminal when it fails) */
static char wf_said[1024];
static int wf_said_n;
static SYSV void wfc_log(const char *line) {
    klog("%s", line);                        /* (takes the lock itself) */
    module_alive();
    while (*line && wf_said_n < (int)sizeof(wf_said) - 2) wf_said[wf_said_n++] = *line++;
    if (wf_said_n && wf_said[wf_said_n - 1] != '\n') wf_said[wf_said_n++] = '\n';
    wf_said[wf_said_n] = 0;
}
static SYSV void wfc_rx(const void *frame, wfb_u32 len) {
    int next = (wf_head + 1) % WF_RING, was_empty = wf_head == wf_tail;
    if (len > sizeof(wf_ring[0]) || next == wf_tail) return;     /* full: dropped */
    memcpy(wf_ring[wf_head], frame, len);
    wf_ring_len[wf_head] = (u16)len;
    __sync_synchronize();                    /* first the frame, then the sign that it is there */
    wf_head = next;
    if (was_empty) kernel_wake();            /* net.c takes it at once, not at its next round */
}
static const WfColibri wf_colibri = {
    WIFIMOD_VERSION, wfc_log, bridge_pages_alloc, bridge_pages_free, bridge_pci_read, bridge_pci_write,
    bridge_map, bridge_time_ns, bridge_file, wfc_rx, bridge_random,
};

/* --- Calling the module (only ever from the worker: one thing at a time) ---- */
static int wf_op, wf_ret, wf_n;
static const void *wf_a;
static void *wf_b;
static void wf_call(void) {
    switch (wf_op) {
    case 0: wf_ret = wf_mod->attach((const WfCard *)wf_a, (char *)wf_b, wf_n); break;
    case 1: wf_mod->poll(); break;
    case 2: wf_ret = wf_mod->scan(); break;
    case 3: wf_ret = wf_mod->networks((WfNetwork *)wf_b, wf_n); break;
    case 4: wf_ret = wf_mod->connect((const char *)wf_a, (const char *)wf_b); break;
    case 5: wf_mod->disconnect(); break;
    case 6: wf_mod->status((WfStatus *)wf_b); break;
    case 7: wf_ret = wf_mod->send(wf_a, (wfb_u32)wf_n); break;
    case 8: wf_ret = wf_mod->debug((char *)wf_b, wf_n); break;
    }
}
static ModuleRun wf_run;
static int wf_do(int op, const void *a, void *b, int n) {
    if (!wf_mod) return -1;
    wf_op = op; wf_a = a; wf_b = b; wf_n = n; wf_ret = 0;
    if (module_run(&wf_run, wf_call, wf_stack, WF_STACK_PAGES) < 0) {   /* the driver crashed: switch it off */
        u64 f = irq_save();
        wf_mod = 0;
        wf_ready = 0;
        wf_failed = 1;
        wf_why = wf_run.fault;
        wf_ret = -1;
        irq_restore(f);
    }
    return wf_ret;
}

/* --- Finding the card ------------------------------------------------------- */
static void wf_find(void) {                      /* from the device manager's list */
    u64 f;
    if (wf_found >= 0) return;
    f = irq_save();
    if (wf_found < 0) {
        wf_found = 0;
        for (int i = 0; i < hardware_pci_count(); i++) {
            const HwPci *p = hardware_pci(i);
            if ((p->cls >> 8) != 0x0280) continue;          /* network controller, "other" = WiFi */
            wf_card.bus = p->bus; wf_card.dev = p->dev; wf_card.fn = p->fn;
            wf_card.vendor = p->vendor; wf_card.device = p->device;
            wf_card.subsystem = p->subsystem;
            wf_card.revision = p->rev;
            wf_found = wf_card.vendor == PCI_VENDOR_INTEL ? 1 : 2;
            if (wf_found == 1) break;                        /* an Intel card wins */
        }
    }
    irq_restore(f);
}

/* (worker) The module from the stick, once */
static const char *wf_load(void) {
    void *entry;
    const char *err;
    if (wf_mod) return 0;
    err = module_load("/drivers/wifi/wifi.mod", "WiFi", &entry);
    if (!err && !wf_stack && !(wf_stack = (u8 *)pages_alloc(WF_STACK_PAGES))) err = "not enough memory for the driver's stack";
    if (!err && !(wf_mod = ((WfModEntry)entry)(&wf_colibri))) err = "the driver module does not fit this Colibri (version)";
    return err;
}

/* (worker) Stage 1: take the card. 0 = ready. A report goes into out. */
static int wf_start(char *out, int max, int *n) {
    const char *err;
    if (wf_ready) return 0;
    if (wf_failed) { *n = text_add(out, max, *n, "The WiFi card did not start (%s). Restart Colibri to try again.\n", wf_why); return -1; }
    wf_find();
    if (wf_found == 0) { *n = text_add(out, max, *n, "No WiFi card found in this PC.\n"); return -1; }
    if (wf_found == 2) {
        *n = text_add(out, max, *n, "WiFi card %04x:%04x found, but Colibri only has a driver for Intel cards.\n", wf_card.vendor, wf_card.device);
        return -1;
    }
    *n = text_add(out, max, *n, "Intel WiFi card %04x:%04x at %02x:%02x.%x -- starting it ...\n",
                  wf_card.vendor, wf_card.device, wf_card.bus, wf_card.dev, wf_card.fn);
    if ((err = wf_load()) != 0) { wf_failed = 1; wf_why = err; *n = text_add(out, max, *n, "WiFi driver: %s.\n", err); return -1; }
    {
        static char report[2048];
        report[0] = 0;
        int r = wf_do(0, &wf_card, report, sizeof(report));
        *n = text_add(out, max, *n, "%s", report);
        if (r) { wf_failed = 1; wf_why = "see the lines above"; return -1; }
    }
    wf_ready = 1;
    klog("WiFi: card ready");
    return 0;
}

/* --- The WiFi as net.c's network card (net.c calls these with the lock) ------ */
static int wfn_send(const void *frame, int len) {          /* 1 = taken: the worker sends it */
    int next = (wf_tx_head + 1) % WF_TX;
    if (!wf_ready || len <= 0 || len > (int)sizeof(wf_tx[0]) || next == wf_tx_tail) return 0;
    memcpy(wf_tx[wf_tx_head], frame, (u64)len);
    wf_tx_len[wf_tx_head] = (u16)len;
    __sync_synchronize();
    wf_tx_head = next;
    worker_wake(wf_worker);
    return 1;
}
static int wfn_recv(u8 *out) {
    int len;
    if (wf_tail == wf_head) return 0;
    len = wf_ring_len[wf_tail];
    memcpy(out, wf_ring[wf_tail], len);
    __sync_synchronize();                    /* copied before the place is given back */
    wf_tail = (wf_tail + 1) % WF_RING;
    return len;
}
static int wfn_link(void) { return wf_connected; }

/* (worker) what net.c handed over, into the card; a frame the card does not take yet waits */
static void wf_send_queued(void) {
    while (wf_tx_tail != wf_tx_head && wf_ready) {
        if (wf_do(7, wf_tx[wf_tx_tail], 0, wf_tx_len[wf_tx_tail]) != 1) return;
        __sync_synchronize();
        wf_tx_tail = (wf_tx_tail + 1) % WF_TX;
    }
}

/* (worker) fresh copies of the status and (list = 1) the networks found */
static void wf_refresh(int list) {
    static WfNetwork found[48];
    WfStatus s;
    int k = -1;
    u64 f;
    if (!wf_ready) return;
    memset(&s, 0, sizeof(s));
    wf_do(6, 0, &s, 0);
    if (list) k = wf_do(3, 0, found, 48);
    f = irq_save();
    wf_st = s;
    if (k >= 0) { wf_nets_n = k > 48 ? 48 : k; memcpy(wf_nets, found, (u64)wf_nets_n * sizeof(found[0])); }
    irq_restore(f);
}

/* --- The saved network: joined by itself when Colibri starts ---------------------
   /system/wifi.txt = "name\npassword\n", written after a connection worked
   (like Linux keeps it in a file only the system reads). */
#define WF_SAVED WIFI_FILE
static char wf_pend_name[33], wf_pend_pw[64];       /* the connection being tried: saved once it works */
static int wf_user_off;                             /* switched off in the menu: do not join by itself */

static int wf_saved(char *name, char *pw) {         /* (with the lock) 1 = there is one */
    Node *f = node_find(WF_SAVED);
    int i = 0, j = 0;
    u64 k = 0;
    name[0] = pw[0] = 0;
    if (!f || f->is_dir || !f->size) return 0;
    while (k < f->size && f->data[k] != '\n' && i < 32) name[i++] = (char)f->data[k++];
    name[i] = 0;
    while (k < f->size && f->data[k] != '\n') k++;
    k++;
    while (k < f->size && f->data[k] != '\n' && j < 63) pw[j++] = (char)f->data[k++];
    pw[j] = 0;
    return name[0] != 0;
}
static void wf_save(const char *name, const char *pw) {   /* (with the lock) */
    char buf[100];
    int n = 0;
    while (*name && n < 33) buf[n++] = *name++;
    buf[n++] = '\n';
    while (*pw && n < 98) buf[n++] = *pw++;
    buf[n++] = '\n';
    node_put(WF_SAVED, buf, n);
    memset(buf, 0, sizeof(buf));
    klog("WiFi: network saved, joined by itself from now on");
}

/* --- Jobs: what a system call asks the worker to do -----------------------------
   One at a time. The call puts it here, wakes the worker and sleeps; it comes
   back every 2 ms (net_wait in process.c) until the answer is there. */
enum { WJ_FREE, WJ_ASKED, WJ_DONE };
#define WJ_AUTO (-1)                                /* (not a call) join the saved network after the start */
static volatile int wj_state;
static int wj_what, wj_pid, wj_n;
static u64 wj_done_at;
static char wj_in[200];                             /* connect: "name\npassword" */
static char wj_text[8192];                          /* the answer */

static void wf_work(void);
static int wf_worker_up(void) {                     /* (with the lock) */
    return wf_worker || (wf_worker = worker_start("WiFi driver", wf_work)) != 0;
}
static void wj_ask(int what) {                      /* (with the lock) */
    wj_what = what;
    wj_pid = current_pid;
    wj_state = WJ_ASKED;
    worker_wake(wf_worker);
}

/* "name\npassword" -> name, password (in place) */
static char *wf_split(char *in) {
    char *pw;
    for (pw = in; *pw && *pw != '\n'; pw++) {}
    if (*pw) *pw++ = 0;
    return pw;
}

/* (worker) job 1: switch the card on and look for networks (or join the saved one) */
static int wf_scan_text(char *text, int size) {
    int n = 0, was_off = wf_user_off;
    wf_user_off = 0;
    if (!wf_start(text, size, &n)) {
        char name[33], pw[64];
        WfStatus st;
        int saved, cable;
        u64 f;
        memset(&st, 0, sizeof(st));
        wf_do(6, 0, &st, 0);
        f = irq_save();
        saved = wf_saved(name, pw);
        cable = net_cable_up();
        irq_restore(f);
        if (st.state < 3 && !cable && saved && (was_off || !wf_connected)) {
            /* switched on again: join the known network by itself (the search happens on the way) */
            klog("WiFi: switched on -- joining the saved network \"%s\"", name);
            if (!wf_do(4, name, pw, 0)) n = text_add(text, size, n, "Joining \"%s\" ...\n", name);
            else if (wf_do(2, 0, 0, 0)) n = text_add(text, size, n, "The card did not start looking.\n");
        } else if (wf_do(2, 0, 0, 0)) n = text_add(text, size, n, "The card did not start looking.\n%s%s",
                                                    wf_said[0] ? "The driver said:\n" : "", wf_said);
        memset(pw, 0, sizeof(pw));
    }
    return n;
}

/* (worker) job 3: connect (wj_in: "name\npassword"). -> text length, -C_EINVAL without a name */
static int wf_connect_text(char *text, int size) {
    char *in = wj_in, *pw = wf_split(in);
    int n = 0;
    if (!in[0]) return -C_EINVAL;
    if (!wf_start(text, size, &n)) {
        int r = wf_do(4, in, pw, 0);
        if (!r) {
            u64 f = irq_save();                         /* (wifi_service reads these) */
            int i;
            for (i = 0; in[i] && i < 32; i++) wf_pend_name[i] = in[i];
            wf_pend_name[i] = 0;
            for (i = 0; pw[i] && i < 63; i++) wf_pend_pw[i] = pw[i];
            wf_pend_pw[i] = 0;
            wf_user_off = 0;
            irq_restore(f);
        }
        n = text_add(text, size, n, r == -2 ? "A WiFi password has 8 to 63 characters.\n" :
                     r ? "Could not start connecting.\n" : "Connecting to \"%s\" ...\n", in);
        if (r && r != -2 && wf_said[0]) n = text_add(text, size, n, "The driver said:\n%s", wf_said);
    }
    return n;
}

/* (worker) job 5: test without a card: load the driver, ask it about a made-up card */
static int wf_driver_test(char *text, int size) {
    static char report[1024];
    WfCard fake;
    const char *err = wf_failed ? wf_why : wf_load();
    int n = 0;
    if (err) n = text_add(text, size, n, "WiFi driver test: %s.\n", err);
    else if (wf_ready) n = text_add(text, size, n, "WiFi driver test: the real card is in use.\n");
    else {
        memset(&fake, 0, sizeof(fake));
        fake.vendor = PCI_VENDOR_INTEL; fake.device = 0xFFFF;
        report[0] = 0;
        int r = wf_do(0, &fake, report, sizeof(report));
        n = text_add(text, size, n, "WiFi driver test: module loaded and answering (%d):\n%s", r, report);
    }
    return n;
}

/* (worker) after the start: join the saved network (wj_in: "name\npassword") */
static void wf_auto_join(void) {
    char tmp[600], *name = wj_in, *pw = wf_split(wj_in);
    int n = 0;
    if (wf_start(tmp, sizeof(tmp), &n)) return;
    klog("WiFi: joining the saved network \"%s\"", name);
    wf_do(4, name, pw, 0);
}

/* (worker) the job in wj_what; the answer into wj_text / wj_n */
static void wf_job_run(void) {
    int what = wj_what, n = 0;
    u64 f;
    wf_said_n = 0; wf_said[0] = 0;
    wj_text[0] = 0;
    if (what == 1) n = wf_scan_text(wj_text, sizeof(wj_text));
    else if (what == 3) n = wf_connect_text(wj_text, sizeof(wj_text));
    else if (what == 4) {
        if (wf_ready) wf_do(5, 0, 0, 0);
        wf_user_off = 1;
        n = text_add(wj_text, sizeof(wj_text), n, "WiFi: disconnected.\n");
    } else if (what == 5) n = wf_driver_test(wj_text, sizeof(wj_text));
    else if (what == 10) {                                   /* counters for finding faults */
        static char d[1024];
        d[0] = 0;
        if (!wf_ready) n = text_add(wj_text, sizeof(wj_text), n, "The WiFi is off.\n");
        else { wf_do(8, 0, d, sizeof(d)); n = text_add(wj_text, sizeof(wj_text), n, "%s", d); }
        f = irq_save();
        n = net_debug_text(wj_text, sizeof(wj_text), n);
        irq_restore(f);
    } else if (what == WJ_AUTO) wf_auto_join();
    memset(wj_in, 0, sizeof(wj_in));                         /* (a password) */
    if (n >= 0 && wf_failed && wf_why == wf_run.fault)
        n = text_add(wj_text, sizeof(wj_text), n, "The WiFi driver crashed: %s.\nColibri keeps running. Please take a photo of this. Restart Colibri to try again.\n", wf_run.fault);
    wf_refresh(1);                                           /* the menus see the new state at once */
    f = irq_save();
    wj_n = n;
    wj_done_at = time_ms();
    wj_state = what == WJ_AUTO ? WJ_FREE : WJ_DONE;
    irq_restore(f);
}

/* --- The worker ----------------------------------------------------------------
   Jobs first; while the card is on, it lets the driver work (poll) every round,
   sends what net.c handed over and keeps the copies fresh (4 times a second). */
static void wf_work(void) {
    u64 next_status = 0, next_list = 0;
    int wf_seen = 0;                                         /* where the ring's head was last time */
    for (;;) {
        u64 f;
        if (wj_state == WJ_ASKED) wf_job_run();
        if (wf_ready) {
            u64 now = time_ms();
            wf_send_queued();
            wf_do(1, 0, 0, 0);
            if (now >= next_status) {
                int list = now >= next_list;
                next_status = now + 250;
                if (list) next_list = now + 1000;
                wf_refresh(list);
            }
        }
        if (wf_ready && wf_head != wf_seen) { wf_seen = wf_head; continue; }   /* frames came: look again at once */
        f = irq_save();                                      /* (checked with the lock: no wake-up gets lost) */
        if (wj_state != WJ_ASKED && wf_tx_tail == wf_tx_head) worker_sleep(wf_ready ? 1 : 0);
        irq_restore(f);
    }
}

/* (with the lock) the driver hung in the card and its worker was stopped: the WiFi is
   off until the next start. The stopped worker never runs again; its module and stack
   are left as they are (it may still point into them), the module is never called again. */
static void wf_hung(void) {
    wf_worker = 0;                                  /* (a new worker answers the next jobs, without the module) */
    wf_mod = 0;
    wf_ready = 0;
    wf_failed = 1;
    wf_why = "the driver got stuck waiting for the card and was stopped";
    wf_st.state = 0;
    wf_nets_n = 0;
    if (wj_state == WJ_ASKED) {                     /* the program waiting for its job gets an answer */
        wj_n = text_add(wj_text, sizeof(wj_text), 0, "WiFi: %s.\nColibri keeps running. Restart Colibri to try again.\n", wf_why);
        wj_done_at = time_ms();
        wj_state = wj_what == WJ_AUTO ? WJ_FREE : WJ_DONE;
    }
    memset(wj_in, 0, sizeof(wj_in));                /* (maybe a password) */
    klog("WiFi: %s", wf_why);
    toast(tr("The WiFi driver got stuck and was stopped. Everything else keeps running."));
}

/* often, from net_service() (with the lock): what follows from the worker's copies */
void wifi_service(void) {
    static int auto_tried;
    if (module_hangs(&wf_run, wf_worker, WF_HANG_MS)) wf_hung();   /* (the shared watchdog, module.c) */
    if (wj_state == WJ_DONE && time_ms() - wj_done_at > 5000) wj_state = WJ_FREE;   /* nobody came for the answer */
    if (!auto_tried && ticks > 5000) {                    /* join the saved network */
        char name[33], pw[64];
        auto_tried = 1;
        wf_find();
        if (wf_found == 1 && !wf_ready && !wf_failed && !wf_user_off && wj_state == WJ_FREE && !net_cable_up()
            && wf_saved(name, pw) && wf_worker_up()) {
            format(wj_in, sizeof(wj_in), "%s\n%s", name, pw);
            wj_ask(WJ_AUTO);
        }
        memset(pw, 0, sizeof(pw));
    }
    wf_connected = wf_ready && wf_st.state == 4;
    if (wf_connected && wf_pend_name[0]) {              /* it worked: remember it */
        wf_save(wf_pend_name, wf_pend_pw);
        memset(wf_pend_pw, 0, sizeof(wf_pend_pw));
        wf_pend_name[0] = 0;
    }
    if (wf_connected && !wf_is_net) {
        wf_is_net = 1;
        net_use_wifi(wf_st.card, wf_st.mac, wfn_send, wfn_recv, wfn_link);
    }
}

/* --- SYS_WIFI (with the lock; the slow parts are jobs for the worker) ------------ */
static const char *wf_state_name(int s) {
    return s == 1 ? "card ready, not connected" : s == 2 ? "looking for networks" : s == 3 ? "connecting" : s == 4 ? "connected" : "off";
}
static int wf_status_text(char *out, int max) {
    const WfStatus *s = &wf_st;
    int n = 0;
    if (!wf_ready) {
        wf_find();
        if (wf_found == 0) return text_add(out, max, 0, "No WiFi card found in this PC.\n");
        if (wf_found == 2) return text_add(out, max, 0, "WiFi card %04x:%04x: no driver (only Intel cards).\n", wf_card.vendor, wf_card.device);
        if (wf_failed) return text_add(out, max, 0, "WiFi: the card did not start (%s).\n", wf_why);
        if (wj_state == WJ_ASKED) return text_add(out, max, 0, "WiFi: Intel card %04x:%04x, starting ...\n", wf_card.vendor, wf_card.device);
        return text_add(out, max, 0, "WiFi: Intel card %04x:%04x, off. \"wifi scan\" switches it on.\n", wf_card.vendor, wf_card.device);
    }
    n = text_add(out, max, n, "WiFi: %s%s%s\n", wf_state_name(s->state), s->ssid[0] ? " -- " : "", s->ssid);
    if (s->state >= 3 && s->ssid[0]) n = text_add(out, max, n, "  signal %d%%\n", s->signal);
    n = text_add(out, max, n, "  card %s, MAC %02x:%02x:%02x:%02x:%02x:%02x\n", s->card, s->mac[0], s->mac[1], s->mac[2], s->mac[3], s->mac[4], s->mac[5]);
    return n;
}
/* the networks found, strongest first (a copy: the worker refreshes the original) */
static int wf_sorted(WfNetwork *list) {
    int i, j, k = wf_nets_n;
    memcpy(list, wf_nets, (u64)k * sizeof(list[0]));
    for (i = 1; i < k; i++)
        for (j = i; j > 0 && list[j].signal > list[j - 1].signal; j--) { WfNetwork t = list[j]; list[j] = list[j - 1]; list[j - 1] = t; }
    return k;
}
static int wf_list_text(char *out, int max) {
    static WfNetwork list[48];
    int k, n = 0, i;
    if (!wf_ready) return text_add(out, max, 0, "The WiFi is off. \"wifi scan\" switches it on.\n");
    k = wf_sorted(list);
    for (i = 0; i < k; i++)
        n = text_add(out, max, n, "%3d%%  %-32s  %s  channel %d\n", list[i].signal, list[i].ssid,
                     list[i].secure == 0 ? "open    " : list[i].secure == 1 ? "password" : "WPA3/other", list[i].channel);
    return n;
}

static void wf_crash_test(void) { (void)*(volatile u32 *)0x14; }      /* reads address 0x14, like the real crash */

/* SYS_WIFI 7: status for menus (CWifiStatus) */
static int wf_menu_status(char *ubuf, int max) {
    CWifiStatus st;
    char pw[64];
    if (max < (int)sizeof(st)) return -C_EINVAL;
    memset(&st, 0, sizeof(st));
    wf_find();
    st.card = wf_found != 1 ? 0 : wf_failed ? 3 : wf_ready ? 2 : 1;
    if (wf_failed && wf_why) for (int i = 0; wf_why[i] && i < 95; i++) st.why[i] = wf_why[i];
    if (wf_ready) {
        st.state = wf_st.state; st.signal = wf_st.signal;
        memcpy(st.ssid, wf_st.ssid, 33);
    }
    st.off = wf_user_off;
    wf_saved(st.saved, pw);
    memset(pw, 0, sizeof(pw));
    memcpy(ubuf, &st, sizeof(st));
    return sizeof(st);
}

/* SYS_WIFI 8: networks for menus (CWifiNet[]), strongest first */
static int wf_menu_networks(char *ubuf, int max) {
    static WfNetwork list[48];
    int k, i, cap = max / (int)sizeof(CWifiNet);
    if (!wf_ready) return 0;
    k = wf_sorted(list);
    if (k > cap) k = cap;
    for (i = 0; i < k; i++) {
        CWifiNet c;
        memset(&c, 0, sizeof(c));
        memcpy(c.ssid, list[i].ssid, 33);
        c.secure = (unsigned char)list[i].secure;
        c.signal = (unsigned char)(list[i].signal < 0 ? 0 : list[i].signal > 100 ? 100 : list[i].signal);
        c.channel = list[i].channel;
        memcpy(ubuf + i * sizeof(CWifiNet), &c, sizeof(c));
    }
    return k;
}

/* SYS_WIFI 6: test the safety net, a crash on the driver's stack. -> text length */
static int wf_safety_test(char *text, int size) {
    static u8 *test_stack;
    static ModuleRun test;
    if (!test_stack) test_stack = (u8 *)pages_alloc(4);
    if (test_stack && module_run(&test, wf_crash_test, test_stack, 4) < 0)
        return text_add(text, size, 0, "Safety net works: caught \"%s\", Colibri keeps running.\n", test.fault);
    return text_add(text, size, 0, "Safety net test: nothing was caught.\n");
}

/* A job for the worker: hand it over, or pick up the answer. *wait = 1: come back in a moment */
static int wf_job(int what, char *ubuf, int max, int *wait) {
    if (wj_state == WJ_DONE && wj_pid == current_pid && wj_what == what) {   /* our answer */
        int n = wj_n;
        wj_state = WJ_FREE;
        if (n < 0) return n;
        if (n >= max) n = max - 1;
        memcpy(ubuf, wj_text, (u64)n);
        ubuf[n] = 0;
        return n;
    }
    *wait = 1;
    if (wj_state != WJ_FREE) return 0;                  /* ours is still running, or someone else's */
    if (!wf_worker_up()) { *wait = 0; return -C_ENOMEM; }
    if (what == 3) {
        int k = max < (int)sizeof(wj_in) - 1 ? max : (int)sizeof(wj_in) - 1;
        memcpy(wj_in, ubuf, (u64)k);
        wj_in[k] = 0;
    }
    wj_ask(what);
    return 0;
}

/* (what, buf, max): 0 status, 1 scan (switches the card on), 2 list of networks,
   3 connect (buf in: "name\npassword"), 4 disconnect. Text back in buf.
   *wait = 1: the worker is still on it -- the call runs again in a moment. */
int wifi_syscall(int what, char *ubuf, int max, int *wait) {
    static char text[8192];
    int n = 0;
    if (what == 1 || what == 3 || what == 4 || what == 5 || what == 10) return wf_job(what, ubuf, max, wait);
    if (what == 7) return wf_menu_status(ubuf, max);
    if (what == 8) return wf_menu_networks(ubuf, max);
    text[0] = 0;
    if (what == 0) n = wf_status_text(text, sizeof(text));
    else if (what == 2) n = wf_list_text(text, sizeof(text));
    else if (what == 9) {                                  /* forget the saved network */
        Node *f = node_find(WF_SAVED);
        if (f) node_delete(f);
        n = text_add(text, sizeof(text), n, "WiFi: the saved network is forgotten.\n");
    } else if (what == 6) n = wf_safety_test(text, sizeof(text));
    else return -C_EINVAL;
    if (wf_failed && wf_why == wf_run.fault && what == 2)
        n = text_add(text, sizeof(text), n, "The WiFi driver crashed: %s.\nColibri keeps running. Please take a photo of this. Restart Colibri to try again.\n", wf_run.fault);
    if (n >= max) n = max - 1;
    memcpy(ubuf, text, n);
    ubuf[n] = 0;
    return n;
}
