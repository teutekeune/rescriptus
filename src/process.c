/* Process-level Darwin calls, mapped onto the host's: fork, exec, wait, pipes,
 * signal dispositions and enough of termios for a shell. exec of a PowerPC
 * program re-runs this emulator; anything else runs natively.
 * Guest signal handlers are never called: a caught signal is ignored. */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#ifdef __APPLE__
int _NSGetExecutablePath(char *, unsigned int *);
#endif
#include "gmem.h"
#include "syscall.h"
#include "ports.h"

#define MAX_ARGS 1024

static uint32_t caught;             /* guest signals with a handler, by number */
static uint32_t handlers[32], masks[32], flags_of[32], blocked;

static int host_signal(uint32_t n)
{
    switch (n) {
    case 1: return SIGHUP;   case 2: return SIGINT;   case 3: return SIGQUIT;
    case 13: return SIGPIPE; case 15: return SIGTERM; case 18: return SIGTSTP;
    case 21: return SIGTTIN; case 22: return SIGTTOU;
    default: return 0;                  /* left alone */
    }
}

static void self_path(char *out, uint32_t size)
{
    const char *wrapper = getenv("RC_SELF");    /* e.g. a qemu wrapper */
    if (wrapper) { snprintf(out, size, "%s", wrapper); return; }
#ifdef __APPLE__
    if (_NSGetExecutablePath(out, &size)) out[0] = 0;
#else
    ssize_t n = readlink("/proc/self/exe", out, size - 1);
    out[n > 0 ? n : 0] = 0;
#endif
}

/* 1: a PowerPC Mach-O, 0: something for the host, negative: -errno */
static int classify(const char *path, char *shebang, size_t size)
{
    uint8_t h[512] = {0};
    struct stat st;
    if (stat(path, &st)) return -errno;
    if (!S_ISREG(st.st_mode) || access(path, X_OK)) return -EACCES;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -errno;
    ssize_t n = read(fd, h, sizeof h - 1);
    close(fd);
    shebang[0] = 0;
    if (n >= 2 && h[0] == '#' && h[1] == '!') {
        h[strcspn((char *)h, "\n")] = 0;
        snprintf(shebang, size, "%s", (char *)h + 2);
        return 0;
    }
    if (n >= 8 && be32(h) == 0xFEEDFACE) return be32(h + 4) == 18;
    if (n >= 8 && be32(h) == 0xCAFEBABE)
        for (uint32_t i = 0; i < be32(h + 4) && 8 + 20 * i + 4 <= (size_t)n; i++)
            if (be32(h + 8 + 20 * i) == 18) return 1;
    return 0;
}

static int read_vector(ppc_cpu *c, uint32_t at, char **out, int max)
{
    for (int n = 0; n < max; n++, at += 4) {
        if (!guest_ok(c, at, 4)) return -1;
        uint32_t p = be32(guest_ptr(c, at));
        if (!p) { out[n] = NULL; return n; }
        const char *s = guest_str_long(c, p);
        if (!s) return -1;
        out[n] = (char *)s;
    }
    return -1;
}

/* returns a host errno; does not return on success */
static int do_exec(ppc_cpu *c, uint32_t path_at, uint32_t argv_at, uint32_t env_at)
{
    static char *args[MAX_ARGS], *env[MAX_ARGS], *run[MAX_ARGS + 8];
    static char first[1024], self[1024], line[512], rootvar[1100];
    const char *path = guest_str(c, path_at);
    int argc = read_vector(c, argv_at, args, MAX_ARGS);
    int envc = env_at ? read_vector(c, env_at, env, MAX_ARGS - 2) : 0;
    if (!path || argc < 0 || envc < 0) return EFAULT;

    snprintf(first, sizeof first, "%s", host_path(path));
    int kind = classify(first, line, sizeof line);
    if (kind < 0) return -kind;

    int n = 0, i = 1;
    const char *name = argc ? args[0] : path;
    if (line[0]) {                          /* #! interpreter [one argument] */
        static char interp[1024];
        char *p = line + strspn(line, " \t");
        char *arg = p + strcspn(p, " \t");
        if (*arg) *arg++ = 0;
        arg += strspn(arg, " \t");
        snprintf(interp, sizeof interp, "%s", host_path(p));
        static char unused[8];
        kind = classify(interp, unused, sizeof unused);
        if (kind < 0) return -kind;
        if (kind == 1) { self_path(self, sizeof self); run[n++] = self;
                         run[n++] = "--argv0"; run[n++] = p; }
        run[n++] = interp;
        if (*arg) run[n++] = arg;
        run[n++] = (char *)path;
    } else if (kind == 1) {
        self_path(self, sizeof self);
        run[n++] = self; run[n++] = "--argv0"; run[n++] = (char *)name;
        run[n++] = first;
    } else {
        run[n++] = (char *)name;            /* a host program */
    }
    for (; i < argc && n < MAX_ARGS + 6; i++) run[n++] = args[i];
    run[n] = NULL;

    int e = 0;
    const char *root = getenv("RC_ROOT");
    for (int k = 0; k < envc; k++)          /* never hand DYLD_* to the host */
        if (strncmp(env[k], "DYLD_", 5) && strncmp(env[k], "RC_ROOT=", 8))
            env[e++] = env[k];
    if (root) { snprintf(rootvar, sizeof rootvar, "RC_ROOT=%s", root); env[e++] = rootvar; }
    env[e] = NULL;

    for (uint32_t s = 1; s < 32; s++)
        if ((caught >> s & 1) && host_signal(s)) signal(host_signal(s), SIG_DFL);
    fflush(NULL);
    if (kind != 1 && !line[0]) ports_before_native_exec();
    execve(kind == 1 ? self : line[0] ? run[0] : first, run, env);
    return errno;
}

