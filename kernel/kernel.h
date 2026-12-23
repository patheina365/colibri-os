/* Colibri OS -- what the parts of the kernel know about each other. */
#pragma once
#include "base.h"
#include "../sdk/abi.h"
#include "../sdk/shared.h"

/* What boot.c brings along from the firmware */
typedef struct {
    u64 fb_addr;                /* framebuffer address */
    u64 fb_size;
    int width, height, pitch;   /* pitch = pixels per line */
    int bgr;                    /* 1 = pixels are stored blue-green-red */
    u8 *mmap;                   /* firmware memory map */
    u64 mmap_size, desc_size;
    u64 rsdp;                   /* ACPI tables (for later) */
    struct StickFile *files;    /* everything from \COLIBRI on the stick */
    int file_count;
    int native;                 /* screen mode = the monitor's own resolution (from EDID) */
    u32 edid_w, edid_h;         /* what the monitor said, if no mode matched */
    u8 *rescue;                 /* \EFI\BOOT\RESCUE.PAK: copy of the system apps (F8: restore) */
    u64 rescue_size;
    u8 *loader;                 /* \EFI\BOOT\BOOTX64.EFI itself (the installer copies it to the SSD) */
    u64 loader_size;
    u64 boot_start;             /* the part Colibri was started from: its first block (0 = not known) */
    u8 boot_guid[16];           /* ... its GPT id (all 0 on an MBR stick) */
    int boot_removable;         /* 1 = started from a USB stick (or the firmware did not say) */
    char boot_note[96];         /* what the start program did with a boot entry ("" = nothing) */
    u64 low_pages;              /* 4 pages below 1 MB kept at the very start, for waking the other cores (0 = none) */
    int read_later;             /* files the firmware could not read whole: listed, read later by Colibri itself */
} BootInfo;
extern BootInfo *start_info;    /* main.c: what the start program brought along */
/* Texts name the drive Colibri runs from as it is: "the stick" or "the SSD" (a built-in NVMe or SATA drive) */
static inline int from_stick(void) { return !start_info || start_info->boot_removable; }
#define ON_DRIVE(stick, ssd) (from_stick() ? (stick) : (ssd))

/* A file from the stick, loaded into memory at boot */
typedef struct StickFile {
    char path[256];             /* e.g. "/apps/calculator/program" */
    u8 *data;
    u64 size;
    int is_dir;
    int later;                  /* left on the stick (data = 0): files.c (node_ready) reads it the first time it is opened */
} StickFile;

void kernel_main(BootInfo *info);
void smp_start(void);          /* smp.c: wake the other cores */
extern int smp_online;

/* --- Several cores: what each core is doing (smp.c, process.c) -------------
   Every core finds its own Cpu through the GS register (this_cpu()). The first
   fields are read by the system call entry in assembler: keep their order. */
/* Model-specific registers the kernel writes */
/* pci.c: the PCI bus. Register offsets in a device's settings (configuration space) */
#define PCI_ID              0x00            /* vendor | device << 16 */
#define PCI_COMMAND         0x04            /* low 16 bits; the status word is the upper half */
#define PCI_CMD_IO          0x0001u
#define PCI_CMD_MEMORY      0x0002u
#define PCI_CMD_MASTER      0x0004u         /* may read and write main memory itself (DMA) */
#define PCI_CMD_DMA         (PCI_CMD_MEMORY | PCI_CMD_MASTER)
#define PCI_CMD_NO_INTX     0x0400u         /* the old interrupt line off */
#define PCI_STATUS_CAPS     (0x0010u << 16) /* it has a list of capabilities */
#define PCI_CLASS           0x08            /* class << 8 | revision */
#define PCI_HEADER_TYPE     0x0C            /* in bits 16..23 */
#define PCI_MULTI_FUNCTION  0x800000u
#define PCI_HEADER_BRIDGE   1
#define PCI_BAR0            0x10
#define PCI_BRIDGE_BUSES    0x18            /* bridges: primary, secondary, subordinate bus */
#define PCI_SUBSYSTEM       0x2C
#define PCI_CAP_LIST        0x34
#define PCI_INTERRUPT_LINE  0x3C
#define PCI_CAP_MSI         0x05
#define PCI_VENDOR_NVIDIA   0x10DE
#define PCI_VENDOR_INTEL    0x8086
#define MSI_ADDRESS         0xFEE00000u     /* | the core's APIC id << 12 */
#define MSI_64BIT           0x0080u
#define MSI_MULTIPLE        0x0070u
#define MSI_ENABLE          0x0001u
#define MSI_FIRST_VECTOR    0x50            /* MSI_FIRST_VECTOR + 0..MSI_VECTORS-1: devices that ring */
#define MSI_VECTORS         16
typedef int (*PciVisit)(int bus, int dev, int fn, u32 id, void *arg);   /* non-zero: stop */
u32 pci_read(int bus, int dev, int fn, int off);
void pci_write(int bus, int dev, int fn, int off, u32 v);
void pci_scan(PciVisit visit, void *arg);
int pci_find_cap(int bus, int dev, int fn, int cap);
u64 pci_bar(int bus, int dev, int fn, int idx);  /* a memory BAR's address, 0 = I/O port BAR */
u32 pci_allow_dma(int bus, int dev, int fn);   /* memory + bus master, bridges too; the old command word */
int msi_enable(int bus, int dev, int fn);      /* the vector, 0 = cannot (then: polling) */
int msi_check(int vector);                     /* rang since the last check? (also with interrupts off) */
void msi_rang(int vector);
struct Thread;
void msi_wakes(int vector, struct Thread *t);   /* t (a worker) is woken when the device rings */
void worker_wake_waiting(struct Thread *t);     /* (from an interrupt: only if it sleeps) */
void msi_selftest(void);                       /* only with QEMU's edu device */

/* cpu.c: the core's own interrupt chip */
int lapic_on(void);
u32 lapic_id(void);                            /* this core's APIC id */
int lapic_irr(int vector);                     /* is this interrupt waiting (interrupts off)? */

