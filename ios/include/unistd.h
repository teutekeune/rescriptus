/* minimal Darwin armv7 declarations for rescriptus; not an SDK */
#pragma once
#include <sys/types.h>
ssize_t write(int, const void *, size_t);
ssize_t read(int, void *, size_t); ssize_t pread(int, void *, size_t, off_t);
int close(int); off_t lseek(int, off_t, int);
int access(const char *, int);
typedef int pid_t; typedef unsigned int uid_t, gid_t;   /* Darwin sizes */
pid_t getpid(void); uid_t getuid(void); uid_t geteuid(void);
gid_t getgid(void); gid_t getegid(void);
#define F_OK 0
int dup(int), chdir(const char *), fchdir(int);
ssize_t readlink(const char *, char *, size_t);
