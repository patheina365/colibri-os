/* Colibri OS -- the crash screen.
   Instead of freezing or simply restarting, Colibri shows a dead hummingbird
   (from the Colibri font, tools/deadbird.py) and says clearly what happened
   and where. Enter restarts, F8 opens the emergency console (rescue.c). */
#include "kernel.h"
#include "deadbird_data.h"

static int panic_active;
static int panic_screen_ok;

void panic_screen_ready(void) { panic_screen_ok = 1; }

static const char *exception_name(u64 vector) {
    switch (vector) {
    case 0: return "Division by zero";
    case 1: return "Debug exception";
    case 2: return "Hardware emergency signal (NMI)";
    case 3: return "Breakpoint";
    case 4: return "Overflow";
    case 5: return "Bound range exceeded";
    case 6: return "Invalid instruction";
    case 7: return "FPU not available";
    case 8: return "Double fault";
    case 10: return "Invalid task state segment (TSS)";
    case 11: return "Segment not present";
    case 12: return "Stack fault";
    case 13: return "General protection fault";
    case 14: return "Access to memory that is not there (page fault)";
    case 16: return "Floating-point error (x87)";
    case 17: return "Misaligned access";
    case 18: return "Hardware error in the processor (machine check)";
    case 19: return "Floating-point error (SIMD)";
    }
    return "Unknown exception";
}

static int pd_dry, pd_regs = 1;        /* panic_draw: measuring only / with the registers */

static void centered(int y, const char *t, int font, Color c) {
    if (pd_dry) return;
    gfx_text((screen_w - text_width(t, font)) / 2, y, t, font, c);
}

/* A long text over several centred lines; returns the y below it */
static int wrapped(int y, const char *t, int font, Color c, int lh) {
    char line[200];
    int maxw = screen_w - 80;
    while (*t) {
        int n = 0, cut = 0;
        while (t[n] && n < 198) {
            n++;
            if (t[n] == ' ' || !t[n]) {
                memcpy(line, t, n);
                line[n] = 0;
                if (text_width(line, font) > maxw) break;
                cut = n;
            }
        }
        if (!cut) cut = n;                      /* one very long word */
        memcpy(line, t, cut);
        line[cut] = 0;
        centered(y, line, font, c);
        y += lh;
        t += cut;
        while (*t == ' ') t++;
    }
    return y;
}

/* A broken part (hardware error) gets a bird in random, changing colours */
static u32 bird_seed = 0xC011B21u;
static Color vivid(void) {
    u32 h, f, r, g, b;
    bird_seed = bird_seed * 1103515245u + 12345u;
    h = (bird_seed >> 8) % 1536;
    f = h % 256;
    switch (h / 256) {
    case 0: r = 255; g = f; b = 0; break;
    case 1: r = 255 - f; g = 255; b = 0; break;
    case 2: r = 0; g = 255; b = f; break;
    case 3: r = 0; g = 255 - f; b = 255; break;
    case 4: r = f; g = 0; b = 255; break;
    default: r = 255; g = 0; b = 255 - f; break;
    }
    return RGB(r, g, b);
}

static void bird_draw(int x, int y, int hw) {
    if (pd_dry) return;
    if (!hw) {
        gfx_mask(x, y, DEADBIRD_W, DEADBIRD_H, deadbird, DEADBIRD_2X_W, DEADBIRD_2X_H, deadbird_2x, RGB(255, 255, 255));
        return;
    }
    for (int i = 0, bh = (DEADBIRD_H + 5) / 6; i < 6; i++) {     /* six stripes, each its own colour */
        gfx_clip(x, y + i * bh, DEADBIRD_W, bh);
        gfx_mask(x, y, DEADBIRD_W, DEADBIRD_H, deadbird, DEADBIRD_2X_W, DEADBIRD_2X_H, deadbird_2x, vivid());
    }
    gfx_clip(0, 0, 0, 0);
}

static const char *panic_status;               /* e.g. "Saving the crash report ..." */

