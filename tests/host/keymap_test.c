/* The keyboard layouts (kernel/keymap.h): German and US, with Shift and AltGr, as printed on the keys.
   clang -I sdk tests/host/keymap_test.c && /tmp/keys */
#include <stdio.h>
#include <string.h>
#include "abi.h"
#include "../kernel/keymap.h"
#include "check.h"

/* the scancodes (set 1) of a row of keys, left to right */
static const int row1[] = {0x29, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D};
static const int row2[] = {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B};
static const int row3[] = {0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x2B};
static const int row4[] = {0x56, 0x2C, 0x2D, 0x2E, 0x2F, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35};

static void row(const char *what, int layout, const int *keys, int n, int shift, const unsigned *want) {
    char w[160];
    for (int i = 0; i < n; i++) {
        int got = keymap_char(layout, keys[i], shift, 0);
        snprintf(w, sizeof(w), "%s, key %d%s: U+%04X (should be U+%04X)", what, i + 1, shift ? " with Shift" : "", got, want[i]);
        must(w, (unsigned)got == want[i]);
    }
}

int main(void) {
    CHECKS_START();
    /* German, as printed: ^ 1 2 3 ... ß ´ / q w e r t z ... ü + / a s d ... ö ä # / < y x c ... - */
    { const unsigned w[] = {'^', '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', 0xDF, 0xB4}; row("German, the digits", C_KEYS_DE, row1, 13, 0, w); }
    { const unsigned w[] = {0xB0, '!', '"', 0xA7, '$', '%', '&', '/', '(', ')', '=', '?', '`'}; row("German, the digits", C_KEYS_DE, row1, 13, 1, w); }
    { const unsigned w[] = {'q', 'w', 'e', 'r', 't', 'z', 'u', 'i', 'o', 'p', 0xFC, '+'}; row("German, the top row", C_KEYS_DE, row2, 12, 0, w); }
    { const unsigned w[] = {'Q', 'W', 'E', 'R', 'T', 'Z', 'U', 'I', 'O', 'P', 0xDC, '*'}; row("German, the top row", C_KEYS_DE, row2, 12, 1, w); }
    { const unsigned w[] = {'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', 0xF6, 0xE4, '#'}; row("German, the middle row", C_KEYS_DE, row3, 12, 0, w); }
    { const unsigned w[] = {'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', 0xD6, 0xC4, '\''}; row("German, the middle row", C_KEYS_DE, row3, 12, 1, w); }
    { const unsigned w[] = {'<', 'y', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '-'}; row("German, the bottom row", C_KEYS_DE, row4, 11, 0, w); }
    { const unsigned w[] = {'>', 'Y', 'X', 'C', 'V', 'B', 'N', 'M', ';', ':', '_'}; row("German, the bottom row", C_KEYS_DE, row4, 11, 1, w); }
    /* US: ` 1 2 ... - = / q w e r t y ... [ ] / a s d ... ; ' \ / (\) z x c ... / */
    { const unsigned w[] = {'`', '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '='}; row("US, the digits", C_KEYS_US, row1, 13, 0, w); }
    { const unsigned w[] = {'~', '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+'}; row("US, the digits", C_KEYS_US, row1, 13, 1, w); }
    { const unsigned w[] = {'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']'}; row("US, the top row", C_KEYS_US, row2, 12, 0, w); }
    { const unsigned w[] = {'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}'}; row("US, the top row", C_KEYS_US, row2, 12, 1, w); }
    { const unsigned w[] = {'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '\\'}; row("US, the middle row", C_KEYS_US, row3, 12, 0, w); }
    { const unsigned w[] = {'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '|'}; row("US, the middle row", C_KEYS_US, row3, 12, 1, w); }
    { const unsigned w[] = {'\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/'}; row("US, the bottom row", C_KEYS_US, row4, 11, 0, w); }
    { const unsigned w[] = {'|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?'}; row("US, the bottom row", C_KEYS_US, row4, 11, 1, w); }
    /* AltGr: only in German */
    must_int("German AltGr+Q: @", keymap_char(C_KEYS_DE, 0x10, 0, 1), '@');
    must_int("German AltGr+E: the euro", keymap_char(C_KEYS_DE, 0x12, 0, 1), 0x20AC);
    must_int("German AltGr+7: {", keymap_char(C_KEYS_DE, 0x08, 0, 1), '{');
    must_int("German AltGr+0: }", keymap_char(C_KEYS_DE, 0x0B, 0, 1), '}');
    must_int("German AltGr+ß: \\", keymap_char(C_KEYS_DE, 0x0C, 0, 1), '\\');
    must_int("German AltGr+<: |", keymap_char(C_KEYS_DE, 0x56, 0, 1), '|');
    must_int("German AltGr+A: nothing of its own, the a", keymap_char(C_KEYS_DE, 0x1E, 0, 1), 'a');
    must_int("US: the right Alt is no AltGr", keymap_char(C_KEYS_US, 0x10, 0, 1), 'q');
    /* the same in both */
    for (int layout = 0; layout < C_KEYS_COUNT; layout++) {
        must_int("Escape", keymap_char(layout, 0x01, 0, 0), K_ESC);
        must_int("Enter", keymap_char(layout, 0x1C, 0, 0), K_ENTER);
        must_int("Backspace", keymap_char(layout, 0x0E, 0, 0), K_BACKSPACE);
        must_int("Tab", keymap_char(layout, 0x0F, 0, 0), K_TAB);
        must_int("Space", keymap_char(layout, 0x39, 1, 0), ' ');
        must_int("F1", keymap_char(layout, 0x3B, 0, 0), K_F1);
        must_int("F12", keymap_char(layout, 0x58, 0, 0), K_F12);
        must_int("keypad 7", keymap_char(layout, 0x47, 0, 0), '7');
        must_int("Shift, Ctrl, Alt give no character", keymap_char(layout, 0x2A, 0, 0) | keymap_char(layout, 0x1D, 0, 0) | keymap_char(layout, 0x38, 0, 0), 0);
        must_int("no scancode outside the table", keymap_char(layout, 200, 0, 0) | keymap_char(layout, -1, 0, 0), 0);
        {
            int letters = 0;                    /* every letter a-z exactly once, and its big one with Shift */
            for (int c = 'a'; c <= 'z'; c++) {
                int found = 0;
                for (int sc = 0; sc < 128; sc++)
                    if (keymap_char(layout, sc, 0, 0) == c) { found++; if (keymap_char(layout, sc, 1, 0) != c - 32) found = 99; }
                letters += found == 1;
            }
            must_int(layout ? "US: a to z, each on one key, big with Shift" : "German: a to z, each on one key, big with Shift", letters, 26);
        }
    }
    return checks_done();
}
