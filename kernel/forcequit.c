/* Colibri OS -- when the memory is full: end programs, never crash.

   A program that needs a page while memory is full does not die: it waits (process.c,
   user_fault) and this window comes up, drawn by the kernel itself, so it works even when
   every program waits. It lists the programs with what they use; "End" ends one, its
   memory comes back, and the waiting programs simply go on. Ctrl+Shift+Esc opens it any
   time. Before it gets that far, at 90 % a notification warns once. */

#define FQ_W 580
#define FQ_ROWS 8
#define FQ_ROW_H 46

static int fq_open, fq_auto, fq_warned;
static u64 fq_closed_at, fq_ok_since, fq_last, fq_ended_at;
static int fq_n, fq_pid[FQ_ROWS], fq_wait[FQ_ROWS];
static char fq_name[FQ_ROWS][32];
static u64 fq_bytes[FQ_ROWS];

static int fq_h(void) { return 150 + (fq_n ? fq_n : 1) * FQ_ROW_H + 60; }
static void fq_rect(int *x, int *y) { *x = (screen_w - FQ_W) / 2; *y = (screen_h - fq_h()) / 2 - 30; if (*y < 20) *y = 20; }
static int fq_full(void) { return memory_ran_out && ticks - memory_ran_out < 2000; }
static void fq_refresh(void) { fq_n = process_memory_list(fq_pid, fq_name, fq_bytes, fq_wait, FQ_ROWS); }
static void fq_dirty(void) { int x, y; fq_rect(&x, &y); mark_dirty(x - 40, y - 40, FQ_W + 80, fq_h() + 120); }

static void fq_show(int automatic) {
    if (fq_open) return;
    fq_open = 1; fq_auto = automatic; fq_ok_since = 0;
    fq_refresh();
    fq_dirty();
}
static void fq_close(void) {
    if (!fq_open) return;
    fq_dirty();
    fq_open = 0;
    fq_closed_at = ticks;
}

static void fq_button(int x, int y, int w, const char *label, Color bg, Color fg) {
    gfx_round_rect(x, y, w, 32, 9, bg);
    gfx_text(x + (w - text_width(label, FONT_BOLD)) / 2, y + 8, label, FONT_BOLD, fg);
}

static void draw_force_quit(void) {
    int x, y, h, k;
    char line[160];
    u64 total = memory_total() / (1024 * 1024), used = (memory_total() - memory_free()) / (1024 * 1024);
    Color soft = cfg_dark ? RGB(160, 164, 178) : RGB(96, 100, 112);
    if (!fq_open || locked) return;
    fq_rect(&x, &y);
    h = fq_h();
    gfx_drop_shadow(x, y, FQ_W, h, 20, 30, 120, 10);
    glass_panel(x, y, FQ_W, h, 20, 1);
    gfx_text(x + 28, y + 24, tr(fq_full() ? "The memory is full" : "End programs"), FONT_LARGE, text_color());
    format(line, sizeof(line), tr("%d %% of the memory in use (%lu of %lu MB)."), memory_used_percent(), used, total);
    gfx_text(x + 28, y + 64, line, FONT_NORMAL, text_color());
    gfx_text(x + 28, y + 88, tr(fq_full() ? "Programs that need more are waiting. End one, and the others go on."
                                          : "A program that hangs or uses too much: end it here."), FONT_NORMAL, soft);
    for (k = 0; k < fq_n; k++) {
        int ry = y + 130 + k * FQ_ROW_H;
        format(line, sizeof(line), "%lu MB", fq_bytes[k] / (1024 * 1024));
        gfx_text(x + 28, ry + 8, fq_name[k], FONT_BOLD, text_color());
        if (fq_wait[k]) gfx_text(x + 220, ry + 8, tr("waits for memory"), FONT_NORMAL, RGB(230, 140, 40));
        gfx_text(x + FQ_W - 150 - text_width(line, FONT_NORMAL), ry + 8, line, FONT_NORMAL, soft);
        fq_button(x + FQ_W - 128, ry, 100, tr("End"), RGB(220, 60, 60), RGB(255, 255, 255));
    }
    if (!fq_n) gfx_text(x + 28, y + 138, tr("No programs are open."), FONT_NORMAL, soft);
    gfx_text(x + 28, y + h - 44, tr("Ctrl+Shift+Esc opens this window any time."), FONT_NORMAL, soft);
    fq_button(x + FQ_W - 128, y + h - 52, 100, tr("Close"), cfg_dark ? RGB(70, 72, 84) : RGB(225, 227, 235), text_color());
}

static void force_quit_glass(void) { int x, y; if (fq_open && !locked) { fq_rect(&x, &y); include_glass(x, y, FQ_W, fq_h()); } }

/* A click: 1 = it was for this window */
static int force_quit_click(void) {
    int x, y, h;
    if (!fq_open || locked) return 0;
    fq_rect(&x, &y);
    h = fq_h();
    if (mx < x || mx >= x + FQ_W || my < y || my >= y + h) return 0;
    for (int k = 0; k < fq_n; k++) {
        int ry = y + 130 + k * FQ_ROW_H;
        if (mx >= x + FQ_W - 128 && mx < x + FQ_W - 28 && my >= ry && my < ry + 32) {
            if (ticks - fq_ended_at < 700) return 1;   /* the rows moved up: a quick second click must not end the next one */
            fq_ended_at = ticks;
            process_kill(fq_pid[k], "you ended it");
            fq_refresh();
            fq_dirty();
            return 1;
        }
    }
    if (mx >= x + FQ_W - 128 && mx < x + FQ_W - 28 && my >= y + h - 52 && my < y + h - 20) fq_close();
    return 1;
}

/* A key: 1 = it was for this window */
static int force_quit_key(InputEvent *e) {
    if (e->key == K_ESC && e->ctrl && e->shift) { if (fq_open) fq_close(); else fq_show(0); return 1; }
    if (fq_open && e->key == K_ESC) { fq_close(); return 1; }
    return 0;
}

/* From the compositor's loop: warn early, open when memory is full, keep the numbers fresh */
static void force_quit_tick(void) {
    int pct;
    if (ticks - fq_last < 500) return;
    fq_last = ticks;
    pct = memory_used_percent();
    for (int k = 0; k < 16 && memory_used_percent() >= 85; k++)        /* short: pack what nobody touched lately (vm.c) */
        if (!memory_squeeze(512)) break;
    {   /* say now and then how much is packed */
        static u64 told;
        if (zip_pages() && ticks - told > 10000) { told = ticks; klog("Memory: %lu pages packed into %lu KB", zip_pages(), zip_bytes() >> 10); }
    }
    if (pct >= 90 && !fq_warned) {
        char t[200];
        fq_warned = 1;
        format(t, sizeof(t), tr("The memory is almost full (%d %%). Close programs you do not need -- Ctrl+Shift+Esc shows them all."), pct);
        toast(t);
    }
    if (pct < 80) fq_warned = 0;
    if (fq_full() && !fq_open && (!fq_closed_at || ticks - fq_closed_at > 15000)) fq_show(1);
    if (!fq_open) return;
    if (fq_auto) {                              /* opened by itself: goes again once all is well for 5 s */
        if (fq_full() || pct >= 95) fq_ok_since = 0;
        else if (!fq_ok_since) fq_ok_since = ticks;
        else if (ticks - fq_ok_since > 5000) { fq_close(); fq_closed_at = 0; return; }
    }
    fq_dirty();
    fq_refresh();
    fq_dirty();
}
