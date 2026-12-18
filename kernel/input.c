/* Colibri OS -- keyboard and mouse over PS/2.
   The PS/2 controller is old, but almost every PC still has one -- or the
   firmware emulates it for USB keyboards ("Legacy USB"). A USB driver of
   our own comes later; then it works without this help too. */
#include "kernel.h"

#define PS2_DATA   0x60
#define PS2_STATUS 0x64

/* --- Queue ------------------------------------------------------------- */
#define INPUT_QUEUE_LEN 128
static InputEvent input_queue[INPUT_QUEUE_LEN];
static volatile int input_head, input_tail;

static void input_enqueue(InputEvent *e) {
    int n = (input_tail + 1) % INPUT_QUEUE_LEN;
    if (n == input_head) return;        /* full: drop it instead of hanging */
    input_queue[input_tail] = *e;
    input_tail = n;
}

int input_pending(void) { return input_head != input_tail; }

int input_poll(InputEvent *e) {
    if (input_head == input_tail) return 0;
    *e = input_queue[input_head];
    input_head = (input_head + 1) % INPUT_QUEUE_LEN;
    return 1;
}

/* --- Talking to the controller (always with a timeout) ----------------- */
static int ps2_write_ready(void) {
    int i;
    for (i = 0; i < 100000; i++) if (!(inb(PS2_STATUS) & 2)) return 1;
    return 0;
}
static int ps2_read_ready(void) {
    int i;
    for (i = 0; i < 100000; i++) if (inb(PS2_STATUS) & 1) return 1;
    return 0;
}
static void ps2_command(u8 b) { if (ps2_write_ready()) outb(PS2_STATUS, b); }
static void ps2_write_data(u8 b) { if (ps2_write_ready()) outb(PS2_DATA, b); }
static int ps2_read(void) { return ps2_read_ready() ? inb(PS2_DATA) : -1; }
static void ps2_flush(void) { int i; for (i = 0; i < 64 && (inb(PS2_STATUS) & 1); i++) { inb(PS2_DATA); io_wait(); } }

static int mouse_send(u8 b) {
    ps2_command(0xD4);
    ps2_write_data(b);
    return ps2_read() == 0xFA;
}

/* --- Keyboard (German layout, scancode set 1) -------------------------- */
static const u16 keymap_normal[128] = {
    0, K_ESC, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', 0xDF, 0xB4, K_BACKSPACE, K_TAB,
    'q', 'w', 'e', 'r', 't', 'z', 'u', 'i', 'o', 'p', 0xFC, '+', K_ENTER, 0, 'a', 's',
    'd', 'f', 'g', 'h', 'j', 'k', 'l', 0xF6, 0xE4, '^', 0, '#', 'y', 'x', 'c', 'v',
    'b', 'n', 'm', ',', '.', '-', 0, '*', 0, ' ', 0, K_F1, K_F2, K_F3, K_F4, K_F5,
    K_F6, K_F7, K_F8, K_F9, K_F10, 0, 0, '7', '8', '9', '-', '4', '5', '6', '+', '1',
    '2', '3', '0', ',', 0, 0, '<', K_F11, K_F12,
};
static const u16 keymap_shift[128] = {
    0, K_ESC, '!', '"', 0xA7, '$', '%', '&', '/', '(', ')', '=', '?', '`', K_BACKSPACE, K_TAB,
    'Q', 'W', 'E', 'R', 'T', 'Z', 'U', 'I', 'O', 'P', 0xDC, '*', K_ENTER, 0, 'A', 'S',
    'D', 'F', 'G', 'H', 'J', 'K', 'L', 0xD6, 0xC4, 0xB0, 0, '\'', 'Y', 'X', 'C', 'V',
    'B', 'N', 'M', ';', ':', '_', 0, '*', 0, ' ', 0, K_F1, K_F2, K_F3, K_F4, K_F5,
    K_F6, K_F7, K_F8, K_F9, K_F10, 0, 0, '7', '8', '9', '-', '4', '5', '6', '+', '1',
    '2', '3', '0', ',', 0, 0, '>', K_F11, K_F12,
};

