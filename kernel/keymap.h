/* The keyboard layouts (scancode set 1 -> character): kernel/input.c, and tests/host/keymap_test.c.
   PS/2 and USB keyboards alike (the USB driver turns its keys into these codes first). */
#pragma once
/* (needs K_ESC ... and C_KEYS_... from sdk/abi.h first) */

/* --- German (QWERTZ) --- */
static const unsigned short keymap_normal[128] = {
    0, K_ESC, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', 0xDF, 0xB4, K_BACKSPACE, K_TAB,
    'q', 'w', 'e', 'r', 't', 'z', 'u', 'i', 'o', 'p', 0xFC, '+', K_ENTER, 0, 'a', 's',
    'd', 'f', 'g', 'h', 'j', 'k', 'l', 0xF6, 0xE4, '^', 0, '#', 'y', 'x', 'c', 'v',
    'b', 'n', 'm', ',', '.', '-', 0, '*', 0, ' ', 0, K_F1, K_F2, K_F3, K_F4, K_F5,
    K_F6, K_F7, K_F8, K_F9, K_F10, 0, 0, '7', '8', '9', '-', '4', '5', '6', '+', '1',
    '2', '3', '0', ',', 0, 0, '<', K_F11, K_F12,
};
static const unsigned short keymap_shift[128] = {
    0, K_ESC, '!', '"', 0xA7, '$', '%', '&', '/', '(', ')', '=', '?', '`', K_BACKSPACE, K_TAB,
    'Q', 'W', 'E', 'R', 'T', 'Z', 'U', 'I', 'O', 'P', 0xDC, '*', K_ENTER, 0, 'A', 'S',
    'D', 'F', 'G', 'H', 'J', 'K', 'L', 0xD6, 0xC4, 0xB0, 0, '\'', 'Y', 'X', 'C', 'V',
    'B', 'N', 'M', ';', ':', '_', 0, '*', 0, ' ', 0, K_F1, K_F2, K_F3, K_F4, K_F5,
    K_F6, K_F7, K_F8, K_F9, K_F10, 0, 0, '7', '8', '9', '-', '4', '5', '6', '+', '1',
    '2', '3', '0', ',', 0, 0, '>', K_F11, K_F12,
};

/* --- US layout (QWERTY): the same keys, other characters; the key next to the left Shift (0x56) gives \\ | */
static const unsigned short keymap_us_normal[128] = {
    0, K_ESC, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', K_BACKSPACE, K_TAB,
    'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', K_ENTER, 0, 'a', 's',
    'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0, '\\', 'z', 'x', 'c', 'v',
    'b', 'n', 'm', ',', '.', '/', 0, '*', 0, ' ', 0, K_F1, K_F2, K_F3, K_F4, K_F5,
    K_F6, K_F7, K_F8, K_F9, K_F10, 0, 0, '7', '8', '9', '-', '4', '5', '6', '+', '1',
    '2', '3', '0', '.', 0, 0, '\\', K_F11, K_F12,
};
static const unsigned short keymap_us_shift[128] = {
    0, K_ESC, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', K_BACKSPACE, K_TAB,
    'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', K_ENTER, 0, 'A', 'S',
    'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0, '|', 'Z', 'X', 'C', 'V',
    'B', 'N', 'M', '<', '>', '?', 0, '*', 0, ' ', 0, K_F1, K_F2, K_F3, K_F4, K_F5,
    K_F6, K_F7, K_F8, K_F9, K_F10, 0, 0, '7', '8', '9', '-', '4', '5', '6', '+', '1',
    '2', '3', '0', '.', 0, 0, '|', K_F11, K_F12,
};

static int altgr_char(int sc) {                 /* German: the third character on a key (AltGr) */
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

/* the character of a key (0 = none here: a key with its own meaning, or nothing) */
static inline int keymap_char(int layout, int sc, int shift, int altgr) {
    int key = 0;
    if (sc < 0 || sc >= 128) return 0;
    if (altgr && layout == C_KEYS_DE) key = altgr_char(sc);
    if (key) return key;
    if (layout == C_KEYS_US) return shift ? keymap_us_shift[sc] : keymap_us_normal[sc];
    return shift ? keymap_shift[sc] : keymap_normal[sc];
}
