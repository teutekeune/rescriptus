/* PowerPC basic block -> ARMv7. r4 = ppc_cpu*, r5 = guest memory base. */
#include "ppc.h"
#include "arm.h"

#define OFF(f)   ((int)offsetof(ppc_cpu, f))
#define MAX_INSNS 64

/* Write-back cache of guest GPRs in r7-r11, for the length of one block.
 * Values are copied to and from scratch registers, so any entry may be evicted
 * between two accesses. writeback() must come before every block exit and
 * before any conditional branch inside a block. */
#define NHOST 5
#define HOST(k) (7 + (k))
static struct { int g, dirty; unsigned used; } rc[NHOST];
static unsigned rc_clock;

static void rc_reset(void)
{
    for (int k = 0; k < NHOST; k++) { rc[k].g = -1; rc[k].dirty = 0; rc[k].used = 0; }
}
static void writeback(code_t c)
{
    for (int k = 0; k < NHOST; k++)
        if (rc[k].dirty) {
            str_cpu(c, HOST(k), OFF(gpr) + 4*rc[k].g);
            rc[k].dirty = 0;
        }
}
static int host_reg(code_t c, int g, int load)
{
    int k, victim = 0;
    for (k = 0; k < NHOST; k++) {
        if (rc[k].g == g) break;
        if (rc[k].used < rc[victim].used) victim = k;
    }
    if (k == NHOST) {
        k = victim;
        if (rc[k].dirty) str_cpu(c, HOST(k), OFF(gpr) + 4*rc[k].g);
        rc[k].g = g;
        rc[k].dirty = 0;
        if (load) ldr_cpu(c, HOST(k), OFF(gpr) + 4*g);
    }
    rc[k].used = ++rc_clock;
    return HOST(k);
}
static void get(code_t c, int r, int g)
{
    int h = host_reg(c, g, 1);
    OP(MOV, r, 0, h);
}
static void put(code_t c, int r, int g)
{
    int h = host_reg(c, g, 0);
    OP(MOV, h, 0, r);
    rc[h - HOST(0)].dirty = 1;
}
/* (rA|0): register 0 reads as zero in addressing and addi */
static void get0(code_t c, int r, int g) { if (g) get(c, r, g); else movimm(c, r, 0); }

/* leave the block; target pc is a constant, or in r6 when reg != 0 */
static void leave(code_t c, uint32_t pc, int reg, int why, int backward)
{
    uint32_t *stop = NULL, *site = NULL;
    writeback(c);
    if (why == EXIT_NEXT) {
        /* Any cycle of direct branches has a backward edge, and an indirect
         * one may close a cycle, so those look for an interrupt request. */
        if (backward || reg) {
            ldr_cpu(c, R0, OFF(interrupt));
            dpi(c, AL, CMP, 1, 0, R0, 0);
            stop = branch_fwd(c);
        }
        if (!reg) {
            /* The slot starts as a branch to the next instruction; jit_run()
             * later repoints it at the target block. */
            site = branch_fwd(c);
            patch(site, site + 1, AL);
        } else {
            /* jump straight to the block if the target has been seen */
            ubfx(c, R0, R6, 2, 10);
            movimm(c, R1, (uint32_t)(uintptr_t)jit_jumps);
            dp(c, AL, ADD, 0, R1, R1, R0, LSL, 3);
            w(c, 0xE5912000);                   /* ldr r2, [r1] */
            OPS(CMP, 0, R2, R6);
            w(c, 0x05913004);                   /* ldreq r3, [r1, #4] */
            w(c, 0x012FFF13);                   /* bxeq r3 */
        }
        if (stop) patch(stop, *c, NE);
        if (site) {
            movimm(c, R0, (uint32_t)(uintptr_t)site);
            str_cpu(c, R0, OFF(link_site));
        }
    }
    if (!reg) movimm(c, R6, pc);
    str_cpu(c, R6, OFF(pc));
    movimm(c, R0, why);
    w(c, 0xE8BD8FF8);                       /* pop {r3-r11, pc} */
}

/* The CR field (or -1) that the ARM flags still describe. A conditional branch
 * directly after a compare or record form can then test the flags. */
static int fl_field, fl_signed;

