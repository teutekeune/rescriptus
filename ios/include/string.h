/* minimal Darwin armv7 declarations for rescriptus; not an SDK */
#pragma once
#include <stddef.h>
void *memcpy(void *, const void *, size_t); void *memmove(void *, const void *, size_t);
void *memset(void *, int, size_t); int memcmp(const void *, const void *, size_t);
size_t strlen(const char *);
void *memchr(const void *, int, size_t);
char *strcpy(char *, const char *); char *strcat(char *, const char *);
int strcmp(const char *, const char *);
int strncmp(const char *, const char *, size_t);
size_t strspn(const char *, const char *), strcspn(const char *, const char *);
char *strrchr(const char *, int);
char *strstr(const char *, const char *);
