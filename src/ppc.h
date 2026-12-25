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
    uint32_t interrupt;         /* set through jit_interrupt() */
    uint8_t *mem;               /* host address of guest address 0 */
} ppc_cpu;

enum { EXIT_NEXT, EXIT_SYSCALL, EXIT_ILLEGAL, EXIT_ICBI, EXIT_INTERRUPT, EXIT_TRAP };

int      jit_init(size_t cache_bytes);
void     jit_flush(void);
/* Runs until a syscall, an unsupported instruction or an interrupt request. */
int      jit_run(ppc_cpu *cpu);
/* Ask jit_run() to return EXIT_INTERRUPT with a consistent cpu state. Safe to
 * call from a signal handler or another thread. */
static inline void jit_interrupt(ppc_cpu *cpu)
{
    __atomic_store_n(&cpu->interrupt, 1, __ATOMIC_RELEASE);
}
uint32_t *jit_translate(uint32_t *out, const ppc_cpu *cpu, uint32_t pc);

/* Loads a static PowerPC Mach-O (thin or fat) into cpu->mem and sets pc and the
 * stack. Returns NULL on success, otherwise the reason it was rejected. */
const char *macho_load(ppc_cpu *cpu, uint32_t mem_size, const uint8_t *file,
                       size_t len, int argc, char **argv);

static inline uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
#endif