/* set CR field n from the current ARM flags; leaves the flags alone */
static void set_cr(code_t c, int n, int is_signed)
{
    dpi(c, AL, MOV, 0, R2, 0, 2);
    dpi(c, is_signed ? LT : CC, MOV, 0, R2, 0, 8);
    dpi(c, is_signed ? GT : HI, MOV, 0, R2, 0, 4);
    ldr_cpu(c, R3, OFF(xer_so));
    OP(ORR, R2, R2, R3);
    ldr_cpu(c, R3, OFF(cr));
    bfi(c, R3, R2, (7-n)*4, 4);
    str_cpu(c, R3, OFF(cr));
    fl_field = n;
    fl_signed = is_signed;
}
static void record(code_t c, int r)         /* Rc=1: compare with zero */
{
    dpi(c, AL, CMP, 1, 0, r, 0);
    set_cr(c, 0, 1);
}
static void save_ca(code_t c)               /* XER[CA] = ARM C */
{
    dpi(c, AL, MOV, 0, R3, 0, 0);
    dpi(c, CS, MOV, 0, R3, 0, 1);
    str_cpu(c, R3, OFF(xer_ca));
}
static void load_ca(code_t c)               /* ARM C = XER[CA] */
{
    ldr_cpu(c, R2, OFF(xer_ca));
    dpi(c, AL, CMP, 1, 0, R2, 1);
}

/* Semantics that are clumsy inline; ARMv7-A may also lack SDIV/UDIV. */
static uint32_t h_divw(int32_t a, int32_t b)
{ return (!b || (a == INT32_MIN && b == -1)) ? 0 : (uint32_t)(a / b); }
static uint32_t h_divwu(uint32_t a, uint32_t b) { return b ? a / b : 0; }
static uint32_t h_sraw(int32_t s, uint32_t n, ppc_cpu *cpu)
{
    n &= 63;
    if (n > 31) { cpu->xer_ca = s < 0; return s < 0 ? ~0u : 0; }
    cpu->xer_ca = s < 0 && ((uint32_t)s & ((1u << n) - 1));
    return (uint32_t)(s >> n);
}
static void call(code_t c, uintptr_t fn)
{
    writeback(c);
    rc_reset();                     /* r9 does not survive calls on iOS */
    movimm(c, IP, (uint32_t)fn);
    blx(c, IP);
}

enum { M_W, M_B, M_H, M_HA, M_WR };         /* WR = byte-reversed word */

/* EA is in r0 */
static void memop(code_t c, int kind, int store, int reg)
{
    if (store) {
        get(c, R1, reg);
        switch (kind) {
        case M_W:  rev(c, R1, R1);   str_mem(c, R1, R0);  break;
        case M_WR:                   str_mem(c, R1, R0);  break;
        case M_B:                    strb_mem(c, R1, R0); break;
        default:   rev16(c, R1, R1); strh_mem(c, R1, R0); break;
        }
    } else {
        switch (kind) {
        case M_W:  ldr_mem(c, R1, R0);  rev(c, R1, R1);   break;
        case M_WR: ldr_mem(c, R1, R0);                    break;
        case M_B:  ldrb_mem(c, R1, R0);                   break;
        case M_H:  ldrh_mem(c, R1, R0); rev16(c, R1, R1); break;
        default:   ldrh_mem(c, R1, R0); revsh(c, R1, R1); break;
        }
        put(c, R1, reg);
    }
}

static uint32_t rlw_mask(int mb, int me)
{
    uint32_t a = 0xFFFFFFFFu >> mb, b = 0xFFFFFFFFu << (31 - me);
    return mb <= me ? a & b : a | b;
}

