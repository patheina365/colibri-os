/* What the parts of the ACPI module know about each other. */
#pragma once
#include <uacpi/uacpi.h>
#include <uacpi/utilities.h>
#include <uacpi/resources.h>
#include <uacpi/opregion.h>
#include <uacpi/notify.h>
#include <uacpi/event.h>
#include <uacpi/tables.h>
#include <uacpi/acpi.h>
#include "bridge.h"
#include "../../sdk/abi.h"

typedef uacpi_namespace_node Node;

/* glue.c */
extern const AcColibri *C;
void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void *memset(void *d, int c, uacpi_size n);
void *memcpy(void *d, const void *s, uacpi_size n);
int memcmp(const void *a, const void *b, uacpi_size n);
uacpi_u64 now_ms(void);
#ifdef __x86_64__                               /* (not when a part is tested on the Mac) */
static inline void out8(uacpi_u16 port, uacpi_u8 v) { __asm__ volatile("outb %0, %1" :: "a"(v), "Nd"(port)); }
static inline uacpi_u8 in8(uacpi_u16 port) { uacpi_u8 v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port)); return v; }
#endif
int node_there(Node *n);                        /* _STA: is the device in the PC and working? */
int run_waiting(void);                          /* the jobs uACPI put aside (notifications ...) -> how many */

/* ec.c */
void ec_start(void);
void ec_work(void);

/* battery.c */
void battery_find(void);
void battery_read(AcBattery *out);
int light_do(int percent);
extern int happened;                            /* AC_... bits since the last work() */

/* surface.c */
void surface_start(void);
extern int surface_silent;                      /* 1 = a question to the chip stayed without an answer */