#define MSR_APIC_BASE       0x1Bu           /* where the core's own interrupt chip (local APIC) is */
#define APIC_BASE_X2        (1ull << 10)    /* x2APIC mode: its registers are MSRs (MSR_X2APIC + reg / 16) */
#define APIC_BASE_ON        (1ull << 11)
#define MSR_X2APIC          0x800u
#define LAPIC_ID            0x20u           /* local APIC registers (byte offsets) */
#define LAPIC_IRR           0x200u          /* interrupts waiting: 8 x 32 bits, 0x10 apart */
#define LAPIC_ICR_LOW       0x300u          /* "send a message to another core": what */
#define LAPIC_ICR_HIGH      0x310u          /*                                     to whom */
#define ICR_PENDING         (1u << 12)      /* still being sent */
#define ICR_FIXED           0x4000u         /* an interrupt (| vector) */
#define ICR_INIT            0x4500u         /* "stop and wait for a start" */
#define ICR_STARTUP         0x4600u         /* "start at (page number)" */
#define ICR_ALL_BUT_ME      0xC0000u        /* to every core except the sender */
#define MSR_EFER            0xC0000080u     /* the EFER_ bits below */
#define EFER_SCE            (1ull << 0)     /* "syscall" allowed */
#define EFER_LME            (1ull << 8)     /* long mode wanted */
#define EFER_LMA            (1ull << 10)    /* long mode on (the processor sets it; never write it) */
#define EFER_NXE            (1ull << 11)    /* "no execute" pages */
#define MSR_STAR            0xC0000081u     /* segments for syscall/sysret */
#define MSR_LSTAR           0xC0000082u     /* where "syscall" jumps */
#define MSR_FMASK           0xC0000084u     /* rflags bits cleared on "syscall" */
#define MSR_FS_BASE         0xC0000100u     /* a thread's TLS base (Linux arch_prctl SET_FS) */
#define MSR_GS_BASE         0xC0000101u     /* the kernel: this core's Cpu */
#define MSR_KERNEL_GS_BASE  0xC0000102u     /* swapped in by swapgs */

#define MAX_CPUS 64
#define SMP_IPI_FLUSH 0xF1             /* another core changed page tables: forget old ones */
#define SMP_IPI_STOP  0xF2             /* the crash screen: stand still */
#define SMP_IPI_WAKE  0xF3             /* there is work: look for it now */
struct Thread;
struct Process;
typedef struct Cpu {
    u64 user_rsp;                       /* gs:0   syscall_entry: the program's stack */
    u64 kstack_top;                     /* gs:8   syscall_entry: the running thread's kernel stack */
    struct Cpu *self;                   /* gs:16  this_cpu() */
    int pid;                            /* gs:24  the program running here (current_pid) */
    int id;                             /* 0 = the boot core */
    struct Thread *thread;              /* running here right now */
    struct Process *proc;               /* its program */
    struct Thread *idle;                /* this core's "nothing to do" thread */
    u64 *rsp0;                          /* its TSS: the kernel stack after an interrupt from a program */
    u64 cr3;                            /* page tables in use */
    u64 last_switch;
    u64 busy, busy_seen;                /* ms of real work, total and at the last count */
    int load;                           /* % busy over the last second */
    int rr;                             /* where the scheduler looks next (round robin) */
    u32 apic;                           /* its APIC id */
    volatile int holds;                 /* holds the big kernel lock */
    volatile int flush;                 /* please forget old page table entries */
} Cpu;
extern Cpu cpus[MAX_CPUS];
static inline Cpu *this_cpu(void) { Cpu *c; __asm__ volatile("mov %%gs:16, %0" : "=r"(c)); return c; }
#define current_pid (this_cpu()->pid)
void smp_cpu_setup(Cpu *c);                       /* GS -> c (each core once) */
void smp_tlb_flush(u64 *pml4, u64 addr, u64 len); /* after changing page tables: here and on the other cores */
void smp_stop_others(void);                       /* crash screen: the other cores stand still */
void smp_resume_others(void);
void smp_wake(int cpu);                           /* a core should look for work now */
void cpu_leave(Frame *f);                         /* interrupt/syscall exit: give back the lock if leaving kernel work */
void cores_rebalance(void);                       /* process.c: once a second, who gets which core */
void cpu_park_other_cores(void);                  /* cpu.c: the other cores asleep until smp_start */
int cores_game(int pid);                          /* process.c: game mode, every core but 0 for pid (0 = back) */
int game_mode_pid(void);                          /* compositor.c: the game in game mode, 0 = off */
int game_mode_syscall(int pid, int what, int sudo);
void syscall_msrs_init(void);                     /* process.c: the system call entry, on each core */
/* chardev.c: a device under /dev that programs use with open/read/write/ioctl/mmap.
   Unused functions may be 0. Pointers from ioctl point into the program: check them. */
