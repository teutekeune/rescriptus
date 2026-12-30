/* iOS armv7 struct stat (64-bit inodes, no symbol suffix); not an SDK */
#pragma once
#include <sys/types.h>
#include <time.h>
struct stat {
    int st_dev; unsigned short st_mode, st_nlink; unsigned long long st_ino;
    unsigned st_uid, st_gid; int st_rdev;
    struct timespec st_atimespec, st_mtimespec, st_ctimespec, st_birthtimespec;
    long long st_size, st_blocks; int st_blksize;
    unsigned st_flags, st_gen; int st_lspare; long long st_qspare[2];
};
#define st_atime st_atimespec.tv_sec
#define st_mtime st_mtimespec.tv_sec
#define st_ctime st_ctimespec.tv_sec
int stat(const char *, struct stat *), lstat(const char *, struct stat *);
int fstat(int, struct stat *);
_Static_assert(sizeof(struct stat) == 108, "iOS armv7 struct stat");
typedef unsigned short mode_t;
mode_t umask(mode_t);
int chmod(const char *, mode_t), mkdir(const char *, mode_t);
#define S_ISREG(m) (((m) & 0170000) == 0100000)
#define S_ISDIR(m) (((m) & 0170000) == 0040000)
#define S_ISLNK(m) (((m) & 0170000) == 0120000)
int fchmod(int, mode_t);
