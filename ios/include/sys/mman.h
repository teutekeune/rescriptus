/* minimal Darwin armv7 declarations for rescriptus; not an SDK */
#pragma once
#include <sys/types.h>
void *mmap(void *, size_t, int, int, int, off_t);
#define PROT_NONE   0
#define PROT_READ   1
#define PROT_WRITE  2
#define PROT_EXEC   4
#define MAP_SHARED  0x0001
#define MAP_FIXED   0x0010
int shm_open(const char *, int, ...), shm_unlink(const char *);
#define MAP_PRIVATE 0x0002
#define MAP_JIT     0x0800
#define MAP_ANON    0x1000
#define MAP_FAILED  ((void *)-1)
int msync(void *, size_t, int);
#define MS_ASYNC      0x0001
#define MS_INVALIDATE 0x0002
#define MS_SYNC       0x0010