enum { CD_CACHE_WB, CD_CACHE_WC, CD_CACHE_UC };     /* memory type of an mmap page */
typedef struct CharDev {
    const char *name;                   /* "nvidiactl" -> /dev/nvidiactl */
    u32 major, minor;                   /* the device number Linux programs see (stat) */
    void *data;                         /* the driver's own */
    int (*open)(struct CharDev *d, int flags, void **ctx);     /* ctx: the driver's data for this open */
    void (*close)(struct CharDev *d, void *ctx);
    i64 (*read)(struct CharDev *d, void *ctx, u8 *buf, u64 n);
    i64 (*write)(struct CharDev *d, void *ctx, const u8 *buf, u64 n);
    i64 (*ioctl)(struct CharDev *d, void *ctx, u64 cmd, u64 arg);
    i64 (*mmap_page)(struct CharDev *d, void *ctx, u64 offset, u64 *phys, int *cache);  /* 0 = fine */
    int (*poll)(struct CharDev *d, void *ctx);                 /* 1 = something to read, 4 = may write */
    i64 (*resize)(struct CharDev *d, void *ctx, u64 size);     /* ftruncate */
    i64 (*rw_at)(struct CharDev *d, void *ctx, u8 *buf, u64 n, u64 pos, int write);   /* a file that is only memory (memfd):
                                                                   read/write at a place, like a file (lseek, pread) */
    u64 (*size)(struct CharDev *d, void *ctx);
    int lazy;                           /* 1 = mmap_page is asked when a page is touched, not for all at mmap */
} CharDev;
int chardev_register(CharDev *d);
i64 chardev_later(CharDev *d, void *ctx);          /* (a driver's ioctl) cannot go on yet: waits, or -EAGAIN (O_NONBLOCK) */
/* sound.c: one mixer for every program; hda.c: the HD Audio driver */
int sound_volume(void);
int sound_muted(void);
void sound_volume_set(int percent);
void sound_mute_set(int on);
i64 sound_syscall(u64 what, u64 a, u64 b);
int sound_busy(void);                              /* (the card's worker) something to play */
void sound_mix(i16 *out, u32 frames, u32 lead);    /* (the card's worker) the next frames: stereo, 48000 a second */
void sound_card_ready(const char *card, const char *out, void (*wake)(void));
void sound_card_output(const char *out);
void sound_card_gone(const char *why);
void sound_card_none(int starting, const char *why);
void sound_service(void);                          /* kernel loop: starts the sound, watches its worker */
void sound_key(int dir, int held);                 /* the volume keys: 1 louder, -1 quieter, (0, 1) mute on / off, (0, 0) let go */
int sound_shown(int *muted);                       /* the volume bar on the screen: the volume, -1 = not now */
int hda_add(int bus, int dev, int fn, u16 vendor, u16 device);
int hda_outputs(char *out, int max);               /* every output, a line each (hda.c) */
void hda_pick(const char *name);                   /* "" = by itself */
int hda_state(int bus, int dev, int fn, const char **driver);   /* C_HW_..., -1 = not one of them */
u64 random_u64(void);                             /* cpu.c: RDRAND (if there) mixed with the time counter */
void random_bytes(void *out, u64 n);
int cores_syscall(int what, u64 a, u64 b);
struct Thread *smp_idle_thread(int cpu, u64 stack);
u64 *tss_rsp0_ptr(void);                          /* cpu.c: the boot core's TSS */
extern u32 lapic_per_ms;
void panic_screen_ready(void);    /* panic.c: from now on the crash screen may draw */

/* cpu.c: segments, interrupts, timer */
void cpu_init(void);
void interrupts_init(void);
void timer_init(int hz);
typedef void (*IrqHandler)(void);
void irq_set(int irq, IrqHandler h);
void irq_unmask(int irq);
extern char cpu_name[49];
void sleep_ms(u64 ms);
u64 time_ms(void);               /* also with interrupts off */
u64 time_ns(void);               /* the same, finer; no lock needed */
void delay_ms(u64 ms);           /* busy wait */
void delay_us(u64 us);           /* busy wait, microseconds */
void tss_set_rsp0(u64 rsp);

/* memory.c: physical memory, page tables, kernel heap */
void memory_init(BootInfo *info);
void memory_release_boot_services(BootInfo *info);
u64 page_alloc(void);
u64 pages_alloc(u64 count);                 /* contiguous */
/* memory.c: the files' area -- a file's content as one stretch of addresses, its pages anywhere */
u8 *fa_alloc(u64 pages, int user);          /* zeroed; user: a program's file (leaves the kernel's reserve). 0 = no room */
u8 *fa_grow(u8 *p, u64 old, u64 pages, int user);   /* -> where it is now (pages kept, not copied), 0 = no room */
void fa_free(u8 *p, u64 from, u64 n);       /* pages [from, from + n) of it */
int fa_is(const void *p);
void fa_drop(u8 *p, u64 from, u64 n);       /* pages [from, from + n) go, the addresses stay */
u8 *fa_reserve(u64 pages);                  /* only addresses (pages come with fa_fill_pages) */
int fa_fill_pages(u8 *p, u64 from, u64 to, int user);
int fa_present(const void *va);
u64 fa_take_old(u8 *va);                    /* the clock: 0 = stays, else its real page (free after a TLB flush) */
u64 kva_phys(const void *va);               /* the real address behind a kernel address (the files' area or the rest) */
u64 pages_alloc_user(u64 count);            /* the same for a program: leaves the kernel's reserve, 0 = no room */
u64 page_alloc_user(void);
int memory_used_percent(void);
int page_share(u64 addr);                   /* one more owner (fork): 0 = could not */
int page_shared(u64 addr);                  /* does somebody else own it too? */
void page_release(u64 addr);                /* one owner less: freed when it was the last */
int running_program(void);                  /* 1 = the kernel works for a program right now (a system call) */
extern volatile u64 memory_ran_out;          /* when a program last found no room (ms) */
void pages_free(u64 addr, u64 count);
void *kmalloc(u64 size);
void kfree(void *p);                        /* back to kmalloc (0 is fine) */
u64 memory_total(void);
u64 memory_free(void);
void map_range(u64 addr, u64 size, int write_combining);
u64 *kernel_pml4(void);

/* gfx.c: drawing at full resolution with true colour */
#include "gfx.h"

/* input.c: keyboard and mouse (PS/2) */
enum { IN_KEY = 1, IN_MOUSE = 2, IN_KEY_UP = 3, IN_MODS = 4 };   /* IN_KEY_UP: key = what its press gave */
#define K_SUPER 0x120           /* Windows key pressed */
#define K_SUPER_OPEN 0x121      /* (window system) Windows key let go alone: the start panel */
typedef struct {
    int type;
    int key;                    /* Unicode character or K_... */
    int ctrl, alt, shift;
    int dx, dy, buttons, wheel; /* mouse */
} InputEvent;
int input_init(void);           /* bit 0 = keyboard present, bit 1 = mouse present */
int input_poll(InputEvent *e);
int input_pending(void);
void input_poll_hardware(void);    /* with interrupts off */
void input_scancode(int byte);
int input_layout(void);             /* C_KEYS_... */
void input_layout_set(int layout);     /* a PS/2 set-1 scancode byte (also from USB keyboards) */
void input_f8(int down);
int input_f8_held_ms(void);
void input_key_event(int key, int ctrl, int alt, int shift);   /* from other keyboards (USB) */
void input_mouse_event(int dx, int dy, int buttons, int wheel);
/* one part on the PCI bus, as the device manager (hardware.c) saw it at start */
typedef struct {
    u8 bus, dev, fn, rev;
    u16 vendor, device;
    u32 cls;                /* class << 16 | subclass << 8 | interface, e.g. 0x0C0330 = USB 3 */
    u32 subsystem;
    i8 driver;              /* index in the driver table, -1 = none */
    i8 started;             /* 1 = running, 0 = not (yet), -1 = failed */
} HwPci;