/* conditional and register branches always end a block */
static void cond_branch(code_t c, uint32_t i, uint32_t pc, uint32_t target, int reg,
                        int flags)
{
    int bo = i>>21 & 31, bi = i>>16 & 31, link = i & 1;
    uint32_t *skip[2];
    int cond[2], n = 0;

    if (reg) {                              /* read LR/CTR before writing LR */
        ldr_cpu(c, R6, reg);
        dpi(c, AL, BIC, 0, R6, R6, 3);
    }
    if (link) { movimm(c, R0, pc + 4); str_cpu(c, R0, OFF(lr)); }
    writeback(c);                           /* both paths leave from here */
    if (!(bo & 4)) {
        ldr_cpu(c, R0, OFF(ctr));
        dpi(c, AL, SUB, 1, R0, R0, 1);
        str_cpu(c, R0, OFF(ctr));
        cond[n] = (bo & 2) ? NE : EQ; skip[n] = branch_fwd(c); n++;
    }
    if (!(bo & 16) && (bo & 4) && flags == bi >> 2 && (bi & 3) != 3) {
        /* LT, GT or EQ of the compare just made (CTR forms clobber flags) */
        int is = (bi & 3) == 0 ? (fl_signed ? LT : CC)
               : (bi & 3) == 1 ? (fl_signed ? GT : HI) : EQ;
        cond[n] = (bo & 8) ? is ^ 1 : is; skip[n] = branch_fwd(c); n++;
    } else if (!(bo & 16)) {
        ldr_cpu(c, R0, OFF(cr));
        movimm(c, R1, 1u << (31 - bi));
        OPS(TST, 0, R0, R1);
        cond[n] = (bo & 8) ? EQ : NE; skip[n] = branch_fwd(c); n++;
    }
    leave(c, target, reg, EXIT_NEXT, target <= pc);
    for (int k = 0; k < n; k++) patch(skip[k], *c, cond[k]);
    if (n) leave(c, pc + 4, 0, EXIT_NEXT, 0);
}

/* tw/twi with the operands in r0 and r1. The block continues if no selected
 * condition holds. */
static void trap(code_t c, int to, uint32_t pc)
{
    static const int cond[5] = { HI, CC, EQ, GT, LT };  /* TO bits 1,2,4,8,16 */
    uint32_t *hit[5], *over;
    writeback(c);
    OPS(CMP, 0, R0, R1);
    for (int k = 0; k < 5; k++)
        hit[k] = (to >> k & 1) ? branch_fwd(c) : NULL;
    over = branch_fwd(c);
    for (int k = 0; k < 5; k++)
        if (hit[k]) patch(hit[k], *c, cond[k]);
    leave(c, pc, 0, EXIT_TRAP, 0);
    patch(over, *c, AL);
}

/* ---- floating point. Arithmetic does not update the guest's FPSCR status. */
#define FPR(n) (OFF(fpr) + 8*(n))

/* lfs/stfs are bit conversions in PowerPC, not rounding ones. */
static uint64_t h_lfs(uint32_t word)
{
    uint64_t sign = (uint64_t)(word >> 31) << 63;
    uint32_t exp = word >> 23 & 0xFF, frac = word & 0x7FFFFF;
    int e = (int)exp - 127 + 1023;
    if (exp == 255) e = 2047;
    else if (!exp) {
        if (!frac) return sign;
        for (e = 897; !(frac & 0x800000); e--) frac <<= 1;
        frac &= 0x7FFFFF;
    }
    return sign | (uint64_t)e << 52 | (uint64_t)frac << 29;
}
static uint32_t h_stfs(uint64_t d)
{
    uint32_t sign = (uint32_t)(d >> 32) & 0x80000000u, exp = d >> 52 & 0x7FF;
    if (exp > 896 || !(d << 1))
        return ((uint32_t)(d >> 32) & 0xC0000000u) | ((uint32_t)(d >> 29) & 0x3FFFFFFFu);
    if (exp < 874) return sign;
    return sign | (uint32_t)(((d & 0xFFFFFFFFFFFFFull) | 1ull << 52) >> (29 + 897 - exp));
}

/* A NaN result: PowerPC returns the first NaN operand (A before B), quieted,
 * while VFP prefers a signalling one. Redo the choice the PowerPC way. */
static void h_nan(ppc_cpu *cpu, int d, int a, int b)
{
    uint64_t x = cpu->fpr[a], y = cpu->fpr[b];
    uint64_t r = (x << 1) > 0xFFE0000000000000ull ? x :
                 (y << 1) > 0xFFE0000000000000ull ? y : 0x7FF8000000000000ull;
    cpu->fpr[d] = r | 1ull << 51;
}

/* store d0 into fD, taking the helper path if it is a NaN */
static void fp_result(code_t c, int d, int a, int b)
{
    uint32_t *nan, *done;
    writeback(c);                   /* both paths then agree on memory */
    w(c, VCMP_D01 & ~0xFu);         /* d0 with d0: unordered if NaN */
    w(c, VMRS_APSR);
    nan = branch_fwd(c);
    vstr_cpu(c, 0, FPR(d));
    done = branch_fwd(c);
    patch(nan, *c, VS);
    OP(MOV, R0, 0, CPU);
    movimm(c, R1, d); movimm(c, R2, a); movimm(c, R3, b);
    movimm(c, IP, (uint32_t)(uintptr_t)h_nan);
    blx(c, IP);
    for (int k = 0; k < NHOST; k++)         /* the call may have lost r9 */
        if (rc[k].g >= 0) ldr_cpu(c, HOST(k), OFF(gpr) + 4*rc[k].g);
    patch(done, *c, AL);
}

