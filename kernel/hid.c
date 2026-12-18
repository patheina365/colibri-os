/* Colibri OS -- reading HID descriptions (see hid.h).

   A description is a list of short items. Each says either
     - a setting that stays ("Global": which page of names, how many bits ...),
     - a name for the next fields ("Local": Usage, Usage Minimum/Maximum),
     - or "here come fields" ("Main": Input, Collection, End Collection).
   We walk through it, count bits per message number, and note where the
   keyboard keys and the mouse movements sit. */
#include "hid.h"

#define PG_DESKTOP 0x01
#define PG_KEYS 0x07
#define PG_BUTTONS 0x09
#define PG_CONSUMER 0x0C
#define PG_DIGITIZER 0x0D

/* bits from a message, lowest bit first; bits beyond its end count as 0 */
static uint32_t get_bits(const uint8_t *r, int len, int pos, int size) {
    uint32_t v = 0;
    for (int i = 0; i < size; i++) {
        int b = pos + i;
        if (b / 8 < len && (r[b / 8] >> (b % 8)) & 1) v |= 1u << i;
    }
    return v;
}
static int get_signed(const uint8_t *r, int len, int pos, int size) {
    uint32_t v = get_bits(r, len, pos, size);
    if (size > 0 && size < 32 && (v >> (size - 1)) & 1) return (int)v - (1 << size);
    return (int)v;
}

typedef struct { uint32_t page; int lmin, lmax, rsize, rcount, rid; } Globals;

/* The walk through a description: the settings that stay, the names for the next Main item,
   and which device (keyboard, mouse, touch pad) the fields belong to now */
typedef struct {
    HidMap *m;
    Globals g, stack[4];
    int sp, depth, kb_cur, ms_cur, kb_locked, ms_locked, tp_cur, finger;
    uint32_t us[32], umin, umax;
    int nus, has_min;
} Walk;

/* the name of field k of a Main item: its own, else from Usage Minimum/Maximum, else (repeat_last) the last one */
static uint32_t usage_at(const Walk *w, int k, int repeat_last) {
    if (k < w->nus) return w->us[k];
    if (w->has_min) return w->umin + (uint32_t)k <= w->umax ? w->umin + (uint32_t)k : 0;
    return repeat_last && w->nus ? w->us[w->nus - 1] : 0;
}

/* start empty: nothing found, every place -1 */
static void map_clear(HidMap *m) {
    int k;
    uint8_t *p = (uint8_t *)m;
    for (k = 0; k < (int)sizeof(*m); k++) p[k] = 0;
    for (k = 0; k < 8; k++) m->mod_pos[k] = -1;
    m->keys_pos = m->bm_pos = m->btn_pos = m->x_pos = m->y_pos = m->w_pos = m->cs_pos = -1;
    m->tp_count_pos = m->tp_btn_pos = m->mode_pos = m->sel_pos[0] = m->sel_pos[1] = -1;
    for (k = 0; k < HID_FINGERS; k++) m->tp_tip[k] = m->tp_cid[k] = m->tp_x[k] = m->tp_y[k] = -1;
}

/* a Global item: a setting that stays */
static void item_global(Walk *w, int tag, uint32_t u, int s) {
    Globals *g = &w->g;
    if (tag == 0) g->page = u;
    else if (tag == 1) g->lmin = s;
    else if (tag == 2) g->lmax = s;
    else if (tag == 7) g->rsize = u > 32 ? 32 : (int)u;             /* (no real device needs more: a forged one */
    else if (tag == 8) { g->rid = (int)(u & 255); w->m->ids = 1; }
    else if (tag == 9) g->rcount = u > 1024 ? 1024 : (int)u;        /*  must not count for ever or overflow the positions) */
    else if (tag == 10 && w->sp < 4) w->stack[w->sp++] = *g;
    else if (tag == 11 && w->sp > 0) *g = w->stack[--w->sp];
}

/* a Local item: a name for the next fields */
static void item_local(Walk *w, int tag, int size, uint32_t u) {
    uint32_t full = size == 4 ? u : (w->g.page << 16) | u;
    if (tag == 0 && w->nus < 32) w->us[w->nus++] = full;
    else if (tag == 1) { w->umin = full; w->has_min = 1; }
    else if (tag == 2) w->umax = full;
}