/* usb.c: our own USB driver */
void usb_add_controller(const HwPci *p);   /* the device manager hands over a USB 3 controller */
int usb_init(void);                /* then: wait for the devices; 0 = no controller */
int usb_poll(void);                /* 1 = something happened */
void usb_service(void);            /* plugged in / out (kernel loop) */
int usb_trust_pending(char *what, int max, char *code);   /* 0 none, 1 mouse, 2 keyboard (type code) */
void usb_trust_answer(int yes);
int usb_devices_syscall(int what, char *out, int max, int allowed);
int net_debug_text(char *out, int max, int n);
int usb_list(char *out, int max);
/* hardware.c: the device manager -- the one way to everything that is hardware
   (except memory, processor and graphics card themselves). It reads the PCI
   list once at start, hands each part to the driver that wants it, and gives
   the sensors (temperature ...) to everyone who asks. */
void hardware_start(void);                    /* at start: read the PCI list, start the drivers */
int hardware_pci_count(void);
const HwPci *hardware_pci(int i);
int hardware_list(CHwDevice *out, int max);
int hardware_sensors(CHwSensor *out, int max);
int acpi_has_battery(void);                   /* acpi.c: do the PC's tables speak of one? */
/* power.c: battery, mains and the power button, through the ACPI module (drivers/acpi) */
void power_service(void);                     /* from the device manager, often */
void battery_get(CBattery *out);              /* what is known right now (does not wait) */
void battery_retry(void);
int power_light(int percent);                 /* the screen's light the ACPI way; 0 = this PC has none */
/* brightness.c: the screen's light */
void brightness_find(void);                   /* at start: the graphics chip's own light control */
void brightness_service(void);
void brightness_acpi(int percent);            /* power.c: there is (again) a light here; -1 = no, it does not work */
int brightness_get(void);
int brightness_real(void);                    /* 1 = the light itself, 0 = only the picture is darkened */
void brightness_set(int percent);
void brightness_key(int dir, int held);       /* a key: +1 brighter, -1 darker, 0 let go; held = 1: goes on until let go */
int brightness_shown(void);                   /* the small bar on the screen: percent, -1 = not now */
void hardware_service(void);
int usb_keyboards(void);           /* trusted USB keyboards */
int usb_disk_find(int nth);        /* USB sticks: index, -1 = none */
extern volatile int usb_sticks_seen;   /* goes up with every stick plugged in */
int usb_disk_read(int id, u64 lba, u32 count, void *buf);
int usb_disk_write(int id, u64 lba, u32 count, const void *buf);

/* disk.c: every drive in one list -- USB sticks and SSDs (NVMe) -- so the file system,
   the installer and "disks" read them all the same way */
typedef struct {
    char name[48];                      /* "Samsung SSD 990 PRO 2TB", "USB stick 0781:5581" */
    const char *kind;                   /* "NVMe SSD", "USB stick" */
    u32 block;                          /* bytes per block */
    u64 blocks;
    int unit;                           /* the driver's own number for it */
    int (*read)(int unit, u64 lba, u32 count, void *buf);    /* 0 = ok */
    int (*write)(int unit, u64 lba, u32 count, const void *buf);   /* 0 = this drive is read-only */
    int (*info)(int unit, char *out, int max);                     /* more about it (serial, health); may be 0 */
    int (*flush)(int unit);                                        /* the drive's cache to the cells; may be 0 */
    int write_all;              /* 1 = may write anywhere (a USB stick) */
    int allow_n;                /* else only into these block ranges (Colibri's own part) */
    u64 allow_first[4], allow_last[4];
    int gone;                   /* a stick that was pulled out */
} Drive;
int drive_add(const Drive *d);          /* its number, -1 = list full */
void drive_gone(const char *kind, int unit);   /* pulled out */
int drive_count(void);
const Drive *drive_get(int i);
int drive_read(int i, u64 lba, u32 count, void *buf);
int drive_write(int i, u64 lba, u32 count, const void *buf);   /* only inside an allowed range, else -1 */

