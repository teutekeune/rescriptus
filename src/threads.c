#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>
#include "gmem.h"
#include "syscall.h"
#include "signals.h"
#include "threads.h"

#define THREADS 64
#define SEMAPHORES 512
#define SLICE_USEC 5000

struct gthread {
    ppc_cpu *cpu, own;
    pthread_t host;
    int used, suspended, dying;
};

static gthread threads[THREADS], *running;
/* a ticket lock: a plain mutex would let the thread that yields take it back */
static pthread_mutex_t lock;
static pthread_cond_t turn, changed;
static unsigned next_ticket, serving;
static int live = 1, ticking;

static struct { pthread_mutex_t m; pthread_cond_t c; int used, count; unsigned flushed; }
    semaphores[SEMAPHORES];

static void acquire(void)
{
    pthread_mutex_lock(&lock);
    unsigned mine = next_ticket++;
    while (mine != serving) pthread_cond_wait(&turn, &lock);
    pthread_mutex_unlock(&lock);
}

static void release(void)
{
    pthread_mutex_lock(&lock);
    serving++;
    pthread_cond_broadcast(&turn);
    pthread_mutex_unlock(&lock);
}

static void reset_locks(void)
{
    pthread_mutex_init(&lock, NULL);
    pthread_cond_init(&turn, NULL);
    pthread_cond_init(&changed, NULL);
    next_ticket = serving = 0;
    ticking = 0;
    for (int i = 0; i < SEMAPHORES; i++) {
        pthread_mutex_init(&semaphores[i].m, NULL);
        pthread_cond_init(&semaphores[i].c, NULL);
    }
}

void threads_init(ppc_cpu *c)
{
    reset_locks();
    threads[0].cpu = c;
    threads[0].used = 1;
    running = &threads[0];
    acquire();
}

gthread *threads_leave(void)
{
    gthread *me = running;
    release();
    return me;
}

void threads_enter(gthread *me)
{
    acquire();
    running = me;
    /* another thread may have run: a lwarx reservation is no longer good */
    fallback_unreserve(me->cpu);
}

ppc_cpu *threads_cpu(void) { return running->cpu; }
uint32_t threads_self(void) { return THREAD_NAME + (uint32_t)(running - threads); }
void threads_interrupt(void) { jit_interrupt(__atomic_load_n(&running, __ATOMIC_RELAXED)->cpu); }

static int contended(void)
{ return __atomic_load_n(&next_ticket, __ATOMIC_RELAXED) - __atomic_load_n(&serving, __ATOMIC_RELAXED) > 1; }

void threads_yield(void)
{
    if (contended()) threads_enter(threads_leave());
}

/* preempts a thread that never makes a call */
static void *ticker(void *arg)
{
    (void)arg;
    for (;;) {
        usleep(SLICE_USEC);
        if (contended()) threads_interrupt();
    }
    return NULL;
}

/* host signals must land on threads that run guest code */
static void start_ticker(void)
{
    if (ticking) return;
    sigset_t all, old;
    pthread_t t;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, &old);
    ticking = !pthread_create(&t, NULL, ticker, NULL);
    pthread_sigmask(SIG_SETMASK, &old, NULL);
}

int threads_run(ppc_cpu *c)
{
    gthread *me = running;
    for (;;) {
        if (me->dying) return -1;
        int status = signals_deliver(c);
        if (status >= 0) return status;
        int why = jit_run(c);
        if (why == EXIT_INTERRUPT) { threads_yield(); continue; }
        if (why != EXIT_SYSCALL) {
            /* to the log: a daemon's stderr is usually gone by now */
            rc_log("%s %08x at %08x (lr %08x, thread %d)\n",
                    why == EXIT_TRAP ? "trap" : "unsupported instruction",
                    guest_ok(c, c->pc, 4) ? be32(guest_ptr(c, c->pc)) : 0, c->pc, c->lr,
                    (int)(me - threads));
            return 3;
        }
        status = darwin_syscall(c);
        if (status >= 0) return status;
    }
}

static void finish(gthread *me)
{
    me->used = 0;
    pthread_mutex_lock(&lock);
    live--;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
}

static void *start(void *arg)
{
    gthread *me = arg;
    threads_enter(me);
    while (me->suspended && !me->dying) {
        gthread *m = threads_leave();
        usleep(1000);
        threads_enter(m);
    }
    int status = threads_run(me->cpu);
    if (status >= 0) {                  /* exit() or a fault ends the process */
        fflush(NULL);
        _exit(status);
    }
    finish(me);
    release();
    return NULL;
}

static void load_state(ppc_cpu *c, const uint32_t *s)
{
    c->pc = s[0];
    for (int i = 0; i < 32; i++) c->gpr[i] = s[2 + i];
    c->cr = s[34];
    c->xer_so = s[35] >> 31;
    c->xer_ov = s[35] >> 30 & 1;
    c->xer_ca = s[35] >> 29 & 1;
    c->xer_bc = s[35] & 0x7F;
    c->lr = s[36];
    c->ctr = s[37];
}

static gthread *find(uint32_t name)
{
    uint32_t i = name - THREAD_NAME;
    return i < THREADS && threads[i].used ? &threads[i] : NULL;
}

int threads_alive(uint32_t name) { return find(name) != NULL; }

int threads_resume(uint32_t name)
{
    gthread *t = find(name);
    if (!t) return -1;
    t->suspended = 0;
    return 0;
}

