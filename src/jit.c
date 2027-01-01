/* Code cache, block lookup and dispatcher. */
#include <string.h>
#include <sys/mman.h>
#include "gmem.h"
#include "ppc.h"
#include "arm.h"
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
static unsigned generation;         /* bumped by every flush */
static int (*enter)(ppc_cpu *, uint8_t *mem, void *code);
struct jit_jump jit_jumps[JUMP_SLOTS];
void (*jit_block_hook)(const ppc_cpu *, uint32_t);

/* one bit per 4 KiB guest page that has translated code */
static uint8_t has_code[1u << 17];

static void mark_code(uint32_t page) { has_code[page >> 3 & 0x1FFFF] |= 1u << (page & 7); }

/* guest memory in this range changed hands: drop translations only if needed */
void jit_flush_range(uint32_t addr, uint32_t len)
{
    if (!len) return;
    for (uint32_t p = addr >> 12; p <= (addr + len - 1) >> 12; p++)
        if (has_code[p >> 3] >> (p & 7) & 1) { jit_flush(); return; }
}

void jit_flush(void)
{
    memset(has_code, 0, sizeof has_code);
    memset(map, 0, sizeof map);
    for (int i = 0; i < JUMP_SLOTS; i++)
        jit_jumps[i].pc = 1;                /* never an instruction address */
    top = cache + 16;               /* keep the trampoline */
    generation++;
}

int jit_init(size_t bytes)
{
    if (bytes > (32u << 20)) bytes = 32u << 20;     /* reach of an ARM B */
    static const uint32_t tramp[] = {
        0xE92D4FF8,                 /* push {r3-r11, lr}  (keeps sp aligned) */
        0xE1A04000,                 /* mov r4, r0 */
        0xE1A05001,                 /* mov r5, r1 */
        0xE12FFF12,                 /* bx r2 */
    };
    /* NB: needs a kernel that permits RWX pages. */
    cache = mmap(NULL, bytes, PROT_READ|PROT_WRITE|PROT_EXEC,
                 MAP_PRIVATE|MAP_ANON, -1, 0);
#ifdef __APPLE__ /* some iOS setups only allow this with MAP_JIT */
    if (cache == MAP_FAILED)
        cache = mmap(NULL, bytes, PROT_READ|PROT_WRITE|PROT_EXEC,
                     MAP_PRIVATE|MAP_ANON|MAP_JIT, -1, 0);
#endif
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
    if (jit_block_hook) jit_block_hook(cpu, pc);
    uint32_t *start = (uint32_t *)top;
    uint32_t *stop = jit_translate(start, cpu, pc);
    top = (uint8_t *)stop;
    FLUSH_ICACHE(start, (uint8_t *)stop - (uint8_t *)start);
    mark_code(pc >> 12);
    mark_code((pc >> 12) + 1);              /* a block may run into the next */
    map[h].pc = pc;
    map[h].code = start;
    return start;
}

/* Translated FP code needs denormals (FZ and default-NaN off) and the guest's
 * rounding mode. Returns the previous FPSCR. */
static uint32_t fp_enter(uint32_t rn)
{
    static const uint8_t mode[4] = { 0, 3, 1, 2 };     /* PPC RN -> ARM RMode */
    uint32_t old;
    __asm__ volatile("vmrs %0, fpscr" : "=r"(old));
    uint32_t want = (old & ~(3u << 22 | 3u << 24)) | (uint32_t)mode[rn & 3] << 22;
    __asm__ volatile("vmsr fpscr, %0" :: "r"(want));
    return old;
}
static void fp_leave(uint32_t old)
{
    __asm__ volatile("vmsr fpscr, %0" :: "r"(old));
}

static uint32_t flat_map[4096];

/* a jump outside guest memory; bare test CPUs declare no bounds */
static int wild(const ppc_cpu *cpu)
{ return (cpu->map || cpu->mem_size) && !guest_ok(cpu, cpu->pc, 4); }

static int run(ppc_cpu *cpu)
{
    uint32_t *map = cpu->map;
    if (!map) {                     /* one block: every MiB has the same offset */
        for (int i = 0; i < 4096; i++) flat_map[i] = (uint32_t)(uintptr_t)cpu->mem;
        map = flat_map;
    }
    if (wild(cpu)) return EXIT_ILLEGAL;
    uint32_t *code = lookup(cpu, cpu->pc);
    for (;;) {
        if (__atomic_exchange_n(&cpu->interrupt, 0, __ATOMIC_ACQUIRE))
            return EXIT_INTERRUPT;
        cpu->link_site = 0;
        int why = enter(cpu, (uint8_t *)map, code);
        if (why == EXIT_ICBI) jit_flush();          /* drops all links too */
        else if (why == EXIT_ILLEGAL) {             /* not translated */
            if (fallback_step(cpu)) return why;
            fp_enter(cpu->fp_rn);                   /* it may have changed */
        } else if (why != EXIT_NEXT) return why;

        unsigned before = generation;
        if (wild(cpu)) return EXIT_ILLEGAL;
        code = lookup(cpu, cpu->pc);
        if (why == EXIT_NEXT) {
            struct jit_jump *j = &jit_jumps[(cpu->pc >> 2) & (JUMP_SLOTS - 1)];
            j->pc = cpu->pc;
            j->code = code;
        }
        /* if lookup() flushed, the slot we would patch no longer exists */
        if (why == EXIT_NEXT && cpu->link_site && generation == before) {
            uint32_t *site = (uint32_t *)(uintptr_t)cpu->link_site;
            patch(site, code, AL);
            FLUSH_ICACHE(site, 4);
        }
    }
}

int jit_run(ppc_cpu *cpu)
{
    uint32_t host = fp_enter(cpu->fp_rn);
    int why = run(cpu);
    fp_leave(host);
    return why;
}
