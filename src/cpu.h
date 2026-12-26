#ifndef CPU_H
#define CPU_H
#include <stdint.h>

/* Guest CPU state. Generated code addresses it through r4. */
typedef struct ppc_cpu {
    uint32_t gpr[32];
    uint32_t pc, lr, ctr, cr;
    uint32_t xer_so, xer_ca, xer_ov, xer_bc;
    uint64_t fpr[32];           /* doubles, shared with the interpreter */
    uint32_t fp_rn;             /* FPSCR[RN], applied to translated FP code */
    uint32_t link_site;         /* exit slot waiting to be chained, or 0 */
    uint32_t interrupt;         /* set through jit_interrupt() */
    uint8_t *mem;               /* host address of guest address 0 */
    uint32_t mem_size;          /* bounds for the fallback interpreter */
    uint32_t image_end;         /* set by the loader */
    uint32_t *map;              /* per guest MiB: host - guest address; or NULL
                                   for one flat block at mem */
    uint8_t *present;           /* which MiBs of map are backed */
    void *fallback;             /* its state: FPSCR, VRs, reservation */
    uint32_t cthread;           /* thread pointer (fast traps 0x7ff1/2) */
} ppc_cpu;

static inline uint8_t *guest_ptr(const ppc_cpu *c, uint32_t a)
{
    return c->map ? (uint8_t *)(uintptr_t)(uint32_t)(c->map[a >> 20] + a) : c->mem + a;
}

/* Is [at, at+n) backed, and contiguous in host memory? */
static inline int guest_ok(const ppc_cpu *c, uint32_t at, uint32_t n)
{
    if (!c->map) return n <= c->mem_size && at <= c->mem_size - n;
    uint32_t last = at + (n ? n - 1 : 0);
    if (last < at) return 0;
    for (uint32_t m = at >> 20; m <= last >> 20; m++)
        if (!c->present[m] || c->map[m] != c->map[at >> 20]) return 0;
    return 1;
}

/* Interpret the instruction at cpu->pc. 0 on success. */
int fallback_step(ppc_cpu *cpu);
#endif