/* Collection: an "application" is a whole device inside; a "finger" inside a touch pad */
static void item_collection(Walk *w, uint32_t u) {
    HidMap *m = w->m;
    int k;
    if (w->depth == 0 && u == 1) {   /* "application": a whole device inside */
        uint32_t app = w->nus ? w->us[0] : 0;
        w->kb_cur = w->ms_cur = w->tp_cur = 0;
        if (app == (PG_DIGITIZER << 16 | 0x05) && !m->tp) { w->tp_cur = 1; w->finger = -1; m->tp_n = 0; }   /* a touch pad */
        if ((app == 0x00010006 || app == 0x00010007) && !m->kb) {
            w->kb_cur = 1; w->kb_locked = 0;
            for (k = 0; k < 8; k++) m->mod_pos[k] = -1;
            m->keys_pos = m->bm_pos = -1; m->bm_n = 0;
        }
        if ((app == 0x00010002 || app == 0x00010001) && !m->ms) {
            w->ms_cur = 1; w->ms_locked = 0;
            m->btn_pos = m->x_pos = m->y_pos = m->w_pos = -1; m->btn_n = 0;
        }
    }
    else if (w->tp_cur && u == 2 && w->nus && w->us[0] == (PG_DIGITIZER << 16 | 0x22) && w->finger < HID_FINGERS - 1) w->finger++;   /* "finger" */
    w->depth++;
}

/* End Collection: at the end of an application, is what was found there usable? */
static void item_end_collection(Walk *w) {
    HidMap *m = w->m;
    if (w->depth > 0) w->depth--;
    if (w->depth == 0) {
        if (w->kb_cur && (m->keys_pos >= 0 || m->bm_pos >= 0)) m->kb = 1;
        if (w->ms_cur && m->x_pos >= 0 && m->y_pos >= 0) m->ms = 1;
        if (w->tp_cur) {             /* usable: at least one finger with all it needs */
            for (int k = 0; k <= w->finger && k < HID_FINGERS; k++)
                if (m->tp_tip[k] >= 0 && m->tp_x[k] >= 0 && m->tp_y[k] >= 0) m->tp_n = k + 1; else break;
            m->tp = m->tp_n > 0 && m->tp_xmax > 0 && m->tp_ymax > 0;
        }
        w->kb_cur = w->ms_cur = w->tp_cur = 0;
    }
}

/* Feature: settings the device can be given (the touch pad's "Input Mode" and its selection) */
static void item_feature(Walk *w, int *featpos) {
    HidMap *m = w->m;
    const Globals *g = &w->g;
    int id = g->rid, start = featpos[id];
    featpos[id] += g->rsize * g->rcount;
    for (int k = 0; k < g->rcount; k++) {
        uint32_t us_k = usage_at(w, k, 1);
        if (us_k == (PG_DIGITIZER << 16 | 0x52) && m->mode_pos < 0) { m->mode_id = id; m->mode_pos = start + k * g->rsize; m->mode_size = g->rsize; }
        if ((us_k == (PG_DIGITIZER << 16 | 0x57) || us_k == (PG_DIGITIZER << 16 | 0x58)) && m->sel_pos[us_k & 1 ? 0 : 1] < 0) {
            m->sel_id = id;
            m->sel_pos[us_k & 1 ? 0 : 1] = start + k * g->rsize;
        }
    }
    if (m->mode_pos >= 0) m->mode_len = 1 + (featpos[m->mode_id] + 7) / 8;
    if (m->sel_pos[0] >= 0 || m->sel_pos[1] >= 0) m->sel_len = 1 + (featpos[m->sel_id] + 7) / 8;
}

