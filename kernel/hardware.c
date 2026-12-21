/* Colibri OS -- the device manager.

   The one way to everything that is hardware (except the memory, the
   processor and the graphics card themselves):
     - At start it reads the PCI list ONCE (hardware_start) and hands each part
       to the driver that wants it -- the drivers do not search on their own.
       A new driver = one line in hw_drivers[] below.
     - It knows every part and every USB device, what it is and how its
       driver is doing (Settings > Devices, "hardware" in the terminal).
     - The sensors go through it: temperature and battery now, fans later.
       Programs ask c_sensors(), never the hardware.
     - It runs along in the background: USB devices coming and going, and a
       warning when the processor gets too hot. */

#define HW_MAX 64
static CHwDevice hw[HW_MAX];
static int hw_n, hw_pci_n;
static u64 hw_last_scan;

/* the makers of PCI parts: the only list (the device manager, Setup and the Nvidia driver use it) */
const char *hw_vendor(u32 v) {
    switch (v) {
    case PCI_VENDOR_INTEL: return "Intel";
    case PCI_VENDOR_NVIDIA: return "Nvidia";
    case 0x1002: case 0x1022: return "AMD";
    case 0x10EC: return "Realtek";
    case 0x14E4: return "Broadcom";
    case 0x168C: case 0x1969: return "Qualcomm Atheros";
    case 0x17CB: return "Qualcomm";
    case 0x11AB: return "Marvell";
    case 0x15AD: return "VMware";
    case 0x144D: return "Samsung";
    case 0x15B7: return "WD / SanDisk";
    case 0x1B21: return "ASMedia";
    case 0x1987: return "Phison";
    case 0x126F: return "Silicon Motion";
    case 0x1C5C: return "SK hynix";
    case 0x1E0F: return "Kioxia";
    case 0x14C3: return "MediaTek";
    case 0x1234: case 0x1B36: case 0x1AF4: return "QEMU";
    }
    return "";
}

static void hw_add(int kind, int state, u32 vendor, u32 device, const char *where, const char *name, const char *driver) {
    CHwDevice *d;
    if (hw_n >= HW_MAX) return;
    d = &hw[hw_n++];
    memset(d, 0, sizeof(*d));
    d->kind = kind; d->state = state;
    d->vendor = (int)vendor; d->device = (int)device;
    format(d->where, sizeof(d->where), "%s", where);
    format(d->name, sizeof(d->name), "%s", name);
    format(d->driver, sizeof(d->driver), "%s", driver);
}

/* --- The PCI list and the drivers ---------------------------------------------- */
#define HW_PCI_MAX 96
static HwPci hw_pcis[HW_PCI_MAX];
static int hw_pci_total;

int hardware_pci_count(void) { return hw_pci_total; }
const HwPci *hardware_pci(int i) { return i >= 0 && i < hw_pci_total ? &hw_pcis[i] : 0; }

static int hw_pci_add(int bus, int dev, int fn, u32 id, void *arg) {
    u32 cls = pci_read(bus, dev, fn, PCI_CLASS);
    HwPci *p;
    (void)arg;
    if (hw_pci_total >= HW_PCI_MAX) return 1;
    p = &hw_pcis[hw_pci_total++];
    p->bus = (u8)bus; p->dev = (u8)dev; p->fn = (u8)fn;
    p->vendor = (u16)(id & 0xFFFF); p->device = (u16)(id >> 16);
    p->cls = cls >> 8; p->rev = (u8)cls;
    p->subsystem = pci_read(bus, dev, fn, PCI_SUBSYSTEM);
    p->driver = -1; p->started = 0;
    return 0;
}
static void hw_pci_read_all(void) {
    hw_pci_total = 0;
    pci_scan(hw_pci_add, 0);
}

/* Each driver: which parts it wants, and how to start one at boot
   (start = 0: it starts later by itself, e.g. the WiFi when switched on).
   start returns 1 = running, 0 = not used, -1 = failed. */
typedef struct {
    const char *name;
    int (*wants)(const HwPci *p);
    int (*start)(const HwPci *p);
} HwDriver;

