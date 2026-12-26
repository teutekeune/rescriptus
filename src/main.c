/* Runs a static PPC Mach-O, or a flat big-endian image, with the Darwin
 * syscalls in syscall.c. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "syscall.h"
#include "gmem.h"

#define MEM_SIZE (64u << 20)
#define LOAD_AT  0x100000u

int main(int argc, char **argv)
{
    ppc_cpu cpu = {0};
    FILE *f = argc > 1 ? fopen(argv[1], "rb") : NULL;
    if (!f) { fprintf(stderr, "usage: %s program [args...]\n", argv[0]); return 2; }
    cpu.mem = calloc(1, MEM_SIZE);
    cpu.mem_size = MEM_SIZE;
    if (!cpu.mem || jit_init(4u << 20)) { perror("init"); return 2; }
    static uint8_t file[16u << 20];
    size_t len = fread(file, 1, sizeof file, f);
    int complete = feof(f);
    fclose(f);
    if (!len || !complete) { fprintf(stderr, "empty or too large\n"); return 2; }
    if (len >= 4 && (be32(file) == 0xFEEDFACE || be32(file) == 0xCAFEBABE)) {
        const char *root = getenv("RC_ROOT");
        if (root && gmem_init(&cpu, cpu.mem, MEM_SIZE)) { perror("init"); return 2; }
        const char *why = macho_load(&cpu, file, len, root, argc - 1, argv + 1);
        if (why) { fprintf(stderr, "%s: %s\n", argv[1], why); return 2; }
    } else {                                    /* flat image for the tests */
        if (len > MEM_SIZE - LOAD_AT - 0x10000) { fprintf(stderr, "too large\n"); return 2; }
        memcpy(cpu.mem + LOAD_AT, file, len);
        cpu.pc = LOAD_AT;
        cpu.gpr[1] = MEM_SIZE - 64;
        cpu.image_end = LOAD_AT + len;
    }

    /* the commpage: not written yet, so reaching it stops with its address */
    if (cpu.map) {
        gmem_map(&cpu, 0xFFFF8000u, 0x8000);
        /* tw 31,r0,r0: an unconditional trap, so a jump into the page stops here */
        uint8_t *cp = guest_ptr(&cpu, 0xFFFF8000u);
        for (uint32_t i = 0; i < 0x8000; i += 4) {
            cp[i] = 0x7F; cp[i + 1] = 0xE0; cp[i + 2] = 0x00; cp[i + 3] = 0x08;
        }
    }
    if (cpu.map) memset(guest_ptr(&cpu, GUEST_TLS), 0, 0x1000);
    darwin_init(MEM_SIZE, cpu.image_end, getenv("RC_ROOT"));

    for (;;) {
        int why = jit_run(&cpu);
        if (why == EXIT_INTERRUPT) continue;    /* nothing to deliver yet */
        if (why == EXIT_TRAP && cpu.pc == 0xFFFF8580u) {
            /* commpage entry dyld calls with ba; returns a per-thread data
             * pointer in r3 (guessed, same as the 0x7ff1 fast trap). */
            cpu.gpr[3] = GUEST_TLS;
            cpu.pc = cpu.lr;
            continue;
        }
        if (why == EXIT_TRAP && cpu.pc == 0xFFFF8600u) {
            /* commpage memset, reached by dyld's zeroing call. Arguments are
             * dst (r3), byte (r4), length (r5); the result is r3, as memset
             * returns dst. Inferred from one call site, not checked against
             * the commpage itself. */
            uint32_t dst = cpu.gpr[3], n = cpu.gpr[5];
            if (!guest_ok(&cpu, dst, n)) {
                fprintf(stderr, "commpage memset: bad range %08x+%x\n", dst, n);
                return 3;
            }
            memset(guest_ptr(&cpu, dst), (int)(cpu.gpr[4] & 0xFF), n);
            cpu.pc = cpu.lr;
            continue;
        }
        if (why != EXIT_SYSCALL) {
            fprintf(stderr, "%s %08x at %08x (lr %08x)\n",
                    why == EXIT_TRAP ? "trap" : "unsupported instruction",
                    guest_ok(&cpu, cpu.pc, 4) ? be32(guest_ptr(&cpu, cpu.pc)) : 0, cpu.pc, cpu.lr);
            return 3;
        }
        int status = darwin_syscall(&cpu);
        if (status >= 0) return status;
    }
}
