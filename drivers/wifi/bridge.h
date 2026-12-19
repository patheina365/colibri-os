/* Bridge between the Colibri kernel and the WiFi driver module.

   The module (drivers/wifi) is OpenBSD's WiFi code (ISC/BSD licence,
   extern.nosync/openbsd): the iwx driver for Intel AX200/AX210 cards, the
   WiFi stack net80211 (scanning, joining, WPA2) and its crypto -- plus our
   translation layer glue.c, which gives that code the "OpenBSD kernel" it
   expects (compat/bsd.h) and asks Colibri through the table below.

   Like the Nvidia module: built as a position-independent ELF file
   (/drivers/wifi/wifi.mod on the stick), System V calling convention on
   its side (SYSV), only fixed-size types cross the bridge. The kernel calls
   it on a stack of its own, from a worker of its own (kernel/wifi.c) with
   interrupts on and without the kernel lock: one thing at a time.
   The card's interrupts are not used: the kernel calls poll() often, and
   while the driver waits for the card it keeps checking the card itself. */
#ifndef COLIBRI_WIFI_BRIDGE_H
#define COLIBRI_WIFI_BRIDGE_H

#define SYSV __attribute__((sysv_abi))
#define WIFIMOD_VERSION 1

typedef unsigned char wfb_u8;
typedef unsigned int wfb_u32;
typedef unsigned long long wfb_u64;

/* What Colibri offers the module */
typedef struct {
    wfb_u32 version;
    void (SYSV *log)(const char *line);                      /* one line into the system log */
    wfb_u64 (SYSV *pages_alloc)(wfb_u64 count);              /* contiguous, zeroed, physical = virtual; 0 = none */
    void (SYSV *pages_free)(wfb_u64 addr, wfb_u64 count);
    wfb_u32 (SYSV *pci_read)(wfb_u32 bus, wfb_u32 dev, wfb_u32 fn, wfb_u32 off);    /* 32 bits */
    void (SYSV *pci_write)(wfb_u32 bus, wfb_u32 dev, wfb_u32 fn, wfb_u32 off, wfb_u32 v);
    void (SYSV *map)(wfb_u64 phys, wfb_u64 size, wfb_u32 mode);   /* 2 = uncached (registers) */
    wfb_u64 (SYSV *time_ns)(void);                           /* since start */
    const void *(SYSV *file)(const char *path, wfb_u64 *size);   /* a file from the stick, 0 = not there */
    void (SYSV *rx)(const void *frame, wfb_u32 len);         /* an Ethernet frame arrived (from the WiFi) */
    wfb_u64 (SYSV *random)(void);                            /* 64 random bits */
} WfColibri;

/* The WiFi card, as Colibri found it on the PCI bus */
typedef struct {
    wfb_u32 bus, dev, fn;
    wfb_u32 vendor, device, subsystem;      /* subsystem: vendor | device << 16 */
    wfb_u32 revision;
} WfCard;

/* One network found by a scan */
typedef struct {
    char ssid[33];
    wfb_u8 bssid[6];
    wfb_u8 channel;
    int signal;                             /* 0..100 */
    int secure;                             /* 0 open, 1 WPA2 (password), 2 something we cannot join */
} WfNetwork;

typedef struct {
    int state;                              /* 0 off, 1 card ready, 2 scanning, 3 joining, 4 connected */
    wfb_u8 mac[6];
    char ssid[33];
    int signal;
    char card[48];
} WfStatus;

/* What the module offers Colibri */
typedef struct {
    wfb_u32 version;
    /* stage 1: take the card, load Intel's firmware into it, read its MAC.
       Writes a short report (lines with \n) into out; 0 = ready. */
    int (SYSV *attach)(const WfCard *card, char *out, int out_len);
    void (SYSV *poll)(void);                                 /* often: let the driver work */
    int (SYSV *scan)(void);                                  /* start looking for networks */
    int (SYSV *networks)(WfNetwork *list, int max);          /* what the last scan found */
    int (SYSV *connect)(const char *ssid, const char *password);   /* password 0/"" = open network */
    void (SYSV *disconnect)(void);
    void (SYSV *status)(WfStatus *out);
    int (SYSV *send)(const void *frame, wfb_u32 len);        /* an Ethernet frame to send; 1 = taken */
    int (SYSV *debug)(char *out, int out_len);               /* counters, for finding faults ("wifi debug") */
} WfModule;

typedef const WfModule *(SYSV *WfModEntry)(const WfColibri *colibri);

#endif
