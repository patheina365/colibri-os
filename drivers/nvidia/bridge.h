/* Bridge between the Colibri kernel and the Nvidia driver module.

   The module (drivers/nvidia) is Nvidia's own open driver core (MIT licence,
   extern.nosync/open-gpu-kernel-modules) plus our translation layer (glue.c):
   where the core asks Linux for something ("shelf 3"), the layer asks Colibri
   ("shelf 1") through the table below.

   The two halves are built differently: the kernel for UEFI (Microsoft
   calling convention), the module like a Linux program (System V). Every
   function that crosses the bridge is therefore marked SYSV, and only plain
   fixed-size types cross it (no "long": 32 bits on one side, 64 on the other).

   The module is a position-independent ELF file on the stick
   (/drivers/nvidia/nvidia.mod). The kernel loads it, applies its relocations
   and calls it from a worker thread of its own (kernel/nvidia.c), on a big stack,
   with interrupts on: the rest of Colibri goes on beside it. Only ever one thread
   is inside the module. */
#ifndef COLIBRI_NV_BRIDGE_H
#define COLIBRI_NV_BRIDGE_H

#define SYSV __attribute__((sysv_abi))
#define NVMOD_VERSION 11

typedef unsigned char nvb_u8;
typedef unsigned int nvb_u32;
typedef unsigned long long nvb_u64;

/* What Colibri offers the module */
typedef struct {
    nvb_u32 version;
    void (SYSV *log)(const char *line);                      /* one line into the system log */
    nvb_u64 (SYSV *pages_alloc)(nvb_u64 count);              /* contiguous, zeroed, physical = virtual; 0 = none */
    void (SYSV *pages_free)(nvb_u64 addr, nvb_u64 count);
    nvb_u32 (SYSV *pci_read)(nvb_u32 bus, nvb_u32 dev, nvb_u32 fn, nvb_u32 off);           /* 32 bits, off < 256 */
    void (SYSV *pci_write)(nvb_u32 bus, nvb_u32 dev, nvb_u32 fn, nvb_u32 off, nvb_u32 v);
    void (SYSV *map)(nvb_u64 phys, nvb_u64 size, nvb_u32 mode);   /* 0 cached, 1 write-combining, 2 uncached */
    nvb_u64 (SYSV *time_ns)(void);                           /* since start */
    void (SYSV *delay_us)(nvb_u64 us);                       /* busy wait */
    const void *(SYSV *file)(const char *path, nvb_u64 *size);   /* a file from the stick, 0 = not there */
    nvb_u64 (SYSV *ram_bytes)(void);
    /* RAM that belongs to the module completely, in whole 2 MB blocks (2 MB aligned):
       give it another cache mode (1 write-combining, 2 uncached, 0 back to normal).
       For memory the card reads past the processor's cache. */
    void (SYSV *map_ram)(nvb_u64 phys, nvb_u64 size, nvb_u32 mode);
    nvb_u64 (SYSV *random)(void);                            /* the kernel's random numbers (random_u64) */
    nvb_u64 (SYSV *wall_ns)(void);                           /* the date: ns since 1970 (the PC's clock) */
    /* The card's interrupts: msi_on switches MSI on (the vector, 0 = cannot: ask
       the card instead), msi_check says whether it rang since the last check --
       also while interrupts are off (it then waits in the processor). */
    nvb_u32 (SYSV *msi_on)(nvb_u32 bus, nvb_u32 dev, nvb_u32 fn);
    nvb_u32 (SYSV *msi_check)(nvb_u32 vector);
    /* 1 = write nothing to the card's memory (the picture) until close_screen(0) */
    void (SYSV *close_screen)(nvb_u32 on);
    /* Programs (/dev/nvidiactl, /dev/nvidia0): the program whose request is being done now --
       copy from (to_program 0) or into (1) its memory; 0 = fine */
    nvb_u32 (SYSV *program_copy)(void *kernel, nvb_u64 program, nvb_u64 n, nvb_u32 to_program);
    /* its file number fd, if it is one of ours: the module's file (from file_open), else 0 */
    void *(SYSV *program_file)(nvb_u32 fd);
} NvColibri;

