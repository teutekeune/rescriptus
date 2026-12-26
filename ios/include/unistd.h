/* minimal Darwin armv7 declarations for rescriptus; not an SDK */
#pragma once
#include <sys/types.h>
ssize_t write(int, const void *, size_t);
ssize_t read(int, void *, size_t); ssize_t pread(int, void *, size_t, off_t);
int close(int); off_t lseek(int, off_t, int);
int access(const char *, int);
#define F_OK 0