/* --- US layout (QWERTY): the same keys, other characters; the key next to the left Shift (0x56) gives \\ | */
static const u16 keymap_us_normal[128] = {
    0, K_ESC, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', K_BACKSPACE, K_TAB,
    'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', K_ENTER, 0, 'a', 's',
    'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0, '\\', 'z', 'x', 'c', 'v',
    'b', 'n', 'm', ',', '.', '/', 0, '*', 0, ' ', 0, K_F1, K_F2, K_F3, K_F4, K_F5,
    K_F6, K_F7, K_F8, K_F9, K_F10, 0, 0, '7', '8', '9', '-', '4', '5', '6', '+', '1',
    '2', '3', '0', '.', 0, 0, '\\', K_F11, K_F12,
};
static const u16 keymap_us_shift[128] = {
    0, K_ESC, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', K_BACKSPACE, K_TAB,
    'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', K_ENTER, 0, 'A', 'S',
    'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0, '|', 'Z', 'X', 'C', 'V',
    'B', 'N', 'M', '<', '>', '?', 0, '*', 0, ' ', 0, K_F1, K_F2, K_F3, K_F4, K_F5,
    K_F6, K_F7, K_F8, K_F9, K_F10, 0, 0, '7', '8', '9', '-', '4', '5', '6', '+', '1',
    '2', '3', '0', '.', 0, 0, '|', K_F11, K_F12,
};
static int kbd_layout;                  /* C_KEYS_... (Settings, the command "keyboard") */
int input_layout(void) { return kbd_layout; }
void input_layout_set(int layout) { if (layout >= 0 && layout < C_KEYS_COUNT) kbd_layout = layout; }

static int kbd_ctrl, kbd_alt, kbd_altgr, kbd_shift_l, kbd_shift_r, kbd_e0;
static int key_down[256];               /* scancode (+128 after E0) -> the key its press gave, for the let-go message */

static int kbd_mods(void) { return ((kbd_shift_l || kbd_shift_r) ? 1 : 0) | (kbd_ctrl ? 2 : 0) | (kbd_alt ? 4 : 0); }

/* A key let go, or Shift/Ctrl/Alt changed: games need this to know what is held */
static void key_message(int type, int key) {
    InputEvent e;
    memset(&e, 0, sizeof(e));
    e.type = type;
    e.key = key;
    e.ctrl = kbd_ctrl;
    e.alt = kbd_alt;
    e.shift = kbd_shift_l || kbd_shift_r;
    input_enqueue(&e);
}

/* F8 held for 5 seconds opens the emergency console (checked by the compositor) */
static u64 f8_down_since;
void input_f8(int down) {
    if (!down) f8_down_since = 0;
    else if (!f8_down_since) f8_down_since = ticks ? ticks : 1;
}
int input_f8_held_ms(void) { return f8_down_since ? (int)(ticks - f8_down_since) : 0; }

static int altgr_char(int sc) {
    switch (sc) {
    case 0x10: return '@';
    case 0x12: return 0x20AC;           /* Euro */
    case 0x08: return '{';
    case 0x09: return '[';
    case 0x0A: return ']';
    case 0x0B: return '}';
    case 0x0C: return '\\';
    case 0x1B: return '~';
    case 0x56: return '|';
    case 0x32: return 0xB5;
    }
    return 0;
}

/* One byte of a PS/2 "set 1" scancode -- from the PS/2 port, or translated
   by the USB driver, so both kinds of keyboard share all the rules below */
