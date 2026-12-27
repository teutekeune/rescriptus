/* Darwin fd_set: 1024 bits in 32-bit words */
#pragma once
#include <sys/time.h>
typedef struct { unsigned int fds_bits[32]; } fd_set;
#define FD_ZERO(s) __builtin_memset((s), 0, sizeof(fd_set))
#define FD_SET(n, s) ((s)->fds_bits[(n) / 32] |= 1u << ((n) % 32))
#define FD_ISSET(n, s) (((s)->fds_bits[(n) / 32] >> ((n) % 32)) & 1)
int select(int, fd_set *, fd_set *, fd_set *, struct timeval *);
