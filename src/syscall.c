/* A small part of the Darwin PowerPC BSD syscall interface.
 *
 * Number in r0, arguments from r3; a 64-bit argument takes two registers, high
 * word first. On success the kernel skips the instruction after sc; on failure
 * it returns to it with errno in r3. Guest paths are host paths: there is no
 * sandbox. Page protections are not enforced. */
#include <errno.h>
#include <stdio.h>
#include <fcntl.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>
#include <stdlib.h>
#include "gmem.h"
#include "syscall.h"

#define PAGE  4096u
#define PAGES (1u << 14)                    /* 64 MB of guest memory */

/* Darwin's values, which the guest uses whatever the host is */
enum { D_ENOENT = 2, D_EBADF = 9, D_ENOMEM = 12, D_EFAULT = 14, D_EINVAL = 22, D_ENOTSUP = 45 };
enum { D_O_NONBLOCK = 4, D_O_APPEND = 8, D_O_CREAT = 0x200, D_O_TRUNC = 0x400,
       D_O_EXCL = 0x800 };
enum { D_MAP_SHARED = 1, D_MAP_FIXED = 0x10, D_MAP_ANON = 0x1000, D_PROT_WRITE = 2 };

static uint8_t used[PAGES];
static uint32_t arena_lo, arena_hi;
static const char *root;

void darwin_init(uint32_t mem_size, uint32_t image_end, const char *dir)
{
    root = dir;
    uint32_t floor = 16u << 20;
    if (image_end > floor) floor = image_end;
    arena_lo = (floor + PAGE - 1) / PAGE;
    arena_hi = (mem_size - (2u << 20)) / PAGE;      /* stay below the stack */
    if (arena_hi > PAGES) arena_hi = PAGES;
    memset(used, 0, sizeof used);
}

static int guest_errno(int e)
{
#ifdef __APPLE__
    return e;
#else
    switch (e) {                            /* where Linux and Darwin differ */
    case EAGAIN:       return 35;
    case EDEADLK:      return 11;
    case ENAMETOOLONG: return 63;
    case ELOOP:        return 62;
    case ENOTEMPTY:    return 66;
    case ENOSYS:       return 78;
    case EOVERFLOW:    return 84;
    default:           return e <= 34 ? e : D_EINVAL;
    }
#endif
}

/* absolute guest paths are looked up under RC_ROOT first */
static const char *host_path(const char *p)
{
    static char buf[1024];
    if (root && p[0] == '/' && strlen(root) + strlen(p) < sizeof buf) {
        strcpy(buf, root);
        strcat(buf, p);
        if (!access(buf, F_OK)) return buf;
    }
    return p;
}

static int open_flags(uint32_t f)
{
    int h = (f & 3) == 1 ? O_WRONLY : (f & 3) == 2 ? O_RDWR : O_RDONLY;
    if (f & D_O_NONBLOCK) h |= O_NONBLOCK;
    if (f & D_O_APPEND)   h |= O_APPEND;
    if (f & D_O_CREAT)    h |= O_CREAT;
    if (f & D_O_TRUNC)    h |= O_TRUNC;
    if (f & D_O_EXCL)     h |= O_EXCL;
    return h;
}

