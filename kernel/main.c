/* Colibri OS -- the kernel starts.
   The order matters: first protection against faults (IDT), then our own
   memory, then the screen, then the timer and input. */
#include "kernel.h"

static int boot_devices;

void run_autostart(void) {
    Node *k = node_find("/system/autostart.txt");
    u64 i = 0;
    if (!k) return;
    while (i < k->size) {
        char line[128];
        int n = 0;
        while (i < k->size && k->data[i] != '\n' && k->data[i] != '\r' && n < 127) line[n++] = k->data[i++];
        line[n] = 0;
        i++;
        if (n && line[0] == '/') process_start(line);
    }
}

/* While starting: a quiet screen that says what is happening right now --
   if something hangs, a photo shows where. */
static void boot_status(const char *what) {
    char line[96];
    int w = screen_w, h = screen_h;
    gfx_clip(0, 0, w, h);
    gfx_fill(0, 0, w, h, RGB(22, 24, 34));
    gfx_text(w / 2 - 60, h / 2 - 40, "Colibri", FONT_TITLE, RGB(240, 242, 248));
    format(line, sizeof(line), "%s", what);
    gfx_text(w / 2 - 60, h / 2 + 20, line, FONT_NORMAL, RGB(150, 155, 175));
    gfx_clip(0, 0, 0, 0);
    gfx_present();
    klog("Start: %s", what);
}

BootInfo *start_info;

void kernel_main(BootInfo *info) {
    start_info = info;
    serial_init();
    klog("Colibri OS %s -- kernel starting", VERSION);
    cpu_init();
    smp_cpu_setup(&cpus[0]);            /* GS: the boot core's own data (this_cpu); after cpu_init, which reloads GS */
    interrupts_init();
    klog("Processor: %s", cpu_name);
    guard_init();                       /* hardware errors (machine checks) on */

    acpi_rsdp = info->rsdp;
    memory_init(info);
    cpu_park_other_cores();             /* before the firmware's memory is reused (cpu.c) */
    memory_release_boot_services(info);
    klog("Memory: %lu MB free of %lu MB", memory_free() >> 20, memory_total() >> 20);

    gfx_init(info->width, info->height, info->pitch, info->fb_addr, info->bgr);
    boot_status("Starting ...");
    if (gfx_scale == 2) klog("Retina: %d x %d points, drawn twice as fine", screen_w, screen_h);
    panic_screen_ready();
    klog("Screen: %d x %d at %p", info->width, info->height, info->fb_addr);
    if (info->native) klog("Screen: the monitor's own resolution (sharp)");
    else if (info->edid_w) klog("Screen: monitor wants %u x %u, the firmware has no such mode", info->edid_w, info->edid_h);
    else klog("Screen: monitor did not say its resolution");
    klog("Started from %s, part at block %lu", info->boot_removable ? "a USB stick" : "a built-in drive", info->boot_start);
    if (info->boot_note[0]) klog("Start program: %s", info->boot_note);
    if (info->read_later) klog("Start program: the firmware could not read %d file(s) whole -- Colibri reads them itself when opened", info->read_later);

    files_init(info);
    guard_boot();                       /* leave out bad memory pages, load function names */
    timer_init(1000);
    processes_init();
    boot_devices = input_init();
    boot_status("Looking for USB devices ...");
    hardware_start();                   /* the device manager: every part to its driver */
    msi_selftest();                     /* test machine only: does a device's ring (MSI) arrive? (pci.c) */
    usb_init();
    boot_status("Starting the network ...");
    net_init();
    boot_status(ON_DRIVE("Opening the stick ...", "Opening the SSD ..."));
    fat_init();
    boot_status("Starting the desktop ...");
    klog("Keyboard %s, mouse %s", (boot_devices & 1) ? "present" : "missing", (boot_devices & 2) ? "present" : "missing");

    compositor_set_devices(boot_devices);
    compositor_init();
    scheduler_start();
    run_autostart();
    klog("Ready.");
    smp_start();                       /* wake the other cores (smp.c) */
    gfx_helpers_start();               /* the screen's helpers on them (helpers.c) */
    compositor_loop();
}
