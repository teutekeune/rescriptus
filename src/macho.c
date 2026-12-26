/* Loader for statically linked 32-bit PowerPC Mach-O executables. */
#include <string.h>
#include "ppc.h"

#define STACK_ROOM 0x100000u            /* kept clear of segments */

/* does [off, off+n) lie inside a buffer of size len? */
static int fits(size_t len, uint32_t off, uint32_t n)
{ return off <= len && n <= len - off; }

static void put32(uint8_t *p, uint32_t v)
{ p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

/* Darwin static entry: r1 -> argc, argv..., NULL, envp NULL, apple NULL */
static const char *build_stack(ppc_cpu *cpu, uint32_t top, int argc, char **argv)
{
    uint32_t ptr[64], sp = top;
    if (argc > 64) return "too many arguments";
    for (int i = argc - 1; i >= 0; i--) {
        size_t n = strlen(argv[i]) + 1;
        if (n > STACK_ROOM / 4 || top - sp + n > STACK_ROOM / 2)
            return "arguments too long";
        sp -= n;
        memcpy(cpu->mem + sp, argv[i], n);
        ptr[i] = sp;
    }
    sp = (sp - 4 * (argc + 4)) & ~15u;
    put32(cpu->mem + sp, argc);
    for (int i = 0; i < argc + 3; i++)
        put32(cpu->mem + sp + 4 + 4 * i, i < argc ? ptr[i] : 0);
    cpu->gpr[1] = sp;
    return NULL;
}

const char *macho_load(ppc_cpu *cpu, uint32_t mem_size, const uint8_t *file,
                       size_t len, int argc, char **argv)
{
    if (len >= 8 && be32(file) == 0xCAFEBABE) {     /* fat: pick ppc */
        uint32_t n = be32(file + 4), k;
        if (n > 32 || !fits(len, 8, 20 * n)) return "bad fat header";
        for (k = 0; k < n && be32(file + 8 + 20 * k) != 18; k++) ;
        if (k == n) return "no 32-bit PowerPC slice";
        uint32_t off = be32(file + 16 + 20 * k), size = be32(file + 20 + 20 * k);
        if (!fits(len, off, size)) return "bad fat slice";
        file += off;
        len = size;
    }
    if (len < 28 || be32(file) != 0xFEEDFACE || be32(file + 4) != 18)
        return "not a 32-bit PowerPC Mach-O";
    if (be32(file + 12) != 2) return "not an executable";

    uint32_t ncmds = be32(file + 16), at = 28;
    int have_entry = 0;
    for (uint32_t i = 0; i < ncmds; i++) {
        if (!fits(len, at, 8)) return "truncated load commands";
        const uint8_t *lc = file + at;
        uint32_t cmd = be32(lc), size = be32(lc + 4);
        if (size < 8 || !fits(len, at, size)) return "bad load command";

        if (cmd == 0xC || cmd == 0xE)           /* LOAD_DYLIB, LOAD_DYLINKER */
            return "dynamically linked (dyld is not supported yet)";
        if (cmd == 1) {                         /* LC_SEGMENT */
            if (size < 56) return "bad segment";
            uint32_t addr = be32(lc + 24), vsize = be32(lc + 28);
            uint32_t off = be32(lc + 32), fsize = be32(lc + 36);
            if (be32(lc + 44)) {                /* skip __PAGEZERO (no access) */
                if (!fits(mem_size - STACK_ROOM, addr, vsize))
                    return "segment outside guest memory";
                if (fsize > vsize || !fits(len, off, fsize))
                    return "segment outside file";
                memcpy(cpu->mem + addr, file + off, fsize);
                memset(cpu->mem + addr + fsize, 0, vsize - fsize);
                if (addr + vsize > cpu->image_end) cpu->image_end = addr + vsize;
            }
        }
        if (cmd == 5) {                         /* LC_UNIXTHREAD */
            /* flavor 1 = PPC_THREAD_STATE: srr0, srr1, r0..r31, ... */
            if (size < 16 + 34 * 4 || be32(lc + 8) != 1) return "bad thread state";
            cpu->pc = be32(lc + 16);
            for (int r = 0; r < 32; r++) cpu->gpr[r] = be32(lc + 24 + 4 * r);
            have_entry = 1;
        }
        at += size;
    }
    if (!have_entry) return "no entry point";
    return build_stack(cpu, mem_size - 16, argc, argv);
}
