/* Runs instructions the translator lacks (FPU, AltiVec, atomics, ...) through
 * Ptolemy's interpreter. Includes Ptolemy's ppc.h, not ours. */
#include <stdlib.h>
#include <string.h>
#include "../third_party/ptolemy/ppc.h"
#include "../third_party/ptolemy/smp.h"
#include "cpu.h"

/* The part of the interpreter's environment that Ptolemy's MMU, SMP and Linux
 * layers normally provide: user mode, one CPU, flat guest memory. */
static const ppc_cpu *guest;

static uint8_t *at(uint32_t ea, uint32_t n)
{
    return guest_ok(guest, ea, n) ? guest_ptr(guest, ea) : NULL;
}
int ppc_ld(CPU *c, uint32_t ea, int n, uint64_t *v)
{
    const uint8_t *p = at(ea, n);
    if (!p) { c->halted = 1; return 1; }
    *v = 0;
    for (int i = 0; i < n; i++) *v = *v << 8 | p[i];
    return 0;
}
int ppc_st(CPU *c, uint32_t ea, int n, uint64_t v)
{
    uint8_t *p = at(ea, n);
    if (!p) { c->halted = 1; return 1; }
    for (int i = n - 1; i >= 0; i--, v >>= 8) p[i] = v;
    return 0;
}
int ppc_st_cond(CPU *c, uint32_t ea, uint32_t expect, uint32_t v)
{ (void)expect; return ppc_st(c, ea, 4, v); }
int ppc_ifetch(CPU *c, uint32_t pc, uint32_t *in)
{
    uint64_t v;
    if (ppc_ld(c, pc, 4, &v)) return 1;
    *in = (uint32_t)v;
    return 0;
}
int ppc_peek_insn32(CPU *c, uint32_t ea, uint32_t *w) { return ppc_ifetch(c, ea, w); }
int pt_smp_cpus(void) { return 1; }
int sys_call(CPU *c) { c->halted = 1; return 1; }     /* sc is translated */
/* supervisor-only paths, unreachable from user mode */
int ppc_external(CPU *c, uint32_t ea, int st, uint32_t *v)
{ (void)ea; (void)st; (void)v; c->halted = 1; return 1; }
uint32_t pt_xlate(CPU *c, uint32_t ea, int acc, int pr, uint32_t *ra, int *wr)
{ (void)c; (void)acc; (void)pr; *ra = ea; *wr = 1; return 0; }
void ppc_mmu_fault(CPU *c, uint32_t ea, int acc, uint32_t why)
{ (void)ea; (void)acc; (void)why; c->halted = 1; }
void ppc_tlb_load(CPU *c, uint32_t ea, int insn) { (void)ea; (void)insn; c->halted = 1; }
void ppc_tlb_invalidate(CPU *c, uint32_t ea) { (void)ea; c->halted = 1; }

/* iOS starts threads with VFP flush-to-zero on, but PowerPC keeps denormals.
 * Clears FZ (FPSCR bit 24) and returns the previous value of the register. */
static uint32_t host_keep_denormals(void)
{
    uint32_t old;
    __asm__ volatile("vmrs %0, fpscr" : "=r"(old));
    /* also round to nearest: the interpreter applies the guest's mode itself */
    __asm__ volatile("vmsr fpscr, %0" :: "r"(old & ~(1u << 24 | 3u << 22)));
    return old;
}

void fallback_unreserve(ppc_cpu *g)
{
    CPU *c = g->fallback;
    if (c) c->reserve = 0;
}

int fallback_step(ppc_cpu *g)
{
    CPU *c = g->fallback;
    if (!c) {
        if (!(c = g->fallback = calloc(1, sizeof *c))) return -1;
        c->msr = MSR_PR | MSR_FP | MSR_VEC;
        c->spr[287] = 0x000C0209;               /* PVR: a G4 7400 */
    }
    guest = g;
    memcpy(c->gpr, g->gpr, sizeof c->gpr);
    memcpy(c->fpr, g->fpr, sizeof c->fpr);
    c->pc = g->pc; c->lr = g->lr; c->ctr = g->ctr;
    for (int f = 0; f < 8; f++) cr_set_field(c, f, g->cr >> (28 - 4 * f) & 15);
    c->so = g->xer_so; c->ca = g->xer_ca; c->ov = g->xer_ov; c->xer_bc = g->xer_bc;
    c->halted = 0;
    uint32_t host_fpscr = host_keep_denormals();
    int failed = interp_step(c) || c->halted;
    __asm__ volatile("vmsr fpscr, %0" :: "r"(host_fpscr));
    if (failed)
        return -1;                              /* guest state left as it was */
    memcpy(g->gpr, c->gpr, sizeof c->gpr);
    memcpy(g->fpr, c->fpr, sizeof c->fpr);
    g->fp_rn = c->fpscr & 3;
    g->pc = c->pc; g->lr = c->lr; g->ctr = c->ctr; g->cr = cr_get(c);
    g->xer_so = c->so; g->xer_ca = c->ca; g->xer_ov = c->ov; g->xer_bc = c->xer_bc;
    return 0;
}
