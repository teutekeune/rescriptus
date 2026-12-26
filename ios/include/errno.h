/* minimal Darwin armv7 declarations for rescriptus; not an SDK */
#pragma once
int *__error(void);
#define errno (*__error())
#define EFAULT 14
