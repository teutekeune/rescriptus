#ifndef PPC_H
#define PPC_H
#include <stdint.h>
#include <stddef.h>

/* Guest CPU state. Generated code addresses it through r4. */
typedef struct ppc_cpu {
    uint32_t gpr[32];
    uint32_t pc, lr, ctr, cr;
    uint32_t xer_so, xer_ca;
    uint32_t link_site;         /* exit slot waiting to be chained, or 0 */
    uint8_t *mem;               /* host address of guest address 0 */
} ppc_cpu;

enum { EXIT_NEXT, EXIT_SYSCALL, EXIT_ILLEGAL, EXIT_ICBI };

int      jit_init(size_t cache_bytes);
void     jit_flush(void);
/* Runs until a syscall or an unsupported instruction. */
int      jit_run(ppc_cpu *cpu);
uint32_t *jit_translate(uint32_t *out, const ppc_cpu *cpu, uint32_t pc);

static inline uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | p[2] << 8 | p[3];
}
#endif