/* returns 0 and the guest address, or a Darwin errno */
static int do_mmap(ppc_cpu *c, uint32_t *out)
{
    uint32_t addr = c->gpr[3], len = c->gpr[4], prot = c->gpr[5], flags = c->gpr[6];
    int fd = (int)c->gpr[7];
    off_t pos = (off_t)((uint64_t)c->gpr[8] << 32 | c->gpr[9]);
    if (!len || (pos & (PAGE - 1))) return D_EINVAL;
    if (len > c->mem_size) return D_ENOMEM;
    /* a private copy cannot write changes back to a file */
    if ((flags & D_MAP_SHARED) && (prot & D_PROT_WRITE) && !(flags & D_MAP_ANON))
        return D_ENOTSUP;
    uint32_t n = (len + PAGE - 1) / PAGE, first;
    if (flags & D_MAP_FIXED) {
        if ((addr & (PAGE - 1)) || !addr) return D_EINVAL;
        if (c->map && gmem_map(c, addr, n * PAGE)) return D_ENOMEM;
        if (!guest_ok(c, addr, n * PAGE)) return D_EINVAL;
        first = addr / PAGE;
    } else {
        uint32_t run = 0, p;
        for (p = arena_lo; p < arena_hi && run < n; p++)
            run = used[p] ? 0 : run + 1;
        if (run < n) return D_ENOMEM;
        first = p - n;
    }
    uint8_t *dst = guest_ptr(c, first * PAGE);
    if (!(flags & D_MAP_ANON)) {
        if (fcntl(fd, F_GETFL) < 0) return D_EBADF;
        memset(dst, 0, n * PAGE);
        for (uint32_t done = 0; done < len;) {
            ssize_t got = pread(fd, dst + done, len - done, pos + done);
            if (got < 0) return guest_errno(errno);
            if (!got) break;                /* the rest stays zero */
            done += got;
        }
    } else {
        memset(dst, 0, n * PAGE);
    }
    for (uint32_t p = first; p < first + n && p < PAGES; p++)
        used[p] = 1;                        /* only the low arena is tracked */
    jit_flush();                            /* code may have been replaced */
    *out = first * PAGE;
    return 0;
}

