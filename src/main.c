/* Runs a static PPC Mach-O, or a flat big-endian image, with the Darwin
 * syscalls in syscall.c. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "syscall.h"
#include "ports.h"
#include "signals.h"
#include "gmem.h"
#include "commpage.h"

#define MEM_SIZE (128u << 20)
#define LOAD_AT  0x100000u

int main(int argc, char **argv)
{
    ppc_cpu cpu = {0};
    char *name = NULL;                  /* --argv0: set by the guest's execve */
    if (argc > 3 && !strcmp(argv[1], "--argv0")) {
        name = argv[2];
        argv[2] = argv[0];
        argv += 2;
        argc -= 2;
    }
    FILE *f = argc > 1 ? fopen(argv[1], "rb") : NULL;
    if (!f) { fprintf(stderr, "usage: %s program [args...]\n", argv[0]); return 2; }
    ports_init();               /* before the guest sees the environment */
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
        char *path = argv[1];
        if (name) argv[1] = name;
        const char *why = macho_load(&cpu, file, len, root, argc - 1, argv + 1);
        argv[1] = path;
        if (why) { fprintf(stderr, "%s: %s\n", argv[1], why); return 2; }
    } else {                                    /* flat image for the tests */
        if (len > MEM_SIZE - LOAD_AT - 0x10000) { fprintf(stderr, "too large\n"); return 2; }
        memcpy(cpu.mem + LOAD_AT, file, len);
        cpu.pc = LOAD_AT;
        cpu.gpr[1] = MEM_SIZE - 64;
        cpu.image_end = LOAD_AT + len;
    }

    if (cpu.map) {
        if (gmem_map(&cpu, 0xFFFF8000u, 0x8000)) { fprintf(stderr, "commpage\n"); return 2; }
        memcpy(guest_ptr(&cpu, 0xFFFF8000u), commpage, sizeof commpage);
    }
    signals_init(&cpu);
    darwin_init(MEM_SIZE, cpu.image_end, getenv("RC_ROOT"));

    for (;;) {
        int status = signals_deliver(&cpu);
        if (status >= 0) return status;
        int why = jit_run(&cpu);
        if (why == EXIT_INTERRUPT) continue;    /* deliver at the top */
        if (why != EXIT_SYSCALL) {
            fprintf(stderr, "%s %08x at %08x\n",
                    why == EXIT_TRAP ? "trap" : "unsupported instruction",
                    guest_ok(&cpu, cpu.pc, 4) ? be32(guest_ptr(&cpu, cpu.pc)) : 0, cpu.pc);
            return 3;
        }
        status = darwin_syscall(&cpu);
        if (status >= 0) return status;
    }
}