static int want_xhci(const HwPci *p) { return p->cls == 0x0C0330; }
static int start_xhci(const HwPci *p) { usb_add_controller(p); return 1; }
static int want_e1000(const HwPci *p) { return (p->cls >> 8) == 0x0200 && p->vendor == PCI_VENDOR_INTEL && e1000_supported(p->device); }
static int start_e1000(const HwPci *p) {
    if (have_nic) return 0;                         /* one cable card is enough */
    have_nic = e1000_start(p->bus, p->dev, p->fn, p->device);
    return have_nic ? 1 : -1;
}
static int want_rtl(const HwPci *p) { return (p->cls >> 8) == 0x0200 && p->vendor == 0x10EC && rtl_supported(p->device); }
static int start_rtl(const HwPci *p) {
    if (have_nic) return 0;
    have_nic = rtl_start(p->bus, p->dev, p->fn, p->device);
    return have_nic ? 1 : -1;
}
static int want_iwx(const HwPci *p) { return (p->cls >> 8) == 0x0280 && p->vendor == PCI_VENDOR_INTEL; }
static int want_nvme(const HwPci *p) { return p->cls == 0x010802; }
static int start_nvme(const HwPci *p) { return nvme_start(p->bus, p->dev, p->fn); }
static int want_ahci(const HwPci *p) { return p->cls == 0x010601; }
static int start_ahci(const HwPci *p) { return ahci_start(p->bus, p->dev, p->fn); }
static int want_hda(const HwPci *p) { return p->cls == 0x040300; }
static int start_hda(const HwPci *p) { return hda_add(p->bus, p->dev, p->fn, p->vendor, p->device); }

static const HwDriver hw_drivers[] = {
    {"Colibri USB (xHCI)", want_xhci, start_xhci},
    {"Colibri Intel Ethernet", want_e1000, start_e1000},
    {"Colibri Realtek Ethernet", want_rtl, start_rtl},
    {"Intel WiFi (from OpenBSD)", want_iwx, 0},
    {"Colibri NVMe", want_nvme, start_nvme},
    {"Colibri SATA", want_ahci, start_ahci},
    {"Colibri HD Audio", want_hda, start_hda},
};
#define HW_DRIVERS ((int)(sizeof(hw_drivers) / sizeof(hw_drivers[0])))

void hardware_start(void) {
    int running = 0;
    hw_pci_read_all();
    for (int i = 0; i < hw_pci_total; i++) {
        HwPci *p = &hw_pcis[i];
        if ((p->cls >> 16) == 0x02)
            klog("Network card %04x:%04x (%s)", p->vendor, p->device, ((p->cls >> 8) & 255) == 0 ? "cable" : "wireless/other");
        for (int d = 0; d < HW_DRIVERS; d++)
            if (hw_drivers[d].wants(p)) {
                p->driver = (i8)d;
                if (hw_drivers[d].start) p->started = (i8)hw_drivers[d].start(p);
                if (p->started > 0) running++;
                break;
            }
        if (p->driver < 0 && (p->cls >> 8) == 0x0200)
            klog("Net: no driver yet for network card %04x:%04x", p->vendor, p->device);
    }
    klog("Devices: %d parts in the PC, %d drivers started", hw_pci_total, running);
    brightness_find();
}

/* the network cards (for the setup to show): pairs (vendor | device << 16, class) */
int net_devices(u32 *out, int max) {
    int n = 0;
    for (int i = 0; i < hw_pci_total && n < max; i++)
        if ((hw_pcis[i].cls >> 16) == 0x02) {
            out[2 * n] = hw_pcis[i].vendor | (u32)hw_pcis[i].device << 16;
            out[2 * n + 1] = hw_pcis[i].cls;
            n++;
        }
    return n;
}