/* Input fields with special keys, in whichever part they are */
static void input_special(Walk *w, int id, int start, int variable) {
    HidMap *m = w->m;
    const Globals *g = &w->g;
    uint32_t first = w->has_min ? w->umin : w->nus ? w->us[0] : 0;
    int list = !variable && g->rsize <= 16, bright = 0, k;
    if ((first >> 16) != PG_CONSUMER || !(list || g->rsize == 1)) return;
    for (k = 0; k < w->nus; k++) bright |= w->us[k] == (PG_CONSUMER << 16 | HID_BRIGHTER);
    bright |= w->has_min && w->umin <= (PG_CONSUMER << 16 | HID_BRIGHTER) && w->umax >= (PG_CONSUMER << 16 | HID_DARKER);
    if (m->cs && id != m->cs_id && bright && !m->cs_bright) {   /* several messages: the one with the brightness keys */
        m->cs = m->cb_n = 0;
        m->cs_pos = -1;
    }
    if (!m->cs || id == m->cs_id) {
        m->cs = 1; m->cs_id = id; m->cs_bright |= bright;
        if (list && m->cs_pos < 0) {
            m->cs_pos = start; m->cs_n = g->rcount; m->cs_size = g->rsize;
            m->cs_umin = (int)(first & 0xFFFF); m->cs_lmin = g->lmin;
        }
        for (k = 0; !list && k < g->rcount && m->cb_n < 16; k++) {
            uint32_t us_k = usage_at(w, k, 0);
            if ((us_k >> 16) != PG_CONSUMER) continue;
            m->cb_pos[m->cb_n] = start + k; m->cb_use[m->cb_n++] = (int)(us_k & 0xFFFF);
        }
    }
}

/* Input fields of a keyboard: modifier bits, one bit per key, or a list of pressed keys */
static void input_keyboard(Walk *w, int id, int start, int variable) {
    HidMap *m = w->m;
    const Globals *g = &w->g;
    if (variable) {
        for (int k = 0; k < g->rcount; k++) {
            uint32_t us_k = usage_at(w, k, 1);
            int pos = start + k * g->rsize, uid = (int)(us_k & 0xFFFF);
            if ((us_k >> 16) != PG_KEYS || g->rsize != 1) continue;
            m->kb_id = id; w->kb_locked = 1;
            if (uid >= 0xE0 && uid <= 0xE7) m->mod_pos[uid - 0xE0] = pos;
            else if (uid >= 4 && uid < 0xE0) {
                if (m->bm_pos < 0) { m->bm_pos = pos; m->bm_min = uid; m->bm_n = 1; }
                else if (pos == m->bm_pos + m->bm_n && uid == m->bm_min + m->bm_n) m->bm_n++;
            }
        }
    } else {
        uint32_t first = w->has_min ? w->umin : w->nus ? w->us[0] : 0;
        if ((first >> 16) == PG_KEYS && m->keys_pos < 0 && g->rsize <= 16) {
            m->kb_id = id; w->kb_locked = 1;
            m->keys_pos = start; m->keys_n = g->rcount; m->keys_size = g->rsize;
            m->keys_umin = (int)(first & 0xFFFF); m->keys_lmin = g->lmin;
        }
    }
}

/* Input fields of the touch pad: per finger, and for all */
static void input_touchpad(Walk *w, int id, int start, int relative) {
    HidMap *m = w->m;
    const Globals *g = &w->g;
    for (int k = 0; k < g->rcount; k++) {
        uint32_t us_k = usage_at(w, k, 1);
        int pos = start + k * g->rsize, f = w->finger;
        m->tp_id = id;
        if (us_k == (PG_DIGITIZER << 16 | 0x54)) { m->tp_count_pos = pos; m->tp_count_size = g->rsize; }
        else if (us_k == (PG_BUTTONS << 16 | 1) && g->rsize == 1) m->tp_btn_pos = pos;
        else if (f < 0) continue;
        else if (us_k == (PG_DIGITIZER << 16 | 0x42) && g->rsize == 1) m->tp_tip[f] = pos;
        else if (us_k == (PG_DIGITIZER << 16 | 0x51)) { m->tp_cid[f] = pos; m->tp_cid_size = g->rsize; }
        else if (us_k == (PG_DESKTOP << 16 | 0x30) && !relative) { m->tp_x[f] = pos; m->tp_xy_size = g->rsize; if (g->lmax > m->tp_xmax) m->tp_xmax = g->lmax; }
        else if (us_k == (PG_DESKTOP << 16 | 0x31) && !relative) { m->tp_y[f] = pos; if (g->lmax > m->tp_ymax) m->tp_ymax = g->lmax; }
    }
}

