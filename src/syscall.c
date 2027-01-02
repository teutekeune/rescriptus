/* A small part of the Darwin PowerPC BSD syscall interface.
 *
 * Number in r0, arguments from r3; a 64-bit argument takes two registers, high
 * word first. On success the kernel skips the instruction after sc; on failure
 * it returns to it with errno in r3. Guest paths are host paths: there is no
 * sandbox. Page protections are not enforced. */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <fcntl.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <dirent.h>
#include "gmem.h"
#include "syscall.h"
#include "ports.h"
#include "signals.h"
#include "threads.h"

#ifdef __APPLE__
#include <mach/mach_time.h>
#else
#include <time.h>
#endif

/* The guest's time base, as the interpreter computes it for mftb: 40 ns ticks. */
static uint64_t guest_ticks(void)
{
#ifdef __APPLE__
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    return mach_absolute_time() * tb.numer / tb.denom / 40;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return ((uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec) / 40;
#endif
}
uint32_t mach_reply_port(void);

#define PAGE  4096u
#define PAGES (1u << 15)                    /* 128 MB of guest memory */

/* Darwin's values, which the guest uses whatever the host is */
enum { D_EBADF = 9, D_ENOMEM = 12, D_EFAULT = 14, D_EINVAL = 22, D_ENOTSUP = 45 };
enum { D_O_NONBLOCK = 4, D_O_APPEND = 8, D_O_CREAT = 0x200, D_O_TRUNC = 0x400,
       D_O_EXCL = 0x800 };
enum { D_MAP_SHARED = 1, D_MAP_FIXED = 0x10, D_MAP_ANON = 0x1000, D_PROT_WRITE = 2 };

static uint8_t used[PAGES];
static uint32_t arena_lo, arena_hi;
static const char *root;

/* RC_VROOT: the tree is the guest's whole volume. "/" is its top folder, which
 * has ID 2 as on HFS+, and new top-level files are made inside the tree. */
static int vroot(void) { return root && getenv("RC_VROOT"); }

uint32_t guest_ino(uint64_t ino)
{
    static uint64_t top;
    struct stat st;
    if (!vroot()) return ino;
    if (!top && !stat(root, &st)) top = st.st_ino;
    return ino == top ? 2 : ino;
}

void darwin_init(uint32_t mem_size, uint32_t image_end, const char *dir)
{
    root = dir;
    uint32_t floor = 16u << 20;
    if (image_end > floor) floor = image_end;
    arena_lo = (floor + PAGE - 1) / PAGE;
    arena_hi = (mem_size - (2u << 20)) / PAGE;      /* stay below the stack */
    if (arena_hi > PAGES) arena_hi = PAGES;
    memset(used, 0, sizeof used);
    for (uint32_t p = 0; p < (image_end + PAGE - 1) / PAGE && p < PAGES; p++)
        used[p] = 1;                    /* the program itself */
}

void put32(uint8_t *p, uint32_t v)
{ p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

int guest_errno(int e)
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
/* Maps a guest path into RC_ROOT, following links the way the guest sees them:
 * an absolute link inside the tree stays inside the tree. The last component is
 * followed only when asked (not for lstat, unlink and the like). */
static const char *map_path(const char *p, int follow)
{
    static char out[2048];
    char rest[2048], link[1024];
    struct stat st;
    /* "/" itself stays the real root, or getcwd() cannot walk up to it */
    if (!root || p[0] != '/' || (!p[1] && !vroot()) || strlen(p) >= 1024) return p;
    size_t base = strlen(root), len = base;
    int links = 0;
    if (base >= 1024) return p;
    strcpy(rest, p);
    strcpy(out, root);

    for (char *at = rest; *at;) {
        at += strspn(at, "/");
        size_t n = strcspn(at, "/");
        if (!n) break;
        char *next = at + n;
        int last = !next[strspn(next, "/")];
        if (n == 1 && at[0] == '.') { at = next; continue; }
        if (n == 2 && at[0] == '.' && at[1] == '.') {   /* never above the root */
            while (len > base && out[--len] != '/') { }
            out[len] = 0;
            at = next;
            continue;
        }
        if (len + n + 2 >= sizeof out) return p;
        out[len] = '/';
        memcpy(out + len + 1, at, n);
        out[len + 1 + n] = 0;
        if (lstat(out, &st)) {
            /* missing: a new file goes in the tree if its folder is there */
            if (last && (links || len > base || vroot())) return out;
            return p;
        }
        if (S_ISLNK(st.st_mode) && (!last || follow)) {
            ssize_t got = readlink(out, link, sizeof link - 1);
            if (got < 0 || ++links > 32 || got + strlen(next) >= sizeof rest) return p;
            link[got] = 0;
            char joined[2048];
            snprintf(joined, sizeof joined, "%s%s", link, next);
            strcpy(rest, joined);
            at = rest;
            if (link[0] == '/') len = base;             /* the tree's root */
            out[len] = 0;
            continue;
        }
        len += n + 1;
        at = next;
    }
    return out;
}

const char *host_path(const char *p) { return map_path(p, 0); }
const char *host_path_follow(const char *p) { return map_path(p, 1); }

static void put16(uint8_t *p, uint32_t v) { p[0] = v >> 8; p[1] = v; }

/* guest string, or NULL if it is not a terminated string of mapped memory */
const char *guest_str_long(const ppc_cpu *c, uint32_t at)
{
    for (uint32_t n = 0; n < 65536; n++) {
        if (!guest_ok(c, at, n + 1)) return NULL;
        if (!*guest_ptr(c, at + n)) return (const char *)guest_ptr(c, at);
    }
    return NULL;
}

const char *guest_str(const ppc_cpu *c, uint32_t at)
{
    for (uint32_t n = 0; n < 1024; n++) {
        if (!guest_ok(c, at, n + 1)) return NULL;
        if (!*guest_ptr(c, at + n)) return (const char *)guest_ptr(c, at);
    }
    return NULL;
}

/* Tiger's 32-bit struct stat: 96 bytes, big-endian */
static int put_stat(ppc_cpu *c, uint32_t at, const struct stat *s)
{
    if (!guest_ok(c, at, 96)) return D_EFAULT;
    uint8_t *p = guest_ptr(c, at);
    memset(p, 0, 96);
    put32(p, s->st_dev);            put32(p + 4, guest_ino(s->st_ino));
    put16(p + 8, s->st_mode);       put16(p + 10, s->st_nlink);
    put32(p + 12, s->st_uid);       put32(p + 16, s->st_gid);
    put32(p + 20, s->st_rdev);      put32(p + 24, s->st_atime);
    put32(p + 32, s->st_mtime);     put32(p + 40, s->st_ctime);
    put32(p + 48, (uint64_t)s->st_size >> 32);
    put32(p + 52, s->st_size);
    put32(p + 56, (uint64_t)s->st_blocks >> 32);
    put32(p + 60, s->st_blocks);    put32(p + 64, s->st_blksize);
    return 0;
}

#define MAX_DIRS 64
static struct { DIR *d; struct dirent *held; } dirs[MAX_DIRS];

/* getdirentries, built on readdir because the host's record layout differs */
static int do_dirents(ppc_cpu *c, int fd, uint32_t buf, uint32_t len, int64_t *ret)
{
    if (fd < 0 || fd >= MAX_DIRS) return D_EBADF;
    if (!guest_ok(c, buf, len)) return D_EFAULT;
    if (!dirs[fd].d) {
        int copy = dup(fd);
        if (copy < 0 || !(dirs[fd].d = fdopendir(copy))) return guest_errno(errno);
    }
    uint32_t used_bytes = 0;
    for (;;) {
        struct dirent *e = dirs[fd].held ? dirs[fd].held : readdir(dirs[fd].d);
        dirs[fd].held = NULL;
        if (!e) break;
        uint32_t n = strlen(e->d_name);
        if (n > 255) continue;
        uint32_t rec = (8 + n + 1 + 3) & ~3u;
        if (used_bytes + rec > len) { dirs[fd].held = e; break; }
        uint8_t *p = guest_ptr(c, buf + used_bytes);
        memset(p, 0, rec);
        put32(p, guest_ino(e->d_ino));
        put16(p + 4, rec);
        p[6] = e->d_type;
        p[7] = n;
        memcpy(p + 8, e->d_name, n);
        used_bytes += rec;
    }
    *ret = used_bytes;
    return 0;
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

/* Zeroes guest memory without making it resident: fresh anonymous pages are
 * mapped over the whole host pages of the range, which also gives back the old
 * ones. Only the low arena is one private block; elsewhere, just memset. */
static void zero_guest(ppc_cpu *c, uint32_t addr, uint32_t len)
{
    uint8_t *p = guest_ptr(c, addr);
    if ((uint64_t)addr + len <= c->mem_size) {
        uintptr_t page = getpagesize();
        uintptr_t lo = (uintptr_t)p, hi = lo + len;
        uintptr_t a = (lo + page - 1) & ~(page - 1), b = hi & ~(page - 1);
        if (a < b && mmap((void *)a, b - a, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) != MAP_FAILED) {
            memset(p, 0, a - lo);
            memset((void *)b, 0, hi - b);
            return;
        }
    }
    memset(p, 0, len);
}

/* Puts the file's own pages under dst instead of copying them: they stay clean
 * and shared between processes until the guest writes to them. The range must
 * already be zeroed anonymous memory. Returns 0 if the caller has to copy. */
static int map_file(uint8_t *dst, uint32_t len, int fd, off_t pos)
{
    size_t page = getpagesize();
    struct stat st;
    if (((uintptr_t)dst | (uintptr_t)pos) & (page - 1)) return 0;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) return 0;
    if (pos >= st.st_size) return 1;                    /* all zeroes */
    /* pages wholly past the end of the file would fault: leave them anonymous */
    uint32_t n = st.st_size - pos < len ? (uint32_t)(st.st_size - pos) : len;
    size_t whole = (n + page - 1) & ~(page - 1);
    if (mmap(dst, whole, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED,
             fd, pos) == MAP_FAILED)
        return 0;
    /* as before, nothing past len comes from the file */
    if (n == len && whole > n && pos + n < st.st_size) memset(dst + n, 0, whole - n);
    return 1;
}

/* returns 0 and the guest address, or a Darwin errno */
static int do_mmap(ppc_cpu *c, uint32_t *out)
{
    uint32_t addr = c->gpr[3], len = c->gpr[4], prot = c->gpr[5], flags = c->gpr[6];
    int fd = (int)c->gpr[7];
    off_t pos = (off_t)((uint64_t)c->gpr[8] << 32 | c->gpr[9]);
    if (!len || (pos & (PAGE - 1))) return D_EINVAL;
    if (len > c->mem_size) return D_ENOMEM;
    if ((flags & D_MAP_SHARED) && !(flags & (D_MAP_ANON | D_MAP_FIXED)) && c->map) {
        int e = gmem_share(c, fd, pos, len, prot & 3, out);
        return e ? guest_errno(e) : 0;
    }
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
        zero_guest(c, first * PAGE, n * PAGE);
        int mapped = map_file(dst, len, fd, pos);
        rc_log("mmap: file %u bytes at %x, offset %u: %s\n", len, first * PAGE,
               (unsigned)pos, mapped ? "mapped" : "COPIED");
        for (uint32_t done = mapped ? len : 0; done < len;) {
            ssize_t got = pread(fd, dst + done, len - done, pos + done);
            if (got < 0) return guest_errno(errno);
            if (!got) break;                /* the rest stays zero */
            done += got;
        }
    } else {
        if (len >= 256u << 10)
            rc_log("mmap: anon %u bytes at %x%s\n", len, first * PAGE,
                   first * PAGE < c->mem_size ? "" : ", zeroed by memset (resident)");
        zero_guest(c, first * PAGE, n * PAGE);
    }
    for (uint32_t p = first; p < first + n && p < PAGES; p++)
        used[p] = 1;                        /* only the low arena is tracked */
    jit_flush_range(first * PAGE, n * PAGE);    /* code may have been replaced */
    *out = first * PAGE;
    return 0;
}

int darwin_vm_allocate(ppc_cpu *c, uint32_t *addr, uint32_t len, int fixed)
{
    /* unlike mmap, a fixed vm_allocate must not replace what is there */
    if (fixed && len)
        for (uint32_t p = *addr / PAGE; p <= (*addr + len - 1) / PAGE && p < PAGES; p++)
            if (used[p]) return D_ENOMEM;
    uint32_t saved[10];
    memcpy(saved, c->gpr, sizeof saved);
    c->gpr[3] = *addr;
    c->gpr[4] = len;
    c->gpr[5] = 3;
    c->gpr[6] = D_MAP_ANON | (fixed ? D_MAP_FIXED : 0);
    c->gpr[7] = (uint32_t)-1;
    c->gpr[8] = c->gpr[9] = 0;
    int err = do_mmap(c, addr);
    memcpy(c->gpr, saved, sizeof saved);
    return err;
}

void darwin_vm_free(ppc_cpu *c, uint32_t addr, uint32_t len)
{
    if ((addr & (PAGE - 1)) || !len || !guest_ok(c, addr, len)) return;
    for (uint32_t p = addr / PAGE; p <= (addr + len - 1) / PAGE && p < PAGES; p++)
        used[p] = 0;
    if ((uint64_t)addr + len <= c->mem_size)
        zero_guest(c, addr, len);           /* hand the memory back */
    jit_flush_range(addr, len);
}

/* Only what `used` tracks: not the stack, commpage or shared windows. */
int darwin_vm_region(uint32_t *addr, uint32_t *size)
{
    uint32_t p = *addr / PAGE;
    while (p < PAGES && !used[p]) p++;
    if (p >= PAGES) return -1;
    uint32_t end = p;
    while (p && used[p - 1]) p--;
    while (end < PAGES && used[end]) end++;
    *addr = p * PAGE;
    *size = (end - p) * PAGE;
    return 0;
}

uint32_t darwin_vm_size(void)
{
    uint32_t n = 0;
    for (uint32_t p = 0; p < PAGES; p++) n += used[p];
    return n * PAGE;
}

/* One line to RC_LOG, or stderr without it. The file is opened each time, so
 * that a guest which daemonizes (closing or replacing its fds) cannot lose it. */
void rc_log(const char *fmt, ...)
{
    char line[512];
    int n = snprintf(line, sizeof line, "[%d] ", (int)getpid());
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line + n, sizeof line - n, fmt, ap);
    va_end(ap);
    if (getenv("RC_TIME")) {        /* at the end: "[pid] " stays first */
        struct timeval tv;
        gettimeofday(&tv, NULL);
        size_t len = strlen(line);
        if (len && line[len - 1] == '\n') len--;
        if (len > sizeof line - 16) len = sizeof line - 16;
        snprintf(line + len, sizeof line - len, " @%ld.%03d\n",
                 (long)(tv.tv_sec % 100000), (int)(tv.tv_usec / 1000));
    }
    const char *path = getenv("RC_LOG");
    int fd = path ? open(path, O_WRONLY | O_CREAT | O_APPEND, 0644) : 2;
    if (fd < 0) return;
    write(fd, line, strlen(line));
    if (path) close(fd);
}

