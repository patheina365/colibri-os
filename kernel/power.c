/* Colibri OS -- battery, mains plug and power button.

   How a laptop tells its battery differs from maker to maker. Each one leaves
   little programs for it in memory (ACPI, "AML"); the driver module drivers/acpi
   runs them. The module works in a worker of its own (like the Nvidia driver):
   slow chips do not hold up the screen, a crash is caught (module.c), and if it
   hangs, the watchdog below stops it.

   It is only started when the PC's tables speak of a battery at all: a desktop PC
   never runs any of this. If a PC stood still twice in a row while the module was
   starting, it is left out from then on ("system.battery_tries"). */
#include "kernel.h"
#include "../drivers/acpi/bridge.h"

#define PW_STACK_PAGES 64                   /* 256 KB */
#define PW_HANG_MS     60000                /* so long in the module without coming back: it hangs */
#define PW_READ_MS     15000                /* how often the battery is read when nothing is reported */
#define PW_TRIES       "system.battery_tries"

static const AcModule *pw_mod;
static struct Thread *pw_worker;
static u8 *pw_stack;
static ModuleRun pw_run;
static volatile int pw_inside;              /* the worker is in the module (the watchdog counts) */
static volatile u64 pw_since;
static volatile int pw_started;             /* the module is running */
static volatile int pw_events;              /* AC_... bits for the kernel loop */
static volatile int pw_light_want = -1;     /* brightness to set, -1 = nothing */
static volatile int pw_light_is = -2;       /* -2 not looked yet, -1 none, else percent */
static CBattery pw_battery;                 /* the last reading; state C_BATTERY_NONE = no battery */

static void pw_fail(const char *why) {
    u64 f = irq_save();
    pw_started = 0;
    memset(&pw_battery, 0, sizeof(pw_battery));
    pw_battery.state = C_BATTERY_FAILED;
    pw_battery.percent = pw_battery.minutes = pw_battery.mains = pw_battery.milliwatts = pw_battery.health = -1;
    format(pw_battery.why, sizeof(pw_battery.why), "%s", why);
    pw_light_is = -1;
    irq_restore(f);
    klog("Battery: %s", why);
}

/* --- What Colibri offers the module ---------------------------------------------
   The same helpers as for the Nvidia module's worker (nvidia.c); each takes the
   kernel lock for as long as it needs the kernel. */
static SYSV void pwc_log(const char *line) {
    u64 f = irq_save();
    klog("%s", line);
    irq_restore(f);
}
static SYSV void pwc_sleep(acb_u64 ms) { worker_sleep(ms); }
static AcColibri pw_colibri = {
    ACPIMOD_VERSION, 0, pwc_log, nvc_pages_alloc, nvc_pages_free, nvc_pci_read, nvc_pci_write, nvc_map, nvc_time_ns, pwc_sleep,
};

/* --- The worker ------------------------------------------------------------------- */
static int pw_ret, pw_arg;
static AcBattery pw_read;
static void pw_call_start(void) { pw_ret = pw_mod->start(); }
static void pw_call_work(void) { pw_ret = pw_mod->work(); }
static void pw_call_battery(void) { pw_mod->battery(&pw_read); }
static void pw_call_light(void) { pw_ret = pw_mod->light(pw_arg); }
static int pw_call(void (*fn)(void)) {      /* 0 = fine, -1 = it crashed: never again */
    int r;
    pw_since = time_ms();
    pw_inside = 1;
    r = module_run(&pw_run, fn, pw_stack, PW_STACK_PAGES);
    pw_inside = 0;
    if (r < 0) { klog("Battery: %s", pw_run.fault); pw_fail("The battery driver crashed. Colibri goes on without it."); }
    return r;
}

static const char *pw_load(void) {
    void *entry;
    const char *err = module_load("/drivers/acpi/acpi.mod", "ACPI", &entry);
    if (err) return err;
    if (!(pw_stack = (u8 *)pages_alloc(PW_STACK_PAGES))) return "not enough memory for the driver's stack";
    pw_colibri.rsdp = acpi_rsdp;
    pw_mod = ((AcModEntry)entry)(&pw_colibri);
    return pw_mod ? 0 : "the driver module does not fit this Colibri (version)";
}

static void pw_take(void) {                 /* the module's answer -> what programs see */
    u64 f = irq_save();
    CBattery *b = &pw_battery;
    memset(b, 0, sizeof(*b));
    b->state = pw_read.count ? pw_read.state : C_BATTERY_NONE;
    b->percent = pw_read.percent; b->minutes = pw_read.minutes; b->mains = pw_read.mains;
    b->milliwatts = pw_read.milliwatts; b->health = pw_read.health; b->count = pw_read.count;
    format(b->name, sizeof(b->name), "%s", pw_read.name);
    if (b->state == C_BATTERY_FAILED) format(b->why, sizeof(b->why), "The chip that looks after the battery does not answer.");
    irq_restore(f);
}

