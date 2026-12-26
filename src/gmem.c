#include <stdlib.h>
#include <sys/mman.h>
#include "gmem.h"

#define CHUNK (1u << 20)
static uint32_t table[4096];
static uint8_t present[4096];

int gmem_init(ppc_cpu *c, uint8_t *low, uint32_t low_size)
{
    /* unbacked chunks point into a PROT_NONE block, so stray accesses fault */
    uint8_t *guard = mmap(NULL, 2 * CHUNK, PROT_NONE, MAP_PRIVATE|MAP_ANON, -1, 0);
    if (guard == MAP_FAILED) return -1;
    for (uint32_t m = 0; m < 4096; m++) {
        present[m] = m < low_size / CHUNK;
        table[m] = present[m] ? (uint32_t)(uintptr_t)low
                              : (uint32_t)(uintptr_t)guard - (m << 20);
    }
    c->map = table;
    c->present = present;
    return 0;
}

int gmem_map(ppc_cpu *c, uint32_t addr, uint32_t len)
{
    if (!len) return 0;
    uint32_t last = addr + len - 1;
    if (last < addr) return -1;
    for (uint32_t m = addr >> 20; m <= last >> 20; m++) {
        if (c->present[m]) continue;
        uint32_t end = m + 1;           /* one host block per unbacked run */
        while (end <= last >> 20 && !c->present[end]) end++;
        uint8_t *host = mmap(NULL, (size_t)(end - m) * CHUNK, PROT_READ|PROT_WRITE,
                             MAP_PRIVATE|MAP_ANON, -1, 0);
        if (host == MAP_FAILED) return -1;
        for (uint32_t k = m; k < end; k++) {
            c->map[k] = (uint32_t)(uintptr_t)host - (m << 20);
            c->present[k] = 1;
        }
        m = end - 1;
    }
    return 0;
}
