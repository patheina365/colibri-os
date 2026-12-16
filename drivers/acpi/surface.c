/* ACPI module -- Microsoft Surface (2017 and later): the battery sits behind a
   chip of its own, the "Surface Aggregator Module" (SAM), on a serial line.

   The normal battery programs of the firmware (_BST ...) put their question into
   a small buffer for a device called SAN (MSHW0091) and expect the system to carry
   it to the chip (MSHW0084) and bring back the answer. That is all this file does:

     firmware program -> san_region() -> sam_ask() -> serial line -> chip

   The line's language is described in the Linux kernel's documentation ("Surface
   Serial Hub Protocol"; found out by watching, not published by Microsoft):
     AA 55 | type len len number | crc | payload | crc
   Every message with a number is confirmed (ACK) by the other side.

   Only questions about the battery are carried (group 2, nothing but the question
   itself). Everything else -- also orders to the battery -- is refused and logged. */
#include "module.h"

/* --- The serial line ------------------------------------------------------------------
   A normal 16550 in Intel's chip set (LPSS), 4 bytes per register, with a clock of
   its own (Intel 100 series datasheet, volume 2: UART interface). */
#define U_DATA 0x00             /* also the divisor's low half */
#define U_IER  0x04             /* also its high half */
#define U_FCR  0x08
#define U_LCR  0x0C
#define U_MCR  0x10
#define U_LSR  0x14
#define U_CLOCK 0x200           /* 1 on | m << 1 | n << 16 | 1 << 31 take it: 120 MHz * m / n */
#define U_RESET 0x204           /* 3 = out of reset */
#define LSR_DATA 0x01
#define LSR_ROOM 0x20

static volatile uacpi_u32 *uart;                /* 0 = not found */
static uacpi_u32 baud;
static int flow;                                /* the line has "wait" signals (RTS / CTS) */
static char uart_path[64];
static uacpi_u64 uart_mem;

#ifndef SURFACE_TEST
static uacpi_u32 reg(int r) { return uart[r / 4]; }
static void reg_set(int r, uacpi_u32 v) { uart[r / 4] = v; }
#else
uacpi_u32 reg(int r);
void reg_set(int r, uacpi_u32 v);
#endif

static int line_send(const uacpi_u8 *p, int n) {
    uacpi_u64 t = now_ms();
    for (int i = 0; i < n; i++) {
        while (!(reg(U_LSR) & LSR_ROOM)) if (now_ms() - t > 200) return 0;
        reg_set(U_DATA, p[i]);
    }
    return 1;
}

/* --- Messages --------------------------------------------------------------------------- */
#define F_NAK 0x04
#define F_ACK 0x40
#define F_DATA_NO_ACK 0x00
#define F_DATA 0x80
#define MSG_MAX 300

static uacpi_u16 crc16(const uacpi_u8 *p, int n) {          /* CCITT, starts at FFFF */
    uacpi_u16 c = 0xFFFF;
    while (n--) {
        c ^= (uacpi_u16)(*p++ << 8);
        for (int k = 0; k < 8; k++) c = (uacpi_u16)(c & 0x8000 ? c << 1 ^ 0x1021 : c << 1);
    }
    return c;
}
static int msg_send(int type, int number, const uacpi_u8 *payload, int len) {
    uacpi_u8 m[MSG_MAX + 10];
    uacpi_u16 c;
    if (len > MSG_MAX) return 0;
    m[0] = 0xAA; m[1] = 0x55;
    m[2] = (uacpi_u8)type; m[3] = (uacpi_u8)len; m[4] = (uacpi_u8)(len >> 8); m[5] = (uacpi_u8)number;
    c = crc16(m + 2, 4);
    m[6] = (uacpi_u8)c; m[7] = (uacpi_u8)(c >> 8);
    memcpy(m + 8, payload, (uacpi_size)len);
    c = crc16(payload, len);
    m[8 + len] = (uacpi_u8)c; m[9 + len] = (uacpi_u8)(c >> 8);
    return line_send(m, len + 10);
}