/* one PCI part: what is it, and who drives it? */
static void hw_pci(const HwPci *p) {
    int bus = p->bus, dev = p->dev, fn = p->fn;
    u32 v = p->vendor, did = p->device, cls = p->cls;
    int base = (int)(cls >> 16), sub = (int)((cls >> 8) & 0xFF), pif = (int)(cls & 0xFF);
    const char *vn = hw_vendor(v);
    char where[16], name[64];
    int kind = C_HW_OTHER, state = C_HW_NO_DRIVER;
    const char *what = "device", *driver = "no driver yet";
    format(where, sizeof(where), "PCI %02x:%02x.%x", bus, dev, fn);

    if (base == 0x03) {                                      /* graphics */
        int shows = 0;
        kind = C_HW_DISPLAY; what = "graphics";
        for (int i = 0; i < gpu_n; i++)
            if ((int)gpus[i].bus == bus && (int)gpus[i].dev == dev && (int)gpus[i].fn == fn && gpu_shows_screen(&gpus[i])) shows = 1;
        if (v == PCI_VENDOR_NVIDIA) { state = C_HW_PARTLY; driver = shows ? "picture from the firmware; Nvidia driver: stage 1" : "Nvidia driver: stage 1 (no picture yet)"; }
        else if (shows) { state = C_HW_PARTLY; driver = "picture from the firmware (no graphics driver)"; }
    } else if (base == 0x02 && sub == 0x80) {               /* WiFi */
        kind = C_HW_WIFI; what = "WiFi card";
        if (v == PCI_VENDOR_INTEL) {
            state = wf_ready ? C_HW_WORKS : wf_failed ? C_HW_PROBLEM : C_HW_READY;
            driver = wf_ready ? "Intel WiFi (from OpenBSD), running" : wf_failed ? "Intel WiFi (from OpenBSD): did not start" : "Intel WiFi (from OpenBSD), starts when WiFi is switched on";
        }
    } else if (base == 0x02) {                               /* cable */
        kind = C_HW_NETWORK; what = "network card (cable)";
        if (p->driver >= 0) {
            state = p->started > 0 ? C_HW_WORKS : p->started < 0 ? C_HW_PROBLEM : C_HW_READY;
            driver = p->started > 0 ? hw_drivers[p->driver].name : p->started < 0 ? "did not start" : "not used (one cable card is enough)";
        }
    } else if (base == 0x0C && sub == 0x03) {                /* USB */
        kind = C_HW_USB; what = pif == 0x30 ? "USB 3 controller" : pif == 0x20 ? "USB 2 controller" : pif == 0x40 ? "USB 4 controller" : "old USB controller";
        if (pif == 0x30) { state = p->started > 0 ? C_HW_WORKS : C_HW_PROBLEM; driver = p->started > 0 ? hw_drivers[p->driver].name : "Colibri USB: too many controllers"; }
        else if (pif == 0x20 || pif == 0x10 || pif == 0x00) { state = C_HW_NOT_NEEDED; driver = "not needed (the USB 3 controller does it)"; }
    } else if (base == 0x01) {                               /* disks */
        kind = C_HW_STORAGE;
        what = sub == 0x08 ? "SSD (NVMe)" : sub == 0x06 ? "disk controller (SATA)" : "disk controller";
        if (p->driver >= 0) {
            state = p->started > 0 ? C_HW_WORKS : C_HW_PROBLEM;
            driver = p->started > 0 ? hw_drivers[p->driver].name : "did not start (see the log)";
        } else driver = "no driver yet";
    } else if (base == 0x04) {                               /* sound */
        kind = C_HW_SOUND; what = sub == 0x03 ? "sound (HD Audio)" : "sound";
        if (sub == 0x03) { int s = hda_state(bus, dev, fn, &driver); if (s >= 0) state = s; }
    } else if (base == 0x0D) {
        kind = C_HW_BLUETOOTH; what = "Bluetooth";
    } else if (base == 0x0C && sub == 0x0A) {
        kind = C_HW_USB; what = "Thunderbolt";
    } else if (base == 0x06 || base == 0x08 || base == 0x05 || base == 0x07 || base == 0x10 || base == 0x11 || (base == 0x0C && sub != 0x03)) {
        kind = C_HW_SYSTEM; state = C_HW_NOT_NEEDED; driver = "part of the mainboard -- needs no driver";
        what = base == 0x06 ? "bridge" : base == 0x05 ? "memory controller" : base == 0x0C ? "system bus" : "system part";
    } else if (base == 0x12) {
        what = "AI accelerator";
    }
    format(name, sizeof(name), "%s%s%s", vn, *vn ? " " : "", what);
    if (!*vn) format(name, sizeof(name), "%s (%04x:%04x)", what, v, did);
    hw_add(kind, state, v, did, where, name, driver);
    if (hw_n && hw[hw_n - 1].vendor == (int)v) format(hw[hw_n - 1].maker, sizeof(hw[0].maker), "%s", vn);
}

