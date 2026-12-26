#ifndef SYSCALL_H
#define SYSCALL_H
#include "ppc.h"

/* image_end: first guest address above the loaded program. */
void darwin_init(uint32_t mem_size, uint32_t image_end, const char *root);
/* Handles the sc just executed. Returns -1 to keep running, else exit status. */
int darwin_syscall(ppc_cpu *cpu);

/* anonymous guest memory, shared by mmap and the Mach vm calls; 0 on success */
int darwin_vm_allocate(ppc_cpu *cpu, uint32_t *addr, uint32_t len, int fixed);
void darwin_vm_free(ppc_cpu *cpu, uint32_t addr, uint32_t len);
uint32_t mach_message(ppc_cpu *cpu, uint32_t msg, uint32_t rcv_size);
#endif