static uacpi_u8 in[MSG_MAX + 10];               /* what came in and is not a whole message yet */
static int in_n;
static void in_drop(int n) {
    for (int i = n; i < in_n; i++) in[i - n] = in[i];
    in_n -= n;
}
/* The next whole message, at most until "until": 1 = *type, *number, *payload, *len; 0 = none */
static int msg_get(uacpi_u64 until, int *type, int *number, uacpi_u8 *payload, int *len) {
    for (;;) {
        int n;
        uacpi_u64 idle = now_ms() + 2;
        while (in_n >= 2 && !(in[0] == 0xAA && in[1] == 0x55)) in_drop(1);
        if (in_n == 1 && in[0] != 0xAA) in_drop(1);
        if (in_n >= 8) {
            n = in[3] | in[4] << 8;
            if (crc16(in + 2, 4) != (in[6] | in[7] << 8) || n > MSG_MAX) { in_drop(2); continue; }
            if (in_n >= n + 10) {
                int good = crc16(in + 8, n) == (in[8 + n] | in[9 + n] << 8);
                *type = in[2]; *number = in[5]; *len = n;
                memcpy(payload, in + 8, (uacpi_size)n);
                in_drop(n + 10);
                if (good) return 1;
                msg_send(F_NAK, 0, 0, 0);       /* broken on the way: once more, please */
                continue;
            }
        }
        while (!(reg(U_LSR) & LSR_DATA)) {
            if (now_ms() >= until) return 0;
            if (now_ms() > idle) uacpi_kernel_sleep(1);      /* (the line holds back what does not fit: RTS) */
            else __asm__ volatile("" ::: "memory");
        }
        if (in_n == (int)sizeof(in)) in_drop(1);
        in[in_n++] = (uacpi_u8)reg(U_DATA);
    }
}

/* One question to the chip -> length of its answer, -1 = none */
static int sam_ask(int group, int target, int instance, int command, int want_answer, uacpi_u8 *out, int max) {
    static int number, id = 0x100;              /* (small ids belong to messages the chip sends by itself) */
    uacpi_u8 q[8], p[MSG_MAX];
    if (++id > 0x7FFF) id = 0x100;
    q[0] = 0x80;                                /* "a command" */
    q[1] = (uacpi_u8)group; q[2] = (uacpi_u8)target; q[3] = 0 /* from us */; q[4] = (uacpi_u8)instance;
    q[5] = (uacpi_u8)id; q[6] = (uacpi_u8)(id >> 8); q[7] = (uacpi_u8)command;
    number = (number + 1) & 255;
    for (int attempt = 0, taken = 0; attempt < 3 && !taken; attempt++) {
        uacpi_u64 until = now_ms() + 1000;
        int type, nr, len;
        if (!msg_send(F_DATA, number, q, 8)) return -1;
        while (msg_get(until, &type, &nr, p, &len)) {
            if (type == F_NAK) break;           /* did not arrive whole: again */
            if (type == F_ACK) {
                if (nr != number) continue;
                taken = 1;
                if (!want_answer) return 0;
                until = now_ms() + 3000;
            }
            if (type == F_DATA) msg_send(F_ACK, nr, 0, 0);
            if ((type == F_DATA || type == F_DATA_NO_ACK) && len >= 8 && p[0] == 0x80 && (p[5] | p[6] << 8) == id) {
                len -= 8;
                if (len > max) len = max;
                memcpy(out, p + 8, (uacpi_size)len);
                return len;
            }
        }
    }
    return -1;
}

/* --- Finding the line --------------------------------------------------------------------- */
static uacpi_iteration_decision line_of(void *user, uacpi_resource *r) {
    (void)user;
    if (r->type != UACPI_RESOURCE_TYPE_SERIAL_UART_CONNECTION) return UACPI_ITERATION_DECISION_CONTINUE;
    baud = r->uart_connection.baud_rate;
    flow = r->uart_connection.flow_control == UACPI_UART_FLOW_CONTROL_HW;
    if (r->uart_connection.common.source.string)
        for (int i = 0; i < (int)sizeof(uart_path) - 1 && r->uart_connection.common.source.string[i]; i++)
            uart_path[i] = r->uart_connection.common.source.string[i];
    return UACPI_ITERATION_DECISION_BREAK;
}
static uacpi_iteration_decision memory_of(void *user, uacpi_resource *r) {
    (void)user;
    if (r->type == UACPI_RESOURCE_TYPE_FIXED_MEMORY32) uart_mem = r->fixed_memory32.address;
    else if (r->type == UACPI_RESOURCE_TYPE_MEMORY32) uart_mem = r->memory32.minimum;
    else return UACPI_ITERATION_DECISION_CONTINUE;
    return UACPI_ITERATION_DECISION_BREAK;
}
static uacpi_iteration_decision chip_found(void *user, Node *n, uacpi_u32 depth) {
    (void)depth;
    *(Node **)user = n;
    return UACPI_ITERATION_DECISION_BREAK;
}