static const char *hw_usb_class(int c) {
    switch (c) {
    case 0x01: return "USB sound";
    case 0x02: case 0x0A: return "USB network adapter";
    case 0x03: return "USB input device";
    case 0x06: return "USB camera (photos)";
    case 0x07: return "USB printer";
    case 0x08: return "USB storage";
    case 0x0B: return "USB card reader";
    case 0x0E: return "USB webcam";
    case 0xE0: return "Bluetooth";
    case 0xEF: case 0xFF: return "USB device";
    }
    return "USB device";
}

static void hw_usb(void) {
    for (int i = 0; i < MAX_DEV; i++) {
        UsbDev *d = &devs[i];
        char where[16], name[64];
        int kind = C_HW_OTHER, state = C_HW_NO_DRIVER;
        const char *driver = "no driver yet";
        if (!d->used) continue;
        format(where, sizeof(where), "USB %d%s", d->root_port, d->parent >= 0 ? "+" : "");
        if (d->audio.ready) {
            hw_add(C_HW_SOUND, C_HW_WORKS, d->vid, d->pid, where, d->audio.name, "Colibri USB Audio");
            if (!d->kind) continue;
        }
        switch (d->kind) {
        case DEV_KEYBOARD: case DEV_MOUSE:
            kind = C_HW_INPUT;
            format(name, sizeof(name), "%s (%04x:%04x)", d->kind == DEV_KEYBOARD ? (d->parts > 1 ? "Keyboard / mouse" : "Keyboard") : "Mouse", d->vid, d->pid);
            state = d->blocked ? C_HW_BLOCKED : d->trusted ? C_HW_WORKS : C_HW_READY;
            driver = d->blocked ? "blocked (did not show the code)" : d->trusted ? "Colibri keyboard and mouse" : "waits for the code check";
            break;
        case DEV_DISK:
            kind = C_HW_STORAGE; state = d->dead ? C_HW_PROBLEM : C_HW_WORKS;
            format(name, sizeof(name), "USB stick (%04x:%04x)", d->vid, d->pid);
            driver = d->dead ? "does not answer" : "Colibri USB stick";
            break;
        case DEV_HUB:
            kind = C_HW_USB; state = C_HW_WORKS;
            format(name, sizeof(name), "USB hub (%04x:%04x)", d->vid, d->pid);
            driver = "Colibri USB hub";
            break;
        default:
            kind = d->icls == 0xE0 ? C_HW_BLUETOOTH : d->icls == 0x0E ? C_HW_CAMERA : d->icls == 0x01 ? C_HW_SOUND
                 : (d->icls == 0x02 || d->icls == 0x0A) ? C_HW_NETWORK : C_HW_OTHER;
            format(name, sizeof(name), "%s (%04x:%04x)", hw_usb_class(d->icls), d->vid, d->pid);
        }
        hw_add(kind, state, d->vid, d->pid, where, name, driver);
    }
}

static void hw_scan(void) {
    hw_n = 0;
    if (!gpu_n) gpus_find();
    for (int i = 0; i < hw_pci_total; i++) hw_pci(&hw_pcis[i]);
    hw_pci_n = hw_n;
    hw_usb();
    hw_last_scan = time_ms();
}

int hardware_list(CHwDevice *out, int max) {
    if (!hw_n || time_ms() - hw_last_scan > 1000) hw_scan();
    if (max > hw_n) max = hw_n;
    memcpy(out, hw, sizeof(CHwDevice) * max);
    return max;
}

/* --- Sensors --------------------------------------------------------------------
   Everyone asks here (c_sensors), never the hardware. Today: the processor's
   temperature (AMD Ryzen from Zen 1 on, Intel Core from 2008 on) and the battery
   (power.c). Fans come later through the same list. */
static int hw_cpu_kind;                 /* 0 = not checked yet, 1 = AMD Zen, 2 = Intel, -1 = no sensor */
static int hw_intel_tjmax, hw_intel_pkg;
static char hw_cpu_name[48];

