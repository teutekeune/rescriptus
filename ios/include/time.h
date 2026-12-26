/* minimal Darwin armv7 declarations for rescriptus; not an SDK */
#pragma once
#include <sys/types.h>
struct timespec { time_t tv_sec; long tv_nsec; };
int nanosleep(const struct timespec *, struct timespec *);
