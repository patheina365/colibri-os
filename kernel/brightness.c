/* Colibri OS -- how bright the screen is.

   Three ways, the best one this PC offers is used:
     1. Intel graphics: the chip itself drives the light behind the picture
        (PWM: on and off very fast; the part of the time it is on = the
        brightness). Two registers, the firmware has set them up already.
     2. ACPI (_BCL / _BCM): the laptop's firmware does it (power.c).
     3. Neither: the picture itself is drawn darker. It looks right, but the
        light stays on full: it saves no power. Settings says so.
   Never darker than C_BRIGHTNESS_MIN percent: a black screen helps nobody.

   The keys: USB keyboards (usb.c), and laptops that report them through ACPI. */
#include "kernel.h"

/* --- 1. Intel ------------------------------------------------------------------
   Registers of the first light, from Intel's open documentation ("Programmer's
   Reference Manual", volume 2: BLC_PWM / SBLC_PWM / SCD_PWM). Which kind depends
   on the chip set (PCH); it is recognised by its ISA bridge. */
#define BL_CTL   0xC8250        /* bit 31: on */
#define BL_FREQ  0xC8254        /* old kinds: upper half = full length, lower half = on part */
#define BL_DUTY  0xC8258        /* new kind (2018 on): the on part, BL_FREQ the full length */
#define BL_CPU_CTL  0x48250     /* the oldest (Core 2nd and 3rd generation) */
#define BL_CPU_DUTY 0x48254
#define BL_ON    (1u << 31)

static volatile u32 *bl_regs;
static int bl_kind;             /* 0 = none, 1 = oldest, 2 = one register, 3 = two registers */

static int bl_kind_of(u16 bridge) {
    switch (bridge & 0xFF80) {
    case 0x1C00: case 0x1E00: return 1;                                         /* Core 2nd, 3rd generation */
    case 0x8C00: case 0x9C00: case 0x8C80: case 0x9C80:                         /* 4th, 5th */
    case 0xA100: case 0x9D00: case 0xA280: case 0xA380: return 2;               /* 6th, 7th (Surface Pro 2017: 9D..) */
    case 0xA300: case 0x9D80: case 0x0280: case 0x0680:                         /* 8th to 10th */
    case 0x3480: case 0x3880: case 0xA080: case 0x4380: case 0x4D80:            /* 10th, 11th */
    case 0x7A80: case 0x5180: case 0x7A00: case 0x5480: return 3;               /* 12th to 14th */
    }
    return 0;
}
static u32 bl_max(void) { return bl_kind == 3 ? bl_regs[BL_FREQ / 4] : bl_regs[BL_FREQ / 4] >> 16; }
static u32 bl_now(void) {
    return bl_kind == 3 ? bl_regs[BL_DUTY / 4] : bl_kind == 2 ? bl_regs[BL_FREQ / 4] & 0xFFFF : bl_regs[BL_CPU_DUTY / 4] & 0xFFFF;
}
static void bl_write(u32 v) {
    if (bl_kind == 3) bl_regs[BL_DUTY / 4] = v;
    else if (bl_kind == 2) bl_regs[BL_FREQ / 4] = (bl_regs[BL_FREQ / 4] & 0xFFFF0000u) | v;
    else bl_regs[BL_CPU_DUTY / 4] = (bl_regs[BL_CPU_DUTY / 4] & 0xFFFF0000u) | v;
}
/* the eye: half the light does not look half as bright. percent -> light: squared, from 1/25 on */
static u32 bl_light(int percent) {
    u64 max = bl_max();
    return (u32)(max / 25 + (max - max / 25) * (u64)(percent * percent) / 10000);
}

static int br_percent = 100;    /* what is wanted and shown */
static int br_acpi;             /* the ACPI way works */
static int br_ready;            /* the saved value was read */
static int br_unsaved;
static u64 br_changed;