static void hw_cpu_check(void) {
    u32 a, b, c, d, r[12];
    char vend[13];
    if (hw_cpu_kind) return;
    hw_cpu_kind = -1;
    cpuid(0, &a, &b, &c, &d);
    memcpy(vend, &b, 4); memcpy(vend + 4, &d, 4); memcpy(vend + 8, &c, 4); vend[12] = 0;
    {
        u32 top = a, ea, eb, ec, ed;
        cpuid(0x80000000, &ea, &eb, &ec, &ed);
        if (ea >= 0x80000004) {
            const char *n;
            for (int k = 0; k < 3; k++) cpuid(0x80000002 + k, &r[4 * k], &r[4 * k + 1], &r[4 * k + 2], &r[4 * k + 3]);
            n = (const char *)r;
            while (*n == ' ') n++;
            format(hw_cpu_name, sizeof(hw_cpu_name), "%s", n);
            for (int k = (int)strlen(hw_cpu_name) - 1; k >= 0 && hw_cpu_name[k] == ' '; k--) hw_cpu_name[k] = 0;
        }
        if (!memcmp(vend, "AuthenticAMD", 12)) {
            u32 fam;
            cpuid(1, &a, &b, &c, &d);
            fam = (a >> 8) & 0xF;
            if (fam == 0xF) fam += (a >> 20) & 0xFF;
            if (fam >= 0x17 && (pci_read(0, 0, 0, 0) & 0xFFFF) == 0x1022) hw_cpu_kind = 1;   /* Zen: the root complex has it */
        } else if (!memcmp(vend, "GenuineIntel", 12) && top >= 6) {
            u32 model, fam;
            cpuid(1, &a, &b, &c, &d);
            fam = (a >> 8) & 0xF;
            model = ((a >> 4) & 0xF) | ((a >> 12) & 0xF0);
            cpuid(6, &ea, &eb, &ec, &ed);
            if ((ea & 1) && fam == 6 && model >= 0x1A) {        /* digital thermal sensor, Core i from 2008 on */
                hw_intel_pkg = (ea >> 6) & 1;
                hw_intel_tjmax = (int)((rdmsr(0x1A2) >> 16) & 0xFF);
                if (hw_intel_tjmax < 60 || hw_intel_tjmax > 130) hw_intel_tjmax = 100;
                hw_cpu_kind = 2;
            }
        }
    }
    klog(hw_cpu_kind > 0 ? "Sensors: processor temperature (%s)" : "Sensors: no temperature sensor known for this processor (%s)",
         hw_cpu_name[0] ? hw_cpu_name : vend);
}

/* the processor's temperature in 1/10 degrees, and from where it is too hot; 0 = none */
static int hw_cpu_temp(int *value, int *hot) {
    hw_cpu_check();
    if (hw_cpu_kind == 1) {                 /* AMD: "Tctl" in the system management network (SMN) */
        u64 f = irq_save();
        u32 v;
        int t;
        pci_write(0, 0, 0, 0x60, 0x00059800);
        v = pci_read(0, 0, 0, 0x64);
        irq_restore(f);
        t = (int)((v >> 21) & 0x7FF) * 5 / 4;               /* steps of 1/8 degree -> 1/10 */
        if (v & (1u << 19)) t -= 490;                       /* this range starts at -49 degrees */
        if (t <= 0 || t > 1500) return 0;
        *value = t; *hot = 950;                             /* Ryzen: 95 degrees is its limit (and normal under full load) */
        return 1;
    }
    if (hw_cpu_kind == 2) {                 /* Intel: degrees below the limit (TjMax) */
        u64 v = rdmsr(hw_intel_pkg ? 0x1B1 : 0x19C);
        if (!(v & (1ull << 31)) && !hw_intel_pkg) return 0;
        *value = (hw_intel_tjmax - (int)((v >> 16) & 0x7F)) * 10;
        *hot = hw_intel_tjmax * 10;
        return *value > 0;
    }
    return 0;
}

