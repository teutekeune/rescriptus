#ifndef SYSCALL_H
#define SYSCALL_H

/* Zeroed guest block that the thread-data fast traps return (see main.c). */
#define GUEST_TLS 0x00FF0000u
#include "ppc.h"

/* image_end: first guest address above the loaded program. */
void darwin_init(uint32_t mem_size, uint32_t image_end, const char *root);
/* Handles the sc just executed. Returns -1 to keep running, else exit status. */
int darwin_syscall(ppc_cpu *cpu);
#endif
