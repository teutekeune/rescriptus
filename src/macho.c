/* Loader for statically linked 32-bit PowerPC Mach-O executables. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gmem.h"

#define STACK_ROOM 0x100000u            /* kept clear of segments */

/* does [off, off+n) lie inside a buffer of size len? */
static int fits(size_t len, uint32_t off, uint32_t n)
{ return off <= len && n <= len - off; }

static void put32(uint8_t *p, uint32_t v)
{ p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

/* Static entry: r1 -> argc, argv..., NULL, envp NULL, apple NULL. With dyld the
 * main image's header address comes first and apple[0] is its path. */
static const char *build_stack(ppc_cpu *cpu, uint32_t top, int argc, char **argv,
                               uint32_t header)
{
    extern char **environ;
    static uint32_t ptr[2048];
    uint32_t sp = top;
    int envc = 0;
    while (environ[envc]) envc++;
    if (argc + envc > 2048) return "too many arguments";
    for (int i = argc + envc - 1; i >= 0; i--) {
        const char *s = i < argc ? argv[i] : environ[i - argc];
        size_t n = strlen(s) + 1;
        if (n > STACK_ROOM / 4 || top - sp + n > STACK_ROOM / 2)
            return "arguments too long";
        sp -= n;
        memcpy(cpu->mem + sp, s, n);
        ptr[i] = sp;
    }
    sp = (sp - 4 * (argc + envc + 6)) & ~15u;
    uint32_t w = sp;
    if (header) { put32(cpu->mem + w, header); w += 4; }
    put32(cpu->mem + w, argc); w += 4;
    for (int k = 0; k < argc; k++, w += 4) put32(cpu->mem + w, ptr[k]);
    put32(cpu->mem + w, 0); w += 4;                         /* end of argv */
    for (int k = 0; k < envc; k++, w += 4) put32(cpu->mem + w, ptr[argc + k]);
    put32(cpu->mem + w, 0); w += 4;                         /* end of envp */
    if (header) { put32(cpu->mem + w, ptr[0]); w += 4; }    /* apple[0] */
    put32(cpu->mem + w, 0);
    cpu->gpr[1] = sp;
    return NULL;
}

struct image {
    uint32_t entry, header, regs[32];
    char linker[256];                   /* empty for a static program */
    int have_entry;
};

/* Maps one Mach-O's segments. filetype: 2 executable, 7 dynamic linker. */
static const char *load_image(ppc_cpu *cpu, const uint8_t *file, size_t len,
                              uint32_t filetype, struct image *im)
{
    memset(im, 0, sizeof *im);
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
    if (be32(file + 12) != filetype) return "wrong Mach-O file type";

    uint32_t ncmds = be32(file + 16), at = 28;
    for (uint32_t i = 0; i < ncmds; i++) {
        if (!fits(len, at, 8)) return "truncated load commands";
        const uint8_t *lc = file + at;
        uint32_t cmd = be32(lc), size = be32(lc + 4);
        if (size < 8 || !fits(len, at, size)) return "bad load command";

        if (cmd == 0xE) {                       /* LC_LOAD_DYLINKER */
            uint32_t o = size >= 12 ? be32(lc + 8) : size;
            if (o >= size || !memchr(lc + o, 0, size - o) ||
                strlen((const char *)lc + o) >= sizeof im->linker)
                return "bad linker name";
            strcpy(im->linker, (const char *)lc + o);
        }
        if (cmd == 1) {                         /* LC_SEGMENT */
            if (size < 56) return "bad segment";
            uint32_t addr = be32(lc + 24), vsize = be32(lc + 28);
            uint32_t off = be32(lc + 32), fsize = be32(lc + 36);
            if (be32(lc + 44) && vsize) {       /* skip __PAGEZERO (no access) */
                if (fsize > vsize || !fits(len, off, fsize))
                    return "segment outside file";
                if (cpu->map ? gmem_map(cpu, addr, vsize) != 0
                             : !fits(cpu->mem_size - STACK_ROOM, addr, vsize))
                    return "segment outside guest memory";
                if (!guest_ok(cpu, addr, vsize)) return "segment not contiguous";
                memcpy(guest_ptr(cpu, addr), file + off, fsize);
                memset(guest_ptr(cpu, addr) + fsize, 0, vsize - fsize);
                if (!off && fsize) im->header = addr;
                if (addr < cpu->mem_size && addr + vsize > cpu->image_end)
                    cpu->image_end = addr + vsize;
            }
        }
        if (cmd == 4 || cmd == 5) {             /* LC_THREAD, LC_UNIXTHREAD */
            /* flavor 1 = PPC_THREAD_STATE: srr0, srr1, r0..r31, ... */
            if (size < 16 + 34 * 4 || be32(lc + 8) != 1) return "bad thread state";
            im->entry = be32(lc + 16);
            for (int r = 0; r < 32; r++) im->regs[r] = be32(lc + 24 + 4 * r);
            im->have_entry = 1;
        }
        at += size;
    }
    return NULL;
}

static uint8_t *read_file(const char *path, size_t *len)
{
    enum { MAX = 8u << 20 };
    FILE *f = fopen(path, "rb");
    uint8_t *p = f ? malloc(MAX) : NULL;
    if (p) *len = fread(p, 1, MAX, f);
    if (f) fclose(f);
    return p;
}

const char *macho_load(ppc_cpu *cpu, const uint8_t *file, size_t len,
                       const char *root, int argc, char **argv)
{
    struct image exe, ld;
    const char *why = load_image(cpu, file, len, 2, &exe);
    if (why) return why;

    struct image *start = &exe;
    if (exe.linker[0]) {
        char path[1024];
        if (!root) return "dynamically linked (set RC_ROOT to a Mac OS X tree)";
        if (strlen(root) + strlen(exe.linker) >= sizeof path) return "path too long";
        strcpy(path, root);
        strcat(path, exe.linker);
        size_t n = 0;
        uint8_t *d = read_file(path, &n);
        if (!d) return "cannot read the dynamic linker under RC_ROOT";
        why = load_image(cpu, d, n, 7, &ld);
        free(d);
        if (why) return why;
        start = &ld;
    }
    if (!start->have_entry) return "no entry point";
    cpu->pc = start->entry;
    memcpy(cpu->gpr, start->regs, sizeof cpu->gpr);
    return build_stack(cpu, cpu->mem_size - 16, argc, argv,
                       exe.linker[0] ? exe.header : 0);
}
