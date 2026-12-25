/* tw: every TO mask against signed/unsigned corner values. */
#include <stdio.h>
#include "ppc.h"

int main(void)
{
    static const uint32_t v[] = { 0, 1, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF };
    static uint8_t mem[8] = { 0,0,0,0, 0x44,0,0,2 };     /* tw ; sc */
    ppc_cpu cpu = {0};
    int bad = 0;
    cpu.mem = mem;
    if (jit_init(1u << 20)) return 2;
    for (uint32_t to = 0; to < 32; to++) {
        uint32_t insn = 31u << 26 | to << 21 | 3 << 16 | 4 << 11 | 4 << 1;
        for (int k = 0; k < 4; k++) mem[k] = insn >> (24 - 8 * k);
        jit_flush();
        for (int i = 0; i < 25; i++) {
            uint32_t a = v[i / 5], b = v[i % 5];
            int hit = ((to & 16) && (int32_t)a < (int32_t)b) ||
                      ((to & 8) && (int32_t)a > (int32_t)b) ||
                      ((to & 4) && a == b) ||
                      ((to & 2) && a < b) || ((to & 1) && a > b);
            cpu.pc = 0; cpu.gpr[3] = a; cpu.gpr[4] = b;
            bad += jit_run(&cpu) != (hit ? EXIT_TRAP : EXIT_SYSCALL);
        }
    }
    printf("trap: %s\n", bad ? "FAIL" : "ok");
    return bad != 0;
}