int hardware_sensors(CHwSensor *out, int max) {
    int n = 0, v, hot;
    if (max > 0 && hw_cpu_temp(&v, &hot)) {
        memset(&out[n], 0, sizeof(out[n]));
        out[n].kind = C_SENSOR_TEMP; out[n].value = v; out[n].hot = hot;
        format(out[n].name, sizeof(out[n].name), "Processor");
        format(out[n].device, sizeof(out[n].device), "%s", hw_cpu_name[0] ? hw_cpu_name : "processor");
        n++;
    }
    {
        CBattery b;
        battery_get(&b);
        if (n < max && b.percent >= 0 && b.state >= C_BATTERY_DISCHARGING && b.state <= C_BATTERY_IDLE) {     /* (there is one, and it answers) */
            memset(&out[n], 0, sizeof(out[n]));
            out[n].kind = C_SENSOR_BATTERY; out[n].value = b.percent;
            format(out[n].name, sizeof(out[n].name), "Battery");
            format(out[n].device, sizeof(out[n].device), "%s", b.name);
            n++;
        }
    }
    return n;
}

/* too hot: say so (at most every 10 minutes) */
static void hw_heat_check(void) {
    static u64 next_check, warned_at;
    int v, hot;
    u64 now = time_ms();
    char t[80];
    if (now < next_check) return;
    next_check = now + 5000;
    if (!hw_cpu_temp(&v, &hot) || v < hot + 20) return;      /* 2 degrees over its limit */
    if (warned_at && now - warned_at < 10 * 60 * 1000) return;
    warned_at = now;
    format(t, sizeof(t), tr("The processor is very hot (%d degrees) -- check the fan"), v / 10);
    klog("Sensors: %s", t);
    toast(t);
}

/* --- the background part: notice USB devices coming and going ------------------- */
static struct { int used; u16 vid, pid; int kind; char name[48]; } hw_seen[MAX_DEV];
static int hw_watching;
static u64 hw_next;

void hardware_service(void) {
    u64 now = time_ms();
    char t[96];
    power_service();
    brightness_service();
    sound_service();
    if (now < hw_next) return;
    hw_next = now + 700;
    hw_heat_check();
    if (!hw_watching) {                       /* at start: just remember what is there */
        if (now < 8000) { for (int i = 0; i < MAX_DEV; i++) { hw_seen[i].used = devs[i].used; hw_seen[i].vid = devs[i].vid; hw_seen[i].pid = devs[i].pid; } return; }
        hw_scan();
        {
            int works = 0, none = 0;
            for (int i = 0; i < hw_n; i++) { if (hw[i].state == C_HW_WORKS) works++; if (hw[i].state == C_HW_NO_DRIVER) none++; }
            klog("Devices: %d found (%d in the PC, %d on USB), %d running, %d without a driver yet", hw_n, hw_pci_n, hw_n - hw_pci_n, works, none);
        }
        hw_watching = 1;
    }
    for (int i = 0; i < MAX_DEV; i++) {
        UsbDev *d = &devs[i];
        int now_there = d->used && d->name[0];
        if (now_there && (!hw_seen[i].used || hw_seen[i].vid != d->vid || hw_seen[i].pid != d->pid)) {
            hw_seen[i].used = 1; hw_seen[i].vid = d->vid; hw_seen[i].pid = d->pid; hw_seen[i].kind = d->kind;
            hw_scan();
            for (int k = hw_pci_n; k < hw_n; k++)
                if (hw[k].vendor == d->vid && hw[k].device == d->pid) {
                    format(hw_seen[i].name, sizeof(hw_seen[i].name), "%s", hw[k].name);
                    if ((d->kind == DEV_KEYBOARD || d->kind == DEV_MOUSE) && !d->trusted) break;   /* the code check says it */
                    format(t, sizeof(t), tr(hw[k].state == C_HW_NO_DRIVER ? "%s is plugged in, but Colibri cannot use it yet." : "%s is plugged in."), hw[k].name);
                    klog("Devices: %s", t);
                    toast(t);
                    break;
                }
        } else if (!d->used && hw_seen[i].used) {
            hw_seen[i].used = 0;
            hw_scan();
            if (hw_seen[i].name[0]) {
                format(t, sizeof(t), tr("%s was unplugged."), hw_seen[i].name);
                klog("Devices: %s", t);
                toast(t);
            }
            hw_seen[i].name[0] = 0;
        }
    }
}