/* One graphics card, as Colibri found it on the PCI bus */
typedef struct {
    nvb_u32 bus, dev, fn;
    nvb_u32 vendor, device, subsystem;      /* subsystem: vendor | device << 16 */
    nvb_u64 bar[6], bar_size[6];            /* memory BARs (64-bit ones take two slots, the upper stays 0) */
    nvb_u32 irq;
    nvb_u64 fb_phys, fb_size;               /* the picture Colibri shows now (firmware screen) */
    nvb_u32 fb_w, fb_h, fb_pitch;           /* pitch in bytes */
} NvPciGpu;

/* What the module offers Colibri. What it does and finds goes out through log(),
   line by line: those lines are also the report of "sudo gpu nvidia". */
typedef struct {
    nvb_u32 version;
    /* stage 1: start Nvidia's core and let it recognise the card (nothing
       is switched on or changed on the card -- it only reads). 0 = recognised. */
    int (SYSV *probe)(const NvPciGpu *gpu);
    /* stage 2: start the card's control processor (GSP) with Nvidia's firmware, the way
       Linux does when the card is first opened. Needs stage 1 first. 0 = it runs. */
    int (SYSV *start)(void);
    /* stage 3a: start Nvidia's display part (NVKMS, kms.c) and list the screens on the
       card -- sockets, what is plugged in, the monitor's name and its modes. Only reads:
       the picture stays the firmware's. Needs stage 2 first. 0 = it answered. */
    int (SYSV *screens)(void);
    /* Tests of Colibri's safety nets, no card needed: 0 = hang (with the screen closed), 1 = crash */
    int (SYSV *test)(nvb_u32 what);
    /* stage 3b: the picture through the card. A picture of want_w x want_h (the size Colibri draws now) in the
       card's memory, shown on the first connected screen in its fastest mode of that size. Fills *out:
       where the picture lies (physical = virtual), its pitch in bytes, the refresh in 1/100 Hz. The caller
       has closed the screen (nothing writes the old picture meanwhile). 0 = shown; else the old one stays. */
    int (SYSV *show)(nvb_u32 want_w, nvb_u32 want_h, nvb_u64 *addr, nvb_u32 *pitch, nvb_u32 *hz100);
    /* the screen back to the firmware's picture (after show); 0 = done */
    int (SYSV *hide)(void);
    /* Programs talk to the card through files, like on Linux (Nvidia's Vulkan and OpenGL).
       minor 255 = /dev/nvidiactl, 0 = /dev/nvidia0. open, ioctl and close run on the driver's worker;
       page and poll are asked directly (they only read the module's lists). */
    void *(SYSV *file_open)(nvb_u32 minor);                  /* 0 = cannot */
    void (SYSV *file_close)(void *file);
    int (SYSV *file_ioctl)(void *file, nvb_u32 cmd, void *arg, nvb_u32 size);   /* 0 or -errno; arg: a copy */
    int (SYSV *file_page)(void *file, nvb_u64 offset, nvb_u64 *phys, nvb_u32 *cache);   /* mmap: 0 = there */
    nvb_u32 (SYSV *file_poll)(void *file);                   /* 1 = an event waits */
    /* /proc/driver/nvidia/...: name "version" or "params" -> its text; bytes */
    nvb_u32 (SYSV *proc_text)(const char *name, char *out, nvb_u32 max);
    /* While programs have the card's files open: the card's interrupts and the core's timers, also when nobody
       asks anything (a program waiting in poll for the card to say "done" waits for exactly this). On the
       worker, when the card rang (MSI) and at least every few ms. */
    void (SYSV *service)(void);
} NvModule;

typedef const NvModule *(SYSV *NvModEntry)(const NvColibri *colibri);

#endif