int threads_set_state(uint32_t name, const uint32_t *state)
{
    gthread *t = find(name);
    if (!t || !t->suspended) return -1;
    load_state(t->cpu, state);
    return 0;
}

uint32_t threads_create(const uint32_t *state, int suspended)
{
    int i = 1;
    while (i < THREADS && threads[i].used) i++;
    if (i == THREADS) return 0;
    gthread *t = &threads[i];
    ppc_cpu *from = running->cpu;
    free(t->own.fallback);
    memset(t, 0, sizeof *t);
    t->own.mem = from->mem;
    t->own.mem_size = from->mem_size;
    t->own.map = from->map;
    t->own.present = from->present;
    t->own.image_end = from->image_end;
    t->own.fp_rn = from->fp_rn;
    t->cpu = &t->own;
    t->used = 1;
    t->suspended = suspended;
    if (state) load_state(t->cpu, state);

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int err = pthread_create(&t->host, &attr, start, t);
    pthread_attr_destroy(&attr);
    if (err) { t->used = 0; return 0; }
    pthread_mutex_lock(&lock);
    live++;
    pthread_mutex_unlock(&lock);
    start_ticker();
    return THREAD_NAME + i;
}

/* Only a thread ending itself, or one that never started, is supported. */
int threads_terminate(uint32_t name)
{
    gthread *t = find(name);
    if (!t || (t != running && !t->suspended)) return -1;
    t->dying = 1;
    return 0;
}

void threads_child(ppc_cpu *c)
{
    gthread *me = running;
    reset_locks();
    for (int i = 0; i < THREADS; i++)
        if (&threads[i] != me) threads[i].used = 0;
    live = 1;
    me->cpu = c;
    running = me;
    acquire();
}

/* the first thread ended with pthread_exit: wait for the rest */
void threads_wait_all(void)
{
    finish(running);
    release();
    pthread_mutex_lock(&lock);
    while (live) pthread_cond_wait(&changed, &lock);
    pthread_mutex_unlock(&lock);
}

uint32_t semaphore_new(int value)
{
    for (int i = 0; i < SEMAPHORES; i++)
        if (!semaphores[i].used) {
            semaphores[i].used = 1;
            semaphores[i].count = value;
            return SEMAPHORE_NAME + i;
        }
    return 0;
}

void semaphore_free(uint32_t name)
{
    uint32_t i = name - SEMAPHORE_NAME;
    if (i >= SEMAPHORES || !semaphores[i].used) return;
    pthread_mutex_lock(&semaphores[i].m);
    semaphores[i].used = 0;
    semaphores[i].flushed++;
    pthread_cond_broadcast(&semaphores[i].c);
    pthread_mutex_unlock(&semaphores[i].m);
}

static int post(uint32_t name, int all)
{
    uint32_t i = name - SEMAPHORE_NAME;
    if (i >= SEMAPHORES || !semaphores[i].used) return 15;  /* INVALID_NAME */
    pthread_mutex_lock(&semaphores[i].m);
    if (all) { semaphores[i].flushed++; semaphores[i].count = 0; }
    else semaphores[i].count++;
    pthread_cond_broadcast(&semaphores[i].c);
    pthread_mutex_unlock(&semaphores[i].m);
    return 0;
}

/* limit_us < 0 waits for ever */
static int take(uint32_t name, int64_t limit_us)
{
    uint32_t i = name - SEMAPHORE_NAME;
    int result = 0;
    if (i >= SEMAPHORES || !semaphores[i].used) return 15;
    gthread *me = threads_leave();
    pthread_mutex_lock(&semaphores[i].m);
    unsigned flushed = semaphores[i].flushed;
    while (semaphores[i].count <= 0 && semaphores[i].flushed == flushed) {
        if (signals_pending()) { result = 14; break; }      /* ABORTED */
        if (limit_us == 0) { result = 49; break; }          /* TIMED_OUT */
        int64_t slice = limit_us < 0 || limit_us > 50000 ? 50000 : limit_us;
        struct timeval now;
        struct timespec until;
        gettimeofday(&now, NULL);
        int64_t us = now.tv_usec + slice;
        until.tv_sec = now.tv_sec + us / 1000000;
        until.tv_nsec = us % 1000000 * 1000;
        if (pthread_cond_timedwait(&semaphores[i].c, &semaphores[i].m, &until) && limit_us > 0)
            limit_us -= slice;
    }
    if (!result && semaphores[i].flushed == flushed) semaphores[i].count--;
    else if (!result && !semaphores[i].used) result = 37;   /* TERMINATED */
    pthread_mutex_unlock(&semaphores[i].m);
    threads_enter(me);
    return result;
}

uint32_t semaphore_trap(int trap, const uint32_t *a)
{
    switch (trap) {
    case 33: return post(a[0], 0);                  /* signal */
    case 34: return post(a[0], 1);                  /* signal_all */
    case 35: return post(a[0], 0);                  /* signal_thread */
    case 36: return take(a[0], -1);
    case 37: post(a[1], 0); return take(a[0], -1);
    case 38: return take(a[0], (int64_t)a[1] * 1000000 + a[2] / 1000);
    case 39: post(a[1], 0); return take(a[0], (int64_t)a[2] * 1000000 + a[3] / 1000);
    default: return 4;
    }
}
