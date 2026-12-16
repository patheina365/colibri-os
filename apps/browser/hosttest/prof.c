/* -finstrument-functions profiler: per-function self/total time */
#include <stdio.h>
#include <stdlib.h>
#include <dlfcn.h>
#include <time.h>
#include <string.h>
typedef struct { void *fn; unsigned long long total, calls; } Ent;
static Ent ents[4096]; static int nents;
static struct { void *fn; unsigned long long t0; } stack[10000]; static int sp;
static unsigned long long now_ns(void) __attribute__((no_instrument_function));
static unsigned long long now_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static Ent *find(void *fn) __attribute__((no_instrument_function));
static Ent *find(void *fn) { for (int i = 0; i < nents; i++) if (ents[i].fn == fn) return &ents[i]; if (nents < 4096) { ents[nents].fn = fn; return &ents[nents++]; } return &ents[0]; }
void __cyg_profile_func_enter(void *fn, void *cs) __attribute__((no_instrument_function));
void __cyg_profile_func_exit(void *fn, void *cs) __attribute__((no_instrument_function));
void __cyg_profile_func_enter(void *fn, void *cs) { (void)cs; if (sp < 10000) { stack[sp].fn = fn; stack[sp].t0 = now_ns(); } sp++; }
void __cyg_profile_func_exit(void *fn, void *cs) { (void)cs; sp--; if (sp < 10000) { int rec = 0; for (int i = 0; i < sp && i < 10000; i++) if (stack[i].fn == fn) rec = 1; Ent *e = find(fn); e->calls++; if (!rec) e->total += now_ns() - stack[sp].t0; } }
static int cmp(const void *a, const void *b) __attribute__((no_instrument_function));
static int cmp(const void *a, const void *b) { const Ent *x = a, *y = b; return x->total < y->total ? 1 : -1; }
void prof_report(void) __attribute__((no_instrument_function));
void prof_report(void) { qsort(ents, nents, sizeof(Ent), cmp); for (int i = 0; i < 25 && i < nents; i++) { Dl_info d; dladdr(ents[i].fn, &d); fprintf(stderr, "%8.1f ms %9llu  %s\n", ents[i].total / 1e6, ents[i].calls, d.dli_sname); } }