static void uart_wake(acb_u32 dev, acb_u32 fn) {            /* PCI: out of its sleep (D3), memory on */
    acb_u32 at = C->pci_read(0, dev, fn, 0x34) & 0xFC;
    for (int i = 0; i < 48 && at; i++) {
        acb_u32 cap = C->pci_read(0, dev, fn, at);
        if ((cap & 0xFF) == 1) {
            acb_u32 st = C->pci_read(0, dev, fn, at + 4);
            if (st & 3) { C->pci_write(0, dev, fn, at + 4, st & ~0x8003u); C->sleep_ms(20); }
            break;
        }
        at = (cap >> 8) & 0xFC;
    }
    C->pci_write(0, dev, fn, 4, (C->pci_read(0, dev, fn, 4) & 0xFFFF) | 2);
}

static int uart_open(void) {                                /* 1 = the line is ready */
    Node *chip = 0, *port = 0;
    uacpi_u64 adr = 0;
    uacpi_u32 m;
    uacpi_find_devices("MSHW0084", chip_found, &chip);
    if (!chip) { say("Surface: its chip (MSHW0084) is not in the tables"); return 0; }
    uacpi_for_each_device_resource(chip, "_CRS", line_of, 0);
    if (!baud || !uart_path[0] || uacpi_namespace_node_find(0, uart_path, &port) != UACPI_STATUS_OK) {
        say("Surface: the line to its chip is not described (%s, %u baud)", uart_path, baud);
        return 0;
    }
    if (uacpi_eval_adr(port, &adr) == UACPI_STATUS_OK) {
        acb_u32 dev = (acb_u32)(adr >> 16) & 31, fn = (acb_u32)adr & 7, id = C->pci_read(0, dev, fn, 0);
        if ((id & 0xFFFF) == 0x8086) {
            acb_u32 bar;
            uart_wake(dev, fn);
            bar = C->pci_read(0, dev, fn, 0x10);
            uart_mem = bar & ~0xFu;
            if ((bar & 6) == 4) uart_mem |= (uacpi_u64)C->pci_read(0, dev, fn, 0x14) << 32;
            say("Surface: serial line %s = PCI 00:%02x.%x (%04x:%04x) at %llx, %u baud%s", uart_path, dev, fn, id & 0xFFFF, id >> 16,
                (unsigned long long)uart_mem, baud, flow ? ", RTS/CTS" : "");
        }
    }
    if (!uart_mem) {                                        /* hidden from PCI: the tables know where it is */
        uacpi_execute_simple(port, "_PS0");
        uacpi_for_each_device_resource(port, "_CRS", memory_of, 0);
        say("Surface: serial line %s at %llx, %u baud%s", uart_path, (unsigned long long)uart_mem, baud, flow ? ", RTS/CTS" : "");
    }
    if (!uart_mem) return 0;
    C->map(uart_mem, 0x1000, 2);
    uart = (volatile uacpi_u32 *)uart_mem;
    if (reg(U_LSR) == 0xFFFFFFFFu) { say("Surface: the serial line does not answer"); uart = 0; return 0; }
    reg_set(U_RESET, 0);
    uacpi_kernel_stall(100);
    reg_set(U_RESET, 3);
    uacpi_kernel_stall(100);
    m = baud / 500;                                         /* clock = 16 x baud = 120 MHz * m / 15000 */
    if (m == 0 || m >= 15000) { say("Surface: %u baud cannot be made", baud); uart = 0; return 0; }
    reg_set(U_CLOCK, 1u | m << 1 | 15000u << 16);
    reg_set(U_CLOCK, 1u | m << 1 | 15000u << 16 | 1u << 31);
    uacpi_kernel_stall(100);
    reg_set(U_IER, 0);                                      /* no interrupts: we ask */
    reg_set(U_FCR, 0x87);                                   /* queues on and empty, "half full" = say wait */
    reg_set(U_LCR, 0x83);                                   /* 8 bits, no parity, 1 stop bit; divisor = 1 */
    reg_set(U_DATA, 1);
    reg_set(U_IER, 0);
    reg_set(U_LCR, 0x03);
    reg_set(U_MCR, flow ? 0x23 : 0x03);                     /* ready; RTS / CTS by itself */
    return 1;
}

