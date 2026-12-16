/* Colibri OS -- switching the PC off (ACPI "S5").

   The firmware leaves tables in memory that describe the mainboard. One of
   them (FADT) says which port switches the power, another (DSDT) holds the
   magic number for "off" in a package called _S5_. We look for those and
   write them. Virtual machines also understand a few simpler ports. */
#include "kernel.h"

u64 acpi_rsdp;

/* the nth table with this name, 0 = there is none */
static const u8 *acpi_table(const char *sig, int nth) {
    const u8 *rsdp = (const u8 *)acpi_rsdp;
    u64 root;
    int wide, n;
    if (!rsdp || memcmp(rsdp, "RSD PTR ", 8)) return 0;
    wide = rsdp[15] >= 2 && *(const u64 *)(rsdp + 24);
    root = wide ? *(const u64 *)(rsdp + 24) : *(const u32 *)(rsdp + 16);
    map_range(root, 0x10000, 0);
    n = (*(const u32 *)(root + 4) - 36) / (wide ? 8 : 4);
    for (int i = 0; i < n; i++) {
        u64 t = wide ? *(const u64 *)(root + 36 + 8 * i) : *(const u32 *)(root + 36 + 4 * i);
        map_range(t, 0x10000, 0);
        if (!memcmp((const u8 *)t, sig, 4) && !nth--) return (const u8 *)t;
    }
    return 0;
}

static const u8 *acpi_find(const char *sig) { return acpi_table(sig, 0); }

/* the mainboard's description in AML (the FADT says where it is), 0 = none */
static const u8 *acpi_dsdt(const u8 *fadt) {
    u64 dsdt = *(const u32 *)(fadt + 4) >= 148 && *(const u64 *)(fadt + 140) ? *(const u64 *)(fadt + 140) : *(const u32 *)(fadt + 40);
    if (!dsdt) return 0;
    map_range(dsdt, 0x200000, 0);
    if (memcmp((const u8 *)dsdt, "DSDT", 4)) return 0;
    map_range(dsdt, *(const u32 *)(dsdt + 4), 0);
    return (const u8 *)dsdt;
}

/* Does a table describe this kind of device? Written as text ("PNP0C0A") or as the
   number it is packed into (id: 0x0A0CD041). Only looks, runs nothing. */
static int acpi_mentions(const u8 *t, const char *text, u32 id) {
    u32 len = t ? *(const u32 *)(t + 4) : 0, n = (u32)strlen(text);
    if (!len) return 0;
    map_range((u64)t, len, 0);
    for (u32 i = 36; i + 8 <= len; i++)
        if ((t[i] == 0x0C && !memcmp(t + i + 1, &id, 4)) || (i + n <= len && !memcmp(t + i, text, n))) return 1;
    return 0;
}
/* a battery's place in this PC? (laptops, tablets) */
int acpi_has_battery(void) {
    const u8 *t = acpi_find("FACP");
    if (!t) return 0;
    if (acpi_mentions(acpi_dsdt(t), "PNP0C0A", 0x0A0CD041u)) return 1;
    for (int i = 0; (t = acpi_table("SSDT", i)); i++) if (acpi_mentions(t, "PNP0C0A", 0x0A0CD041u)) return 1;
    return 0;
}

void acpi_poweroff(void) {
    const u8 *fadt = acpi_find("FACP");
    klog("Switching off");
    cli();
    if (fadt) {
        const u8 *d = acpi_dsdt(fadt);
        u32 pm1a = *(const u32 *)(fadt + 64), pm1b = *(const u32 *)(fadt + 68);
        u32 smi = *(const u32 *)(fadt + 48);
        u8 enable = fadt[52];
        int typa = -1, typb = 0;
        if (d) {
            u32 dl = *(const u32 *)(d + 4);
            for (u32 i = 36; i + 12 < dl; i++) {
                /* "_S5_" followed by a package: 12 len count value value */
                if (memcmp(d + i, "_S5_", 4) || d[i + 4] != 0x12) continue;
                const u8 *p = d + i + 5;
                p += ((*p & 0xC0) >> 6) + 2;          /* package length bytes, then element count */
                if (*p == 0x0A) p++;
                typa = *p++;
                if (*p == 0x0A) p++;
                typb = *p;
                break;
            }
        }
        if (typa >= 0 && pm1a) {
            if (smi && enable && !(inw((u16)pm1a) & 1)) {            /* ACPI mode not on yet */
                outb((u16)smi, enable);
                for (int i = 0; i < 300 && !(inw((u16)pm1a) & 1); i++) sleep_ms(10);
            }
            klog("ACPI off: port %x value %d", pm1a, typa);
            outw((u16)pm1a, (u16)((typa << 10) | (1 << 13)));
            if (pm1b) outw((u16)pm1b, (u16)((typb << 10) | (1 << 13)));
            for (int i = 0; i < 100; i++) io_wait();
        }
    }
    outw(0x604, 0x2000);        /* QEMU */
    outw(0xB004, 0x2000);       /* older QEMU, Bochs */
    outw(0x4004, 0x3400);       /* VirtualBox */
    halt_forever();             /* still on: at least stand still */
}

void power_down(int restart) {
    fat_flush();
    if (restart) reboot();
    acpi_poweroff();
}
