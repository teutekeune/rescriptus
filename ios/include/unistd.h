/* minimal Darwin armv7 declarations for rescriptus; not an SDK */
#pragma once
#include <sys/types.h>
ssize_t write(int, const void *, size_t);
ssize_t read(int, void *, size_t); ssize_t pread(int, void *, size_t, off_t);
ssize_t pwrite(int, const void *, size_t, off_t);
int close(int); off_t lseek(int, off_t, int);
int access(const char *, int);
typedef int pid_t; typedef unsigned int uid_t, gid_t;   /* Darwin sizes */
pid_t getpid(void); uid_t getuid(void); uid_t geteuid(void);
gid_t getgid(void); gid_t getegid(void);
int setuid(uid_t), setgid(gid_t), seteuid(uid_t), setegid(gid_t);
pid_t setsid(void);
int getgroups(int, gid_t *);
#define F_OK 0
int dup(int), chdir(const char *), fchdir(int);
ssize_t readlink(const char *, char *, size_t);
pid_t fork(void), getppid(void), getpgrp(void), getpgid(pid_t);
int setpgid(pid_t, pid_t), execve(const char *, char *const *, char *const *);
int dup2(int, int), pipe(int *), fsync(int), unlink(const char *), rmdir(const char *);
int link(const char *, const char *), symlink(const char *, const char *);
pid_t tcgetpgrp(int); int tcsetpgrp(int, pid_t);
#define X_OK 1
_Noreturn void _exit(int);
int gethostname(char *, size_t);
int ftruncate(int, off_t);
int usleep(unsigned int);
int getpagesize(void);