/* --- The firmware's questions ----------------------------------------------------------------
   Buffer: status, length, then the question:
     1 ("ask the chip"), group, target, instance, answer wanted?, command, length (2 bytes), data
   Answer: status 0, length, then: 0 = fine, length, data */
#define SAN_ASK 1
#define SAN_LOG 2
#define GROUP_BATTERY 2

static void answer(uacpi_u8 *b, int status, const uacpi_u8 *data, int len) {
    b[0] = 0; b[1] = (uacpi_u8)(len + 2);
    b[2] = (uacpi_u8)status; b[3] = (uacpi_u8)len;
    memcpy(b + 4, data, (uacpi_size)len);
}

int surface_silent;

static uacpi_status san_region(uacpi_region_op op, uacpi_handle data) {
    static int state, told, misses;             /* state: 0 not tried, 1 line open, -1 none */
    uacpi_region_serial_rw_data *d = data;
    uacpi_u8 *b, got[255];
    int max, n;
    if (op == UACPI_REGION_OP_ATTACH || op == UACPI_REGION_OP_DETACH) return UACPI_STATUS_OK;
    if (op != UACPI_REGION_OP_SERIAL_READ && op != UACPI_REGION_OP_SERIAL_WRITE) return UACPI_STATUS_INVALID_ARGUMENT;
    b = d->in_out_buffer.bytes;
    max = d->in_out_buffer.length > 259 ? 255 : (int)d->in_out_buffer.length - 4;
    if (max < 6) return UACPI_STATUS_INVALID_ARGUMENT;
    if (b[2] == SAN_LOG) { answer(b, 0, 0, 0); return UACPI_STATUS_OK; }      /* a line for the maker's log */
    n = b[8] | b[9] << 8;
    if (b[2] != SAN_ASK || b[3] != GROUP_BATTERY || n) {
        if (told < 12) { told++; say("Surface: not carried: kind %x, group %x, target %x, instance %x, command %x, %d bytes", b[2], b[3], b[4], b[5], b[7], n); }
        answer(b, 0xFF, 0, 0);
        return UACPI_STATUS_OK;
    }
    if (!state) state = uart_open() ? 1 : -1;
    n = state > 0 ? sam_ask(b[3], b[4], b[5], b[7], b[6], got, max) : -1;
    if (state > 0) {
        static uacpi_u8 seen[32];
        int c = b[7];
        if (n < 0 && ++misses >= 8) { state = -1; say("Surface: the chip does not answer: given up"); }
        if (n >= 0) misses = 0;
        if (!(seen[c / 8] & 1 << c % 8)) { seen[c / 8] |= (uacpi_u8)(1 << c % 8); say("Surface: battery question %x: %d bytes back", c, n); }
    }
    if (n < 0) { answer(b, 0xFF, 0, 0); surface_silent = 1; }
    else answer(b, 0, got, n);
    return UACPI_STATUS_OK;
}

void surface_start(void) {
    Node *san = 0;
    uacpi_find_devices("MSHW0091", chip_found, &san);
    if (!san) return;                           /* not a Surface with that chip */
    uacpi_install_address_space_handler(san, UACPI_ADDRESS_SPACE_GENERIC_SERIAL_BUS, san_region, 0);
    say("Surface: the battery is asked through Microsoft's chip");
}
