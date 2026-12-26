/* Native ARM loops against the same loops translated from PowerPC. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ppc.h"
#include "kernels.h"
#ifdef __APPLE__
#include <mach/mach_time.h>
static double now(void)
{
    mach_timebase_info_data_t t;
    mach_timebase_info(&t);
    return (double)mach_absolute_time() * t.numer / t.denom;
}
#else
#include <time.h>
static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e9 + t.tv_nsec;
}
#endif

#define KEEP(x)  __asm__ volatile("" : "+r"(x))     /* stop the optimiser */
#define NOINLINE __attribute__((noinline))

static NOINLINE uint32_t n_int(uint32_t n)
{
    uint32_t r = 1, i = 0;
    while (n--) {
        i += 13; r += i; r ^= i; r = r << 5 | r >> 27; r += i * 7;
        KEEP(r);
    }
    return r;
}
static NOINLINE uint32_t n_br(uint32_t n)
{
    uint32_t r = 0, i = 0;
    while (n--) {
        i++; KEEP(i);
        if (i & 1) { r += 3; KEEP(r); }
        if (!(i & 6)) { r += 5; KEEP(r); }
        if ((int32_t)i >= 1000) i = 0;
    }
    return r;
}
static uint32_t words[4096];
static NOINLINE uint32_t n_mem(uint32_t n)
{
    uint32_t r = 0, i = 0;
    while (n--) {
        uint32_t v = words[i];
        r += v; words[i] = v + 1; i = (i + 1) & 4095;
        KEEP(r);
    }
    return r;
}
static NOINLINE uint32_t seven(uint32_t r) { KEEP(r); return r + 7; }
static NOINLINE uint32_t n_call(uint32_t n)
{
    uint32_t r = 0;
    while (n--) r = seven(r);
    return r;
}
static NOINLINE uint32_t n_fp(uint32_t n)
{
    volatile double slot;
    double x = 0, k = 0.5, step = 1.25;
    while (n--) {
        double p = x * k;
        __asm__ volatile("" : "+w"(p));             /* no fused multiply-add */
        slot = p + step;
        x = slot;
    }
    return (uint32_t)(int32_t)x;
}

#define MEM_SIZE (1u << 20)
#define CODE     0x1000u
#define DATA     0x20000u
static ppc_cpu cpu;

static void reset_data(void)
{
    static const unsigned char fp[24] =             /* 0.0, 0.5, 1.25, big-endian */
        { 0,0,0,0,0,0,0,0, 0x3F,0xE0,0,0,0,0,0,0, 0x3F,0xF4 };
    memset(cpu.mem + DATA, 0, 0x4000);
    memcpy(cpu.mem + DATA, fp, sizeof fp);
    memset(words, 0, sizeof words);
    /* the FP kernel's constants would disturb the sum in the memory kernel */
}
static uint32_t translated(int off, uint32_t n)
{
    cpu.pc = CODE + off;
    cpu.gpr[3] = n;
    cpu.gpr[4] = DATA;
    if (jit_run(&cpu) != EXIT_SYSCALL) { printf("kernel stopped early\n"); exit(1); }
    return cpu.gpr[3];
}

/* grow the iteration count until a run is long enough to time */
static double ns_per_iter(int off, uint32_t (*native)(uint32_t))
{
    for (uint32_t n = 1000;; n *= 4) {
        double t = now();
        if (native) native(n); else translated(off, n);
        t = now() - t;
        if (t > 3e8 || n > (1u << 28)) return t / n;
    }
}

int main(void)
{
    static const struct { const char *name; int off; uint32_t (*fn)(uint32_t); } k[] = {
        { "integer",  OFF_INT_K,  n_int },
        { "branches", OFF_BR_K,   n_br },
        { "memory",   OFF_MEM_K,  n_mem },
        { "calls",    OFF_CALL_K, n_call },
        { "float",    OFF_FP_K,   n_fp },
    };
    int bad = 0;
    cpu.mem = calloc(1, MEM_SIZE);
    cpu.mem_size = MEM_SIZE;
    if (!cpu.mem || jit_init(4u << 20)) { perror("init"); return 2; }
    memcpy(cpu.mem + CODE, kernels, sizeof kernels);

    printf("loop       native ns   ppc ns   slowdown  result\n");
    for (int i = 0; i < 5; i++) {
        reset_data();
        if (k[i].off == OFF_MEM_K) memset(cpu.mem + DATA, 0, 0x4000);
        uint32_t want = k[i].fn(10000), got = translated(k[i].off, 10000);
        bad += want != got;
        double a = ns_per_iter(0, k[i].fn), b = ns_per_iter(k[i].off, NULL);
        printf("%-9s %9.2f %9.2f %8.1fx  %s\n", k[i].name, a, b, b / a,
               want == got ? "ok" : "WRONG");
    }
    return bad != 0;
}