void brightness_find(void) {
    u16 bridge = 0;
    const HwPci *gpu = 0;
    u32 max, now, on;
    for (int i = 0; i < hardware_pci_count(); i++) {
        const HwPci *p = hardware_pci(i);
        if (p->vendor != PCI_VENDOR_INTEL) continue;
        if ((p->cls >> 8) == 0x0601) bridge = p->device;
        if ((p->cls >> 16) == 0x03 && p->bus == 0) gpu = p;
    }
    if (!gpu || !(bl_kind = bl_kind_of(bridge))) return;
    if (!pci_bar(gpu->bus, gpu->dev, gpu->fn, 0)) { bl_kind = 0; return; }
    bl_regs = (volatile u32 *)pci_bar(gpu->bus, gpu->dev, gpu->fn, 0);
    map_range((u64)bl_regs, 0x200000, 2);               /* device registers: never cached */
    on = bl_regs[(bl_kind == 1 ? BL_CPU_CTL : BL_CTL) / 4];
    max = bl_max();
    now = bl_now();
    klog("Brightness: Intel graphics %04x, chip set %04x: control %08x, %u of %u", gpu->device, bridge, on, now, max);
    if (on == 0xFFFFFFFFu || !(on & BL_ON) || max < 25 || now > max) {      /* no built-in screen, or another way */
        klog("Brightness: the graphics chip does not drive this screen's light");
        bl_kind = 0;
        return;
    }
    for (br_percent = 100; br_percent > C_BRIGHTNESS_MIN && bl_light(br_percent - 1) >= now; br_percent--) ;
}

/* --- Setting it --------------------------------------------------------------- */
int brightness_real(void) { return bl_kind || br_acpi; }
int brightness_get(void) { return br_percent; }

/* Two saved values: the light's and the darkened picture's. One stick, two PCs: a laptop
   turned down for the evening must not darken the desktop PC's picture. */
static const char *br_key(void) { return brightness_real() ? "system.brightness" : "system.brightness_picture"; }

static void br_apply(void) {
    int picture = 256;
    if (bl_kind) bl_write(bl_light(br_percent));
    else if (!br_acpi || !power_light(br_percent)) picture = 64 + 192 * br_percent / 100;   /* (still readable at the lowest) */
    gfx_dim(picture);
}
void brightness_set(int percent) {
    if (percent < C_BRIGHTNESS_MIN) percent = C_BRIGHTNESS_MIN;
    if (percent > 100) percent = 100;
    if (percent == br_percent) return;
    br_percent = percent;
    br_unsaved = 1;
    br_changed = time_ms();
    br_apply();
}
static void br_load(int now) {                          /* as it was before the last switch-off, else as it is now */
    int saved = (int)prefs_get_int(br_key(), 0);
    br_percent = saved >= C_BRIGHTNESS_MIN && saved <= 100 ? saved : now < C_BRIGHTNESS_MIN ? C_BRIGHTNESS_MIN : now;
    if (br_percent != now || !brightness_real()) br_apply();
    else gfx_dim(256);
}
void brightness_acpi(int percent) {
    if (bl_kind || (percent < 0 && !br_acpi)) return;
    br_acpi = percent >= 0;
    br_load(br_acpi ? percent : 100);
}

/* --- The keys and the small bar ------------------------------------------------ */
static int key_dir;
static u64 key_next, br_show_until;

static void br_step(int dir) {
    int p = br_percent;
    p = dir > 0 ? (p < 10 ? 10 : (p + 10) / 10 * 10) : (p <= 10 ? C_BRIGHTNESS_MIN : (p - 1) / 10 * 10);
    brightness_set(p);
    br_show_until = time_ms() + 1500;
}
void brightness_key(int dir, int held) {
    u64 f = irq_save();                                 /* (also from the USB interrupt and the battery's worker) */
    if (dir) br_step(dir);
    key_dir = held ? dir : 0;
    key_next = time_ms() + 450;
    irq_restore(f);
}
int brightness_shown(void) { return time_ms() < br_show_until ? br_percent : -1; }

void brightness_service(void) {
    u64 now = time_ms();
    if (!br_ready) { br_ready = 1; br_load(br_percent); }
    if (key_dir && now >= key_next) { br_step(key_dir); key_next = now + 120; }
    if (br_unsaved && now - br_changed > 1500) {        /* not while somebody still turns it */
        br_unsaved = 0;
        prefs_set_int(br_key(), C_PREF_INT, br_percent);
    }
}