/* "what: address image+offset". The image is the nearest Mach-O header below
 * the address; its LC_ID_DYLIB names it (the program and dyld have none). */
static void log_frame(ppc_cpu *c, const char *what, uint32_t at)
{
    for (uint32_t base = at & ~0xFFFu; base; base -= 0x1000) {
        if (!guest_ok(c, base, 28)) break;
        if (be32(guest_ptr(c, base)) != 0xfeedface) continue;
        const char *name = "(no dylib id)";
        uint32_t cmd = base + 28, n = be32(guest_ptr(c, base + 16));
        for (uint32_t i = 0; i < n && guest_ok(c, cmd, 12); i++) {
            uint32_t size = be32(guest_ptr(c, cmd + 4));
            if (size < 8 || !guest_ok(c, cmd, size)) break;
            if (be32(guest_ptr(c, cmd)) == 0xd) {           /* LC_ID_DYLIB */
                uint32_t off = be32(guest_ptr(c, cmd + 8));
                if (off < size && memchr(guest_ptr(c, cmd + off), 0, size - off))
                    name = (const char *)guest_ptr(c, cmd + off);
                break;
            }
            cmd += size;
        }
        rc_log("%s: %08x %s+0x%x\n", what, at, name, at - base);
        return;
    }
    rc_log("%s: %08x\n", what, at);
}

