/* getattrlist, laid out as xnu-792 (Darwin 8) does it for a 32-bit process.
 * The reply is a 4-byte length, then the requested attributes in bit order
 * (common, volume or directory or file), each padded to 4 bytes, then the
 * strings that attribute references point at. The host has no Finder info,
 * resource forks or HFS volume, so those are zeros or made up. */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include "gmem.h"
#include "syscall.h"

enum { D_ENOENT = 2, D_EFAULT = 14, D_EINVAL = 22 };
enum { NOFOLLOW = 1, REPORT_FULLSIZE = 4 };

enum {                                          /* common */
    CMN_NAME = 0x1, CMN_DEVID = 0x2, CMN_FSID = 0x4, CMN_OBJTYPE = 0x8,
    CMN_OBJTAG = 0x10, CMN_OBJID = 0x20, CMN_OBJPERMANENTID = 0x40,
    CMN_PAROBJID = 0x80, CMN_SCRIPT = 0x100, CMN_CRTIME = 0x200,
    CMN_MODTIME = 0x400, CMN_CHGTIME = 0x800, CMN_ACCTIME = 0x1000,
    CMN_BKUPTIME = 0x2000, CMN_FNDRINFO = 0x4000, CMN_OWNERID = 0x8000,
    CMN_GRPID = 0x10000, CMN_ACCESSMASK = 0x20000, CMN_FLAGS = 0x40000,
    CMN_USERACCESS = 0x200000, CMN_EXTENDED_SECURITY = 0x400000,
    CMN_UUID = 0x800000, CMN_GRPUUID = 0x1000000,
};

#define CMN_ON_VOLUME 0x0027FFFFu
#define CMN_ON_FILE   0x01E7FFFFu
#define VOL_KNOWN     0xC003FFFFu
#define DIR_KNOWN     0x00000007u
#define FILE_KNOWN    0x0000362Fu

struct reply {
    uint8_t fixed[512], var[2048];
    uint32_t nfixed, nvar;
    uint32_t refs[4], nrefs;        /* where in fixed each reference is */
};

static void add32(struct reply *a, uint32_t v)
{ put32(a->fixed + a->nfixed, v); a->nfixed += 4; }

static void add64(struct reply *a, uint64_t v)
{ add32(a, v >> 32); add32(a, v); }

static void add_zero(struct reply *a, uint32_t n)
{ memset(a->fixed + a->nfixed, 0, n); a->nfixed += n; }

/* The offset is from the reference to the string, which is only known once
 * the fixed part is complete: keep the string's place in var until then. */
static void add_string(struct reply *a, const char *s)
{
    uint32_t n = strlen(s) + 1, padded = (n + 3) & ~3u;
    if (padded > sizeof a->var - a->nvar) n = padded = 0;
    a->refs[a->nrefs++] = a->nfixed;
    add32(a, a->nvar);
    add32(a, n);
    memset(a->var + a->nvar, 0, padded);
    memcpy(a->var + a->nvar, s, n);
    a->nvar += padded;
}

static void add_time(struct reply *a, long seconds) { add32(a, seconds); add32(a, 0); }

/* the last component of path; "." and ".." are resolved first */
static const char *name_of(const char *path, char *buf, size_t size)
{
    static char full[4096];
    size_t n = strlen(path);
    if (n >= size) n = size - 1;
    memcpy(buf, path, n);
    while (n > 1 && buf[n - 1] == '/') n--;
    buf[n] = 0;
    const char *slash = strrchr(buf, '/'), *last = slash ? slash + 1 : buf;
    if (!strcmp(last, ".") || !strcmp(last, "..")) {
        if (!realpath(buf, full)) return last;
        slash = strrchr(full, '/');
        last = slash ? slash + 1 : full;
    }
    return *last ? last : "/";
}

static uint32_t parent_id(const char *path, int isdir)
{
    char up[2100];
    struct stat st;
    size_t n = strlen(path);
    if (n + 4 > sizeof up) return 0;
    memcpy(up, path, n + 1);
    if (isdir) memcpy(up + n, "/..", 4);
    else {
        while (n && up[n - 1] != '/') n--;
        if (n) up[n] = 0;
        else memcpy(up, ".", 2);
    }
    return stat(up, &st) ? 0 : guest_ino(st.st_ino);
}

static uint32_t entry_count(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    DIR *d = fdopendir(fd);
    if (!d) { close(fd); return 0; }
    uint32_t n = 0;
    for (struct dirent *e; (e = readdir(d));)
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) n++;
    closedir(d);
    return n;
}

