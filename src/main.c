/* Runs a static PPC Mach-O, or a flat big-endian image, with a tiny subset of
 * the Darwin syscall ABI (exit, write). */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "ppc.h"

#define MEM_SIZE (16u << 20)
#define LOAD_AT  0x100000u

int main(int argc, char **argv)
{
    ppc_cpu cpu = {0};
    FILE *f = argc > 1 ? fopen(argv[1], "rb") : NULL;
    if (!f) { fprintf(stderr, "usage: %s program [args...]\n", argv[0]); return 2; }
    cpu.mem = calloc(1, MEM_SIZE);
    cpu.mem_size = MEM_SIZE;
    if (!cpu.mem || jit_init(4u << 20)) { perror("init"); return 2; }
    static uint8_t file[MEM_SIZE];
    size_t len = fread(file, 1, sizeof file, f);
    int complete = feof(f);
    fclose(f);
    if (!len || !complete) { fprintf(stderr, "empty or too large\n"); return 2; }
    if (len >= 4 && (be32(file) == 0xFEEDFACE || be32(file) == 0xCAFEBABE)) {
        const char *why = macho_load(&cpu, MEM_SIZE, file, len, argc - 1, argv + 1);
        if (why) { fprintf(stderr, "%s: %s\n", argv[1], why); return 2; }
    } else {                                    /* flat image for the tests */
        if (len > MEM_SIZE - LOAD_AT - 0x10000) { fprintf(stderr, "too large\n"); return 2; }
        memcpy(cpu.mem + LOAD_AT, file, len);
        cpu.pc = LOAD_AT;
        cpu.gpr[1] = MEM_SIZE - 64;
    }

    for (;;) {
        int why = jit_run(&cpu);
        if (why == EXIT_INTERRUPT) continue;    /* nothing to deliver yet */
        if (why != EXIT_SYSCALL) {
            fprintf(stderr, "%s %08x at %08x\n",
                    why == EXIT_TRAP ? "trap" : "unsupported instruction",
                    be32(cpu.mem + cpu.pc), cpu.pc);
            return 3;
        }
        uint32_t *r = cpu.gpr;
        switch (r[0]) {
        case 1: return (int)r[3];
        case 4: {
            ssize_t n = -1;
            errno = EFAULT;
            if (r[4] <= MEM_SIZE && r[5] <= MEM_SIZE - r[4])
                n = write(r[3], cpu.mem + r[4], r[5]);
            if (n < 0) { r[3] = errno; continue; }  /* error: no skip */
            r[3] = (uint32_t)n;
            break;
        }
        default:
            fprintf(stderr, "unimplemented syscall %d\n", (int)r[0]);
            return 4;
        }
        /* Darwin BSD calls skip one instruction on success. */
        cpu.pc += 4;
    }
}
