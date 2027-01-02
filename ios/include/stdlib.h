/* minimal Darwin armv7 declarations for rescriptus; not an SDK */
#pragma once
#include <stddef.h>
void *malloc(size_t); void *calloc(size_t, size_t); void free(void *);
char *realpath(const char *, char *);
_Noreturn void exit(int); _Noreturn void abort(void);
char *getenv(const char *); long strtol(const char *, char **, int);
unsigned long strtoul(const char *, char **, int);
int abs(int);
int atoi(const char *);
int setenv(const char *, const char *, int);
