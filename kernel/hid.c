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

int hid_parse(const uint8_t *d, int len, HidMap *m) {
    static int bitpos[256], featpos[256];     /* input / feature bits so far, per message number */
    Globals g = {0}, stack[4];
    int sp = 0, depth = 0, kb_cur = 0, ms_cur = 0, kb_locked = 0, ms_locked = 0, tp_cur = 0, finger = -1;
    uint32_t us[32], umin = 0, umax = 0;
    int nus = 0, has_min = 0, i = 0, k;

    for (k = 0; k < 256; k++) bitpos[k] = featpos[k] = 0;
    {   /* start empty */
        uint8_t *p = (uint8_t *)m;
        for (k = 0; k < (int)sizeof(*m); k++) p[k] = 0;
    }
    for (k = 0; k < 8; k++) m->mod_pos[k] = -1;
    m->keys_pos = m->bm_pos = m->btn_pos = m->x_pos = m->y_pos = m->w_pos = m->cs_pos = -1;
    m->tp_count_pos = m->tp_btn_pos = m->mode_pos = m->sel_pos[0] = m->sel_pos[1] = -1;
    for (k = 0; k < HID_FINGERS; k++) m->tp_tip[k] = m->tp_cid[k] = m->tp_x[k] = m->tp_y[k] = -1;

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

        if (type == 1) {                      /* Global */
            if (tag == 0) g.page = u;
            else if (tag == 1) g.lmin = s;
            else if (tag == 2) g.lmax = s;
            else if (tag == 7) g.rsize = (int)u;
            else if (tag == 8) { g.rid = (int)(u & 255); m->ids = 1; }
            else if (tag == 9) g.rcount = (int)u;
            else if (tag == 10 && sp < 4) stack[sp++] = g;
            else if (tag == 11 && sp > 0) g = stack[--sp];
        } else if (type == 2) {               /* Local */
            uint32_t full = size == 4 ? u : (g.page << 16) | u;
            if (tag == 0 && nus < 32) us[nus++] = full;
            else if (tag == 1) { umin = full; has_min = 1; }
            else if (tag == 2) umax = full;
        } else if (type == 0) {               /* Main */
            if (tag == 10) {                  /* Collection */
                if (depth == 0 && u == 1) {   /* "application": a whole device inside */
                    uint32_t app = nus ? us[0] : 0;
                    kb_cur = ms_cur = tp_cur = 0;
                    if (app == (PG_DIGITIZER << 16 | 0x05) && !m->tp) { tp_cur = 1; finger = -1; m->tp_n = 0; }   /* a touch pad */
                    if ((app == 0x00010006 || app == 0x00010007) && !m->kb) {
                        kb_cur = 1; kb_locked = 0;
                        for (k = 0; k < 8; k++) m->mod_pos[k] = -1;
                        m->keys_pos = m->bm_pos = -1; m->bm_n = 0;
                    }
                    if ((app == 0x00010002 || app == 0x00010001) && !m->ms) {
                        ms_cur = 1; ms_locked = 0;
                        m->btn_pos = m->x_pos = m->y_pos = m->w_pos = -1; m->btn_n = 0;
                    }
                }
                else if (tp_cur && u == 2 && nus && us[0] == (PG_DIGITIZER << 16 | 0x22) && finger < HID_FINGERS - 1) finger++;   /* "finger" */
                depth++;
            } else if (tag == 12) {           /* End Collection */
                if (depth > 0) depth--;
                if (depth == 0) {
                    if (kb_cur && (m->keys_pos >= 0 || m->bm_pos >= 0)) m->kb = 1;
                    if (ms_cur && m->x_pos >= 0 && m->y_pos >= 0) m->ms = 1;
                    if (tp_cur) {             /* usable: at least one finger with all it needs */
                        for (k = 0; k <= finger && k < HID_FINGERS; k++)
                            if (m->tp_tip[k] >= 0 && m->tp_x[k] >= 0 && m->tp_y[k] >= 0) m->tp_n = k + 1; else break;
                        m->tp = m->tp_n > 0 && m->tp_xmax > 0 && m->tp_ymax > 0;
                    }
                    kb_cur = ms_cur = tp_cur = 0;
                }
            } else if (tag == 11 && g.rsize > 0 && g.rsize <= 32) {  /* Feature: settings the device can be given */
                int id = g.rid, start = featpos[id];
                featpos[id] += g.rsize * g.rcount;
                for (k = 0; k < g.rcount; k++) {
                    uint32_t us_k = k < nus ? us[k] : has_min ? (umin + (uint32_t)k <= umax ? umin + (uint32_t)k : 0) : nus ? us[nus - 1] : 0;
                    if (us_k == (PG_DIGITIZER << 16 | 0x52) && m->mode_pos < 0) { m->mode_id = id; m->mode_pos = start + k * g.rsize; m->mode_size = g.rsize; }
                    if ((us_k == (PG_DIGITIZER << 16 | 0x57) || us_k == (PG_DIGITIZER << 16 | 0x58)) && m->sel_pos[us_k & 1 ? 0 : 1] < 0) {
                        m->sel_id = id;
                        m->sel_pos[us_k & 1 ? 0 : 1] = start + k * g.rsize;
                    }
                }
                if (m->mode_pos >= 0) m->mode_len = 1 + (featpos[m->mode_id] + 7) / 8;
                if (m->sel_pos[0] >= 0 || m->sel_pos[1] >= 0) m->sel_len = 1 + (featpos[m->sel_id] + 7) / 8;
            } else if (tag == 8 && g.rsize > 0 && g.rsize <= 32) {   /* Input: fields */
                int id = g.rid, start = bitpos[id];
                int constant = u & 1, variable = u & 2, relative = u & 4;
                bitpos[id] += g.rsize * g.rcount;
                if (!constant && g.rcount) {  /* special keys, in whichever part they are */
                    uint32_t first = has_min ? umin : nus ? us[0] : 0;
                    int list = !variable && g.rsize <= 16, bright = 0;
                    if ((first >> 16) == PG_CONSUMER && (list || g.rsize == 1)) {
                        for (k = 0; k < nus; k++) bright |= us[k] == (PG_CONSUMER << 16 | HID_BRIGHTER);
                        bright |= has_min && umin <= (PG_CONSUMER << 16 | HID_BRIGHTER) && umax >= (PG_CONSUMER << 16 | HID_DARKER);
                        if (m->cs && id != m->cs_id && bright && !m->cs_bright) {   /* several messages: the one with the brightness keys */
                            m->cs = m->cb_n = 0;
                            m->cs_pos = -1;
                        }
                        if (!m->cs || id == m->cs_id) {
                            m->cs = 1; m->cs_id = id; m->cs_bright |= bright;
                            if (list && m->cs_pos < 0) {
                                m->cs_pos = start; m->cs_n = g.rcount; m->cs_size = g.rsize;
                                m->cs_umin = (int)(first & 0xFFFF); m->cs_lmin = g.lmin;
                            }
                            for (k = 0; !list && k < g.rcount && m->cb_n < 16; k++) {
                                uint32_t us_k = k < nus ? us[k] : has_min ? (umin + (uint32_t)k <= umax ? umin + (uint32_t)k : 0) : 0;
                                if ((us_k >> 16) != PG_CONSUMER) continue;
                                m->cb_pos[m->cb_n] = start + k; m->cb_use[m->cb_n++] = (int)(us_k & 0xFFFF);
                            }
                        }
                    }
                }
                if (!constant && kb_cur && !(kb_locked && id != m->kb_id)) {
                    if (variable) {
                        for (k = 0; k < g.rcount; k++) {
                            uint32_t us_k = k < nus ? us[k] : has_min ? (umin + (uint32_t)k <= umax ? umin + (uint32_t)k : 0) : nus ? us[nus - 1] : 0;
                            int pos = start + k * g.rsize, uid = (int)(us_k & 0xFFFF);
                            if ((us_k >> 16) != PG_KEYS || g.rsize != 1) continue;
                            m->kb_id = id; kb_locked = 1;
                            if (uid >= 0xE0 && uid <= 0xE7) m->mod_pos[uid - 0xE0] = pos;
                            else if (uid >= 4 && uid < 0xE0) {
                                if (m->bm_pos < 0) { m->bm_pos = pos; m->bm_min = uid; m->bm_n = 1; }
                                else if (pos == m->bm_pos + m->bm_n && uid == m->bm_min + m->bm_n) m->bm_n++;
                            }
                        }
                    } else {
                        uint32_t first = has_min ? umin : nus ? us[0] : 0;
                        if ((first >> 16) == PG_KEYS && m->keys_pos < 0 && g.rsize <= 16) {
                            m->kb_id = id; kb_locked = 1;
                            m->keys_pos = start; m->keys_n = g.rcount; m->keys_size = g.rsize;
                            m->keys_umin = (int)(first & 0xFFFF); m->keys_lmin = g.lmin;
                        }
                    }
                }
                if (!constant && tp_cur && variable) {   /* the touch pad: per finger, and for all */
                    for (k = 0; k < g.rcount; k++) {
                        uint32_t us_k = k < nus ? us[k] : has_min ? (umin + (uint32_t)k <= umax ? umin + (uint32_t)k : 0) : nus ? us[nus - 1] : 0;
                        int pos = start + k * g.rsize, f = finger;
                        m->tp_id = id;
                        if (us_k == (PG_DIGITIZER << 16 | 0x54)) { m->tp_count_pos = pos; m->tp_count_size = g.rsize; }
                        else if (us_k == (PG_BUTTONS << 16 | 1) && g.rsize == 1) m->tp_btn_pos = pos;
                        else if (f < 0) continue;
                        else if (us_k == (PG_DIGITIZER << 16 | 0x42) && g.rsize == 1) m->tp_tip[f] = pos;
                        else if (us_k == (PG_DIGITIZER << 16 | 0x51)) { m->tp_cid[f] = pos; m->tp_cid_size = g.rsize; }
                        else if (us_k == (PG_DESKTOP << 16 | 0x30) && !relative) { m->tp_x[f] = pos; m->tp_xy_size = g.rsize; if (g.lmax > m->tp_xmax) m->tp_xmax = g.lmax; }
                        else if (us_k == (PG_DESKTOP << 16 | 0x31) && !relative) { m->tp_y[f] = pos; if (g.lmax > m->tp_ymax) m->tp_ymax = g.lmax; }
                    }
                }
                if (!constant && ms_cur && variable && !(ms_locked && id != m->ms_id)) {
                    for (k = 0; k < g.rcount; k++) {
                        uint32_t us_k = k < nus ? us[k] : has_min ? (umin + (uint32_t)k <= umax ? umin + (uint32_t)k : 0) : nus ? us[nus - 1] : 0;
                        int pos = start + k * g.rsize, uid = (int)(us_k & 0xFFFF), page = (int)(us_k >> 16);
                        if (page == PG_BUTTONS && g.rsize == 1) {
                            if (uid == 1) { m->btn_pos = pos; m->btn_n = 1; m->ms_id = id; ms_locked = 1; }
                            else if (m->btn_pos >= 0 && uid == m->btn_n + 1 && pos == m->btn_pos + m->btn_n) m->btn_n++;
                        } else if (page == PG_DESKTOP && relative) {
                            if (uid == 0x30) { m->x_pos = pos; m->x_size = g.rsize; }
                            else if (uid == 0x31) { m->y_pos = pos; m->y_size = g.rsize; }
                            else if (uid == 0x38) { m->w_pos = pos; m->w_size = g.rsize; }
                            else continue;
                            m->ms_id = id; ms_locked = 1;
                        }
                    }
                }
            }
            nus = 0; has_min = 0; umin = umax = 0;   /* names count only for one Main item */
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