enum { F_D, F_S, F_IW };            /* double, single, integer word (stfiwx) */

/* EA is in r0; r0 and r6 are clobbered */
static void fmemop(code_t c, int kind, int store, int f)
{
    OP(MOV, R6, 0, R0);
    if (!store) {
        ldr_mem(c, R0, R6);
        rev(c, R0, R0);
        if (kind == F_D) {
            str_cpu(c, R0, FPR(f) + 4);
            dpi(c, AL, ADD, 0, R6, R6, 4);
            ldr_mem(c, R0, R6);
            rev(c, R0, R0);
            str_cpu(c, R0, FPR(f));
        } else {
            call(c, (uintptr_t)h_lfs);
            str_cpu(c, R0, FPR(f));
            str_cpu(c, R1, FPR(f) + 4);
        }
        return;
    }
    if (kind == F_S) {
        ldr_cpu(c, R0, FPR(f));
        ldr_cpu(c, R1, FPR(f) + 4);
        call(c, (uintptr_t)h_stfs);
    } else {
        ldr_cpu(c, R0, FPR(f) + (kind == F_D ? 4 : 0));
    }
    rev(c, R0, R0);
    str_mem(c, R0, R6);
    if (kind == F_D) {
        dpi(c, AL, ADD, 0, R6, R6, 4);
        ldr_cpu(c, R0, FPR(f));
        rev(c, R0, R0);
        str_mem(c, R0, R6);
    }
}

/* opcode 63, double precision. Returns 0 if left to the interpreter. */
static int op63(code_t c, uint32_t i)
{
    int d = i>>21 & 31, a = i>>16 & 31, b = i>>11 & 31, fc = i>>6 & 31;
    int xo = i>>1 & 0x3FF, xo5 = xo & 31;

    if (i & 1) return 0;                    /* record forms set CR1 */
    if (xo5 == 18 || xo5 == 20 || xo5 == 21 || xo5 == 25) {
        vldr_cpu(c, 0, FPR(a));
        vldr_cpu(c, 1, FPR(xo5 == 25 ? fc : b));
        w(c, xo5 == 18 ? VDIV_D01 : xo5 == 20 ? VSUB_D01 :
             xo5 == 21 ? VADD_D01 : VMUL_D01);
        fp_result(c, d, a, xo5 == 25 ? fc : b);
        return 1;
    }
    switch (xo) {
    case 72: case 40: case 264:             /* fmr, fneg, fabs: bits only */
        ldr_cpu(c, R0, FPR(b));
        ldr_cpu(c, R1, FPR(b) + 4);
        if (xo == 40)  dpi(c, AL, EOR, 0, R1, R1, 0x102);   /* 0x80000000 */
        if (xo == 264) dpi(c, AL, BIC, 0, R1, R1, 0x102);
        str_cpu(c, R0, FPR(d));
        str_cpu(c, R1, FPR(d) + 4);
        return 1;
    case 0:                                 /* fcmpu */
        vldr_cpu(c, 0, FPR(a));
        vldr_cpu(c, 1, FPR(b));
        w(c, VCMP_D01);
        w(c, VMRS_APSR);
        dpi(c, AL, MOV, 0, R2, 0, 4);       /* greater */
        dpi(c, MI, MOV, 0, R2, 0, 8);
        dpi(c, EQ, MOV, 0, R2, 0, 2);
        dpi(c, VS, MOV, 0, R2, 0, 1);       /* unordered */
        ldr_cpu(c, R3, OFF(cr));
        bfi(c, R3, R2, (7 - (d >> 2))*4, 4);
        str_cpu(c, R3, OFF(cr));
        return 1;
    case 15:                                /* fctiwz */
        vldr_cpu(c, 0, FPR(b));
        w(c, VCMP_D01 & ~0xFu);             /* d0 with d0: unordered if NaN */
        w(c, VMRS_APSR);
        w(c, VCVTZ_S0);
        w(c, VMOV_R0S0);
        dpi(c, VS, MOV, 0, R0, 0, 0x102);   /* NaN gives 0x80000000 */
        str_cpu(c, R0, FPR(d));
        movimm(c, R0, 0xFFF80000u);
        str_cpu(c, R0, FPR(d) + 4);
        return 1;
    }
    return 0;
}