/* --- On-disk formats (named fields, never bare byte offsets) ------------------------ */
typedef struct __attribute__((packed)) {        /* one of the 4 parts in an old MBR (block 0, from byte 446) */
    u8 status, chs_first[3], type, chs_last[3];
    u32 first, count;                           /* blocks */
} MbrPart;
#define MBR_PARTS 446                           /* where the 4 MbrParts start in block 0 */
_Static_assert(sizeof(MbrPart) == 16, "MBR layout");
typedef struct __attribute__((packed)) {        /* GPT header, block 1 (the backup: the drive's last block) */
    char sig[8];                                /* "EFI PART" */
    u32 revision, header_size, header_crc, reserved;
    u64 my_lba, alt_lba, first_usable, last_usable;
    u8 disk_guid[16];
    u64 table_lba;
    u32 count, entry_size, table_crc;
} GptHeader;                                    /* 92 bytes */
typedef struct __attribute__((packed)) {        /* one part in the GPT */
    u8 type[16], id[16];                        /* GUIDs as on the disk (first three fields little-endian) */
    u64 first, last, attrs;                     /* blocks, last included */
    u16 name[36];                               /* UTF-16 */
} GptEntry;                                     /* 128 bytes */
_Static_assert(sizeof(GptHeader) == 92 && sizeof(GptEntry) == 128, "GPT layout");
typedef struct __attribute__((packed)) {        /* FAT32 boot block */
    u8 jump[3];
    char oem[8];
    u16 bytes_per_block;
    u8 blocks_per_cluster;
    u16 reserved_blocks;
    u8 fats;
    u16 root_entries, blocks16;                 /* 0 on FAT32 */
    u8 media;
    u16 fat_size16, blocks_per_track, heads;    /* fat_size16: 0 on FAT32 */
    u32 hidden_blocks, blocks;
    u32 fat_size;
    u16 flags, version;
    u32 root_cluster;
    u16 fsinfo_block, backup_block;
    u8 reserved2[12];
    u8 drive, nt_reserved, ext_sig;
    u32 serial;
    char label[11], fs_type[8];                 /* "FAT32   " */
} Fat32Boot;                                    /* 90 bytes; 0x55 0xAA at 510 */
_Static_assert(sizeof(Fat32Boot) == 90, "FAT32 boot block layout");
typedef struct __attribute__((packed)) {        /* FAT32 FSInfo block: a note of the free space */
    char lead[4];                               /* "RRaA" */
    u8 reserved[480];
    char sig[4];                                /* "rrAa" */
    u32 free_count, next_free;
    u8 reserved2[12];
    u32 trail;                                  /* 0xAA550000 */
} FsInfo;
_Static_assert(sizeof(FsInfo) == 512, "FSInfo layout");
typedef struct __attribute__((packed)) {        /* one entry of a FAT32 folder */
    u8 name[11];                                /* "NOTES~1 TXT"; name[0]: ENTRY_END, ENTRY_GONE or a letter */
    u8 attr;                                    /* ATTR_... */
    u8 nt, made_tenth;
    u16 made_time, made_date, read_date;
    u16 cluster_high, time, date, cluster_low;  /* time, date: last change */
    u32 size;
} DirEntry;
typedef struct __attribute__((packed)) {        /* a piece of a long name: 13 letters, in front of its DirEntry */
    u8 order;                                   /* 1, 2, 3 ...; the last piece comes first, with LONG_LAST */
    u16 a[5];
    u8 attr, type, sum;                         /* attr = ATTR_LONG; sum: of the short name it belongs to */
    u16 b[6], zero, c[2];
} LongEntry;
_Static_assert(sizeof(DirEntry) == 32 && sizeof(LongEntry) == 32, "FAT32 folder layout");
enum { ENTRY_END = 0, ENTRY_GONE = 0xE5, LONG_LAST = 0x40,
       ATTR_LABEL = 0x08, ATTR_FOLDER = 0x10, ATTR_CHANGED = 0x20, ATTR_LONG = 0x0F };

/* A drive's whole part table in memory (disk.c); ents points to a shared 64 KB buffer */
typedef struct {
    int drive;
    u32 block, table_blocks;
    GptHeader head;
    GptEntry *ents;             /* head.count entries (entry_size 128: others are refused) */
} Gpt;
#define GPT_TABLE_MAX 512       /* entries a table buffer must hold (64 KB) */
int gpt_load(int drive, Gpt *g, GptEntry *table);   /* 1 = a valid GPT (both checksums right) */
int gpt_used(const Gpt *g, u32 i);
int drive_flush(int i);
void drive_allow(int i, u64 first, u64 last);    /* Colibri's own part: writing allowed there */
void drive_allow_reset(int i);                   /* back to: nowhere (sticks: everywhere) */
int disks_syscall(int what, int drive, u64 lba, char *out, int max, int sudo);   /* SYS_DISKS as text */
int nvme_start(int bus, int dev, int fn);   /* nvme.c: an NVMe SSD (only reads for now); 1 ok, -1 failed */
int ahci_start(int bus, int dev, int fn);   /* ahci.c: a SATA controller and its disks (only reads for now) */

/* rescue.c: the emergency console */
int rescue_console(int crashed);   /* 2 = "repair" was chosen after a crash */
void rescue_crash_info(const char *reason, u64 rip, int culprit, const char *culprit_name);

/* base.c: the clock on the mainboard */
typedef struct { int year, month, day, hour, minute, second; } Time;
void rtc_read(Time *t);         /* the PC's own clock, as it is */
/* The time to show: the PC clock moved into the chosen time zone (prefs
   system.clock_utc, system.tz_minutes, system.tz_dst: 0 none, 1 EU, 2 USA) */
void clock_read(Time *t);
i64 time_seconds(const Time *t);              /* seconds since 1970 */
void seconds_time(i64 s, Time *t);
int weekday(const Time *t);                   /* 0 = Sunday */

/* base.c: serial port for the log */
void serial_init(void);
void serial_putc(char c);

void reboot(void);

/* files.c: files in memory */
typedef struct Node {
    char name[256];                     /* up to 255 bytes, as on Linux (Python's packages have long names) */
    int is_dir;
    u8 *data;
    u64 size, capacity;         /* capacity = owned bytes (whole pages); 0 = data lives in stick memory */
    int dirty;                  /* changed: still has to be saved to the stick (fat.c) */
    int lazy;                   /* still only on the stick (more than fit at the start): node_ready reads it */
    struct FileMem *fm;         /* its pages are shown to programs (mmap): they stay while one still maps them */
    int paged;                  /* a big file from the stick, read piece by piece (1; 2 = being read whole) */
    u32 *chain, chain_n;        /* ... where its pieces lie on the stick */
    struct Node *parent, *child, *next;
} Node;
/* A file's pages that programs see through mmap (instead of a copy each). Kept as long as the file or a
   program uses them: a file that grows or goes away gets new pages, the old ones stay for the programs. */
typedef struct FileMem { u8 *data; u64 pages, size; int refs, owned; struct Node *node; } FileMem;   /* node: to fetch a missing piece (0 = none) */
FileMem *node_share(Node *k);   /* its pages for one more program (0 = cannot: then a copy); fm_unref when done */
void fm_unref(FileMem *fm);
int node_ready(Node *k);        /* its content in memory (a lazy file is read from the stick now): 1 = there */
int node_open_ready(Node *k);   /* the same when a program opens it: a big file only gets ready to be read piece by piece */
int node_load(Node *k, u64 pos, u64 len);   /* the pieces of [pos, pos + len) are there (a big file read piece by piece). 1 = yes */
u64 files_squeeze(u64 want);    /* memory short: pieces of big files nobody read lately go (they come again from the stick) */
int files_fault(u64 addr);      /* the kernel touched a missing piece: fetch it (1 = there) */
void files_init(BootInfo *info);
int node_rename(Node *k, const char *to);   /* mv: 0 or -C_E... */
int node_in_apps(Node *n);         /* inside /apps? (changing it needs sudo) */
int is_app_file(const char *name); /* ends in ".app" (a program), any case */
/* The program in an app folder: the file ending in ".app" (older apps: "program").
   out = full path; 1 = found */
