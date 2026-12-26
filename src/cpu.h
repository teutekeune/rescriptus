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
    void *fallback;             /* its state: FPSCR, VRs, reservation */
} ppc_cpu;

/* Interpret the instruction at cpu->pc. 0 on success. */
int fallback_step(ppc_cpu *cpu);
#endif
