#pragma once
#include <time.h>
struct timeval { long tv_sec; int tv_usec; };
int gettimeofday(struct timeval *, void *);
struct itimerval { struct timeval it_interval, it_value; };
int setitimer(int, const struct itimerval *, struct itimerval *);
int getitimer(int, struct itimerval *);