static void get_termios(uint8_t *p, const struct termios *t)
{
    uint32_t in = 0, out = 0, local = 0;
    if (t->c_iflag & ICRNL) in |= 0x100;
    if (t->c_iflag & IXON) in |= 0x200;
    if (t->c_oflag & OPOST) out |= 1;
    if (t->c_oflag & ONLCR) out |= 2;
    if (t->c_lflag & ECHOE) local |= 2;
    if (t->c_lflag & ECHOK) local |= 4;
    if (t->c_lflag & ECHO) local |= 8;
    if (t->c_lflag & ISIG) local |= 0x80;
    if (t->c_lflag & ICANON) local |= 0x100;
    if (t->c_lflag & IEXTEN) local |= 0x400;
    memset(p, 0, 44);
    put32(p, in); put32(p + 4, out); put32(p + 8, 0x4B00); put32(p + 12, local);
    uint8_t *cc = p + 16;
    cc[0] = t->c_cc[VEOF];    cc[3] = t->c_cc[VERASE];  cc[4] = t->c_cc[VWERASE];
    cc[6] = t->c_cc[VKILL];   cc[8] = t->c_cc[VINTR];   cc[9] = t->c_cc[VQUIT];
    cc[10] = t->c_cc[VSUSP];  cc[16] = t->c_cc[VMIN];   cc[17] = t->c_cc[VTIME];
    put32(p + 36, 38400); put32(p + 40, 38400);
}

#define SET(field, bit, on) ((field) = (on) ? (field) | (bit) : (field) & ~(bit))

static void set_termios(struct termios *t, const uint8_t *p)
{
    uint32_t in = be32(p), out = be32(p + 4), local = be32(p + 12);
    const uint8_t *cc = p + 16;
    SET(t->c_iflag, ICRNL, in & 0x100);  SET(t->c_iflag, IXON, in & 0x200);
    SET(t->c_oflag, OPOST, out & 1);     SET(t->c_oflag, ONLCR, out & 2);
    SET(t->c_lflag, ECHOE, local & 2);   SET(t->c_lflag, ECHOK, local & 4);
    SET(t->c_lflag, ECHO, local & 8);    SET(t->c_lflag, ISIG, local & 0x80);
    SET(t->c_lflag, ICANON, local & 0x100);
    SET(t->c_lflag, IEXTEN, local & 0x400);
    t->c_cc[VEOF] = cc[0];   t->c_cc[VERASE] = cc[3]; t->c_cc[VWERASE] = cc[4];
    t->c_cc[VKILL] = cc[6];  t->c_cc[VINTR] = cc[8];  t->c_cc[VQUIT] = cc[9];
    t->c_cc[VSUSP] = cc[10]; t->c_cc[VMIN] = cc[16];  t->c_cc[VTIME] = cc[17];
}

