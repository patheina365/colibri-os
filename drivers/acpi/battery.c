/* ACPI module -- batteries, the mains plug and the screen's brightness through
   the standard ACPI devices. Only questions are asked (_STA, _BIF/_BIX, _BST,
   _PSR); nothing here changes how a battery is charged. */
#include "module.h"

#define UNKNOWN 0xFFFFFFFFu
#define MAX_BATTERIES 4

int happened;

typedef struct { Node *node; int known; uacpi_u32 unit, design, full, volt; char name[48]; } Battery;
static Battery bats[MAX_BATTERIES];
static int bat_n;
static Node *mains[4];
static int mains_n;

/* --- The screen ------------------------------------------------------------------- */
static Node *light_node;                        /* the output that has _BCL / _BCM */
static uacpi_u8 levels[100];                    /* what it can do, in percent, dark to bright */
static int level_n, light_now = -1;

static void light_found(Node *n) {
    uacpi_object *o = 0;
    uacpi_object_array a;
    uacpi_u64 v;
    if (light_node || uacpi_eval_simple_package(n, "_BCL", &o) != UACPI_STATUS_OK) return;
    if (uacpi_object_get_package(o, &a) == UACPI_STATUS_OK)
        for (uacpi_size i = 2; i < a.count && level_n < (int)sizeof(levels); i++) {   /* (the first two: defaults) */
            int k;
            if (uacpi_object_get_integer(a.objects[i], &v) != UACPI_STATUS_OK || v < 1 || v > 100) continue;   /* 0 would be black */
            for (k = level_n; k > 0 && levels[k - 1] > v; k--) levels[k] = levels[k - 1];
            levels[k] = (uacpi_u8)v;
            level_n++;
        }
    uacpi_object_unref(o);
    if (level_n < 2) { level_n = 0; return; }
    light_node = n;
    if (uacpi_eval_simple_integer(n, "_BQC", &v) == UACPI_STATUS_OK && v <= 100) light_now = (int)v;
    say("ACPI: screen brightness in %d steps, %d..%d %%, now %d", level_n, levels[0], levels[level_n - 1], light_now);
}

int light_do(int percent) {
    uacpi_object *arg;
    uacpi_object_array args;
    uacpi_status s;
    uacpi_u64 v;
    int want;
    if (!light_node) return -1;
    if (percent < 0) return light_now < 0 ? 100 : light_now;
    want = levels[0];
    for (int i = 0; i < level_n; i++) if (levels[i] <= percent) want = levels[i];
    if (!(arg = uacpi_object_create_integer((uacpi_u64)want))) return -1;
    args.objects = &arg; args.count = 1;
    s = uacpi_execute(light_node, "_BCM", &args);
    uacpi_object_unref(arg);
    if (s != UACPI_STATUS_OK) { light_node = 0; return -1; }
    /* some firmwares take the order and do nothing (they expect the graphics driver to) */
    if (uacpi_eval_simple_integer(light_node, "_BQC", &v) == UACPI_STATUS_OK && v <= 100 && (int)v != want) {
        say("ACPI: the screen stays at %d %% instead of %d: no brightness this way", (int)v, want);
        light_node = 0;
        return -1;
    }
    return light_now = want;
}

/* --- Finding them -------------------------------------------------------------------- */
static uacpi_iteration_decision bat_found(void *user, Node *n, uacpi_u32 depth) {
    (void)user; (void)depth;
    if (bat_n < MAX_BATTERIES) { bats[bat_n].node = n; bat_n++; }
    return UACPI_ITERATION_DECISION_CONTINUE;
}
static uacpi_iteration_decision mains_found(void *user, Node *n, uacpi_u32 depth) {
    (void)user; (void)depth;
    if (mains_n < 4 && node_there(n)) mains[mains_n++] = n;
    return UACPI_ITERATION_DECISION_CONTINUE;
}
static uacpi_iteration_decision any_device(void *user, Node *n, uacpi_u32 depth) {
    Node *m;
    (void)user; (void)depth;
    if (uacpi_namespace_node_find(n, "_BCM", &m) == UACPI_STATUS_OK) light_found(n);
    return UACPI_ITERATION_DECISION_CONTINUE;
}

