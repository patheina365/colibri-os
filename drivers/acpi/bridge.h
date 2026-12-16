/* Bridge between the Colibri kernel and the ACPI driver module.

   The module (drivers/acpi) is uACPI (MIT licence, drivers/acpi/uacpi), an
   interpreter for the little programs (AML) a PC's maker leaves in memory:
   they know how THIS laptop tells its battery, its mains plug and its
   brightness keys. Around it our own parts:
     glue.c      what uACPI expects from a kernel
     ec.c        the embedded controller (the small extra chip in laptops)
     battery.c   battery, mains, brightness, through the standard ACPI devices
     surface.c   Microsoft's Surface: the battery sits behind a chip of its own

   Like the WiFi and Nvidia modules: a position-independent ELF file
   (/drivers/acpi/acpi.mod on the stick), System V calling convention on its
   side (SYSV), only fixed-size types cross the bridge. The kernel side is
   kernel/power.c: it calls the module from a worker of its own, with interrupts
   on and without the kernel lock -- a slow chip never holds up the screen.
   The module only reads the battery. It never changes how it is charged. */
#ifndef COLIBRI_ACPI_BRIDGE_H
#define COLIBRI_ACPI_BRIDGE_H

#define SYSV __attribute__((sysv_abi))
#define ACPIMOD_VERSION 1

typedef unsigned int acb_u32;
typedef unsigned long long acb_u64;

/* What Colibri offers the module */
typedef struct {
    acb_u32 version;
    acb_u64 rsdp;                                            /* where the ACPI tables start */
    void (SYSV *log)(const char *line);                      /* one line into the system log */
    acb_u64 (SYSV *pages_alloc)(acb_u64 count);              /* contiguous, zeroed, physical = virtual; 0 = none */
    void (SYSV *pages_free)(acb_u64 addr, acb_u64 count);
    acb_u32 (SYSV *pci_read)(acb_u32 bus, acb_u32 dev, acb_u32 fn, acb_u32 off);    /* 32 bits */
    void (SYSV *pci_write)(acb_u32 bus, acb_u32 dev, acb_u32 fn, acb_u32 off, acb_u32 v);
    void (SYSV *map)(acb_u64 phys, acb_u64 size, acb_u32 mode);   /* 0 = normal, 2 = uncached (registers) */
    acb_u64 (SYSV *time_ns)(void);                           /* since start */
    void (SYSV *sleep_ms)(acb_u64 ms);                       /* the others go on meanwhile */
} AcColibri;

/* All batteries of the PC together */
typedef struct {
    int count;                  /* batteries in their place, 0 = none */
    int state;                  /* C_BATTERY_... (sdk/abi.h) */
    int percent;                /* -1 = not known */
    int minutes;                /* until empty / full, -1 = not known */
    int mains;                  /* 1 = plugged in, 0 = not, -1 = not known */
    int milliwatts;             /* flowing in or out now, -1 = not known */
    int health;                 /* full today, in percent of when it was new; -1 = not known */
    char name[48];              /* "LGC-LGC3.65" */
} AcBattery;

/* What can happen: bits from work() */
#define AC_BATTERY      1       /* battery or mains changed: read them again */
#define AC_BRIGHTER     2       /* brightness keys of laptops that report them through ACPI */
#define AC_DARKER       4
#define AC_POWER_BUTTON 8

/* What the module offers Colibri */
typedef struct {
    acb_u32 version;
    int (SYSV *start)(void);                                 /* 0 = ready, else it cannot work here */
    int (SYSV *work)(void);                                  /* often: lets it work -> AC_... bits */
    void (SYSV *battery)(AcBattery *out);                    /* may take a while (slow chips) */
    int (SYSV *light)(int percent);                          /* screen brightness 1..100; -1 = only ask -> percent now, < 0 = this PC has none here */
} AcModule;

typedef const AcModule *(SYSV *AcModEntry)(const AcColibri *colibri);

#endif