/* returns a host errno, or -1 for a request we do not have (ENOTTY) */
static int do_ioctl(ppc_cpu *c, int fd, uint32_t req, uint32_t at)
{
    uint32_t size = req >> 16 & 0x1FFF;
    if (size && !guest_ok(c, at, size)) return EFAULT;
    uint8_t *p = size ? guest_ptr(c, at) : NULL;
    struct termios t;
    struct winsize w;
    int v;
    switch (req) {
    case 0x402C7413:                                    /* TIOCGETA */
        if (tcgetattr(fd, &t)) return errno;
        get_termios(p, &t); return 0;
    case 0x802C7414: case 0x802C7415: case 0x802C7416:  /* TIOCSETA, W, F */
        if (tcgetattr(fd, &t)) return errno;
        set_termios(&t, p);
        return tcsetattr(fd, (int[]){TCSANOW, TCSADRAIN, TCSAFLUSH}[req - 0x802C7414], &t)
               ? errno : 0;
    case 0x40087468:                                    /* TIOCGWINSZ */
        if (ioctl(fd, TIOCGWINSZ, &w)) return errno;
        put32(p, (uint32_t)w.ws_row << 16 | w.ws_col);
        put32(p + 4, (uint32_t)w.ws_xpixel << 16 | w.ws_ypixel); return 0;
    case 0x40047477:                                    /* TIOCGPGRP */
        v = tcgetpgrp(fd);
        if (v < 0) return errno;
        put32(p, v); return 0;
    case 0x80047476:                                    /* TIOCSPGRP */
        return tcsetpgrp(fd, be32(p)) ? errno : 0;
    default: return -1;
    }
}

