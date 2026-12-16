/* Browser: the bit of <sys/time.h> QuickJS needs (Colibri's libc has no such header). */
#pragma once
#include <time.h>
#ifndef COLIBRI_TIMEVAL
#define COLIBRI_TIMEVAL
struct timeval { long tv_sec; long tv_usec; };
struct timezone { int tz_minuteswest, tz_dsttime; };
int gettimeofday(struct timeval *tv, void *tz);
#endif
