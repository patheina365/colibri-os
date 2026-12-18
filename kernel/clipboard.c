/* Colibri OS -- the clipboard: the text copied last, for every program.
   One piece of text in the kernel. It is gone when the user signs out
   (process_kill_all_programs) and when the PC restarts. */

static u8 *clip_text;
static u64 clip_n, clip_pages;
static int user_ok(u64 a, u64 n);

static void clipboard_clear(void) {
    if (clip_pages) {
        memset(clip_text, 0, clip_n);           /* it may have been a password */
        pages_free((u64)clip_text, clip_pages);
    }
    clip_text = 0;
    clip_n = clip_pages = 0;
}

static i64 clipboard_set(u64 text, u64 n) {
    u64 pages = (n + PAGE_SIZE - 1) / PAGE_SIZE;
    if (n > C_CLIPBOARD_MAX) return -C_E2BIG;
    if (n && !user_ok(text, n)) return -C_EFAULT;
    clipboard_clear();
    if (!n) return 0;
    clip_text = (u8 *)pages_alloc(pages);
    if (!clip_text) return -C_ENOMEM;
    clip_pages = pages;
    clip_n = n;
    memcpy(clip_text, (const void *)text, n);
    return 0;
}

static i64 clipboard_get(u64 out, u64 max) {
    u64 n = clip_n < max ? clip_n : max;
    if (n && !user_ok(out, n)) return -C_EFAULT;
    memcpy((void *)out, clip_text, n);
    return clip_n;
}
