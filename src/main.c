/* Test runner: executes a flat big-endian PPC binary with a tiny subset of
 * the Darwin syscall ABI (exit, write). */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "ppc.h"

#define MEM_SIZE (16u << 20)
#define LOAD_AT  0x100000u

int main(int argc, char **argv)
{
    ppc_cpu cpu = {0};
    FILE *f = argc > 1 ? fopen(argv[1], "rb") : NULL;
    if (!f) { fprintf(stderr, "usage: %s image.bin\n", argv[0]); return 2; }
    cpu.mem = calloc(1, MEM_SIZE);
    if (!cpu.mem || jit_init(4u << 20)) { perror("init"); return 2; }
    if (!fread(cpu.mem + LOAD_AT, 1, MEM_SIZE - LOAD_AT - 0x10000, f)) return 2;
    fclose(f);
    cpu.pc = LOAD_AT;
    cpu.gpr[1] = MEM_SIZE - 64;

    for (;;) {
        int why = jit_run(&cpu);
        if (why == EXIT_INTERRUPT) continue;    /* nothing to deliver yet */
        if (why != EXIT_SYSCALL) {
            fprintf(stderr, "unsupported instruction %08x at %08x\n",
                    be32(cpu.mem + cpu.pc), cpu.pc);
            return 3;
        }
        uint32_t *r = cpu.gpr;
        /* NOTE: no guest pointer bounds checking in this test runner */
        switch (r[0]) {
        case 1: return (int)r[3];
        case 4: r[3] = (uint32_t)write(r[3], cpu.mem + r[4], r[5]); break;
        default:
            fprintf(stderr, "unimplemented syscall %d\n", (int)r[0]);
            return 4;
        }
        /* Darwin BSD calls skip one instruction on success. */
        cpu.pc += 4;
    }
}