/* opcode 31. Returns 0 if unsupported. */
static int op31(code_t c, uint32_t i)
{
    int d = i>>21 & 31, a = i>>16 & 31, b = i>>11 & 31, rc = i & 1;
    int xo = i>>1 & 0x3FF;                  /* OE forms fall to default */

    switch (xo) {
    /* arithmetic: rD = rA op rB */
    case 266: case 10: case 138: case 40: case 8: case 136:
        get(c, R0, a); get(c, R1, b);
        if (xo == 138 || xo == 136) load_ca(c);
        if (xo == 266)      OP(ADD, R0, R0, R1);
        else if (xo == 10)  OPS(ADD, R0, R0, R1);
        else if (xo == 138) OPS(ADC, R0, R0, R1);
        else if (xo == 40)  OP(SUB, R0, R1, R0);
        else if (xo == 8)   OPS(SUB, R0, R1, R0);
        else                OPS(SBC, R0, R1, R0);
        if (xo != 266 && xo != 40) save_ca(c);
        break;
    case 202:                               /* addze */
        get(c, R0, a); load_ca(c); dpi(c, AL, ADC, 1, R0, R0, 0); save_ca(c); break;
    case 200:                               /* subfze: ~a + CA */
        get(c, R0, a); load_ca(c); dpi(c, AL, RSC, 1, R0, R0, 0); save_ca(c); break;
    case 234: case 232:                     /* addme, subfme */
        get(c, R0, a); movimm(c, R1, ~0u); load_ca(c);
        if (xo == 234) OPS(ADC, R0, R0, R1); else OPS(SBC, R0, R1, R0);
        save_ca(c);
        break;
    case 104: get(c, R0, a); dpi(c, AL, RSB, 0, R0, R0, 0); break;
    case 235: get(c, R0, a); get(c, R1, b); mul(c, R0, R0, R1); break;
    case 75: case 11:                       /* mulhw, mulhwu */
        get(c, R1, a); get(c, R2, b); mull(c, xo == 75, R3, R0, R1, R2); break;
    case 491: case 459:
        get(c, R0, a); get(c, R1, b);
        call(c, xo == 491 ? (uintptr_t)h_divw : (uintptr_t)h_divwu);
        break;

    /* logical and shifts: rA = rS op rB, so the destination is 'a' */
    case 28: case 60: case 444: case 412: case 316: case 124: case 476: case 284:
        get(c, R0, d); get(c, R1, b);
        if (xo == 60 || xo == 412) dp(c, AL, MVN, 0, R1, 0, R1, LSL, 0);
        OP(xo == 28 || xo == 60 || xo == 476 ? AND :
           xo == 316 || xo == 284 ? EOR : ORR, R0, R0, R1);
        if (xo == 124 || xo == 476 || xo == 284) dp(c, AL, MVN, 0, R0, 0, R0, LSL, 0);
        goto to_ra;
    case 24: case 536:                      /* slw, srw */
        get(c, R0, d); get(c, R1, b);
        dpi(c, AL, AND, 0, R1, R1, 63);
        shift_reg(c, xo == 24 ? LSL : LSR, R0, R0, R1);
        goto to_ra;
    case 792:                               /* sraw */
        get(c, R0, d); get(c, R1, b); OP(MOV, R2, 0, CPU);
        call(c, (uintptr_t)h_sraw);
        goto to_ra;
    case 824:                               /* srawi */
        get(c, R0, d);
        movimm(c, R2, (1u << b) - 1);
        OP(AND, R2, R2, R0);
        dp(c, AL, AND, 0, R2, R2, R0, ASR, 31);
        dpi(c, AL, CMP, 1, 0, R2, 0);
        dpi(c, NE, MOV, 0, R2, 0, 1);
        str_cpu(c, R2, OFF(xer_ca));
        if (b) dp(c, AL, MOV, 0, R0, 0, R0, ASR, b);
        goto to_ra;
    case 26:  get(c, R0, d); clz(c, R0, R0);  goto to_ra;
    case 954: get(c, R0, d); sxtb(c, R0, R0); goto to_ra;
    case 922: get(c, R0, d); sxth(c, R0, R0); goto to_ra;

    case 0: case 32:                        /* cmp, cmpl */
        get(c, R0, a); get(c, R1, b); OPS(CMP, 0, R0, R1);
        set_cr(c, d >> 2, xo == 0);
        return 1;

    case 339: case 467: {                   /* mfspr, mtspr */
        int spr = b << 5 | a;
        if (spr == 1) {                     /* XER, held as separate fields */
            if (xo == 339) {
                ldr_cpu(c, R0, OFF(xer_so));
                dp(c, AL, MOV, 0, R0, 0, R0, LSL, 31);
                ldr_cpu(c, R1, OFF(xer_ca));
                dp(c, AL, ORR, 0, R0, R0, R1, LSL, 29);
                ldr_cpu(c, R1, OFF(xer_ov));
                dp(c, AL, ORR, 0, R0, R0, R1, LSL, 30);
                ldr_cpu(c, R1, OFF(xer_bc));
                OP(ORR, R0, R0, R1);
                put(c, R0, d);
            } else {
                get(c, R0, d);
                dp(c, AL, MOV, 0, R1, 0, R0, LSR, 31);
                str_cpu(c, R1, OFF(xer_so));
                dp(c, AL, MOV, 0, R1, 0, R0, LSR, 29);
                dpi(c, AL, AND, 0, R1, R1, 1);
                str_cpu(c, R1, OFF(xer_ca));
                dp(c, AL, MOV, 0, R1, 0, R0, LSR, 30);
                dpi(c, AL, AND, 0, R1, R1, 1);
                str_cpu(c, R1, OFF(xer_ov));
                dpi(c, AL, AND, 0, R1, R0, 0x7F);
                str_cpu(c, R1, OFF(xer_bc));
            }
            return 1;
        }
        int off = spr == 8 ? OFF(lr) : spr == 9 ? OFF(ctr) : -1;
        if (off < 0) return 0;
        if (xo == 339) { ldr_cpu(c, R0, off); put(c, R0, d); }
        else           { get(c, R0, d); str_cpu(c, R0, off); }
        return 1;
    }
    case 19:  ldr_cpu(c, R0, OFF(cr)); put(c, R0, d); return 1;     /* mfcr */
    case 144: {                             /* mtcrf */
        uint32_t m = 0;
        for (int f = 0; f < 8; f++)
            if (i >> (12 + f) & 1) m |= 0xFu << (4*f);
        get(c, R0, d); movimm(c, R1, m); ldr_cpu(c, R2, OFF(cr));
        OP(AND, R0, R0, R1); OP(BIC, R2, R2, R1); OP(ORR, R0, R0, R2);
        str_cpu(c, R0, OFF(cr));
        return 1;
    }
    case 982: return 1;                  /* icbi: handled by caller */
    case 598: case 854: case 278: case 246: case 54: case 86:
        return 1;                           /* sync, eieio, cache hints */

    case 597: case 725: {                   /* lswi, stswi */
        int left = b ? b : 32, store = xo == 725, reg = d;
        get0(c, R0, a);
        for (int k = 0; left; k++, left--) {
            int shift = 24 - 8 * (k & 3);
            if ((k & 3) == 0) {
                if (store) get(c, R1, reg); else movimm(c, R2, 0);
            }
            if (store) {
                dp(c, AL, MOV, 0, R2, 0, R1, LSR, shift);
                strb_mem(c, R2, R0);
            } else {
                ldrb_mem(c, R1, R0);
                dp(c, AL, ORR, 0, R2, R2, R1, LSL, shift);
            }
            dpi(c, AL, ADD, 0, R0, R0, 1);
            if ((k & 3) == 3 || left == 1) {
                if (!store) put(c, R2, reg);
                reg = (reg + 1) & 31;
            }
        }
        return 1;
    }

    case 535: case 567: case 599: case 631:     /* lfs(u)x, lfd(u)x */
    case 663: case 695: case 727: case 759:     /* stfs(u)x, stfd(u)x */
    case 983: {                                 /* stfiwx */
        int kind = xo == 983 ? F_IW : (xo & 64) ? F_D : F_S;
        get0(c, R0, a); get(c, R1, b); OP(ADD, R0, R0, R1);
        if (xo != 983 && (xo & 32)) put(c, R0, a);
        fmemop(c, kind, xo >= 663, d);
        return 1;
    }

    default: {                              /* indexed loads and stores */
        int kind, store, update = 0;
        switch (xo) {
        case 23:  kind = M_W;  store = 0; break;
        case 55:  kind = M_W;  store = 0; update = 1; break;
        case 87:  kind = M_B;  store = 0; break;
        case 279: kind = M_H;  store = 0; break;
        case 343: kind = M_HA; store = 0; break;
        case 534: kind = M_WR; store = 0; break;
        case 151: kind = M_W;  store = 1; break;
        case 183: kind = M_W;  store = 1; update = 1; break;
        case 215: kind = M_B;  store = 1; break;
        case 407: kind = M_H;  store = 1; break;
        case 662: kind = M_WR; store = 1; break;
        default:  return 0;
        }
        get0(c, R0, a); get(c, R1, b); OP(ADD, R0, R0, R1);
        memop(c, kind, store, d);
        if (update) put(c, R0, a);
        return 1;
    }
    }
    put(c, R0, d);
    if (rc) record(c, R0);
    return 1;
to_ra:
    put(c, R0, a);
    if (rc) record(c, R0);
    return 1;
}