/* who got here: follow the PowerPC back chain */
void rc_backtrace(ppc_cpu *c, const char *what)
{
    log_frame(c, what, c->lr);
    for (uint32_t sp = c->gpr[1], next, n = 0; n < 24 && guest_ok(c, sp, 12); n++) {
        uint32_t at = be32(guest_ptr(c, sp + 8));
        if (at) log_frame(c, what, at);
        next = be32(guest_ptr(c, sp));
        if (next <= sp) break;
        sp = next;
    }
}

/* The host may use the same names (iOS has its own notifyd), so the guest's
 * shared memory gets names of its own: a hash, to stay within Darwin's limit. */
static void shm_name(const char *guest, char out[16])
{
    uint32_t h = 2166136261u;
    while (*guest) h = (h ^ (uint8_t)*guest++) * 16777619u;
    snprintf(out, 16, "/rc.%08x", h);
}

/* mach_msg and mach_msg_overwrite (trap -32), which differs in receiving into
 * a second buffer when r10 is set. Scatter lists are not supported. */
static uint32_t do_mach_msg(ppc_cpu *c, uint32_t msg, uint32_t option, uint32_t send_size,
                            uint32_t rcv_size, uint32_t rcv_name, uint32_t timeout,
                            uint32_t rcv_msg)
{
    int apart = (option & 2) && rcv_msg && rcv_msg != msg;
    /* messages to the emulated kernel objects are answered here */
    int ours = !ports_on || (guest_ok(c, msg, 24) && (option & 1) &&
                             be32(guest_ptr(c, msg + 8)) >= 0xF0000000u &&
                             be32(guest_ptr(c, msg + 8)) != 0xFFFFFFFFu);   /* dead */
    /* The kernel cannot read a PowerPC vm request about another process, and
     * the memory it names is ours to translate: answer those here too. */
    if (!ours && (option & 1) && guest_ok(c, msg, 24)) {
        uint32_t id = be32(guest_ptr(c, msg + 20));
        if (id >= 3800 && id < 3900 && ports_other_task(be32(guest_ptr(c, msg + 8))))
            ours = 1;
    }
    if (!ours) {
        if (!apart) return ports_msg(c, msg, option, send_size, rcv_size, rcv_name, timeout);
        uint32_t ret = ports_msg(c, msg, option & ~2u, send_size, rcv_size, rcv_name, timeout);
        if (ret) return ret;
        return ports_msg(c, rcv_msg, option & ~1u, send_size, rcv_size, rcv_name, timeout);
    }
    if (!apart) return mach_message(c, msg, rcv_size);

    /* The reply is built over the request, so put the request back afterwards. */
    if (rcv_size > 65536 || !guest_ok(c, msg, rcv_size) || !guest_ok(c, rcv_msg, rcv_size))
        return 0x10004004;                                  /* MACH_RCV_TOO_LARGE */
    uint8_t *saved = malloc(rcv_size ? rcv_size : 1);
    if (!saved) return 0x10004004;
    memcpy(saved, guest_ptr(c, msg), rcv_size);
    uint32_t ret = mach_message(c, msg, rcv_size);
    uint32_t size = !ret && rcv_size >= 8 ? be32(guest_ptr(c, msg + 4)) : 0;
    if (size > rcv_size) size = rcv_size;
    /* Take the reply out before restoring: the two buffers may overlap. */
    uint8_t *reply = size ? malloc(size) : NULL;
    if (reply) memcpy(reply, guest_ptr(c, msg), size);
    else if (size) ret = 0x10004004;
    memcpy(guest_ptr(c, msg), saved, rcv_size);
    if (reply) memcpy(guest_ptr(c, rcv_msg), reply, size);
    free(reply);
    free(saved);
    return ret;
}