int darwin_syscall(ppc_cpu *c)
{
    uint32_t *r = c->gpr;
    int err = 0;
    int64_t ret = 0;

    /* Mach traps have negative numbers and return to the next instruction.
     * Port names are made up: nothing can be sent to them yet. */
    switch ((int32_t)r[0]) {
    case -26: r[3] = 0x103; return -1;                  /* mach_reply_port */
    case -27: r[3] = 0x203; return -1;                  /* thread_self_trap */
    case -28: r[3] = 0x303; return -1;                  /* task_self_trap */
    case -29: r[3] = 0x403; return -1;                  /* host_self_trap */
    case -31: {                                         /* mach_msg_overwrite_trap: log the request, then fail it */
        uint32_t msg = r[3];
        fprintf(stderr, "mach_msg %08x option %x send %u rcv %u rcv_name %x timeout %u\n",
                msg, r[4], r[5], r[6], r[7], r[8]);
        if (guest_ok(c, msg, 40)) {
            const uint8_t *h = guest_ptr(c, msg);   /* header: bits, size, remote, local, reserved, id */
            fprintf(stderr, "  bits %08x size %u remote %08x local %08x id %d\n",
                    be32(h), be32(h + 4), be32(h + 8), be32(h + 12), (int)be32(h + 20));
            /* the whole body, up to the send size, and the reply buffer */
            uint32_t words = (r[5] > 24 ? r[5] - 24 : 0) / 4;
            if (words > 12) words = 12;
            fprintf(stderr, "  body");
            for (uint32_t i = 0; i < words && guest_ok(c, msg + 24 + 4 * i, 4); i++)
                fprintf(stderr, " %08x", be32(guest_ptr(c, msg + 24 + 4 * i)));
            fprintf(stderr, "\n  rcv_msg %08x rcv_size %u\n", r[10], r[6]);
            /* nine arguments fit in r3..r11; the first stack parameter is at r1+24 */
            fprintf(stderr, "  r9 %08x r10 %08x r11 %08x stack24 %08x\n", r[9], r[10], r[11],
                    guest_ok(c, r[1] + 24, 4) ? be32(guest_ptr(c, r[1] + 24)) : 0);
        }
        r[3] = 0x10000003;                              /* MACH_SEND_INVALID_DEST, as before */
        return -1;
    }
    }

    switch (r[0]) {
    case 1:                                             /* exit */
        return (int)r[3];
    case 3: case 4: {                                   /* read, write */
        if (!guest_ok(c, r[4], r[5])) { err = D_EFAULT; break; }
        ssize_t n = r[0] == 3 ? read(r[3], guest_ptr(c, r[4]), r[5])
                              : write(r[3], guest_ptr(c, r[4]), r[5]);
        if (n < 0) err = guest_errno(errno); else ret = n;
        break;
    }
    case 5: {                                           /* open */
        uint32_t n = 0;                         /* find the NUL, byte by byte */
        while (n < 1023 && guest_ok(c, r[3] + n, 1) && *guest_ptr(c, r[3] + n)) n++;
        if (!guest_ok(c, r[3], n + 1) || *guest_ptr(c, r[3] + n)) { err = D_EFAULT; break; }
        int fd = open(host_path((const char *)guest_ptr(c, r[3])), open_flags(r[4]),
                      r[5] & 07777);
        if (fd < 0) err = guest_errno(errno); else ret = fd;
        break;
    }
    case 6:                                             /* close */
        if (close(r[3]) < 0) err = guest_errno(errno);
        break;
    case 73: {                                          /* munmap */
        uint32_t len = r[4];
        if ((r[3] & (PAGE - 1)) || !len || !guest_ok(c, r[3], len)) { err = D_EINVAL; break; }
        for (uint32_t p = r[3] / PAGE; p <= (r[3] + len - 1) / PAGE && p < PAGES; p++)
            used[p] = 0;
        jit_flush();
        break;
    }
    case 197: {                                         /* mmap */
        uint32_t at = 0;
        err = do_mmap(c, &at);
        ret = at;
        break;
    }
    case 199: {                                         /* lseek: 64-bit */
        off_t off = (off_t)((uint64_t)r[4] << 32 | r[5]);
        if (r[6] > 2) { err = D_EINVAL; break; }
        off_t at = lseek(r[3], off, r[6]);
        if (at < 0) { err = guest_errno(errno); break; }
        r[3] = (uint32_t)((uint64_t)at >> 32);
        r[4] = (uint32_t)at;
        c->pc += 4;
        return -1;
    }
    case 202: {                                         /* sysctl: only {CTL_HW, HW_PAGESIZE} */
        uint32_t mib = r[3], oldp = r[5], oldlenp = r[6];
        if (r[4] != 2 || !guest_ok(c, mib, 8)) { err = D_EINVAL; break; }
        const uint8_t *m = guest_ptr(c, mib);
        if (be32(m) != 6 || be32(m + 4) != 7) { err = D_ENOENT; break; }
        if (oldp) {
            if (!guest_ok(c, oldp, 4)) { err = D_EFAULT; break; }
            uint8_t *o = guest_ptr(c, oldp);    /* 4096, big-endian */
            o[0] = 0; o[1] = 0; o[2] = 0x10; o[3] = 0;
        }
        if (oldlenp) {
            if (!guest_ok(c, oldlenp, 4)) { err = D_EFAULT; break; }
            uint8_t *l = guest_ptr(c, oldlenp); /* the size of the value written */
            l[0] = 0; l[1] = 0; l[2] = 0; l[3] = 4;
        }
        break;
    }
    case 20: ret = getpid(); break;                     /* getpid */
    case 24: ret = getuid(); break;                     /* getuid */
    case 25: ret = geteuid(); break;                    /* geteuid */
    case 43: ret = getegid(); break;                    /* getegid */
    case 47: ret = getgid(); break;                     /* getgid */
    case 0x7FF1:                                        /* PPC fast trap: li r0,0x7ff1; sc; blr */
        /* Fast traps return to sc+4 (the blr), not sc+8: no skip on success. */
        r[3] = GUEST_TLS;                               /* guessed: per-thread data pointer, dyld reads it */
        return -1;
    default:
        fprintf(stderr, "unimplemented syscall %d at %08x\n", (int)r[0], c->pc - 4);
        return 4;
    }
    if (err) {
        r[3] = err;                                     /* no skip */
    } else {
        r[3] = (uint32_t)ret;
        c->pc += 4;
    }
    return -1;
}