uint32_t *jit_translate(uint32_t *out, const ppc_cpu *cpu, uint32_t pc)
{
    code_t c = &out;
    rc_reset();
    fl_field = -1;

    for (int n = 0; n < MAX_INSNS; n++, pc += 4) {
        uint32_t i = be32(guest_ptr(cpu, pc));
        int op = i >> 26, d = i>>21 & 31, a = i>>16 & 31;
        int32_t simm = (int16_t)i;
        uint32_t uimm = i & 0xFFFF;
        int flags = fl_field;               /* left by the previous instruction */
        fl_field = -1;

        switch (op) {
        case 14: case 15:                   /* addi, addis */
            get0(c, R0, a);
            movimm(c, R1, op == 15 ? uimm << 16 : (uint32_t)simm);
            OP(ADD, R0, R0, R1); put(c, R0, d); break;
        case 12: case 13: case 8:           /* addic, addic., subfic */
            get(c, R0, a); movimm(c, R1, (uint32_t)simm);
            if (op == 8) OPS(SUB, R0, R1, R0); else OPS(ADD, R0, R0, R1);
            save_ca(c); put(c, R0, d);
            if (op == 13) record(c, R0);
            break;
        case 7:                             /* mulli */
            get(c, R0, a); movimm(c, R1, (uint32_t)simm);
            mul(c, R0, R0, R1); put(c, R0, d); break;
        case 11: case 10:                   /* cmpi, cmpli */
            get(c, R0, a); movimm(c, R1, op == 11 ? (uint32_t)simm : uimm);
            OPS(CMP, 0, R0, R1); set_cr(c, d >> 2, op == 11); break;
        case 24: case 25: case 26: case 27: case 28: case 29:
            get(c, R0, d); movimm(c, R1, (op & 1) ? uimm << 16 : uimm);
            OP(op >= 28 ? AND : op >= 26 ? EOR : ORR, R0, R0, R1);
            put(c, R0, a);
            if (op >= 28) record(c, R0);
            break;
        case 20: case 21: case 23: {        /* rlwimi, rlwinm, rlwnm */
            int sh = i>>11 & 31;
            uint32_t m = rlw_mask(i>>6 & 31, i>>1 & 31);
            get(c, R0, d);
            if (op == 23) {
                get(c, R1, sh); dpi(c, AL, RSB, 0, R1, R1, 32);
                dpi(c, AL, AND, 0, R1, R1, 31); shift_reg(c, ROR, R0, R0, R1);
            } else if (sh) {
                dp(c, AL, MOV, 0, R0, 0, R0, ROR, 32 - sh);
            }
            movimm(c, R1, m); OP(AND, R0, R0, R1);
            if (op == 20) { get(c, R2, a); OP(BIC, R2, R2, R1); OP(ORR, R0, R0, R2); }
            put(c, R0, a);
            if (i & 1) record(c, R0);
            break;
        }
        case 32: case 33: case 34: case 35: case 36: case 37: case 38: case 39:
        case 40: case 41: case 42: case 43: case 44: case 45: {
            static const uint8_t kind[] = { M_W, M_B, M_W, M_B, M_H, M_HA, M_H };
            int store = (op >= 36 && op <= 39) || op >= 44;
            get0(c, R0, a); movimm(c, R1, (uint32_t)simm); OP(ADD, R0, R0, R1);
            memop(c, kind[(op - 32) / 2], store, d);
            if (op & 1) put(c, R0, a);
            break;
        }
        case 48: case 49: case 50: case 51:     /* lfs, lfd and updates */
        case 52: case 53: case 54: case 55:     /* stfs, stfd and updates */
            get0(c, R0, a); movimm(c, R1, (uint32_t)simm); OP(ADD, R0, R0, R1);
            if (op & 1) put(c, R0, a);
            fmemop(c, (op & 2) ? F_D : F_S, op >= 52, d);
            break;
        case 63:
            if (!op63(c, i)) goto illegal;
            break;
        case 46: case 47:                   /* lmw, stmw */
            get0(c, R0, a); movimm(c, R1, (uint32_t)simm); OP(ADD, R0, R0, R1);
            for (int r = d; r < 32; r++) {
                memop(c, M_W, op == 47, r);
                dpi(c, AL, ADD, 0, R0, R0, 4);
            }
            break;
        case 3:                             /* twi */
            get(c, R0, a); movimm(c, R1, (uint32_t)simm); trap(c, d, pc); break;
        case 31:
            if ((i>>1 & 0x3FF) == 4) {      /* tw */
                get(c, R0, a); get(c, R1, i>>11 & 31); trap(c, d, pc); break;
            }
            if (!op31(c, i)) goto illegal;
            break;
        case 18: {                          /* b, bl, ba, bla */
            int32_t li = (int32_t)(i << 6) >> 6 & ~3;
            if (i & 1) { movimm(c, R0, pc + 4); str_cpu(c, R0, OFF(lr)); }
            uint32_t target = (i & 2) ? (uint32_t)li : pc + li;
            leave(c, target, 0, EXIT_NEXT, target <= pc);
            return out;
        }
        case 16: {                          /* bc */
            int32_t bd = (int16_t)(i & 0xFFFC);
            cond_branch(c, i, pc, (i & 2) ? (uint32_t)bd : pc + bd, 0, flags);
            return out;
        }
        case 19: {
            int xo = i>>1 & 0x3FF, b = i>>11 & 31;
            if (xo == 16)  { cond_branch(c, i, pc, 0, OFF(lr), flags);  return out; }
            if (xo == 528) { cond_branch(c, i, pc, 0, OFF(ctr), flags); return out; }
            if (xo == 150) break;           /* isync */
            int arm_op, inv_b = 0, inv_r = 0;
            switch (xo) {                   /* CR bit logic */
            case 257: arm_op = AND; break;
            case 449: arm_op = ORR; break;
            case 193: arm_op = EOR; break;
            case 33:  arm_op = ORR; inv_r = 1; break;
            case 289: arm_op = EOR; inv_r = 1; break;
            case 129: arm_op = AND; inv_b = 1; break;
            case 417: arm_op = ORR; inv_b = 1; break;
            case 225: arm_op = AND; inv_r = 1; break;
            default:  goto illegal;
            }
            ldr_cpu(c, R0, OFF(cr));
            dp(c, AL, MOV, 0, R1, 0, R0, LSR, (31 - a) & 31);   /* bit A */
            dp(c, AL, MOV, 0, R2, 0, R0, LSR, (31 - b) & 31);   /* bit B */
            if (inv_b) dp(c, AL, MVN, 0, R2, 0, R2, LSL, 0);
            OP(arm_op, R1, R1, R2);
            if (inv_r) dp(c, AL, MVN, 0, R1, 0, R1, LSL, 0);
            bfi(c, R0, R1, 31 - d, 1);
            str_cpu(c, R0, OFF(cr));
            break;
        }
        case 17:                            /* sc */
            leave(c, pc + 4, 0, EXIT_SYSCALL, 0);
            return out;
        default:
            goto illegal;
        }
        /* icbi must leave the block so that stale code can be dropped */
        if (op == 31 && (i>>1 & 0x3FF) == 982) {
            leave(c, pc + 4, 0, EXIT_ICBI, 0);
            return out;
        }
        continue;
illegal:
        leave(c, pc, 0, EXIT_ILLEGAL, 0);
        return out;
    }
    leave(c, pc, 0, EXIT_NEXT, 0);      /* block length limit */
    return out;
}