int app_program(const char *dir, char *out, int max);
extern volatile int apps_changed;
extern volatile u64 apps_changed_at;
/* fat.c: saving to the stick */
extern int fat_on;
void fat_init(void);
int fat_format(int drive, u64 first, u64 blocks);                    /* install.c: a fresh FAT32 part */
int fat_install_copy(int drive, u64 first, int (*skip)(const char *path));   /* Colibri onto it; files copied or -1 */
void fat_changed(Node *n);
int fat_node_path(Node *n, char *out, int max);     /* "/desktop/a.txt" */
int fat_move_room(Node *n);                         /* may a file still on the stick move without being read? */
int fat_moved(Node *n, const char *from);           /* ... it did: only its entry moves at the next save. 0 = noted */
u32 *fat_chain(const char *path, u32 *n, int *busy);   /* a file's clusters (kmalloc'd), for reading it piece by piece */
int fat_read_span(const u32 *chain, u32 n, u64 pos, u64 len, u8 *dst, int *busy);   /* 0 = read */
u8 *fat_read_file_now(const char *path, u64 *size, int *busy);   /* fat_read_file without waiting (*busy = 1: try again) */
void process_name_now(char *out, int max);         /* the running program's name (smp.c's lock report) */
extern int bkl_call[];
void smp_lock_call(int *call, char *prog, int max);
void syscall_again(void);                           /* the running system call cannot go on now: it runs again a moment later */
void syscall_again_soon(void);                      /* the same, but at once after the others ran (a long job in steps) */
int fat_deleted(Node *n);          /* 0 = it will be gone on the stick too; -1 = no room: do not delete */
void fat_save_background(void);    /* on the stick soon, without waiting (fat.c) */
int fat_flush(void);               /* save everything now; 0 = ok */
u8 *fat_read_file(const char *path, u64 *size);   /* a file from where Colibri was started, into fresh pages; 0 = no */
void fat_save_log(void);           /* the log onto the stick now (before a risky step) */
/* The user's own files in /system on the stick (a reset erases all of these: reset.c) */
#define PREFS_FILE "/system/settings.db"
#define PREFS_BACKUP "/system/settings.bak"
#define USERS_FILE "/system/users.key"
#define OLD_KEY_FILE "/system/sudo.key"     /* the one password of older sticks */
#define WIFI_FILE "/system/wifi.txt"        /* the saved network */
#define LOG_FILE "/system/log.txt"          /* the log on the stick: read it on another computer */
#define BOOT_LOG_FILE "/system/boot-log.txt"  /* the first 20 seconds, kept until the next start */
#define LOG_BEFORE_FILE "/system/log-before.txt"  /* the log of the start before (after a sudden restart: what came last) */
#define NV_REPORT_FILE "/system/nvidia-report.txt"   /* "sudo gpu nvidia": the whole answer */
#define ONE_CORE_FILE "/system/onecore.txt"   /* on the stick: start with one core only (the way out of a restart loop) */
void fat_service(void);            /* from the kernel loop */
Node *node_find(const char *path);
Node *node_create(const char *path, int is_dir);
int node_delete(Node *n);
/* A whole file at once: folders on the way made, the file made or emptied, data in
   (saved to the stick a moment later). 0 or -C_E... */
int node_put(const char *path, const void *data, u64 len);
int name_ends_with(const char *name, const char *end);   /* "x.colibri", ".colibri": case does not matter */
int node_write(Node *n, u64 pos, const u8 *src, u64 len);
void node_truncate(Node *n, u64 size);
Node *node_root(void);
void files_changed(Node *n);

/* acpi.c, sudo.c */
extern u64 acpi_rsdp;
void acpi_poweroff(void);
void power_down(int restart);       /* save everything, then switch off or restart (does not come back) */
void sha256(const u8 *data, u64 n, u8 out[32]);
i64 sudo_call(u64 *until, const char *pw, const char *new_pw);
int sudo_has_password(void);
extern const char *const personal_files[];   /* reset.c: the person's own files (0 at the end) */
void ssh_service(void);             /* ssh.c: from the shell keeper */
int ssh_is_service(int pid);
void ssh_forget(const char *user, const char *key);     /* key = 0: every computer of this user */
i64 ssh_syscall(int pid, int what, CSsh *out, const char *code, int sudo);
#define BOOT_NOTE_FILE "/system/bootentry.todo"   /* install.c -> boot.c: make the boot menu entry */
int install_syscall(int what, int option, u64 size_mb, char *out, int max);
int update_look(CUpdate *u);        /* update.c: is there a newer Colibri on a stick? */
int update_run(CUpdate *u);         /* install it and restart (returns only when it failed) */
void update_service(void);          /* from the kernel loop: a notice when a stick brings one */
void system_reset(void);            /* reset.c: erase everything of the user, restart (does not return) */
int sudo_check(const char *pw);     /* a sudo password: 1 right, 0 wrong, -1 wait, -2 locked (10 wrong) */
int sudo_check_user(int user, const char *pw);   /* lock screen: that user's password, same answers */
void pw_fingerprint(const u8 salt[16], const char *pw, u8 out[32]);
/* users.c */
void users_init(void);
void users_ensure(void);
int users_count(void);
int users_current(void);
const char *users_name(int i);
u32 users_rights(int i);
int users_has_pw(int i);
int users_find(const char *name);
int users_sudo_protected(void);
int users_sudo_password(const char *pw);
int users_login_password(int i, const char *pw);
void users_set_own_password(const char *pw);
i64 users_add(const char *name, const char *pw, u32 rights);
i64 users_delete(const char *name, int files_too);
i64 users_set_rights(const char *name, u32 rights);
i64 users_set_password(const char *name, const char *pw);
void users_translate(char *path, int max);
int users_denied(const char *path, int sudo);
i64 users_list(CUser *out, int max);
void users_switch(int i);
void run_autostart(void);
void process_kill_all_programs(void);
void process_kill_others(void);                 /* every program but the calling one (before a reset) */
int process_user(int pid);        /* who started it (users.c index), -1 unknown */
int sudo_rescue_check(const char *pw);   /* emergency console when locked: 1 right, 0 wrong, -2 no tries left */
int sudo_fails(void);
int sudo_locked_out(void);
int sudo_rescue_tries_left(void);
i64 sudo_wait_seconds(void);
int compositor_lock(void);          /* show the lock screen (needs a password) */
int net_devices(u32 *out, int max); /* network cards found: pairs (vendor | device << 16, class) */
int gpu_syscall(int what, char *user_out, int max, int sudo);   /* nvidia.c: graphics cards, Nvidia driver */
void gpu_service(void);            /* from the kernel loop: watches over the Nvidia driver's worker */
int gpu_driver_works(void);        /* 1 = the worker is in the driver right now */
const char *hw_vendor(u32 vendor);  /* hardware.c: the maker of a PCI part ("Intel"), "" = not known */

