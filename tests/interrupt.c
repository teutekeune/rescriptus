/* A chained endless loop must still be stoppable, and resumable. */
#include <signal.h>
#include <stdio.h>
#include <unistd.h>
#include "ppc.h"

static ppc_cpu cpu;
static void on_alarm(int sig) { (void)sig; jit_interrupt(&cpu); }

static int stops(const uint8_t *code)
{
    cpu.mem = (uint8_t *)code;
    cpu.pc = 0;
    jit_flush();
    for (int round = 0; round < 2; round++) {
        uint32_t before = cpu.gpr[3];
        alarm(1);
        if (jit_run(&cpu) != EXIT_INTERRUPT) return 0;
        if (cpu.gpr[3] == before) return 0;     /* made no progress */
    }
    return 1;
}

int main(void)
{
    /* addi 3,3,1 ; b .-4          (one block branching to itself) */
    static const uint8_t one[] = { 0x38,0x63,0x00,0x01, 0x4B,0xFF,0xFF,0xFC };
    /* addi 3,3,1 ; b .+4 ; b .-8  (a cycle through two chained blocks) */
    static const uint8_t two[] = { 0x38,0x63,0x00,0x01, 0x48,0x00,0x00,0x04,
                                   0x4B,0xFF,0xFF,0xF8 };
    if (jit_init(1u << 20)) return 2;
    signal(SIGALRM, on_alarm);
    /* li 4,0 ; mtctr 4 ; addi 3,3,1 ; bctr   (an indirect loop) */
    static const uint8_t ind[] = { 0x38,0x80,0x00,0x08, 0x7C,0x89,0x03,0xA6,
                                   0x38,0x63,0x00,0x01, 0x4E,0x80,0x04,0x20 };
    if (!stops(one) || !stops(two) || !stops(ind)) { puts("interrupt: FAIL"); return 1; }
    puts("interrupt: ok");
    return 0;
}
