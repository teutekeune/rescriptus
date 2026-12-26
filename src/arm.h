/* Minimal ARMv7 A32 encoder. */
#ifndef ARM_H
#define ARM_H
#include <stdint.h>

enum { R0, R1, R2, R3, CPU, MEM, R6, R7, IP = 12, SP, LR, PC };
enum { EQ, NE, CS, CC, MI, PL, VS, VC, HI, LS, GE, LT, GT, LE, AL };
enum { AND, EOR, SUB, RSB, ADD, ADC, SBC, RSC, TST, TEQ, CMP, CMN, ORR, MOV, BIC, MVN };
enum { LSL, LSR, ASR, ROR };

typedef uint32_t **code_t;
static inline void w(code_t c, uint32_t i) { *(*c)++ = i; }

/* data processing, register operand with immediate shift */
static inline void dp(code_t c, int cond, int op, int s, int rd, int rn, int rm, int sh, int amt)
{
    if (!amt) sh = 0;   /* "LSR/ASR #0" would mean #32, "ROR #0" means RRX */
    w(c, (uint32_t)cond<<28 | op<<21 | s<<20 | rn<<16 | rd<<12 | amt<<7 | sh<<5 | rm);
}
/* rotated 8-bit immediate operand (imm12 already encoded) */
static inline void dpi(code_t c, int cond, int op, int s, int rd, int rn, uint32_t imm12)
{ w(c, (uint32_t)cond<<28 | 1<<25 | op<<21 | s<<20 | rn<<16 | rd<<12 | imm12); }
static inline void shift_reg(code_t c, int type, int rd, int rm, int rs)
{ w(c, 0xE1A00010 | rd<<12 | rs<<8 | type<<5 | rm); }

#define OP(op, rd, rn, rm)   dp(c, AL, op, 0, rd, rn, rm, LSL, 0)
#define OPS(op, rd, rn, rm)  dp(c, AL, op, 1, rd, rn, rm, LSL, 0)

static inline void movimm(code_t c, int rd, uint32_t v)
{
    w(c, 0xE3000000 | (v>>12 & 0xF)<<16 | rd<<12 | (v & 0xFFF));          /* movw */
    if (v >> 16)
        w(c, 0xE3400000 | (v>>28)<<16 | rd<<12 | (v>>16 & 0xFFF));        /* movt */
}
static inline void ldr_cpu(code_t c, int rt, int off) { w(c, 0xE5900000 | CPU<<16 | rt<<12 | off); }
static inline void str_cpu(code_t c, int rt, int off) { w(c, 0xE5800000 | CPU<<16 | rt<<12 | off); }

/* Guest access. MEM points to a table with one entry per guest MiB holding
 * host - guest, so: ip = table[rm >> 20], then access [ip, rm]. */
static inline void xlat(code_t c, int rm)
{
    w(c, 0xE7EB0A50 | IP<<12 | rm);             /* ubfx ip, rm, #20, #12 */
    w(c, 0xE7900100 | MEM<<16 | IP<<12 | IP);   /* ldr ip, [MEM, ip, lsl #2] */
}
static inline void mem_op(code_t c, uint32_t op, int rt, int rm)
{ xlat(c, rm); w(c, op | IP<<16 | rt<<12 | rm); }
static inline void ldr_mem(code_t c, int rt, int rm)  { mem_op(c, 0xE7900000, rt, rm); }
static inline void str_mem(code_t c, int rt, int rm)  { mem_op(c, 0xE7800000, rt, rm); }
static inline void ldrb_mem(code_t c, int rt, int rm) { mem_op(c, 0xE7D00000, rt, rm); }
static inline void strb_mem(code_t c, int rt, int rm) { mem_op(c, 0xE7C00000, rt, rm); }
static inline void ldrh_mem(code_t c, int rt, int rm) { mem_op(c, 0xE19000B0, rt, rm); }
static inline void strh_mem(code_t c, int rt, int rm) { mem_op(c, 0xE18000B0, rt, rm); }

static inline void rev(code_t c, int rd, int rm)   { w(c, 0xE6BF0F30 | rd<<12 | rm); }
static inline void rev16(code_t c, int rd, int rm) { w(c, 0xE6BF0FB0 | rd<<12 | rm); }
static inline void revsh(code_t c, int rd, int rm) { w(c, 0xE6FF0FB0 | rd<<12 | rm); }
static inline void sxtb(code_t c, int rd, int rm)  { w(c, 0xE6AF0070 | rd<<12 | rm); }
static inline void sxth(code_t c, int rd, int rm)  { w(c, 0xE6BF0070 | rd<<12 | rm); }
static inline void clz(code_t c, int rd, int rm)   { w(c, 0xE16F0F10 | rd<<12 | rm); }
static inline void mul(code_t c, int rd, int rn, int rm)
{ w(c, 0xE0000090 | rd<<16 | rm<<8 | rn); }
static inline void mull(code_t c, int sign, int lo, int hi, int rn, int rm)
{ w(c, (sign ? 0xE0C00090 : 0xE0800090) | hi<<16 | lo<<12 | rm<<8 | rn); }
static inline void bfi(code_t c, int rd, int rn, int lsb, int width)
{ w(c, 0xE7C00010 | (lsb+width-1)<<16 | rd<<12 | lsb<<7 | rn); }
static inline void blx(code_t c, int rm) { w(c, 0xE12FFF30 | rm); }

static inline void ubfx(code_t c, int rd, int rn, int lsb, int width)
{ w(c, 0xE7E00050 | (width-1)<<16 | rd<<12 | lsb<<7 | rn); }

/* VFP, double registers. off is a byte offset from CPU, at most 1020. */
static inline void vldr_cpu(code_t c, int d, int off) { w(c, 0xED900B00 | CPU<<16 | d<<12 | off/4); }
static inline void vstr_cpu(code_t c, int d, int off) { w(c, 0xED800B00 | CPU<<16 | d<<12 | off/4); }
#define VADD_D01  0xEE300B01u   /* d0 = d0 + d1 */
#define VSUB_D01  0xEE300B41u
#define VMUL_D01  0xEE200B01u
#define VDIV_D01  0xEE800B01u
#define VCMP_D01  0xEEB40B41u
#define VMRS_APSR 0xEEF1FA10u   /* FP flags -> ARM flags */
#define VCVTZ_S0  0xEEBD0BC0u   /* s0 = (int32) d0, toward zero */
#define VMOV_R0S0 0xEE100A10u

/* forward branch: emit a placeholder, patch once the target is known */
static inline uint32_t *branch_fwd(code_t c) { uint32_t *p = *c; w(c, 0); return p; }
static inline void patch(uint32_t *at, uint32_t *target, int cond)
{ *at = (uint32_t)cond<<28 | 0x0A000000 | ((target - at - 2) & 0xFFFFFF); }
#endif