/* process.c: programs */
void processes_init(void);
/* A driver's worker: a kernel thread on the last core, with interrupts on and without the
   kernel lock -- the rest of Colibri goes on beside it. What it needs from the kernel it
   does between irq_save and irq_restore, like everyone else. */
struct Thread *worker_start(const char *name, void (*fn)(void));   /* 0 = no room */
void worker_sleep(u64 ms);                             /* (the worker itself) until worker_wake or ms over, 0 = no limit */
void worker_wake(struct Thread *t);
void worker_look(struct Thread *t, void (*fn)(Frame *f));   /* at its next timer tick: fn sees where it stands */
void worker_stop(struct Thread *t);                    /* never runs again */
typedef struct ModuleRun ModuleRun;                    /* module.c: the safety net around a driver module */
ModuleRun **thread_guard(void);                        /* the running thread's net (0 = none) */
void module_alive(void);                               /* (in a module's bridge) it is still working */
void module_rest(u64 ms);                              /* (a driver's loop) waits on purpose: not counted as hanging */
u64 module_quiet(ModuleRun *run);                      /* ms since its last sign of life, 0 = not in the module */
int module_hangs(ModuleRun *run, struct Thread *worker, u64 limit);   /* quiet that long: worker stopped, 1 */
int process_start(const char *path);
int process_start_with(const char *path, const char *arg);
int process_start_args(const char *path, int argc, const char *const *argv, const void *setup);   /* setup: StartSetup (process.c) or 0 */
void process_allow_sudo(int pid, u64 ms);         /* only for programs the kernel starts itself */
int user_string(u64 a, char *dst, int max);       /* a text from the running program: 0 = not readable */
int process_sudo_now(void);                        /* the running program may use sudo now (typed it, or no password to type) */
void process_kill(int pid, const char *reason);
void process_reap(void);
Frame *schedule(Frame *f);
Frame *syscall_dispatch(Frame *f);
int user_fault(Frame *f);
void kernel_wait(u64 until);
void kernel_wake(void);
int process_post_event(int pid, CEvent *e);
int process_count(void);
int process_list(CProcess *list, int max);
u64 user_map(u64 *pml4, u64 virt, u64 pages, int executable);
void user_unmap(u64 *pml4, u64 virt, u64 pages);
u64 *process_pml4(int pid);
u64 current_user_phys(u64 va);                  /* where the running program's page really is; 0 = not there */
u64 user_map_phys(int pid, u64 phys, u64 pages);
void user_unmap_phys(int pid, u64 virt, u64 pages);
int process_path_is(int pid, const char *path);
int process_app(int pid, char *out, int max);
void packages_tick(void);                       /* services.c: the bundled packages (/system/packages) */
int process_path_starts(int pid, const char *prefix);
int process_name(int pid, char *out, int max);
int process_current(char *name, int max);   /* running program, 0 = kernel */
void scheduler_start(void);       /* cpu.c: timer interrupt may now switch processes */
int schedule_needed(void);        /* process.c */