static uint32_t vnode_type(uint32_t mode)
{
    switch (mode & 0170000) {
    case 0100000: return 1;             /* VREG */
    case 0040000: return 2;             /* VDIR */
    case 0060000: return 3;             /* VBLK */
    case 0020000: return 4;             /* VCHR */
    case 0120000: return 5;             /* VLNK */
    case 0140000: return 6;             /* VSOCK */
    case 0010000: return 7;             /* VFIFO */
    default:      return 0;
    }
}

/* The volume is a made-up HFS+ one: 16 GB, a quarter of it free. */
static void add_volume(struct reply *a, uint32_t want)
{
    const uint64_t block = 4096, total = 16ull << 30, avail = 4ull << 30;
    if (want & 0x1) add32(a, 17);                       /* FSTYPE */
    if (want & 0x2) add32(a, 0x482B);                   /* SIGNATURE 'H+' */
    if (want & 0x4) add64(a, total);                    /* SIZE */
    if (want & 0x8) add64(a, avail);                    /* SPACEFREE */
    if (want & 0x10) add64(a, avail);                   /* SPACEAVAIL */
    if (want & 0x20) add64(a, block);                   /* MINALLOCATION */
    if (want & 0x40) add64(a, block);                   /* ALLOCATIONCLUMP */
    if (want & 0x80) add32(a, 65536);                   /* IOBLOCKSIZE */
    if (want & 0x100) add32(a, 100000);                 /* OBJCOUNT */
    if (want & 0x200) add32(a, 90000);                  /* FILECOUNT */
    if (want & 0x400) add32(a, 10000);                  /* DIRCOUNT */
    if (want & 0x800) add32(a, 0xFFFFFFFFu);            /* MAXOBJCOUNT */
    if (want & 0x1000) add_string(a, "/");              /* MOUNTPOINT */
    if (want & 0x2000) add_string(a, "Macintosh HD");   /* NAME */
    if (want & 0x4000) add32(a, 0x5000);    /* MOUNTFLAGS: local, root fs */
    if (want & 0x8000) add_string(a, "/dev/disk0s1");   /* MOUNTEDDEVICE */
    if (want & 0x10000) add64(a, ~0ull);                /* ENCODINGSUSED */
    if (want & 0x20000) {                               /* CAPABILITIES */
        /* symlinks, hard links, case sensitive and preserving; attrlist */
        add32(a, 0x306); add32(a, 0x2); add32(a, 0); add32(a, 0);
        add32(a, 0xFFF); add32(a, 0xFFF); add32(a, 0); add32(a, 0);
    }
    if (want & 0x40000000)                              /* ATTRIBUTES */
        for (int i = 0; i < 2; i++) {                   /* valid, native */
            add32(a, CMN_ON_VOLUME); add32(a, VOL_KNOWN);
            add32(a, DIR_KNOWN);     add32(a, FILE_KNOWN); add32(a, 0);
        }
}

