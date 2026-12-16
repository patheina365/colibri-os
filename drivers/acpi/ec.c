/* ACPI module -- the embedded controller: a small chip in most laptops that
   looks after the battery, the fan and some keys. The firmware's programs read
   and write its 256 bytes through us (ACPI specification, chapter 12). When
   something happens it raises a flag; we ask "what?" (a number) and run the
   firmware's program for that number (_Qxx). */
#include "module.h"

#define EC_OBF      0x01        /* status: a byte for us is waiting */
#define EC_IBF      0x02        /* it has not taken our last byte yet */
#define EC_EVENT    0x20        /* something happened: query it */
#define EC_READ     0x80        /* commands */
#define EC_WRITE    0x81
#define EC_QUERY    0x84
#define EC_WAIT_MS  500

static uacpi_u16 ec_data, ec_cmd;               /* its two ports, 0 = this PC has none */
static Node *ec_node;
static int ec_lock;                             /* the firmware uses it at the same time: take the global lock */
static int ec_bad;                              /* answers that never came, in a row */

static int ec_wait(uacpi_u8 bit, uacpi_u8 want) {
    uacpi_u64 t = now_ms();
    for (;;) {
        for (int i = 0; i < 200; i++) {
            if ((in8(ec_cmd) & bit) == want) return 1;
            uacpi_kernel_stall(5);
        }
        if (now_ms() - t > EC_WAIT_MS) return 0;
        uacpi_kernel_sleep(1);
    }
}
static int ec_send(uacpi_u16 port, uacpi_u8 v) {
    if (!ec_wait(EC_IBF, 0)) return 0;
    out8(port, v);
    return 1;
}
static int ec_get(uacpi_u8 *v) {
    if (!ec_wait(EC_OBF, EC_OBF)) return 0;
    *v = in8(ec_data);
    return 1;
}

static uacpi_status ec_byte(int write, uacpi_u8 addr, uacpi_u8 *v) {
    uacpi_u32 seq = 0;
    int ok, locked = 0;
    if (ec_bad >= 20) return UACPI_STATUS_HARDWARE_TIMEOUT;        /* dead: do not wait again and again */
    if (ec_lock) locked = uacpi_acquire_global_lock(1000, &seq) == UACPI_STATUS_OK;
    ok = ec_send(ec_cmd, write ? EC_WRITE : EC_READ) && ec_send(ec_data, addr) && (write ? ec_send(ec_data, *v) : ec_get(v));
    if (locked) uacpi_release_global_lock(seq);
    if (ok) ec_bad = 0;
    else if (++ec_bad == 20) say("ACPI: the embedded controller does not answer");
    return ok ? UACPI_STATUS_OK : UACPI_STATUS_HARDWARE_TIMEOUT;
}

static uacpi_status ec_region(uacpi_region_op op, uacpi_handle data) {
    uacpi_region_rw_data *d = data;
    if (op == UACPI_REGION_OP_ATTACH || op == UACPI_REGION_OP_DETACH) return UACPI_STATUS_OK;
    if (op != UACPI_REGION_OP_READ && op != UACPI_REGION_OP_WRITE) return UACPI_STATUS_INVALID_ARGUMENT;
    if (op == UACPI_REGION_OP_READ) d->value = 0;
    for (int i = 0; i < d->byte_width; i++) {
        uacpi_u8 b = (uacpi_u8)(d->value >> 8 * i);
        uacpi_status s = ec_byte(op == UACPI_REGION_OP_WRITE, (uacpi_u8)(d->offset + (uacpi_u64)i), &b);
        if (s != UACPI_STATUS_OK) return s;
        if (op == UACPI_REGION_OP_READ) d->value |= (uacpi_u64)b << 8 * i;
    }
    return UACPI_STATUS_OK;
}

static uacpi_iteration_decision ec_ports(void *user, uacpi_resource *r) {
    uacpi_u16 *port = user, p = 0;
    if (r->type == UACPI_RESOURCE_TYPE_IO) p = r->io.minimum;
    else if (r->type == UACPI_RESOURCE_TYPE_FIXED_IO) p = r->fixed_io.address;
    else return UACPI_ITERATION_DECISION_CONTINUE;
    if (!port[0]) port[0] = p;                  /* the data port comes first, then the command port */
    else if (!port[1]) port[1] = p;
    return UACPI_ITERATION_DECISION_CONTINUE;
}
static uacpi_iteration_decision ec_found(void *user, Node *n, uacpi_u32 depth) {
    uacpi_u16 port[2] = {0, 0};
    uacpi_u64 glk = 0;
    (void)user; (void)depth;
    if (uacpi_for_each_device_resource(n, "_CRS", ec_ports, port) != UACPI_STATUS_OK || !port[1])
        return UACPI_ITERATION_DECISION_CONTINUE;
    ec_node = n;
    ec_data = port[0];
    ec_cmd = port[1];
    uacpi_eval_simple_integer(n, "_GLK", &glk);
    ec_lock = glk != 0;
    return UACPI_ITERATION_DECISION_BREAK;
}

void ec_start(void) {
    uacpi_find_devices("PNP0C09", ec_found, 0);
    if (!ec_node) return;
    if (in8(ec_cmd) == 0xFF) { say("ACPI: no embedded controller at port %x", ec_cmd); ec_node = 0; return; }
    say("ACPI: embedded controller at ports %x/%x%s", ec_data, ec_cmd, ec_lock ? ", shared with the firmware" : "");
    uacpi_install_address_space_handler(ec_node, UACPI_ADDRESS_SPACE_EMBEDDED_CONTROLLER, ec_region, 0);
}

void ec_work(void) {
    if (!ec_node || ec_bad >= 20) return;
    for (int i = 0; i < 8 && (in8(ec_cmd) & EC_EVENT); i++) {
        static const char hex[] = "0123456789ABCDEF";
        char name[5] = "_Q00";
        uacpi_u8 q = 0;
        if (!ec_send(ec_cmd, EC_QUERY) || !ec_get(&q)) { ec_bad++; return; }
        if (!q) return;                         /* "nothing more" */
        name[2] = hex[q >> 4];
        name[3] = hex[q & 15];
        uacpi_execute_simple(ec_node, name);    /* (not every number has a program) */
    }
}
