/* iOS armv7 dirent (64-bit inodes); not an SDK */
#pragma once
typedef struct __dirstream DIR;
struct dirent {
    unsigned long long d_ino, d_seekoff;
    unsigned short d_reclen, d_namlen;
    unsigned char d_type;
    char d_name[1024];
};
DIR *fdopendir(int);
struct dirent *readdir(DIR *);
int closedir(DIR *);
