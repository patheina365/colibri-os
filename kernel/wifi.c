/* WiFi: Intel cards (AX200, AX210, AX201 ...) with OpenBSD's iwx driver,
   built as a module (drivers/wifi, loaded with module.c).
   The card is taken only when asked ("wifi scan" / "wifi connect"), never
   at start: a driver problem cannot stop Colibri from starting.
   Stage 1: load Intel's firmware into the card, read its MAC.
   Stage 2: look for networks. Stage 3: join one (WPA2 password); then the
   WiFi becomes the network card for net.c (DHCP, ping, curl, browser). */
#include "kernel.h"
#include "../drivers/wifi/bridge.h"

static const WfModule *wf_mod;
static u8 *wf_stack;
#define WF_STACK_PAGES 64                   /* 256 KB */
static WfCard wf_card;
static int wf_found = -1;                   /* -1 not looked yet, 0 no card, 1 Intel card, 2 other card */
static int wf_ready, wf_failed, wf_in, wf_is_net;
static const char *wf_why;                  /* why it could not start */

/* frames from the WiFi, waiting for net.c */
#define WF_RING 32
static u8 wf_ring[WF_RING][1600];
static u16 wf_ring_len[WF_RING];
static int wf_head, wf_tail;

/* --- What Colibri offers the module (bridge.h) ------------------------------ */
/* what the driver said during the current command (shown in the terminal when it fails) */
static char wf_said[1024];
static int wf_said_n;
static SYSV void wfc_log(const char *line) {
    klog("%s", line);
    while (*line && wf_said_n < (int)sizeof(wf_said) - 2) wf_said[wf_said_n++] = *line++;
    if (wf_said_n && wf_said[wf_said_n - 1] != '\n') wf_said[wf_said_n++] = '\n';
    wf_said[wf_said_n] = 0;
}
static SYSV wfb_u64 wfc_pages_alloc(wfb_u64 count) {
    u64 a = pages_alloc(count);
    if (a) memset((void *)a, 0, count * PAGE_SIZE);
    return a;
}
static SYSV void wfc_pages_free(wfb_u64 a, wfb_u64 count) { pages_free(a, count); }
static SYSV wfb_u32 wfc_pci_read(wfb_u32 bus, wfb_u32 dev, wfb_u32 fn, wfb_u32 off) { return pci_read(bus, dev, fn, off); }
static SYSV void wfc_pci_write(wfb_u32 bus, wfb_u32 dev, wfb_u32 fn, wfb_u32 off, wfb_u32 v) { pci_write(bus, dev, fn, off, v); }
static SYSV void wfc_map(wfb_u64 phys, wfb_u64 size, wfb_u32 mode) { module_map(phys, size, (int)mode); }
static SYSV wfb_u64 wfc_time_ns(void) { return module_time_ns(); }
static SYSV const void *wfc_file(const char *path, wfb_u64 *size) { return module_file(path, (u64 *)size); }
static SYSV void wfc_rx(const void *frame, wfb_u32 len) {
    int next = (wf_head + 1) % WF_RING;
    if (len > sizeof(wf_ring[0]) || next == wf_tail) return;     /* full: dropped */
    memcpy(wf_ring[wf_head], frame, len);
    wf_ring_len[wf_head] = (u16)len;
    wf_head = next;
}
static SYSV wfb_u64 wfc_random(void) { return random_u64(); }
static const WfColibri wf_colibri = {
    WIFIMOD_VERSION, wfc_log, wfc_pages_alloc, wfc_pages_free, wfc_pci_read, wfc_pci_write,
    wfc_map, wfc_time_ns, wfc_file, wfc_rx, wfc_random,
};

/* --- Calling the module (on its own stack, interrupts off, never twice at once) */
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
    u64 f;
    if (wf_in || !wf_mod) return -1;
    f = irq_save();
    wf_in = 1;
    wf_op = op; wf_a = a; wf_b = b; wf_n = n; wf_ret = 0;
    if (module_run(&wf_run, wf_call, wf_stack, WF_STACK_PAGES) < 0) {   /* the driver crashed: switch it off */
        wf_mod = 0;
        wf_ready = 0;
        wf_failed = 1;
        wf_why = wf_run.fault;
        wf_ret = -1;
    }
    wf_in = 0;
    irq_restore(f);
    return wf_ret;
}

