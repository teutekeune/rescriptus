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
/* The run of allocated pages at or above *addr. 0, or -1 if there is none. */
int darwin_vm_region(uint32_t *addr, uint32_t *size);
uint32_t darwin_vm_size(void);                   /* bytes allocated */
/* shared with process.c */
void rc_log(const char *fmt, ...);
void rc_backtrace(ppc_cpu *c, const char *what);
const char *host_path(const char *path);          /* last link kept */
const char *host_path_follow(const char *path);
const char *guest_str(const ppc_cpu *cpu, uint32_t at);
uint32_t guest_ino(uint64_t ino);
const char *guest_str_long(const ppc_cpu *cpu, uint32_t at);
void put32(uint8_t *p, uint32_t v);
int guest_errno(int host);
int darwin_getattrlist(ppc_cpu *cpu);           /* 0 or a Darwin errno */
int process_syscall(ppc_cpu *cpu, uint32_t number, int64_t *ret, int *err);
uint32_t mach_message(ppc_cpu *cpu, uint32_t msg, uint32_t rcv_size);
#endif