static void pw_work(void) {
    const char *err = pw_load();
    u64 next = 0;
    if (err) pw_fail(err);
    else if (pw_call(pw_call_start) == 0 && pw_ret) pw_fail("This PC's description of its battery could not be used.");
    else if (pw_mod && pw_battery.state != C_BATTERY_FAILED) {
        pw_arg = -1;
        if (pw_call(pw_call_light) == 0) { pw_started = 1; pw_light_is = pw_ret; }
    }
    while (pw_started) {
        if (pw_call(pw_call_work) < 0) break;
        if (pw_ret) { u64 f = irq_save(); pw_events |= pw_ret; irq_restore(f); }
        if ((pw_ret & AC_BATTERY) || time_ms() >= next) {
            next = time_ms() + PW_READ_MS;
            if (pw_call(pw_call_battery) < 0) break;
            pw_take();
        }
        if (pw_light_want >= 0) {
            pw_arg = pw_light_want;
            pw_light_want = -1;
            if (pw_call(pw_call_light) < 0) break;
            pw_light_is = pw_ret;
        }
        worker_sleep(100);                  /* keys and plugs are asked for ten times a second */
    }
    for (;;) worker_sleep(0);
}

/* --- For the rest of Colibri --------------------------------------------------------- */
void battery_get(CBattery *out) {
    u64 f = irq_save();
    *out = pw_battery;
    irq_restore(f);
}
void battery_retry(void) { prefs_set_int(PW_TRIES, C_PREF_INT, 0); }    /* from the next start on */
int power_light(int percent) {
    if (!pw_started || pw_light_is < 0) return 0;
    pw_light_want = percent;
    worker_wake(pw_worker);
    return 1;
}

static void pw_low_check(void) {            /* at 10 and at 5 percent: say so, once each time */
    static int told = 101;
    const CBattery *b = &pw_battery;
    char t[100];
    int at;
    if (b->state != C_BATTERY_DISCHARGING || b->percent < 0) { if (b->state && b->state < C_BATTERY_WAIT) told = 101; return; }
    at = b->percent <= C_BATTERY_LOW / 2 ? C_BATTERY_LOW / 2 : b->percent <= C_BATTERY_LOW ? C_BATTERY_LOW : 101;
    if (at >= told) return;
    told = at;
    format(t, sizeof(t), at == C_BATTERY_LOW ? "The battery is at %d%%. Plug in the charger soon." :
           "The battery is almost empty (%d%%). Save your work and plug in the charger.", b->percent);
    klog("Battery: %d %% left", b->percent);
    toast(t);
}

void power_service(void) {                  /* kernel loop */
    static int looked, light_told, saved_ok;
    int ev;
    u64 f;
    if (!looked && ticks > 3000) {
        int tries;
        looked = 1;
        if (!acpi_has_battery()) { klog("Battery: this PC has none"); return; }
        tries = (int)prefs_get_int(PW_TRIES, 0);
        if (tries >= 2) { pw_fail("The battery driver stopped this PC twice at the start, so it stays off."); return; }
        prefs_set_int(PW_TRIES, C_PREF_INT, tries + 1);     /* on the stick BEFORE it starts */
        fat_flush();
        pw_battery.state = C_BATTERY_WAIT;
        pw_battery.percent = pw_battery.minutes = pw_battery.mains = pw_battery.milliwatts = pw_battery.health = -1;
        if (!(pw_worker = worker_start("Battery", pw_work))) pw_fail("Not enough room for the battery driver.");
        return;
    }
    if (!pw_worker) return;
    if (pw_inside && time_ms() - pw_since > PW_HANG_MS) {
        worker_stop(pw_worker);
        pw_worker = 0;
        pw_inside = 0;
        pw_fail("The battery driver got stuck and was stopped.");
    }
    if (!saved_ok && (pw_started || pw_battery.state == C_BATTERY_FAILED)) {    /* it came through: the PC did not stop */
        saved_ok = 1;
        prefs_set_int(PW_TRIES, C_PREF_INT, 0);
    }
    if ((pw_light_is >= 0) != light_told) {                 /* only when it appears or stops working, not at each step */
        light_told = pw_light_is >= 0;
        brightness_acpi(light_told ? pw_light_is : -1);
    }
    if (!pw_events) { pw_low_check(); return; }
    f = irq_save();
    ev = pw_events;
    pw_events = 0;
    irq_restore(f);
    if (ev & AC_BRIGHTER) brightness_key(1, 0);
    if (ev & AC_DARKER) brightness_key(-1, 0);
    if (ev & AC_POWER_BUTTON) {             /* (while ACPI is on, the button only tells us) */
        klog("Power button: switching off");
        fat_flush();
        acpi_poweroff();
    }
    pw_low_check();
}