/* compositor.c: windows, desktop, glass */
void compositor_init(void);
void compositor_loop(void);
int window_create(int pid, int width, int height, const char *title, u64 *user_buf);
int window_present(int pid, int id, int x, int y, int w, int h);
int window_close(int pid, int id);
int window_set_title(int pid, int id, const char *title);
int window_resize(int pid, int id, int w, int h, u64 *user_buf);
void windows_remove_process(int pid);
int window_move(int pid, int id, int x, int y);
int window_cursor_show(int pid, int visible);    /* SYS_CURSOR */
int windows_list(CWindowInfo *list, int max);
int window_action(int id, int action);
int window_fullscreen_ask(int pid, int id, int on);   /* a program, for its own window */
int window_glass_top(int pid, int id, int px);
int dnd_start(int pid, int kind, const char *text, int len, const u32 *pixels, int size);   /* drag and drop (compositor.c) */
int dnd_image_bytes(int size);
int dnd_get(int pid, int *kind, char *out, int max);
int dnd_accept(int pid, int yes);
int window_min_size(int pid, int id, int w, int h);
int window_cursor_image(int pid, int id, const u32 *px, int w, int h, int hx, int hy);   /* its own mouse pointer (0: none) */
int window_shown_for(int pid, int id, int for_pid);   /* SYS_WINDOW_FOR */
int window_title_color(int pid, int id, u32 color);
int window_menu_set(int pid, int id, const char *text, int len);
int window_menu_get(int id, char *out, int max);
int window_menu_pick(int id, int item);
int setting_get(int nr);
void setting_set(int nr, int value);
/* prefs.c: the settings store (/system/settings.db) */
void prefs_load(void);
int prefs_get(const char *key, int *type, void *out, int max);
i64 prefs_get_int(const char *key, i64 fallback);
/* lang.c: the system language. tr("English") -> the text in the chosen language */
const char *tr(const char *s);
int lang_get(void);                 /* C_LANG_... */
int lang_set(int lang);             /* 1 = done (the caller tells the windows) */
int lang_by_code(const char *code); /* "de" -> C_LANG_DE, -1 = unknown */
void lang_init(void);
int prefs_set(const char *key, int type, const void *value, int len);
void prefs_set_int(const char *key, int type, i64 value);
int prefs_entry(int index, char *key, int *type);
void prefs_reset(void);
void prefs_forget(const char *prefix);
i64 prefs_syscall_get(const char *proc, const char *key, void *buf, int max);
i64 prefs_syscall_set(const char *proc, int sudo, const char *key, int type, const void *buf, int len);
void toast(const char *text);
/* services.c: programs that run for others (each package's service.txt) */
void services_needed(const char *program);
void services_tick(void);
i64 services_syscall(int what, int index, const char *name, CService *out, int sudo);
void compositor_hold(int on);       /* 1: the programs' windows wait, the kernel draws alone */
void work_screen(int permille, const char *text, const char *note);   /* then: black, a text, a bar */
int screen_locked(void);
/* capture.c: programs that see the screen (the person allowed it) */
int capture_bar(void);                  /* pid of the open capture bar, -1 = none */
void capture_bar_open(int toggle);      /* Win+I */
int capture_bar_slides(void);           /* the bar of Win+I is open: its pid, else -1 */
i64 capture_ask(int pid, const char *text, int bar);
void capture_damage(int x0, int y0, int x1, int y1);    /* this part of the picture is new (real pixels) */
void capture_unlocked(void);
void capture_process_gone(int pid);
int capture_list(CCaptureUse *u);
i64 capture_syscall(int pid, int what, int id, const char *text, CCapture *c, int bar, int core);
/* network (net.c) */
void net_init(void);
void net_service(void);
void net_use_wifi(const char *name, const u8 *mac, int (*send)(const void *, int), int (*recv)(u8 *), int (*link)(void));
int net_cable_up(void);
void wifi_service(void);                                     /* wifi.c */
int wifi_syscall(int what, char *buf, int max, int *wait);  /* *wait = 1: call again (its worker is busy) */
void module_catch(Frame *f);                 /* module.c: a crash inside a driver module */
int net_busy(void);
void net_info(CNetInfo *o);
int net_dns(const char *name, u32 *ip);
int net_ping_start(u32 ip);
int net_ping_result(int seq);
int net_ping_start_ttl(u32 ip, int ttl);                      /* traceroute: only ttl routers far */
int net_ping_result_ex(int seq, u32 *from, int *kind);        /* + who answered, and how (0 / 11 / 3) */
int net_tcp_open(int pid, u32 ip, int port);
int net_tcp_status(int pid, int h);
int net_tcp_readable(int pid, int h);
int net_tcp_send(int pid, int h, const u8 *data, int len);
int net_tcp_recv(int pid, int h, u8 *out, int max);
void net_tcp_close(int pid, int h);
int net_tcp_listen(int pid, int port);       /* others may connect to this PC: -> listen handle */
int net_tcp_accept(int pid, int l, u32 *ip, u32 *port);   /* who did: -> connection handle, -C_EAGAIN = nobody */
void net_tcp_unlisten(int pid, int l);
void net_process_gone(int pid);
void notify_from_program(const char *program_path, const char *name, const char *text);
int compositor_power_later(int mode, int seconds);
void compositor_set_devices(int devices);
void compositor_redraw_all(void);

/* guard.c: crash protection -- crash report, hardware errors, watchdog, self-tests */
typedef void (*GuardSay)(const char *line);
typedef int (*GuardBusy)(int percent);      /* show progress; 1 = stop (Esc) */
void guard_init(void);                      /* machine checks on (right after the IDT) */
void guard_boot(void);                      /* after files_init: bad memory pages, function names */
void guard_heartbeat(void);                 /* the kernel loop is alive (compositor loop) */
void smp_lock_stats(u64 *held_us, u64 *wait_us, void **where);   /* smp.c: longest lock hold / wait since the last call */
/* smp.c: one user at a time for a slow device, without keeping the kernel lock while it
   waits for the hardware (usb.c, ahci.c, nvme.c, fat.c's saving) */
typedef struct { volatile int held; } DevLock;
void smp_standstill_begin(int (*busy)(void));       /* the emergency console owns the PC (smp.c) */
void smp_standstill_end(void);
int fat_busy(void);
int usb_busy(void);
int devlock_try(DevLock *l);                    /* 1 = got it */
int devlock_take(DevLock *l);                   /* waits (max 30 s, never on the crash screen); 0 = not got.
                                                   With the kernel lock it gives that away while it waits: pointers
                                                   looked up before may be stale after it (smp.c says what to do) */
void kernel_lock_keep(int on);
void vault_release(void);
u64 memory_shared(void);                        /* memory.c: bytes of pages with more than one owner */
u64 fa_used(void);
u64 files_memory(void);                         /* files.c: bytes the files' contents take in memory */
int fat_save_text(char *out, int max);          /* fat.c: how saving to the stick goes, as a line */                              /* memory.c: bytes of files kept in memory */
u64 zip_pages(void), zip_bytes(void);           /* zip.c: packed pages, and what they take */                       /* guard.c: the card's memory is its driver's now */                  /* 1 ... 0: devlock_take keeps the kernel lock (if held), fails if busy */
void devlock_give(DevLock *l);
int irq_enabled(void);                          /* 1 = interrupts on: this core does not hold the kernel lock */
void guard_pet(void);                       /* long legit work: "not frozen" */
int guard_lock_hangs(u64 waiting_since_ms, int holder_core);   /* (smp.c, while waiting for the kernel lock) */
int panic_froze(const char *reason);         /* the crash screen for a hang (guard.c) */
void smp_take_over(void);                    /* this core owns the PC now (the hang watchdog) */
int guard_tick(Frame *f);                   /* timer interrupt: the watchdog; 1 = repaired, schedule */
int guard_msr_fault(Frame *f);              /* a probed MSR is missing: skip it */
void guard_hw_fault(Frame *f);              /* machine check (18) / NMI (2): what broke */
const char *guard_hw_reason(void);          /* 0 = this is no hardware crash */
const char *guard_hw_text(void);
void guard_where(u64 addr, char *out, int max);
void guard_nested_fault(void);              /* a fault inside the crash screen's own work */
void guard_report_make(const char *reason, Frame *f, int culprit, const char *culprit_name);
const char *guard_report(int *len);
int guard_report_save(void);                /* 0 = saved in /system/crashes */
const char *guard_report_name(void);
int guard_simulate(int kind, const char *who);
void guard_test(const char *what, GuardSay out, GuardBusy busy);
int guard_disk_info(CDiskInfo *o);
void guard_status(GuardSay out);