/* Input fields of a mouse: buttons, movement, wheel */
static void input_mouse(Walk *w, int id, int start, int relative) {
    HidMap *m = w->m;
    const Globals *g = &w->g;
    for (int k = 0; k < g->rcount; k++) {
        uint32_t us_k = usage_at(w, k, 1);
        int pos = start + k * g->rsize, uid = (int)(us_k & 0xFFFF), page = (int)(us_k >> 16);
        if (page == PG_BUTTONS && g->rsize == 1) {
            if (uid == 1) { m->btn_pos = pos; m->btn_n = 1; m->ms_id = id; w->ms_locked = 1; }
            else if (m->btn_pos >= 0 && uid == m->btn_n + 1 && pos == m->btn_pos + m->btn_n) m->btn_n++;
        } else if (page == PG_DESKTOP && relative) {
            if (uid == 0x30) { m->x_pos = pos; m->x_size = g->rsize; }
            else if (uid == 0x31) { m->y_pos = pos; m->y_size = g->rsize; }
            else if (uid == 0x38) { m->w_pos = pos; m->w_size = g->rsize; }
            else continue;
            m->ms_id = id; w->ms_locked = 1;
        }
    }
}

/* Input: fields. Count their bits and note those of the devices we are inside of */
static void item_input(Walk *w, uint32_t u, int *bitpos) {
    HidMap *m = w->m;
    int id = w->g.rid, start = bitpos[id];
    int constant = u & 1, variable = u & 2, relative = u & 4;
    bitpos[id] += w->g.rsize * w->g.rcount;
    if (!constant && w->g.rcount) input_special(w, id, start, variable);
    if (!constant && w->kb_cur && !(w->kb_locked && id != m->kb_id)) input_keyboard(w, id, start, variable);
    if (!constant && w->tp_cur && variable) input_touchpad(w, id, start, relative);
    if (!constant && w->ms_cur && variable && !(w->ms_locked && id != m->ms_id)) input_mouse(w, id, start, relative);
}

int hid_parse(const uint8_t *d, int len, HidMap *m) {
    static int bitpos[256], featpos[256];     /* input / feature bits so far, per message number */
    Walk w = {0};
    int i = 0, k;

    for (k = 0; k < 256; k++) bitpos[k] = featpos[k] = 0;
    map_clear(m);
    w.m = m;
    w.finger = -1;

    while (i < len) {
        int b = d[i], size, type, tag;
        uint32_t u = 0;
        int s;
        if (b == 0xFE) {                      /* long item: skip */
            if (i + 1 >= len) break;
            i += 3 + d[i + 1];
            continue;
        }
        size = (b & 3) == 3 ? 4 : (b & 3);
        type = (b >> 2) & 3;
        tag = b >> 4;
        if (i + 1 + size > len) break;
        for (k = 0; k < size; k++) u |= (uint32_t)d[i + 1 + k] << (8 * k);
        s = size == 1 ? (int8_t)u : size == 2 ? (int16_t)u : (int)u;
        i += 1 + size;

        if (type == 1) item_global(&w, tag, u, s);
        else if (type == 2) item_local(&w, tag, size, u);
        else if (type == 0) {                 /* Main */
            if (tag == 10) item_collection(&w, u);
            else if (tag == 12) item_end_collection(&w);
            else if (tag == 11 && w.g.rsize > 0 && w.g.rsize <= 32) item_feature(&w, featpos);
            else if (tag == 8 && w.g.rsize > 0 && w.g.rsize <= 32) item_input(&w, u, bitpos);
            w.nus = 0; w.has_min = 0; w.umin = w.umax = 0;   /* names count only for one Main item */
        }
    }
    if (!m->ids) m->kb_id = m->ms_id = m->cs_id = m->tp_id = m->mode_id = m->sel_id = 0;
    if (m->tp && m->mode_pos < 0) m->tp = 0;           /* it cannot be switched to fingers: stays a mouse */
    return m->kb || m->ms || m->cs || m->tp;
}

static void put_bits(uint8_t *r, int pos, int size, uint32_t v) {
    for (int i = 0; i < size; i++) {
        int b = pos + i;
        if (v >> i & 1) r[b / 8] |= (uint8_t)(1 << (b % 8)); else r[b / 8] &= (uint8_t)~(1 << (b % 8));
    }
}

int hid_touch_switch(const HidMap *m, int what, uint8_t *out, int max) {
    int len = what ? m->sel_len : m->mode_len, k;
    if (!m->tp || len < 2 || len > max) return 0;
    for (k = 0; k < len; k++) out[k] = 0;
    out[0] = (uint8_t)(what ? m->sel_id : m->mode_id);
    if (!what) put_bits(out + 1, m->mode_pos, m->mode_size, 3);           /* 3: "touchpad", 0 would be "mouse" */
    else for (k = 0; k < 2; k++) if (m->sel_pos[k] >= 0) put_bits(out + 1, m->sel_pos[k], 1, 1);
    return len;
}