/* Draws the crash page from y on (or only measures it, pd_dry); returns the y below it */
static int panic_body(const char *reason, Frame *f, int hw, int y) {
    char line[200];
    int lh = font_height(FONT_MONO) + 4;
    u64 cr2 = 0;
    const Color dim = RGB(150, 150, 150), dimmer = RGB(95, 95, 95);
    __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
    bird_draw((screen_w - DEADBIRD_W) / 2, y, hw);
    y += DEADBIRD_H + 40;
    centered(y, "Colibri had to stop", FONT_TITLE, RGB(255, 255, 255));
    y += 52 + 8;
    centered(y, reason, FONT_BOLD, RGB(220, 220, 220));
    y += 34;
    if (hw && guard_hw_text()) y = wrapped(y, guard_hw_text(), FONT_MONO, RGB(255, 170, 80), lh) + 12;
    if (f) {
        if (!(f->cs & 3)) {
            char where[140];
            guard_where(f->rip, where, sizeof(where));
            format(line, sizeof(line), "In: %s", where);
            centered(y, line, FONT_MONO, RGB(200, 200, 200));
            y += lh;
        }
        if (f->vector == 14)
            format(line, sizeof(line), "Address %p (%s, %s)   at %p", cr2, (f->error & 2) ? "write" : "read",
                   (f->error & 16) ? "execute" : (f->error & 1) ? "forbidden" : "not present", f->rip);
        else
            format(line, sizeof(line), "At %p   error %lx   vector %lu", f->rip, f->error, f->vector);
        centered(y, line, FONT_MONO, dim);
        y += lh + 18;
    }
    if (f && !pd_regs) {                        /* no room (big letters): the registers are in the report */
        centered(y, "(The processor registers are in the report: F8, then report.)", FONT_MONO, dimmer);
        y += lh + 18;
    } else if (f) {
        format(line, sizeof(line), "RAX %p  RBX %p  RCX %p  RDX %p", f->rax, f->rbx, f->rcx, f->rdx);
        centered(y, line, FONT_MONO, dimmer); y += lh;
        format(line, sizeof(line), "RSI %p  RDI %p  RBP %p  RSP %p", f->rsi, f->rdi, f->rbp, f->rsp);
        centered(y, line, FONT_MONO, dimmer); y += lh;
        format(line, sizeof(line), "R8  %p  R9  %p  R10 %p  R11 %p", f->r8, f->r9, f->r10, f->r11);
        centered(y, line, FONT_MONO, dimmer); y += lh;
        format(line, sizeof(line), "R12 %p  R13 %p  R14 %p  R15 %p", f->r12, f->r13, f->r14, f->r15);
        centered(y, line, FONT_MONO, dimmer); y += lh;
        format(line, sizeof(line), "CS %lx   FLAGS %lx", f->cs, f->rflags);
        centered(y, line, FONT_MONO, dimmer); y += lh + 18;
    }
    y += 16;
    if (panic_status) centered(y, panic_status, FONT_BOLD, RGB(255, 210, 110));
    else centered(y, "Enter  save the report and restart          F8  emergency console", FONT_BOLD, RGB(255, 255, 255));
    y += 30;
    centered(y, "Take a photo of this: it shows what went wrong.", FONT_NORMAL, dim);
    return y + font_height(FONT_NORMAL) + 4;
}

static void panic_draw(const char *reason, Frame *f, int hw) {
    int h, y;
    gfx_pixel_begin();                          /* big pixels: the screen gets smaller -- measure after this */
    pd_dry = 1;                                 /* measure first: everything must fit on the screen */
    pd_regs = 1;
    h = panic_body(reason, f, hw, 0);
    if (h > screen_h - 16) { pd_regs = 0; h = panic_body(reason, f, hw, 0); }
    pd_dry = 0;
    y = (screen_h - h) / 2;
    if (y < 8) y = 8;
    gfx_clip(0, 0, 0, 0);
    gfx_fill(0, 0, screen_w, screen_h, RGB(0, 0, 0));
    panic_body(reason, f, hw, y);
    gfx_pixel_end();
    cursor_set(-100, -100);
    gfx_close(0);                               /* (a driver may have closed the screen) */
    gfx_invalidate_all();
    gfx_present();
}

/* 1 = repaired: the guilty program was ended, the system goes on */
static int panic_report(const char *reason, Frame *f) {
    InputEvent e;
    char culprit_name[32] = "";
    int culprit, hw;
    u64 next_colour = 0;
    cli();
    smp_stop_others();                          /* the other cores stand still while the crash screen shows */
    if (panic_active++) { guard_nested_fault(); halt_forever(); }   /* fault inside the crash screen */
    hw = guard_hw_reason() != 0;                /* a broken part (machine check, NMI) */
    if (hw) reason = guard_hw_reason();
    /* Did it happen while the kernel worked for a program? Then ending that
       program can repair it. (Not when the kernel's own part or the hardware broke.) */
    culprit = !hw && f && (f->cs & 3) == 0 ? process_current(culprit_name, sizeof(culprit_name)) : 0;
    rescue_crash_info(reason, f ? f->rip : 0, culprit, culprit_name);
    if (f) klog("PANIC: %s (vector %lu) at %p", reason, f->vector, f->rip);
    else klog("PANIC: %s", reason);
    guard_report_make(reason, f, culprit, culprit_name);   /* the whole report (guard.c) */
    if (!panic_screen_ok) halt_forever();
    panic_status = 0;
    panic_draw(reason, f, hw);
    while (input_poll(&e)) ;
    for (;;) {
        /* interrupts are off: fetch the keys ourselves */
        input_poll_hardware();
        while (input_poll(&e)) {
            if (e.type != IN_KEY) continue;
            if (e.key == K_ENTER) {
                panic_status = ON_DRIVE("Saving the crash report on the stick ...", "Saving the crash report on the SSD ...");
                panic_draw(reason, f, hw);
                guard_report_save();            /* /system/crashes/crash-<date>-<time>.txt */
                reboot();
            }
            if (e.key == K_F8) {
                if (rescue_console(1) == 2) {
                    process_kill(culprit, "it crashed the system -- ended by repair");
                    klog("Repaired: %s ended, system goes on", culprit_name);
                    panic_active = 0;
                    gfx_clip(0, 0, 0, 0);
                    compositor_redraw_all();
                    smp_resume_others();
                    return 1;
                }
                panic_draw(reason, f, hw);
            }
        }
        if (hw && time_ms() >= next_colour) {   /* the bird changes its colours */
            next_colour = time_ms() + 400;
            panic_draw(reason, f, hw);
        }
        for (int i = 0; i < 200; i++) io_wait();
    }
}

int panic_frame(Frame *f) { return panic_report(exception_name(f->vector), f); }
void panic(const char *reason) { panic_report(reason, 0); halt_forever(); }
int panic_froze(const char *reason) { return panic_report(reason, 0); }
