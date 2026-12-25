/* Code cache, block lookup and dispatcher. */
#include <string.h>
#include <sys/mman.h>
#include "ppc.h"
#ifdef __APPLE__
#include <libkern/OSCacheControl.h>
#define FLUSH_ICACHE(p, n) sys_icache_invalidate((p), (n))
#else
#define FLUSH_ICACHE(p, n) __builtin___clear_cache((char *)(p), (char *)(p) + (n))
#endif

#define SLOTS 65536
#define BLOCK_ROOM 65536            /* worst case for one block */

static struct { uint32_t pc; uint32_t *code; } map[SLOTS];
static uint8_t *cache, *top, *end;
static int (*enter)(ppc_cpu *, uint8_t *mem, void *code);

void jit_flush(void)
{
    memset(map, 0, sizeof map);
    top = cache + 16;               /* keep the trampoline */
}

int jit_init(size_t bytes)
{
    static const uint32_t tramp[] = {
        0xE92D4FF8,                 /* push {r3-r11, lr}  (keeps sp aligned) */
        0xE1A04000,                 /* mov r4, r0 */
        0xE1A05001,                 /* mov r5, r1 */
        0xE12FFF12,                 /* bx r2 */
    };
    /* NB: needs a kernel that permits RWX pages. */
    cache = mmap(NULL, bytes, PROT_READ|PROT_WRITE|PROT_EXEC,
                 MAP_PRIVATE|MAP_ANON, -1, 0);
    if (cache == MAP_FAILED) return -1;
    end = cache + bytes;
    memcpy(cache, tramp, sizeof tramp);
    FLUSH_ICACHE(cache, sizeof tramp);
    enter = (int (*)(ppc_cpu *, uint8_t *, void *))(uintptr_t)cache;
    jit_flush();
    return 0;
}

static uint32_t *lookup(const ppc_cpu *cpu, uint32_t pc)
{
    unsigned h = (pc >> 2) & (SLOTS - 1);
    if (map[h].code && map[h].pc == pc) return map[h].code;
    if (end - top < BLOCK_ROOM) jit_flush();
    uint32_t *start = (uint32_t *)top;
    uint32_t *stop = jit_translate(start, cpu, pc);
    top = (uint8_t *)stop;
    FLUSH_ICACHE(start, (uint8_t *)stop - (uint8_t *)start);
    map[h].pc = pc;
    map[h].code = start;
    return start;
}

int jit_run(ppc_cpu *cpu)
{
    for (;;) {
        int why = enter(cpu, cpu->mem, lookup(cpu, cpu->pc));
        if (why == EXIT_ICBI) { jit_flush(); continue; }
        if (why != EXIT_NEXT) return why;
    }
}