/* the firmware tells that something changed */
static uacpi_status notified(uacpi_handle ctx, Node *n, uacpi_u64 v) {
    (void)ctx;
    if (v == 0x86 || v == 0x87) {               /* brightness keys: told to the screen's output */
        Node *m;
        if (uacpi_namespace_node_find(n, "_BCM", &m) == UACPI_STATUS_OK || uacpi_namespace_node_find(n, "_BCL", &m) == UACPI_STATUS_OK)
            happened |= v == 0x86 ? AC_BRIGHTER : AC_DARKER;
        return UACPI_STATUS_OK;
    }
    for (int i = 0; i < bat_n; i++) if (bats[i].node == n) { if (v == 0x81) bats[i].known = 0; happened |= AC_BATTERY; }
    for (int i = 0; i < mains_n; i++) if (mains[i] == n) happened |= AC_BATTERY;
    return UACPI_STATUS_OK;
}

void battery_find(void) {
    uacpi_find_devices("PNP0C0A", bat_found, 0);
    uacpi_find_devices("ACPI0003", mains_found, 0);
    uacpi_namespace_for_each_child(uacpi_namespace_root(), any_device, 0, UACPI_OBJECT_DEVICE_BIT, UACPI_MAX_DEPTH_ANY, 0);
    uacpi_install_notify_handler(uacpi_namespace_root(), notified, 0);
    say("ACPI: %d place%s for a battery, %d for a mains plug", bat_n, bat_n == 1 ? "" : "s", mains_n);
}

/* --- Reading them ---------------------------------------------------------------------- */
static uacpi_u32 number(const uacpi_object_array *a, uacpi_size i) {
    uacpi_u64 v;
    return i < a->count && uacpi_object_get_integer(a->objects[i], &v) == UACPI_STATUS_OK ? (uacpi_u32)v : UNKNOWN;
}
static int text(const uacpi_object_array *a, uacpi_size i, char *out, int n, int max) {
    uacpi_data_view v;
    if (i >= a->count || uacpi_object_get_string_or_buffer(a->objects[i], &v) != UACPI_STATUS_OK) return n;
    for (uacpi_size k = 0; k < v.length && n < max - 1; k++) {
        char c = (char)v.bytes[k];
        if (!c) break;
        if (c >= 32 && c < 127 && (c != ' ' || n)) out[n++] = c;
    }
    while (n && out[n - 1] == ' ') n--;
    out[n] = 0;
    return n;
}

static int bat_info(Battery *b) {               /* what does not change: size, maker */
    uacpi_object *o = 0;
    uacpi_object_array a;
    uacpi_size at = 1, names = 16;              /* _BIX: a version comes first */
    int n;
    if (b->known) return 1;
    if (uacpi_eval_simple_package(b->node, "_BIX", &o) != UACPI_STATUS_OK) {
        at = 0; names = 9;                      /* _BIF, the older one */
        if (uacpi_eval_simple_package(b->node, "_BIF", &o) != UACPI_STATUS_OK) return 0;
    }
    if (uacpi_object_get_package(o, &a) != UACPI_STATUS_OK) { uacpi_object_unref(o); return 0; }
    b->unit = number(&a, at);                   /* 0 = mW, mWh   1 = mA, mAh */
    b->design = number(&a, at + 1);
    b->full = number(&a, at + 2);
    b->volt = number(&a, at + 4);
    n = text(&a, names + 3, b->name, 0, sizeof(b->name));       /* maker, then model */
    if (n && n < (int)sizeof(b->name) - 2) { b->name[n++] = ' '; b->name[n] = 0; }
    n = text(&a, names, b->name, n, sizeof(b->name));
    uacpi_object_unref(o);
    if (b->full == 0 || b->full == UNKNOWN) b->full = b->design;
    b->known = 1;
    say("ACPI: battery \"%s\": %u of %u %s, %u mV", b->name, b->full, b->design, b->unit ? "mAh" : "mWh", b->volt);
    return 1;
}