static int refuse(uint32_t number, int error)
{
    rc_log("unsupported syscall %d: errno %d\n", (int)number, error);
    return error;
}

/* the guest's 40 ns ticks and the host's Mach absolute time */
static uint64_t ticks_to_host(uint64_t t)
{
#ifdef __APPLE__
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    if (t > UINT64_MAX / 40 / tb.denom) return UINT64_MAX;      /* never */
    return t * 40 * tb.denom / tb.numer;
#else
    return t;
#endif
}

static uint64_t ticks_from_host(uint64_t t)
{
#ifdef __APPLE__
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    return t * tb.numer / tb.denom / 40;
#else
    return t;
#endif
}

int darwin_syscall(ppc_cpu *c)
{
    uint32_t *r = c->gpr;
    int err = 0;
    int64_t ret = 0;

    if (getenv("RC_TRACE"))
        rc_log("sc %d(%x, %x, %x, %x) at %08x\n", (int)r[0], r[3], r[4],
               r[5], r[6], c->pc - 4);

    /* machine-dependent fast traps */
    if (r[0] == 0x7FF1) { c->cthread = r[3]; return -1; }
    if (r[0] == 0x7FF2) { r[3] = c->cthread; return -1; }

    /* Mach traps have negative numbers and return to the next instruction.
     * Port names are made up: nothing can be sent to them yet. */
    switch ((int32_t)r[0]) {
    case -26: r[3] = ports_on ? mach_reply_port() : 0x103; return -1;
    case -27: r[3] = threads_self(); return -1;  /* thread_self */
    case -28: r[3] = ports_on ? FAKE_TASK : 0x303; return -1;    /* task_self */
    case -29: r[3] = ports_on ? FAKE_HOST : 0x403; return -1;    /* host_self */
    case -33: case -34: case -35: case -36: case -37: case -38: case -39:
        r[3] = semaphore_trap(-(int)r[0], &r[3]);
        return -1;
    case -43: {                 /* map_fd(fd, offset, &address, anywhere, size) */
        uint32_t fd = r[3], pos = r[4], at_at = r[5], len = r[7], at = 0;
        if (!guest_ok(c, at_at, 4)) { r[3] = 1; return -1; }
        if (!r[6]) at = be32(guest_ptr(c, at_at));
        if ((r[6] && darwin_vm_allocate(c, &at, len, 0)) || !guest_ok(c, at, len)) {
            r[3] = 3;                                   /* KERN_NO_SPACE */
            return -1;
        }
        ssize_t n = pread(fd, guest_ptr(c, at), len, pos);
        if (n < 0) { r[3] = 4; return -1; }
        jit_flush();                        /* the pages may have held code */
        put32(guest_ptr(c, at_at), at);
        r[3] = 0;
        return -1;
    }
    case -45: {                             /* task_for_pid(target, pid, &task) */
        uint32_t task = 0;
        if (!guest_ok(c, r[5], 4)) { r[3] = 5; return -1; }
        r[3] = ports_task_for_pid(r[4], &task);
        put32(guest_ptr(c, r[5]), task);
        return -1;
    }
    case -46: {                             /* pid_for_task(task, &pid) */
        uint32_t pid = 0;
        if (!guest_ok(c, r[4], 4)) { r[3] = 5; return -1; }
        r[3] = ports_task_pid(r[3], &pid);
        if (!r[3]) put32(guest_ptr(c, r[4]), pid);
        return -1;
    }
    case -91:                                           /* mk_timer_create */
        r[3] = ports_timer_create();
        return -1;
    case -92:                                           /* mk_timer_destroy */
        r[3] = ports_timer_destroy(r[3]);
        return -1;
    case -93:                               /* mk_timer_arm(name, deadline) */
        r[3] = ports_timer_arm(r[3], ticks_to_host((uint64_t)r[4] << 32 | r[5]));
        return -1;
    case -94: {                             /* mk_timer_cancel(name, &armed) */
        uint64_t armed = 0;
        uint32_t at = r[4];
        r[3] = ports_timer_cancel(r[3], &armed);
        if (!r[3] && at && guest_ok(c, at, 8)) {
            armed = ticks_from_host(armed);
            put32(guest_ptr(c, at), armed >> 32);
            put32(guest_ptr(c, at + 4), armed);
        }
        return -1;
    }
    case -59: case -60: case -61:                       /* give up the processor */
        threads_yield();
        r[3] = 0;
        return -1;
    case -62: {     /* clock_sleep_trap(clock, type, sec, nsec, &wake_time) */
        uint64_t t = (uint64_t)r[5] * 25000000 + r[6] / 40, now;    /* ticks */
        uint32_t at = r[7];
        if (r[4] > 1 || r[6] >= 1000000000u) { r[3] = 18; return -1; } /* KERN_INVALID_VALUE */
        uint64_t deadline = r[4] ? guest_ticks() + t : t;   /* 1 = TIME_RELATIVE */
        r[3] = 0;
        while ((now = guest_ticks()) < deadline) {
            if (signals_pending()) { r[3] = 14; break; }    /* KERN_ABORTED */
            uint64_t left = deadline - now;
            BLOCKING(usleep(left > 250000 ? 10000 : left / 25 + 1));
        }
        if (at && guest_ok(c, at, 8)) {                     /* mach_timespec */
            put32(guest_ptr(c, at), now / 25000000);
            put32(guest_ptr(c, at + 4), now % 25000000 * 40);
        }
        return -1;
    }
    case -90: {                             /* mach_wait_until(deadline) */
        uint64_t deadline = (uint64_t)r[3] << 32 | r[4], now;
        r[3] = 0;
        while ((now = guest_ticks()) < deadline) {
            if (signals_pending()) { r[3] = 14; break; }    /* KERN_ABORTED */
            uint64_t left = deadline - now;                 /* in short naps, */
            BLOCKING(usleep(left > 250000 ? 10000 : left / 25 + 1)); /* so a signal is seen */
        }
        return -1;
    }
    case -89:                               /* mach_timebase_info: 40 ns a tick */
        if (!guest_ok(c, r[3], 8)) { r[3] = 1; return -1; }
        put32(guest_ptr(c, r[3]), 40);
        put32(guest_ptr(c, r[3] + 4), 1);
        r[3] = 0;
        return -1;
    case -31:                                                    /* mach_msg */
        r[3] = do_mach_msg(c, r[3], r[4], r[5], r[6], r[7], r[8], 0);
        return -1;
    case -32:                                            /* mach_msg_overwrite */
        r[3] = do_mach_msg(c, r[3], r[4], r[5], r[6], r[7], r[8], r[10]);
        return -1;
    }

    uint32_t number = r[0];
    if (number == 0) {                  /* indirect: real number in r3 */
        number = r[3];
        memmove(&r[3], &r[4], 7 * sizeof r[0]);
    }

    uint32_t args[8];               /* to run it again after a signal */
    memcpy(args, &r[3], sizeof args);
    int signals = signal_syscall(c, number, &ret, &err);
    if (signals == 2) return -1;
    if (signals || process_syscall(c, number, &ret, &err)) goto done;

    switch (number) {
    case 1:                                             /* exit */
        if (getenv("RC_LOG")) {
            rc_log("exit %d\n", (int)r[3]);
            rc_backtrace(c, "exit stack");
        }
        return (int)r[3];
    case 3: case 4: {                                   /* read, write */
        if (!guest_ok(c, r[4], r[5])) { err = D_EFAULT; break; }
        ssize_t n;
        BLOCKING(n = number == 3 ? read(r[3], guest_ptr(c, r[4]), r[5])
                                 : write(r[3], guest_ptr(c, r[4]), r[5]));
        if (n < 0) err = guest_errno(errno); else ret = n;
        break;
    }
    case 5: {                                           /* open */
        uint32_t n = 0;                         /* find the NUL, byte by byte */
        while (n < 1023 && guest_ok(c, r[3] + n, 1) && *guest_ptr(c, r[3] + n)) n++;
        if (!guest_ok(c, r[3], n + 1) || *guest_ptr(c, r[3] + n)) { err = D_EFAULT; break; }
        int fd = open(host_path_follow((const char *)guest_ptr(c, r[3])), open_flags(r[4]),
                      r[5] & 07777);
        if (fd < 0) err = guest_errno(errno); else ret = fd;
        break;
    }
    case 266: case 267: {                               /* shm_open, shm_unlink */
        const char *name = guest_str(c, r[3]);
        char host[16];
        if (!name) { err = D_EFAULT; break; }
        shm_name(name, host);
        if (number == 267) { if (shm_unlink(host)) err = guest_errno(errno); break; }
        int fd = shm_open(host, open_flags(r[4]), r[5] & 07777);
        if (fd < 0) err = guest_errno(errno); else ret = fd;
        break;
    }
    case 201:                                           /* ftruncate: 64-bit */
        if (ftruncate(r[3], (off_t)((uint64_t)r[4] << 32 | r[5]))) err = guest_errno(errno);
        break;
    case 6:                                             /* close */
        if (r[3] < MAX_DIRS && dirs[r[3]].d) {
            closedir(dirs[r[3]].d);
            dirs[r[3]].d = NULL;
            dirs[r[3]].held = NULL;
        }
        if (close(r[3]) < 0) err = guest_errno(errno);
        break;
    case 20: ret = getpid(); break;
    case 24: ret = getuid(); break;
    case 25: ret = geteuid(); break;
    case 43: ret = getegid(); break;
    case 47: ret = getgid(); break;
    case 327: break;                                    /* issetugid: no */
    case 79: {                                          /* getgroups(n, gids) */
        gid_t ids[64];
        int n = getgroups(64, ids);
        if (n < 0) { err = guest_errno(errno); break; }
        if (n > 16) n = 16;                     /* Tiger's NGROUPS_MAX */
        ret = n;
        if (!r[3]) break;                       /* only asking how many */
        if ((int32_t)r[3] < n) { err = D_EINVAL; break; }
        if (!guest_ok(c, r[4], 4 * n)) { err = D_EFAULT; break; }
        for (int i = 0; i < n; i++) put32(guest_ptr(c, r[4] + 4 * i), ids[i]);
        break;
    }
    case 23: if (setuid(r[3])) err = guest_errno(errno); break;
    case 181: if (setgid(r[3])) err = guest_errno(errno); break;
    case 182: if (setegid(r[3])) err = guest_errno(errno); break;
    case 183: if (seteuid(r[3])) err = guest_errno(errno); break;
    case 147:                                           /* setsid */
        ret = setsid();
        if (ret < 0) err = guest_errno(errno);
        break;
    case 50: break;                                     /* setlogin: ignored */
    case 33: case 188: case 190: {          /* access, stat, lstat */
        const char *path = guest_str(c, r[3]);
        struct stat st;
        if (!path) { err = D_EFAULT; break; }
        path = number == 190 ? host_path(path) : host_path_follow(path);
        if (number == 33) { if (access(path, r[4])) err = guest_errno(errno); }
        else if (number == 188 ? stat(path, &st) : lstat(path, &st)) err = guest_errno(errno);
        else err = put_stat(c, r[4], &st);
        break;
    }
    case 279: case 280: case 281: {     /* stat, lstat, fstat _extended: no ACLs */
        struct stat st;
        const char *path = number == 281 ? NULL : guest_str(c, r[3]);
        if (number != 281 && !path) { err = D_EFAULT; break; }
        if (number == 281 ? fstat(r[3], &st)
            : number == 279 ? stat(host_path_follow(path), &st) : lstat(host_path(path), &st))
            err = guest_errno(errno);
        else err = put_stat(c, r[4], &st);
        if (!err && r[6] && guest_ok(c, r[6], 4)) put32(guest_ptr(c, r[6]), 0);
        break;
    }
    case 189: {                                         /* fstat */
        struct stat st;
        if (fstat(r[3], &st)) err = guest_errno(errno);
        else err = put_stat(c, r[4], &st);
        break;
    }
    case 220:                                           /* getattrlist */
        err = darwin_getattrlist(c);
        break;
    case 196:                                           /* getdirentries */
        err = do_dirents(c, r[3], r[4], r[5], &ret);
        if (!err && r[6] && guest_ok(c, r[6], 4)) put32(guest_ptr(c, r[6]), 0);
        break;
    case 121: {                                         /* writev */
        if (r[5] > 1024 || !guest_ok(c, r[4], 8 * r[5])) { err = D_EINVAL; break; }
        for (uint32_t i = 0; i < r[5]; i++) {
            uint32_t at = be32(guest_ptr(c, r[4] + 8 * i));
            uint32_t len = be32(guest_ptr(c, r[4] + 8 * i + 4));
            if (!guest_ok(c, at, len)) { err = D_EFAULT; break; }
            ssize_t n = write(r[3], guest_ptr(c, at), len);
            if (n < 0) { if (!ret) err = guest_errno(errno); break; }
            ret += n;
            if ((uint32_t)n < len) break;
        }
        break;
    }
    case 153: {                                         /* pread */
        if (!guest_ok(c, r[4], r[5])) { err = D_EFAULT; break; }
        ssize_t n = pread(r[3], guest_ptr(c, r[4]), r[5],
                          (off_t)((uint64_t)r[6] << 32 | r[7]));
        if (n < 0) err = guest_errno(errno); else ret = n;
        break;
    }
    case 154: {                                         /* pwrite */
        if (!guest_ok(c, r[4], r[5])) { err = D_EFAULT; break; }
        ssize_t n = pwrite(r[3], guest_ptr(c, r[4]), r[5],
                           (off_t)((uint64_t)r[6] << 32 | r[7]));
        if (n < 0) err = guest_errno(errno); else ret = n;
        break;
    }
    /* Not provided. The volume does not claim setattrlist, readdirattr,
     * exchangedata or searchfs, so callers have another way. */
    case 214: case 221: case 222: case 223: case 225:
    case 236: case 237: case 238: case 239:
        err = refuse(number, D_ENOTSUP);
        break;
    case 242: err = refuse(number, 25); break;          /* fsctl: ENOTTY */
    case 122: err = refuse(number, 1); break;   /* settimeofday: not the iPad's */
    case 271: case 272: case 273:               /* sem_*: there is no sem_open */
        err = refuse(number, D_EINVAL);
        break;
    case 275: case 276:                         /* sem_init: ENOSYS on Darwin */
    case 314: case 315: case 317: case 318: case 319:          /* aio */
    case 351: case 355:                                 /* auditon, getaudit */
        err = refuse(number, 78);
        break;
    case 350: case 356: break;          /* audit, setaudit: nothing is kept */
    case 240: case 241: break;                          /* list xattrs: none */
    case 234: case 235: err = 93; break;                /* get xattr: ENOATTR */
    case 26: break;           /* ptrace: Foundation calls it at start-up */
    case 331: break;          /* __disable_threadsignal: a thread on its way out */
    case 74: case 75: break;            /* mprotect, madvise: not enforced */
    case 65: case 405: {                                /* msync */
        uint32_t f = r[5];
        if ((r[3] & (PAGE - 1)) || (f & ~0x13u) || (f & 0x11) == 0x11) { err = D_EINVAL; break; }
        if (!guest_ok(c, r[3], r[4])) { err = D_ENOMEM; break; }
        /* Shared file mappings are real host ones (gmem_share), so the host
         * does the work. Its pages may be larger than the guest's. */
        uintptr_t p = (uintptr_t)guest_ptr(c, r[3]);
        uintptr_t lo = p & ~(uintptr_t)(getpagesize() - 1);
        int h = (f & 0x01 ? MS_ASYNC : 0) | (f & 0x02 ? MS_INVALIDATE : 0)
              | (f & 0x10 ? MS_SYNC : 0);
        if (msync((void *)lo, p - lo + r[4], h)) err = guest_errno(errno);
        break;
    }
    case 296: case 299: case 300:       /* no shared region: dyld maps itself */
        err = 45;
        break;
    case 12: {                                          /* chdir */
        const char *path = guest_str(c, r[3]);
        if (!path) err = D_EFAULT;
        else if (chdir(host_path_follow(path))) err = guest_errno(errno);
        break;
    }
    case 13:                                            /* fchdir */
        if (fchdir(r[3])) err = guest_errno(errno);
        break;
    case 18: {                  /* getfsstat(buf, bufsize, flags): just "/" */
        ret = 1;
        if (!r[3]) break;                       /* only asking how many */
        if ((int32_t)r[4] < 272) { ret = 0; break; }
        if (!guest_ok(c, r[3], 272)) { err = D_EFAULT; break; }
        uint8_t *p = guest_ptr(c, r[3]);        /* Tiger's struct statfs */
        memset(p, 0, 272);
        put32(p + 4, 4096);                     /* f_bsize */
        put32(p + 8, 65536);                    /* f_iosize */
        put32(p + 12, 4u << 20);                /* f_blocks: 16 GB */
        put32(p + 16, 1u << 20);                /* f_bfree */
        put32(p + 20, 1u << 20);                /* f_bavail */
        put32(p + 48, 0x5000);                  /* f_flags: local, root fs */
        put16(p + 46, 17);                      /* f_type */
        strcpy((char *)p + 60, "hfs");
        strcpy((char *)p + 75, "/");
        strcpy((char *)p + 165, "/dev/disk0s1");
        break;
    }
    case 157: case 158: {       /* statfs, fstatfs: enough for opendir() */
        if (!guest_ok(c, r[4], 256)) { err = D_EFAULT; break; }
        uint8_t *p = guest_ptr(c, r[4]);
        memset(p, 0, 256);              /* no union mount flags */
        put32(p + 4, 4096);             /* f_bsize */
        put32(p + 8, 65536);            /* f_iosize */
        break;
    }
    case 58: {                                          /* readlink */
        const char *path = guest_str(c, r[3]);
        if (!path || !guest_ok(c, r[4], r[5])) { err = D_EFAULT; break; }
        ssize_t n = readlink(host_path(path), (char *)guest_ptr(c, r[4]), r[5]);
        if (n < 0) err = guest_errno(errno); else ret = n;
        break;
    }
    case 49:                                            /* getlogin */
        if (r[4] < 7 || !guest_ok(c, r[3], 7)) err = D_EINVAL;
        else memcpy(guest_ptr(c, r[3]), "mobile", 7);
        break;
    case 116: {                                         /* gettimeofday */
        struct timeval tv;
        gettimeofday(&tv, NULL);
        if (r[3]) {
            if (!guest_ok(c, r[3], 8)) { err = D_EFAULT; break; }
            put32(guest_ptr(c, r[3]), tv.tv_sec);
            put32(guest_ptr(c, r[3] + 4), tv.tv_usec);
        }
        ret = (uint32_t)tv.tv_sec;      /* ppc: libc stores r3 and r4 itself */
        r[4] = tv.tv_usec;
        break;
    }
    case 73: {                                          /* munmap */
        uint32_t len = r[4];
        if ((r[3] & (PAGE - 1)) || !len || !guest_ok(c, r[3], len)) { err = D_EINVAL; break; }
        for (uint32_t p = r[3] / PAGE; p <= (r[3] + len - 1) / PAGE && p < PAGES; p++)
            used[p] = 0;
        jit_flush_range(r[3], len);
        break;
    }
    case 202: {                                         /* __sysctl, reads only */
        if (r[4] < 2 || !guest_ok(c, r[3], 8) || (r[5] && !guest_ok(c, r[6], 4))) {
            err = D_EFAULT; break;
        }
        uint32_t top = be32(guest_ptr(c, r[3])), sub = be32(guest_ptr(c, r[3] + 4));
        const char *str = NULL;
        uint32_t val = 0;
        static const char *const names[] =      /* sysctlbyname: OIDs {6, 100+i} */
            { "hw.cputype", "hw.cpusubtype" };
        if (top == 0 && sub == 3) {             /* name to OID */
            uint32_t at = r[7], n = r[8], i;
            if (!guest_ok(c, at, n) || !r[5] || !guest_ok(c, r[5], 8) || !r[6]) {
                err = D_EFAULT; break;
            }
            for (i = 0; i < 2; i++)
                if (n == strlen(names[i]) && !memcmp(guest_ptr(c, at), names[i], n)) break;
            if (i == 2) { err = 2; break; }
            put32(guest_ptr(c, r[5]), 6);
            put32(guest_ptr(c, r[5] + 4), 100 + i);
            put32(guest_ptr(c, r[6]), 8);
            break;
        }
        if (top == 6 && sub == 100)     val = 18;           /* CPU_TYPE_POWERPC */
        else if (top == 6 && sub == 101) val = 10;          /* 7400 */
        else if (top == 6 && sub == 3)  val = 1;            /* hw.ncpu */
        else if (top == 6 && sub == 7)  val = 4096;         /* hw.pagesize */
        else if (top == 1 && sub == 2)  str = "8.0.0";      /* kern.osrelease */
        else if (top == 1 && sub == 10) {                   /* kern.hostname */
            static char host[256];
            if (gethostname(host, sizeof host - 1)) host[0] = 0;
            str = host;
        }
        else if (top == 1 && sub == 35) val = c->mem_size;  /* kern.usrstack */
        else { err = 2; break; }                            /* ENOENT */
        uint32_t len = str ? strlen(str) + 1 : 4;
        if (r[5]) {
            if (be32(guest_ptr(c, r[6])) < len || !guest_ok(c, r[5], len)) {
                err = D_ENOMEM; break;
            }
            if (str) memcpy(guest_ptr(c, r[5]), str, len);
            else put32(guest_ptr(c, r[5]), val);
        }
        if (r[6]) put32(guest_ptr(c, r[6]), len);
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
    default:
        rc_log("unimplemented syscall %d at %08x\n", (int)number, c->pc - 4);
        return 4;
    }
done:
    /* read, write, wait4, writev interrupted by a handler with SA_RESTART */
    if (err == 4 && (number == 3 || number == 4 || number == 7 || number == 121) &&
        signals_restartable()) {
        memcpy(&r[3], args, sizeof args);
        c->pc -= 4;
        return -1;
    }
    const char *paths = getenv("RC_PATHS");   /* 1: failures, 2: successes too */
    if (paths && !err && paths[0] == '2' &&
        (number == 5 || number == 188 || number == 190 || number == 196)) {
        const char *p = number == 196 ? NULL : guest_str(c, args[0]);
        rc_log("ok: syscall %d, %s\n", (int)number, p ? p : "?");
    }
    if (err && paths) {                 /* which file was it? */
        switch (number) {
        case 5: case 15: case 33: case 58: case 136: case 157: case 188:
        case 190: case 196: case 220: case 226: case 279: case 280: {
            const char *p = number == 196 ? NULL : guest_str(c, args[0]);
            rc_log("failed: syscall %d, error %d, %s\n", (int)number, err, p ? p : "?");
            break;
        }
        case 189: case 222: case 225:
            rc_log("failed: syscall %d, error %d\n", (int)number, err);
            break;
        }
    }
    if (err) {
        r[3] = err;                                     /* no skip */
    } else {
        r[3] = (uint32_t)ret;
        c->pc += 4;
    }
    return -1;
}