int darwin_getattrlist(ppc_cpu *c)
{
    const uint32_t *r = c->gpr;
    uint32_t list = r[4], buf = r[5], size = r[6], options = r[7];
    const char *guest = guest_str(c, r[3]);
    if (!guest) return D_EFAULT;
    if (!*guest) return D_ENOENT;

    static char path[2048];             /* map_path's buffer is reused */
    const char *mapped = options & NOFOLLOW ? host_path(guest) : host_path_follow(guest);
    if (strlen(mapped) >= sizeof path) return guest_errno(ENAMETOOLONG);
    strcpy(path, mapped);
    struct stat st;
    if (options & NOFOLLOW ? lstat(path, &st) : stat(path, &st)) return guest_errno(errno);

    if (!guest_ok(c, list, 24)) return D_EFAULT;
    const uint8_t *l = guest_ptr(c, list);
    uint32_t cmn = be32(l + 4), vol = be32(l + 8), dir = be32(l + 12),
             file = be32(l + 16), fork = be32(l + 20);
    int count = l[0] << 8 | l[1];
    int isdir = (st.st_mode & 0170000) == 0040000;

    /* volume attributes cannot be mixed with the others */
    int bad = count != 5 || (vol ? (cmn & ~CMN_ON_VOLUME) || (vol & ~VOL_KNOWN) ||
                                   dir || file || fork
                                 : (cmn & ~CMN_ON_FILE) ||
                                   (isdir ? dir & ~DIR_KNOWN : file & ~FILE_KNOWN));
    if (bad) {
        rc_log("getattrlist: unsupported %d %08x %08x %08x %08x %08x on %s\n",
               count, cmn, vol, dir, file, fork, guest);
        return D_EINVAL;
    }

    static struct reply a;
    a.nfixed = 4;                       /* the length, filled in last */
    a.nvar = a.nrefs = 0;

    static char name_buf[2048];
    if (cmn & CMN_NAME)
        add_string(&a, vol ? "Macintosh HD" : name_of(path, name_buf, sizeof name_buf));
    if (cmn & CMN_DEVID) add32(&a, st.st_dev);
    if (cmn & CMN_FSID) { add32(&a, st.st_dev); add32(&a, 17); }
    if (cmn & CMN_OBJTYPE) add32(&a, vol ? 0 : vnode_type(st.st_mode));
    if (cmn & CMN_OBJTAG) add32(&a, 16);                /* VT_HFS */
    if (cmn & CMN_OBJID) add64(&a, vol ? 0 : (uint64_t)guest_ino(st.st_ino) << 32);
    if (cmn & CMN_OBJPERMANENTID) add64(&a, vol ? 0 : (uint64_t)guest_ino(st.st_ino) << 32);
    if (cmn & CMN_PAROBJID)
        add64(&a, vol ? 0 : (uint64_t)(getenv("RC_VROOT") && guest_ino(st.st_ino) == 2
                              ? 1 : parent_id(path, isdir)) << 32);
    if (cmn & CMN_SCRIPT) add32(&a, 0x7E);              /* Mac Unicode */
    if (cmn & CMN_CRTIME) add_time(&a, st.st_mtime);    /* no birth time */
    if (cmn & CMN_MODTIME) add_time(&a, st.st_mtime);
    if (cmn & CMN_CHGTIME) add_time(&a, vol ? st.st_mtime : st.st_ctime);
    if (cmn & CMN_ACCTIME) add_time(&a, st.st_atime);
    if (cmn & CMN_BKUPTIME) add_time(&a, 0);
    if (cmn & CMN_FNDRINFO) add_zero(&a, 32);
    if (cmn & CMN_OWNERID) add32(&a, st.st_uid);
    if (cmn & CMN_GRPID) add32(&a, st.st_gid);
    if (cmn & CMN_ACCESSMASK) add32(&a, st.st_mode);
    if (cmn & CMN_FLAGS) add32(&a, 0);
    if (cmn & CMN_USERACCESS)                           /* R 4, W 2, X 1 */
        add32(&a, (access(path, 4) ? 0 : 4) | (access(path, 2) ? 0 : 2) |
                  (access(path, 1) ? 0 : 1));
    if (cmn & CMN_EXTENDED_SECURITY) add64(&a, 0);      /* no ACL */
    if (cmn & CMN_UUID) add_zero(&a, 16);
    if (cmn & CMN_GRPUUID) add_zero(&a, 16);

    if (vol) {
        add_volume(&a, vol);
    } else if (isdir) {
        if (dir & 0x1) add32(&a, st.st_nlink);          /* LINKCOUNT */
        if (dir & 0x2) add32(&a, entry_count(path));    /* ENTRYCOUNT */
        if (dir & 0x4) add32(&a, !strcmp(guest, "/"));  /* MOUNTSTATUS */
    } else {
        uint64_t length = st.st_size, alloc = (uint64_t)st.st_blocks * 512;
        int device = vnode_type(st.st_mode) == 3 || vnode_type(st.st_mode) == 4;
        if (file & 0x1) add32(&a, st.st_nlink);         /* LINKCOUNT */
        if (file & 0x2) add64(&a, length);              /* TOTALSIZE */
        if (file & 0x4) add64(&a, alloc);               /* ALLOCSIZE */
        if (file & 0x8) add32(&a, st.st_blksize);       /* IOBLOCKSIZE */
        if (file & 0x20) add32(&a, device ? st.st_rdev : 0);    /* DEVTYPE */
        if (file & 0x200) add64(&a, length);            /* DATALENGTH */
        if (file & 0x400) add64(&a, alloc);             /* DATAALLOCSIZE */
        if (file & 0x1000) add64(&a, 0);                /* RSRCLENGTH */
        if (file & 0x2000) add64(&a, 0);                /* RSRCALLOCSIZE */
    }

    for (uint32_t i = 0; i < a.nrefs; i++) {
        uint8_t *ref = a.fixed + a.refs[i];
        put32(ref, a.nfixed - a.refs[i] + be32(ref));
    }
    uint32_t needed = a.nfixed + a.nvar, fit = size < needed ? size : needed;
    put32(a.fixed, options & REPORT_FULLSIZE ? needed : fit);
    if (!guest_ok(c, buf, fit)) return D_EFAULT;
    const char *paths = getenv("RC_PATHS");
    if (paths && paths[0] == '2')
        rc_log("attrs: %s: cmn %x vol %x, id %u, parent %u\n", guest, cmn, vol,
               (unsigned)st.st_ino, (unsigned)parent_id(path, isdir));
    uint32_t head = fit < a.nfixed ? fit : a.nfixed;
    memcpy(guest_ptr(c, buf), a.fixed, head);
    memcpy(guest_ptr(c, buf + head), a.var, fit - head);    /* cut off if short */
    return 0;
}