void battery_read(AcBattery *out) {
    static uacpi_u64 smooth;                    /* the rate, averaged: the time left must not jump */
    static int last_state;
    uacpi_u64 left = 0, full = 0, design = 0, rate = 0, psr;
    int charging = 0, discharging = 0, rate_known = 1, plug = -1;
    surface_silent = 0;
    memset(out, 0, sizeof(*out));
    out->percent = out->minutes = out->milliwatts = out->health = -1;
    for (int i = 0; i < mains_n; i++)
        if (uacpi_eval_simple_integer(mains[i], "_PSR", &psr) == UACPI_STATUS_OK) plug = plug == 1 || psr == 1;
    for (int i = 0; i < bat_n; i++) {
        Battery *b = &bats[i];
        uacpi_object *o = 0;
        uacpi_object_array a;
        uacpi_u32 sta = 0, state, r, rem, volt, k;
        if (uacpi_eval_sta(b->node, &sta) != UACPI_STATUS_OK || !(sta & ACPI_STA_RESULT_DEVICE_BATTERY_PRESENT)) { b->known = 0; continue; }
        if (!bat_info(b) || uacpi_eval_simple_package(b->node, "_BST", &o) != UACPI_STATUS_OK) continue;
        if (uacpi_object_get_package(o, &a) != UACPI_STATUS_OK) { uacpi_object_unref(o); continue; }
        state = number(&a, 0); r = number(&a, 1); rem = number(&a, 2); volt = number(&a, 3);
        uacpi_object_unref(o);
        if (!out->count++) memcpy(out->name, b->name, sizeof(out->name));
        if (state == UNKNOWN) state = 0;
        if (state & 1) discharging = 1;
        if (state & 2) charging = 1;
        /* mA and mAh -> mW and mWh */
        k = !b->unit ? 1000 : b->volt != UNKNOWN && b->volt ? b->volt : volt != UNKNOWN && volt ? volt : 1000;
        if (r == UNKNOWN) rate_known = 0;
        else rate += (uacpi_u64)((int)r < 0 && (int)r > -100000 ? -(int)r : (int)r) * k / 1000;    /* (some count backwards) */
        if (rem != UNKNOWN && b->full != UNKNOWN && b->full) {
            left += (uacpi_u64)rem * k / 1000;
            full += (uacpi_u64)b->full * k / 1000;
            if (b->design != UNKNOWN) design += (uacpi_u64)b->design * k / 1000;
        }
    }
    if (surface_silent) {                       /* the numbers above are made up by the firmware: no answer came */
        for (int i = 0; i < bat_n; i++) bats[i].known = 0;
        out->count = 1;
        out->state = C_BATTERY_FAILED;
        out->mains = -1;
        return;
    }
    if (!out->count) { out->mains = plug; return; }
    if (full) out->percent = left >= full ? 100 : (int)((left * 100 + full / 2) / full);
    if (full && design) out->health = full >= design ? 100 : (int)(full * 100 / design);
    out->state = discharging && !charging ? C_BATTERY_DISCHARGING : charging ? C_BATTERY_CHARGING :
                 plug == 0 ? C_BATTERY_DISCHARGING : out->percent >= 95 ? C_BATTERY_FULL : C_BATTERY_IDLE;
    out->mains = plug >= 0 ? plug : out->state != C_BATTERY_DISCHARGING;
    if (!rate_known) return;
    out->milliwatts = (int)rate;
    if (out->state != last_state) smooth = 0;
    last_state = out->state;
    if (rate < 100) return;                     /* (hardly anything flows: no sense in a time) */
    smooth = smooth ? (smooth * 3 + rate) / 4 : rate;
    if (out->state == C_BATTERY_DISCHARGING && full) out->minutes = (int)(left * 60 / smooth);
    if (out->state == C_BATTERY_CHARGING && full > left) out->minutes = (int)((full - left) * 60 / smooth);
    if (out->minutes > 48 * 60) out->minutes = -1;
}
