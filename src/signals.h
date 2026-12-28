#ifndef SIGNALS_H
#define SIGNALS_H
#include "ppc.h"

void signals_init(ppc_cpu *c);
int signals_pending(void);              /* something deliverable is waiting */
int signals_restartable(void);          /* ...and it asks for SA_RESTART */
int signals_deliver(ppc_cpu *c);        /* -1 to go on, else exit status */
void signals_child(void);               /* after fork */
int signal_to_host(uint32_t guest);     /* 0: no such signal */
int status_to_guest(int status);        /* a wait() status */
/* 0: not a signal call; 1: handled; 2: handled and registers are final */
int signal_syscall(ppc_cpu *c, uint32_t number, int64_t *ret, int *err);
#endif
