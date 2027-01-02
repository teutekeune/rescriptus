#ifndef _PTHREAD_H
#define _PTHREAD_H
#include <signal.h>
#include <sys/time.h>
typedef struct { long sig; char opaque[40]; } pthread_mutex_t;
typedef struct { long sig; char opaque[24]; } pthread_cond_t;
typedef struct { long sig; char opaque[36]; } pthread_attr_t;
typedef struct _opaque_pthread_t *pthread_t;
#define PTHREAD_CREATE_DETACHED 2
int pthread_mutex_init(pthread_mutex_t *, const void *);
int pthread_mutex_lock(pthread_mutex_t *), pthread_mutex_unlock(pthread_mutex_t *);
int pthread_cond_init(pthread_cond_t *, const void *);
int pthread_cond_wait(pthread_cond_t *, pthread_mutex_t *);
int pthread_cond_timedwait(pthread_cond_t *, pthread_mutex_t *, const struct timespec *);
int pthread_cond_broadcast(pthread_cond_t *);
int pthread_attr_init(pthread_attr_t *), pthread_attr_destroy(pthread_attr_t *);
int pthread_attr_setdetachstate(pthread_attr_t *, int);
int pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
int pthread_detach(pthread_t);
int pthread_sigmask(int, const sigset_t *, sigset_t *);
#endif