/* --- Finding the card ------------------------------------------------------- */
static void wf_find(void) {                      /* from the device manager's list */
    if (wf_found >= 0) return;
    wf_found = 0;
    for (int i = 0; i < hardware_pci_count(); i++) {
        const HwPci *p = hardware_pci(i);
        if ((p->cls >> 8) != 0x0280) continue;          /* network controller, "other" = WiFi */
        wf_card.bus = p->bus; wf_card.dev = p->dev; wf_card.fn = p->fn;
        wf_card.vendor = p->vendor; wf_card.device = p->device;
        wf_card.subsystem = p->subsystem;
        wf_card.revision = p->rev;
        wf_found = wf_card.vendor == 0x8086 ? 1 : 2;
        if (wf_found == 1) return;                       /* an Intel card wins */
    }
}

/* Stage 1: take the card. 0 = ready. A report goes into out. */
static int wf_start(char *out, int max, int *n) {
    void *entry;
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
    if (!wf_mod) {
        const char *err = module_load("/drivers/wifi/wifi.mod", "WiFi", &entry);
        if (!err && !(wf_stack = (u8 *)pages_alloc(WF_STACK_PAGES))) err = "not enough memory for the driver's stack";
        if (!err && !(wf_mod = ((WfModEntry)entry)(&wf_colibri))) err = "the driver module does not fit this Colibri (version)";
        if (err) { wf_failed = 1; wf_why = err; *n = text_add(out, max, *n, "WiFi driver: %s.\n", err); return -1; }
    }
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

/* --- The WiFi as net.c's network card ---------------------------------------- */
static int wfn_send(const void *frame, int len) { return wf_do(7, frame, 0, len) == 1; }
static int wfn_recv(u8 *out) {
    int len;
    if (wf_tail == wf_head) return 0;
    len = wf_ring_len[wf_tail];
    memcpy(out, wf_ring[wf_tail], len);
    wf_tail = (wf_tail + 1) % WF_RING;
    return len;
}
static int wf_connected;
static int wfn_link(void) { return wf_connected; }

/* --- The saved network: joined by itself when Colibri starts ---------------------
   /system/wifi.txt = "name\npassword\n", written after a connection worked
   (like Linux keeps it in a file only the system reads). */
#define WF_SAVED WIFI_FILE
static char wf_pend_name[33], wf_pend_pw[64];       /* the connection being tried: saved once it works */
static int wf_user_off;                             /* switched off in the menu: do not join by itself */

static int wf_saved(char *name, char *pw) {         /* 1 = there is one */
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
static void wf_save(const char *name, const char *pw) {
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

/* often, from net_service(): let the driver work */
void wifi_service(void) {
    static u64 last, last_status;
    static int auto_tried;
    if (!auto_tried && !wf_ready && !wf_in && !wf_failed && ticks > 5000) {      /* join the saved network */
        char name[33], pw[64], tmp[600];
        int n = 0;
        auto_tried = 1;
        if (!wf_user_off && !net_cable_up() && wf_saved(name, pw) && !wf_start(tmp, sizeof(tmp), &n)) {
            klog("WiFi: joining the saved network \"%s\"", name);
            wf_do(4, name, pw, 0);
        }
        memset(pw, 0, sizeof(pw));
    }
    if (!wf_ready || wf_in || ticks == last) return;
    last = ticks;
    wf_do(1, 0, 0, 0);
    if (ticks - last_status >= 250) {
        WfStatus s;
        last_status = ticks;
        wf_do(6, 0, &s, 0);
        wf_connected = s.state == 4;
        if (wf_connected && wf_pend_name[0]) {          /* it worked: remember it */
            wf_save(wf_pend_name, wf_pend_pw);
            memset(wf_pend_pw, 0, sizeof(wf_pend_pw));
            wf_pend_name[0] = 0;
        }
        if (wf_connected && !wf_is_net) {
            wf_is_net = 1;
            net_use_wifi(s.card, s.mac, wfn_send, wfn_recv, wfn_link);
        }
    }
}

/* --- SYS_WIFI ------------------------------------------------------------------ */
static const char *wf_state_name(int s) {
    return s == 1 ? "card ready, not connected" : s == 2 ? "looking for networks" : s == 3 ? "connecting" : s == 4 ? "connected" : "off";
}
static int wf_status_text(char *out, int max) {
    WfStatus s;
    int n = 0;
    if (!wf_ready) {
        wf_find();
        if (wf_found == 0) return text_add(out, max, 0, "No WiFi card found in this PC.\n");
        if (wf_found == 2) return text_add(out, max, 0, "WiFi card %04x:%04x: no driver (only Intel cards).\n", wf_card.vendor, wf_card.device);
        if (wf_failed) return text_add(out, max, 0, "WiFi: the card did not start (%s).\n", wf_why);
        return text_add(out, max, 0, "WiFi: Intel card %04x:%04x, off. \"wifi scan\" switches it on.\n", wf_card.vendor, wf_card.device);
    }
    wf_do(6, 0, &s, 0);
    n = text_add(out, max, n, "WiFi: %s%s%s\n", wf_state_name(s.state), s.ssid[0] ? " -- " : "", s.ssid);
    if (s.state >= 3 && s.ssid[0]) n = text_add(out, max, n, "  signal %d%%\n", s.signal);
    n = text_add(out, max, n, "  card %s, MAC %02x:%02x:%02x:%02x:%02x:%02x\n", s.card, s.mac[0], s.mac[1], s.mac[2], s.mac[3], s.mac[4], s.mac[5]);
    return n;
}
static int wf_list_text(char *out, int max) {
    static WfNetwork list[48];
    int k, n = 0, i, j;
    if (!wf_ready) return text_add(out, max, 0, "The WiFi is off. \"wifi scan\" switches it on.\n");
    k = wf_do(3, 0, list, 48);
    if (k <= 0) return 0;
    for (i = 1; i < k; i++)                                  /* strongest first */
        for (j = i; j > 0 && list[j].signal > list[j - 1].signal; j--) { WfNetwork t = list[j]; list[j] = list[j - 1]; list[j - 1] = t; }
    for (i = 0; i < k; i++)
        n = text_add(out, max, n, "%3d%%  %-32s  %s  channel %d\n", list[i].signal, list[i].ssid,
                     list[i].secure == 0 ? "open    " : list[i].secure == 1 ? "password" : "WPA3/other", list[i].channel);
    return n;
}

static void wf_crash_test(void) { (void)*(volatile u32 *)0x14; }      /* reads address 0x14, like the real crash */

/* (what, buf, max): 0 status, 1 scan (switches the card on), 2 list of networks,
   3 connect (buf in: "name\npassword"), 4 disconnect. Text back in buf. */
int wifi_syscall(int what, char *ubuf, int max) {
    static char text[8192];
    int n = 0;
    text[0] = 0;
    wf_said_n = 0; wf_said[0] = 0;
    if (what == 0) n = wf_status_text(text, sizeof(text));
    else if (what == 1) {
        int was_off = wf_user_off;
        wf_user_off = 0;
        if (!wf_start(text, sizeof(text), &n)) {
            char name[33], pw[64];
            WfStatus st;
            wf_do(6, 0, &st, 0);
            if (st.state < 3 && !net_cable_up() && wf_saved(name, pw) && (was_off || !wf_connected)) {
                /* switched on again: join the known network by itself (the search happens on the way) */
                klog("WiFi: switched on -- joining the saved network \"%s\"", name);
                if (!wf_do(4, name, pw, 0)) n = text_add(text, sizeof(text), n, "Joining \"%s\" ...\n", name);
                else if (wf_do(2, 0, 0, 0)) n = text_add(text, sizeof(text), n, "The card did not start looking.\n");
            } else if (wf_do(2, 0, 0, 0)) n = text_add(text, sizeof(text), n, "The card did not start looking.\n%s%s",
                                                        wf_said[0] ? "The driver said:\n" : "", wf_said);
            memset(pw, 0, sizeof(pw));
        }
    } else if (what == 2) n = wf_list_text(text, sizeof(text));
    else if (what == 3) {
        char in[200], *pw;
        int k = max < (int)sizeof(in) - 1 ? max : (int)sizeof(in) - 1;
        memcpy(in, ubuf, k);
        in[k] = 0;
        for (pw = in; *pw && *pw != '\n'; pw++) {}
        if (*pw) *pw++ = 0;
        if (!in[0]) return -C_EINVAL;
        if (!wf_start(text, sizeof(text), &n)) {
            int r = wf_do(4, in, pw, 0);
            if (!r) {
                int i;
                for (i = 0; in[i] && i < 32; i++) wf_pend_name[i] = in[i];
                wf_pend_name[i] = 0;
                for (i = 0; pw[i] && i < 63; i++) wf_pend_pw[i] = pw[i];
                wf_pend_pw[i] = 0;
                wf_user_off = 0;
            }
            n = text_add(text, sizeof(text), n, r == -2 ? "A WiFi password has 8 to 63 characters.\n" :
                         r ? "Could not start connecting.\n" : "Connecting to \"%s\" ...\n", in);
            if (r && r != -2 && wf_said[0]) n = text_add(text, sizeof(text), n, "The driver said:\n%s", wf_said);
        }
        memset(in, 0, sizeof(in));
    } else if (what == 4) {
        if (wf_ready) wf_do(5, 0, 0, 0);
        wf_user_off = 1;
        n = text_add(text, sizeof(text), n, "WiFi: disconnected.\n");
    } else if (what == 5) {                                  /* test without a card: load the driver, ask it about a made-up card */
        static char report[1024];
        WfCard fake;
        void *entry;
        const char *err = 0;
        if (!wf_mod) {
            err = module_load("/drivers/wifi/wifi.mod", "WiFi", &entry);
            if (!err && !(wf_stack = (u8 *)pages_alloc(WF_STACK_PAGES))) err = "not enough memory";
            if (!err && !(wf_mod = ((WfModEntry)entry)(&wf_colibri))) err = "wrong version";
        }
        if (err) n = text_add(text, sizeof(text), n, "WiFi driver test: %s.\n", err);
        else if (wf_ready) n = text_add(text, sizeof(text), n, "WiFi driver test: the real card is in use.\n");
        else {
            memset(&fake, 0, sizeof(fake));
            fake.vendor = 0x8086; fake.device = 0xFFFF;
            report[0] = 0;
            int r = wf_do(0, &fake, report, sizeof(report));
            n = text_add(text, sizeof(text), n, "WiFi driver test: module loaded and answering (%d):\n%s", r, report);
        }
    } else if (what == 7) {                                  /* status for menus (CWifiStatus) */
        CWifiStatus st;
        char pw[64];
        if (max < (int)sizeof(st)) return -C_EINVAL;
        memset(&st, 0, sizeof(st));
        wf_find();
        st.card = wf_found != 1 ? 0 : wf_failed ? 3 : wf_ready ? 2 : 1;
        if (wf_failed && wf_why) for (int i = 0; wf_why[i] && i < 95; i++) st.why[i] = wf_why[i];
        if (wf_ready) {
            WfStatus s;
            wf_do(6, 0, &s, 0);
            st.state = s.state; st.signal = s.signal;
            memcpy(st.ssid, s.ssid, 33);
        }
        st.off = wf_user_off;
        wf_saved(st.saved, pw);
        memset(pw, 0, sizeof(pw));
        memcpy(ubuf, &st, sizeof(st));
        return sizeof(st);
    } else if (what == 8) {                                  /* networks for menus (CWifiNet[]), strongest first */
        static WfNetwork list[48];
        int k, i, j, cap = max / (int)sizeof(CWifiNet);
        if (!wf_ready) return 0;
        k = wf_do(3, 0, list, 48);
        if (k <= 0) return 0;
        for (i = 1; i < k; i++)
            for (j = i; j > 0 && list[j].signal > list[j - 1].signal; j--) { WfNetwork t = list[j]; list[j] = list[j - 1]; list[j - 1] = t; }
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
    } else if (what == 9) {                                  /* forget the saved network */
        Node *f = node_find(WF_SAVED);
        if (f) node_delete(f);
        n = text_add(text, sizeof(text), n, "WiFi: the saved network is forgotten.\n");
    } else if (what == 10) {                                 /* counters for finding faults */
        static char d[1024];
        d[0] = 0;
        if (!wf_ready) n = text_add(text, sizeof(text), n, "The WiFi is off.\n");
        else { wf_do(8, 0, d, sizeof(d)); n = text_add(text, sizeof(text), n, "%s", d); }
        n = net_debug_text(text, sizeof(text), n);
    } else if (what == 6) {                                  /* test the safety net: a crash on the driver's stack */
        static u8 *test_stack;
        static ModuleRun test;
        if (!test_stack) test_stack = (u8 *)pages_alloc(4);
        if (test_stack && module_run(&test, wf_crash_test, test_stack, 4) < 0)
            n = text_add(text, sizeof(text), n, "Safety net works: caught \"%s\", Colibri keeps running.\n", test.fault);
        else n = text_add(text, sizeof(text), n, "Safety net test: nothing was caught.\n");
    } else return -C_EINVAL;
    if (wf_failed && wf_why == wf_run.fault && what != 6 && what != 0)
        n = text_add(text, sizeof(text), n, "The WiFi driver crashed: %s.\nColibri keeps running. Please take a photo of this. Restart Colibri to try again.\n", wf_run.fault);
    if (n >= max) n = max - 1;
    memcpy(ubuf, text, n);
    ubuf[n] = 0;
    return n;
}
