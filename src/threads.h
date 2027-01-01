#ifndef THREADS_H
#define THREADS_H
#include "ppc.h"

/* Guest threads are host threads, but only the holder of one lock runs guest
 * code or emulator code. Blocking host calls go between leave and enter. */
#define THREAD_NAME 0xF1000000u     /* port names the guest sees */
/* Libc's "this thread is done" message carries the thread's port, which only we
 * know: on the way through the kernel the name rides in the message id. */
#define MSG_THREAD_DEAD 0x44454144u     /* 'DEAD' */
#define MSG_DEAD_TAG    0xDEAD0000u     /* + thread slot */
#define SEMAPHORE_NAME 0xF2000000u

typedef struct gthread gthread;

void threads_init(ppc_cpu *main_cpu);
gthread *threads_leave(void);
void threads_enter(gthread *me);
#define BLOCKING(statement) do { \
    gthread *me_ = threads_leave(); statement; \
    int errno_ = errno; threads_enter(me_); errno = errno_; } while (0)

ppc_cpu *threads_cpu(void);             /* the thread now running */
uint32_t threads_self(void);
void threads_yield(void);
int threads_run(ppc_cpu *c);            /* -1: this thread ended; else exit status */
/* start a thread from PowerPC thread state (srr0, srr1, r0..r31, cr, xer, lr,
 * ctr); returns its name, or 0 */
uint32_t threads_create(const uint32_t *state, int suspended);
int threads_set_state(uint32_t name, const uint32_t *state);
int threads_resume(uint32_t name);
int threads_terminate(uint32_t name);
int threads_alive(uint32_t name);
void threads_child(ppc_cpu *c);         /* after fork: only the caller is left */
void threads_interrupt(void);           /* make the running thread stop soon */
void threads_wait_all(void);            /* the first thread ended early */

uint32_t semaphore_new(int value);      /* 0 when out of them */
void semaphore_free(uint32_t name);
/* the mach traps -33..-39; returns a kern_return_t */
uint32_t semaphore_trap(int trap, const uint32_t *arg);
#endif
