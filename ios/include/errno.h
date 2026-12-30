/* minimal Darwin armv7 declarations for rescriptus; not an SDK */
#pragma once
int *__error(void);
#define errno (*__error())
#define EFAULT 14
#define EACCES 13
#define EINVAL 22
#define EINTR 4
#define EAFNOSUPPORT 47
#define ENAMETOOLONG 63
#define ENOMEM 12