/* the message's own part (after its number); 0 = not the wanted number */
static const uint8_t *body(const HidMap *m, int id, const uint8_t *r, int *len) {
    if (!m->ids) return r;
    if (*len < 1 || r[0] != id) return 0;
    (*len)--;
    return r + 1;
}

int hid_keyboard(const HidMap *m, const uint8_t *r, int len, uint8_t out[8]) {
    int n = 2, k;
    if (!m->kb || !(r = body(m, m->kb_id, r, &len))) return 0;
    for (k = 0; k < 8; k++) out[k] = 0;
    for (k = 0; k < 8; k++)
        if (m->mod_pos[k] >= 0 && get_bits(r, len, m->mod_pos[k], 1)) out[0] |= (uint8_t)(1 << k);
    if (m->keys_pos >= 0)
        for (k = 0; k < m->keys_n && n < 8; k++) {
            int v = (int)get_bits(r, len, m->keys_pos + k * m->keys_size, m->keys_size);
            int usage = v - m->keys_lmin + m->keys_umin;
            if (usage >= 1 && usage <= 3) return 0;     /* "too many keys at once": ignore */
            if (usage >= 4 && usage < 0xE0) out[n++] = (uint8_t)usage;
            else if (usage >= 0xE0 && usage <= 0xE7) out[0] |= (uint8_t)(1 << (usage - 0xE0));
        }
    if (m->bm_pos >= 0)
        for (k = 0; k < m->bm_n && n < 8; k++)
            if (get_bits(r, len, m->bm_pos + k, 1)) out[n++] = (uint8_t)(m->bm_min + k);
    return 1;
}

int hid_touch(const HidMap *m, const uint8_t *r, int len, HidFinger f[HID_FINGERS], int *button) {
    int n, k, count;
    if (!m->tp || !(r = body(m, m->tp_id, r, &len))) return -1;
    /* All fingers in one message ("count" says how many places are filled), or one finger per message
       (the first says the count, the next ones 0): then only the first place counts */
    count = m->tp_count_pos >= 0 ? (int)get_bits(r, len, m->tp_count_pos, m->tp_count_size) : m->tp_n;
    n = count > 0 ? (count < m->tp_n ? count : m->tp_n) : 1;
    *button = m->tp_btn_pos >= 0 ? (int)get_bits(r, len, m->tp_btn_pos, 1) : 0;
    for (k = 0; k < n; k++) {
        f[k].down = (int)get_bits(r, len, m->tp_tip[k], 1);
        f[k].x = (int)get_bits(r, len, m->tp_x[k], m->tp_xy_size);
        f[k].y = (int)get_bits(r, len, m->tp_y[k], m->tp_xy_size);
        f[k].id = m->tp_cid[k] >= 0 ? (int)get_bits(r, len, m->tp_cid[k], m->tp_cid_size) : k;
    }
    return n;
}

int hid_special(const HidMap *m, const uint8_t *r, int len, int *key) {
    int k;
    if (!m->cs || !(r = body(m, m->cs_id, r, &len))) return 0;
    *key = 0;
    if (m->cs_pos >= 0)
        for (k = 0; k < m->cs_n && !*key; k++) {
            int v = (int)get_bits(r, len, m->cs_pos + k * m->cs_size, m->cs_size);
            if (v >= m->cs_lmin && v) *key = v - m->cs_lmin + m->cs_umin;
        }
    for (k = 0; k < m->cb_n && !*key; k++) if (get_bits(r, len, m->cb_pos[k], 1)) *key = m->cb_use[k];
    return 1;
}

int hid_pointer(const HidMap *m, const uint8_t *r, int len, int *dx, int *dy, int *buttons, int *wheel) {
    int k;
    if (!m->ms || !(r = body(m, m->ms_id, r, &len))) return 0;
    *dx = get_signed(r, len, m->x_pos, m->x_size);
    *dy = get_signed(r, len, m->y_pos, m->y_size);
    *wheel = m->w_pos >= 0 ? get_signed(r, len, m->w_pos, m->w_size) : 0;
    *buttons = 0;
    for (k = 0; k < m->btn_n && k < 3; k++)
        if (get_bits(r, len, m->btn_pos + k, 1)) *buttons |= 1 << k;
    return 1;
}
