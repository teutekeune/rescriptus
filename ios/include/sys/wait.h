#pragma once
#include <sys/types.h>
int waitpid(int, int *, int);
#define WNOHANG 1
#define WUNTRACED 2
