/* Included by usb.c. Enumeration, endpoint events and removal run with
   the USB lock. The sound worker only borrows a device while holding it.
   The first page of xfer is for control; the following pages are unused
   on an audio device. All DMA packets fit inside its aligned 64 KB. */
#define UA_ISOCH (5u << 10 | 1u << 31 | 1u << 5)   /* Isoch, schedule ASAP, completion */
static int ua_dci(int addr) { return 2 * (addr & 15) + (addr >> 7); }

static void ua_setup(UsbDev *d, const u8 *cfg, int len) {
    UsbAudio *a = &d->audio;
    UaFormat *fmt = &a->fmt;
    if (!ua_find(cfg, len, d->speed, fmt)) return;
    if (fmt->protocol) {
        u8 rate[4] = {0};
        /* Never retune a clock shared with another function. */
        if (control(d, 0xA1, 1, 0x100, (u16)(fmt->clock << 8 | fmt->control), 4, rate) < 0) goto fail;
        fmt->rate = (int)ua_le(rate, 4);
        if (fmt->rate != 48000 && fmt->rate != 44100) goto fail;
    }
    if (configure_endpoint(d, ua_dci(fmt->addr), 1, fmt->mps, fmt->interval, &a->out) < 0) goto fail;
    if (fmt->feedback && configure_endpoint(d, ua_dci(fmt->feedback), 5, fmt->fb_mps, fmt->fb_interval, &a->fb) < 0) goto fail;
    if (control(d, 1, 11, (u16)fmt->alt, (u16)fmt->iface, 0, 0) < 0) goto fail;
    if (fmt->rate_control) {
        u8 hz[3] = {(u8)fmt->rate, (u8)(fmt->rate >> 8), 0};
        if (control(d, 0x22, 1, 0x100, (u16)fmt->addr, 3, hz) < 0) {
            control(d, 1, 11, 0, (u16)fmt->iface, 0, 0);
            goto fail;
        }
    }
    format(a->name, sizeof(a->name), "USB Audio %04x:%04x (port %d.%d", d->vid, d->pid, (int)(d->x - hcs) + 1, d->root_port);
    int n = (int)strlen(a->name);
    if (d->parent >= 0) n += format(a->name + n, sizeof(a->name) - n, ".%x", d->route);
    format(a->name + n, sizeof(a->name) - n, ")");
    a->rate = (u32)fmt->rate << 16;
    a->ready = 1;
    klog("Sound: %s, UAC%d, %d Hz, %d channels, %d bits", a->name, fmt->protocol ? 2 : 1,
         fmt->rate, fmt->channels, fmt->bits);
    ua_changed();
    return;
fail:
    klog("Sound: USB %04x:%04x could not start its playback interface", d->vid, d->pid);
}

/* Retire packets in ring order. Ring underrun (14) has no packet and is
   normal when a sound ends. Feedback is samples per (micro)frame. */
static void ua_complete(UsbDev *d, int dci, const Trb *event) {
    UsbAudio *a = &d->audio;
    UaFormat *fmt = &a->fmt;
    int code = event->s >> 24;
    if (!a->ready || code == 14 || code == 15) return;
    if (dci == ua_dci(fmt->addr)) {
        if (a->queued) a->queued--;
        a->progress = time_ms();
        if (code == 1) a->errors = 0;
        else if (++a->errors >= 16) {
            klog("Sound: %s stopped (USB error %d)", a->name, code);
            a->ready = 0;
            ua_changed();
        }
    } else if (fmt->feedback && dci == ua_dci(fmt->feedback)) {
        a->fb_pending = 0;
        int n = fmt->fb_mps - (int)(event->s & 0xFFFFFF);
        if ((code != 1 && code != 13) || (n != 3 && n != 4)) return;
        u64 rate = (u64)ua_le(d->xfer + 4096, n) * (d->speed == 1 ? 1000 : 8000);
        if (n == 3) rate <<= 2;            /* 10.14 -> 16.16 */
        u64 normal = (u64)fmt->rate << 16;
        if (rate > normal * 98 / 100 && rate < normal * 102 / 100) a->rate = (u32)rate;
    }
}

/* Keep 16 ms ahead. Slot stride scales with interval: at high speed
   128 packets of 64 bytes, at full speed 16 packets of 512 bytes. */
static int ua_pump(UsbDev *d) {
    UsbAudio *a = &d->audio;
    UaFormat *fmt = &a->fmt;
    int depth = 128 >> fmt->interval, stride = 64 << fmt->interval;
    int hz = 8000 >> fmt->interval, added = 0;
    u64 now = time_ms();
    if (a->queued && now - a->progress > 1000) {
        klog("Sound: %s stopped answering", a->name);
        a->ready = 0;
        ua_changed();
        return 0;
    }
    if (sound_busy()) a->until = now + 80;
    if (now >= a->until) {
        /* No samples waiting. Let the mixer retire empty, closed streams
           and report only the packets that are still on the bus. */
        i16 idle[2];
        sound_mix(idle, 1, (u32)(a->queued * 48000 / hz));
        return a->queued != 0;
    }
    if (fmt->feedback && !a->fb_pending) {
        ring_push(&a->fb, (u64)(d->xfer + 4096), fmt->fb_mps, UA_ISOCH);
        a->fb_pending = 1;
        barrier();
        d->x->db[d->slot] = ua_dci(fmt->feedback);
    }
    while (a->queued < depth) {
        i16 mix[2 * 64];
        u8 *buf = d->xfer + 8192 + a->next * stride;
        a->fraction += a->rate;
        int frames = (int)(a->fraction / ((u64)hz << 16));
        a->fraction %= (u64)hz << 16;
        int cap = (fmt->mps < stride ? fmt->mps : stride) / (fmt->channels * fmt->bytes);
        if (frames > cap) frames = cap;
        int take = (a->phase + frames * 48000u) / fmt->rate;
        sound_mix(mix, take, (u32)(a->queued * 48000 / hz));
        int bytes = ua_pack(fmt, buf, mix, frames, &a->phase);
        ring_push(&a->out, (u64)buf, (u32)bytes, UA_ISOCH);
        a->next = (a->next + 1) % depth;
        if (!a->queued) a->progress = now;
        a->queued++;
        added++;
    }
    if (added) {
        barrier();
        d->x->db[d->slot] = ua_dci(fmt->addr);
    }
    return 1;
}
