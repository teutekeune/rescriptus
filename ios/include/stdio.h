/* minimal Darwin armv7 declarations for rescriptus; not an SDK */
#pragma once
#include <stddef.h>
typedef struct __sFILE FILE;
extern FILE *__stdinp, *__stdoutp, *__stderrp;
#define stdin  __stdinp
#define stdout __stdoutp
#define stderr __stderrp
FILE *fopen(const char *, const char *); int fclose(FILE *); int feof(FILE *);
size_t fread(void *, size_t, size_t, FILE *);
int putchar(int); int printf(const char *, ...); int fprintf(FILE *, const char *, ...);
int puts(const char *); void perror(const char *);
int fputc(int, FILE *);
int snprintf(char *, size_t, const char *, ...), rename(const char *, const char *);
int fflush(FILE *);
int remove(const char *);
int vsnprintf(char *, size_t, const char *, __builtin_va_list);