void input_scancode(int sc) {
    int released, key = 0, slot, mods = kbd_mods();
    InputEvent e;
    if (sc == 0xE0) { kbd_e0 = 1; return; }
    released = sc & 0x80;
    sc &= 0x7F;
    slot = sc + (kbd_e0 ? 128 : 0);
    if (released && sc != 0x1D && sc != 0x38 && sc != 0x2A && sc != 0x36) {   /* a normal key let go */
        kbd_e0 = 0;
        if (slot == 0x42) input_f8(0);
        if (key_down[slot]) { key_message(IN_KEY_UP, key_down[slot]); key_down[slot] = 0; }
        return;
    }
    if (kbd_e0) {
        kbd_e0 = 0;
        if (sc == 0x1D) { kbd_ctrl = !released; if (kbd_mods() != mods) key_message(IN_MODS, 0); return; }
        if (sc == 0x38) { kbd_altgr = !released; return; }
        if (sc == 0x2A || sc == 0x36) return;   /* fake shift messages */
        switch (sc) {
        case 0x48: key = K_UP; break;
        case 0x50: key = K_DOWN; break;
        case 0x4B: key = K_LEFT; break;
        case 0x4D: key = K_RIGHT; break;
        case 0x53: key = K_DELETE; break;
        case 0x47: key = K_HOME; break;
        case 0x4F: key = K_END; break;
        case 0x1C: key = K_ENTER; break;
        case 0x35: key = '/'; break;
        case 0x5B: case 0x5C: key = K_SUPER; break;
        case 0x49: key = K_PAGE_UP; break;
        case 0x51: key = K_PAGE_DOWN; break;
        default: return;
        }
    } else {
        if (sc == 0x1D) kbd_ctrl = !released;
        else if (sc == 0x38) kbd_alt = !released;
        else if (sc == 0x2A) kbd_shift_l = !released;
        else if (sc == 0x36) kbd_shift_r = !released;
        if (sc == 0x1D || sc == 0x38 || sc == 0x2A || sc == 0x36) {
            if (kbd_mods() != mods) key_message(IN_MODS, 0);
            return;
        }
        if (sc == 0x42) input_f8(1);
        if (kbd_altgr && kbd_layout == C_KEYS_DE) key = altgr_char(sc);
        if (!key && kbd_layout == C_KEYS_US) key = (kbd_shift_l || kbd_shift_r) ? keymap_us_shift[sc] : keymap_us_normal[sc];
        else if (!key) key = (kbd_shift_l || kbd_shift_r) ? keymap_shift[sc] : keymap_normal[sc];
        if (!key) return;
    }
    /* Ctrl+Alt+Del: restart immediately, no matter what is running */
    if (key == K_DELETE && kbd_ctrl && kbd_alt) reboot();
    key_down[slot] = key;
    memset(&e, 0, sizeof(e));
    e.type = IN_KEY;
    e.key = key;
    e.ctrl = kbd_ctrl;
    e.alt = kbd_alt;
    e.shift = kbd_shift_l || kbd_shift_r;
    input_enqueue(&e);
}

/* Keys and mouse moves from other devices (the USB driver) */
void input_key_event(int key, int ctrl, int alt, int shift) {
    InputEvent e;
    if (key == K_DELETE && ctrl && alt) reboot();
    memset(&e, 0, sizeof(e));
    e.type = IN_KEY;
    e.key = key;
    e.ctrl = ctrl;
    e.alt = alt;
    e.shift = shift;
    input_enqueue(&e);
}

void input_mouse_event(int dx, int dy, int buttons, int wheel) {
    InputEvent e;
    memset(&e, 0, sizeof(e));
    e.type = IN_MOUSE;
    e.dx = dx;
    e.dy = dy;
    e.buttons = buttons;
    e.wheel = wheel;
    e.ctrl = kbd_ctrl;
    e.alt = kbd_alt;
    e.shift = kbd_shift_l || kbd_shift_r;
    input_enqueue(&e);
}

static void keyboard_irq(void) { input_scancode(inb(PS2_DATA)); }

/* --- Mouse ------------------------------------------------------------- */
static u8 mouse_packet[4];
static int mouse_packet_pos, mouse_packet_size = 3;

