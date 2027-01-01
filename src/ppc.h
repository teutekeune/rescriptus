#ifndef PPC_H
#define PPC_H
#include <stdint.h>
#include <stddef.h>
#include "cpu.h"


enum { EXIT_NEXT, EXIT_SYSCALL, EXIT_ILLEGAL, EXIT_ICBI, EXIT_INTERRUPT, EXIT_TRAP };

int      jit_init(size_t cache_bytes);
void     jit_flush(void);
/* if set, called before each block is translated; cpu is as it arrives there */
extern void (*jit_block_hook)(const ppc_cpu *cpu, uint32_t pc);
void     fallback_unreserve(ppc_cpu *cpu);    /* drop any lwarx reservation */
void     jit_flush_range(uint32_t addr, uint32_t len);
/* Runs until a syscall, an unsupported instruction or an interrupt request. */
int      jit_run(ppc_cpu *cpu);
/* Ask jit_run() to return EXIT_INTERRUPT with a consistent cpu state. Safe to
 * call from a signal handler or another thread. */
/* Targets of blr/bctr, looked up by generated code without leaving it. */
#define JUMP_SLOTS 1024
extern struct jit_jump { uint32_t pc; uint32_t *code; } jit_jumps[JUMP_SLOTS];

static inline void jit_interrupt(ppc_cpu *cpu)
{
    __atomic_store_n(&cpu->interrupt, 1, __ATOMIC_RELEASE);
}
uint32_t *jit_translate(uint32_t *out, const ppc_cpu *cpu, uint32_t pc);

/* Loads a PowerPC Mach-O executable (thin or fat) and sets up pc and the stack.
 * Dynamic ones need cpu->map and root, a directory holding usr/lib/dyld.
 * Returns NULL on success, otherwise the reason it was rejected. */
const char *macho_load(ppc_cpu *cpu, const uint8_t *file, size_t len,
                       const char *root, int argc, char **argv);

static inline uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
#endif
