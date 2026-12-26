/* minimal Darwin armv7 declarations for rescriptus; not an SDK */
#pragma once
#include <stdint.h>
typedef struct { uint32_t numer, denom; } mach_timebase_info_data_t;
int mach_timebase_info(mach_timebase_info_data_t *);
uint64_t mach_absolute_time(void);