int process_syscall(ppc_cpu *c, uint32_t number, int64_t *ret, int *err)
{
    uint32_t *r = c->gpr;
    int e = 0, status, fds[2];
    switch (number) {
    case 2: case 66: {                                  /* fork, vfork */
        fflush(NULL);
        pid_t pid = fork();
        if (pid < 0) { e = errno; break; }
        *ret = pid ? pid : getppid();
        r[4] = pid == 0;                        /* libc tells them apart by r4 */
        /* a MAP_JIT region may not survive fork: the child gets its own */
        if (!pid && jit_init(4u << 20)) _exit(127);
        break;
    }
    case 7: {                                           /* wait4 */
        int host = (r[5] & 1 ? WNOHANG : 0) | (r[5] & 2 ? WUNTRACED : 0);
        if (r[4] && !guest_ok(c, r[4], 4)) { e = EFAULT; break; }
        if (r[6] && !guest_ok(c, r[6], 72)) { e = EFAULT; break; }
        pid_t pid = waitpid((int)r[3], &status, host);
        if (pid < 0) { e = errno; break; }
        if (r[4] && pid) put32(guest_ptr(c, r[4]), status);
        if (r[6]) memset(guest_ptr(c, r[6]), 0, 72);    /* rusage: not kept */
        *ret = pid;
        break;
    }
    case 59: e = do_exec(c, r[3], r[4], r[5]); break;   /* execve */
    case 39: *ret = getppid(); break;
    case 81: *ret = getpgrp(); break;
    case 82: if (setpgid(r[3], r[4])) e = errno; break;
    case 151: { pid_t g = getpgid(r[3]); if (g < 0) e = errno; else *ret = g; break; }
    case 60: *ret = umask(r[3]); break;
    case 41: { int fd = dup(r[3]); if (fd < 0) e = errno; else *ret = fd; break; }
    case 90: if (dup2(r[3], r[4]) < 0) e = errno; else *ret = r[4]; break;
    case 42:                                            /* pipe: r3 and r4 */
        if (pipe(fds)) { e = errno; break; }
        *ret = fds[0]; r[4] = fds[1];
        break;
    case 92: {                                          /* fcntl */
        int v = 0;
        switch (r[4]) {
        case 0: v = fcntl(r[3], F_DUPFD, (int)r[5]); break;
        case 1: v = fcntl(r[3], F_GETFD); break;
        case 2: v = fcntl(r[3], F_SETFD, r[5] & 1); break;
        case 3: v = fcntl(r[3], F_GETFL);               /* Darwin's bits */
            if (v >= 0) v = (v & 3) | (v & O_NONBLOCK ? 4 : 0) | (v & O_APPEND ? 8 : 0);
            break;
        case 4: v = fcntl(r[3], F_SETFL,
                          (r[5] & 4 ? O_NONBLOCK : 0) | (r[5] & 8 ? O_APPEND : 0)); break;
        default: e = EINVAL;
        }
        if (v < 0) e = errno; else *ret = v;
        break;
    }
    case 46: {                          /* sigaction: {handler, mask, flags} */
        uint32_t s = r[3];
        if (!s || s >= 32) { e = EINVAL; break; }
        uint32_t old[3] = { handlers[s], masks[s], flags_of[s] };
        if (r[4]) {
            if (!guest_ok(c, r[4], 12)) { e = EFAULT; break; }
            const uint8_t *a = guest_ptr(c, r[4]);
            handlers[s] = be32(a);      /* the kernel struct has a trampoline */
            masks[s] = be32(a + 8);
            flags_of[s] = be32(a + 12);
            caught = handlers[s] > 1 ? caught | 1u << s : caught & ~(1u << s);
            if (host_signal(s)) signal(host_signal(s), handlers[s] ? SIG_IGN : SIG_DFL);
        }
        if (r[5]) {
            if (!guest_ok(c, r[5], 12)) { e = EFAULT; break; }
            for (int k = 0; k < 3; k++) put32(guest_ptr(c, r[5] + 4 * k), old[k]);
        }
        break;
    }
    case 48: {                                          /* sigprocmask: kept, unused */
        uint32_t old = blocked;
        if (r[4]) {
            if (!guest_ok(c, r[4], 4)) { e = EFAULT; break; }
            uint32_t set = be32(guest_ptr(c, r[4]));
            blocked = r[3] == 1 ? blocked | set : r[3] == 2 ? blocked & ~set : set;
        }
        if (r[5] && guest_ok(c, r[5], 4)) put32(guest_ptr(c, r[5]), old);
        break;
    }
    case 54: e = do_ioctl(c, r[3], r[4], r[5]); if (e < 0) e = 25; break;
    case 89: *ret = 256; break;                         /* getdtablesize */
    case 117:                                           /* getrusage */
        if (!guest_ok(c, r[4], 72)) e = EFAULT;
        else memset(guest_ptr(c, r[4]), 0, 72);
        break;
    case 194:                                           /* getrlimit */
        if (!guest_ok(c, r[4], 16)) { e = EFAULT; break; }
        for (int k = 0; k < 4; k++) put32(guest_ptr(c, r[4] + 4 * k), k & 1 ? 0xFFFFFFFF : 0x7FFFFFFF);
        if (r[3] == 8) { put32(guest_ptr(c, r[4]), 0); put32(guest_ptr(c, r[4] + 4), 256);
                         put32(guest_ptr(c, r[4] + 8), 0); put32(guest_ptr(c, r[4] + 12), 256); }
        break;
    case 195: break;                                    /* setrlimit: ignored */
    case 191: case 192:                                 /* pathconf, fpathconf */
        *ret = r[4] == 4 ? 255 : r[4] == 5 ? 1024 : r[4] == 6 ? 512 : 255;
        break;
    case 9: case 10: case 15: case 57: case 128: case 136: case 137: {
        /* link unlink chmod symlink rename mkdir rmdir */
        static char a[1100];
        const char *p = guest_str(c, r[3]), *q = NULL;
        if (!p) { e = EFAULT; break; }
        snprintf(a, sizeof a, "%s", number == 57 ? p : host_path(p));
        if (number == 9 || number == 57 || number == 128) {
            if (!(q = guest_str(c, r[4]))) { e = EFAULT; break; }
            q = host_path(q);
        }
        int bad = number == 9 ? link(a, q) : number == 10 ? unlink(a)
                : number == 15 ? chmod(a, r[4]) : number == 57 ? symlink(a, q)
                : number == 128 ? rename(a, q) : number == 136 ? mkdir(a, r[4])
                : rmdir(a);
        if (bad) e = errno;
        break;
    }
    case 95: if (fsync(r[3])) e = errno; break;
    case 93: {                                          /* select, up to 256 fds */
        fd_set set[3];
        struct timeval tv;
        uint32_t n = r[3], words = (n + 31) / 32;
        if (n > 256) { e = EINVAL; break; }
        for (int k = 0; k < 3; k++) {
            FD_ZERO(&set[k]);
            if (!r[4 + k]) continue;
            if (!guest_ok(c, r[4 + k], 4 * words)) { e = EFAULT; break; }
            for (uint32_t fd = 0; fd < n; fd++)
                if (be32(guest_ptr(c, r[4 + k] + 4 * (fd / 32))) >> (fd % 32) & 1)
                    FD_SET(fd, &set[k]);
        }
        if (e) break;
        if (r[7]) {
            if (!guest_ok(c, r[7], 8)) { e = EFAULT; break; }
            tv.tv_sec = be32(guest_ptr(c, r[7]));
            tv.tv_usec = be32(guest_ptr(c, r[7] + 4));
        }
        int got = select(n, r[4] ? &set[0] : NULL, r[5] ? &set[1] : NULL,
                         r[6] ? &set[2] : NULL, r[7] ? &tv : NULL);
        if (got < 0) { e = errno; break; }
        for (int k = 0; k < 3; k++) {
            if (!r[4 + k]) continue;
            for (uint32_t w = 0; w < words; w++) {
                uint32_t bits = 0;
                for (uint32_t fd = 32 * w; fd < n && fd < 32 * w + 32; fd++)
                    if (FD_ISSET(fd, &set[k])) bits |= 1u << (fd % 32);
                put32(guest_ptr(c, r[4 + k] + 4 * w), bits);
            }
        }
        *ret = got;
        break;
    }
    default: return 0;
    }
    *err = e ? guest_errno(e) : 0;
    return 1;
}