static void mouse_irq(void) {
    u8 b = inb(PS2_DATA);
    InputEvent e;
    if (mouse_packet_pos == 0 && !(b & 8)) return;     /* out of sync: wait */
    mouse_packet[mouse_packet_pos++] = b;
    if (mouse_packet_pos < mouse_packet_size) return;
    mouse_packet_pos = 0;
    if (mouse_packet[0] & 0xC0) return;                /* overflow: discard */
    memset(&e, 0, sizeof(e));
    e.type = IN_MOUSE;
    e.dx = mouse_packet[1] - ((mouse_packet[0] & 0x10) ? 256 : 0);
    e.dy = -(mouse_packet[2] - ((mouse_packet[0] & 0x20) ? 256 : 0));
    e.buttons = mouse_packet[0] & 7;
    e.ctrl = kbd_ctrl;                                 /* Shift/Ctrl/Alt held during the click */
    e.alt = kbd_alt;
    e.shift = kbd_shift_l || kbd_shift_r;
    if (mouse_packet_size == 4) {
        int r = mouse_packet[3] & 15;
        if (r > 7) r -= 16;
        e.wheel = r > 0 ? -1 : r < 0 ? 1 : 0;      /* turning upwards = +1 */
    }
    input_enqueue(&e);
}

int input_init(void) {
    int config, found = 0;

    if (inb(PS2_STATUS) == 0xFF) return 0;      /* no controller */
    ps2_command(0xAD);
    ps2_command(0xA7);
    ps2_flush();

    ps2_command(0x20);
    config = ps2_read();
    if (config < 0) return 0;
    config &= ~(1 | 2);                         /* no interrupts for now */
    config |= 0x40;                             /* translation to set 1 */
    ps2_command(0x60);
    ps2_write_data(config);

    ps2_command(0xAE);                          /* keyboard on */
    ps2_write_data(0xF4);
    if (ps2_read() == 0xFA) found |= 1;
    ps2_flush();

    ps2_command(0xA8);                          /* mouse on */
    if (mouse_send(0xF6)) {
        /* Unlock the mouse wheel: secret sample rates 200, 100, 80 */
        if (mouse_send(0xF3) && mouse_send(200) && mouse_send(0xF3) && mouse_send(100) && mouse_send(0xF3) &&
            mouse_send(80) && mouse_send(0xF2) && ps2_read() == 3)
            mouse_packet_size = 4;
        if (mouse_send(0xF4)) found |= 2;
    }
    ps2_flush();

    ps2_command(0x20);
    config = ps2_read();
    if (config >= 0) {
        config |= 1 | 0x40;
        if (found & 2) config |= 2;
        config &= ~0x30;                        /* clock on for both */
        ps2_command(0x60);
        ps2_write_data(config);
    }
    /* Some firmware gives no answer even though the keyboard works --
       so listen in any case. */
    irq_set(1, keyboard_irq);
    irq_set(12, mouse_irq);
    irq_unmask(1);
    irq_unmask(12);
    return found;
}

/* With interrupts off (crash screen, emergency console): fetch keys and
   mouse moves ourselves */
void input_poll_hardware(void) {
    int i;
    for (i = 0; i < 32; i++) {
        u8 st = inb(PS2_STATUS);
        if (!(st & 1) || st == 0xFF) break;
        if (st & 0x20) mouse_irq(); else keyboard_irq();
    }
    usb_poll();
}

/* Restart: via the PS/2 controller, otherwise via the chipset */
void reboot(void) {
    int i;
    cli();
    for (i = 0; i < 1000 && (inb(PS2_STATUS) & 2); i++) io_wait();
    outb(PS2_STATUS, 0xFE);
    for (i = 0; i < 10000; i++) io_wait();
    outb(0xCF9, 0x06);
    for (i = 0; i < 10000; i++) io_wait();
    /* Last resort: empty IDT and an interrupt -> restart */
    {
        struct __attribute__((packed)) { u16 limit; u64 base; } p = {0, 0};
        __asm__ volatile("lidt %0; int $3" ::"m"(p));
    }
    halt_forever();
}
