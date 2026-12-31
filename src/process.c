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
int chown(const char *, uid_t, gid_t), lchown(const char *, uid_t, gid_t);
int fchown(int, uid_t, gid_t), flock(int, int), setpriority(int, unsigned int, int);
int socketpair(int, int, int, int *);
int socket(int, int, int), listen(int, int), accept(int, void *, unsigned int *);
int bind(int, const void *, unsigned int), connect(int, const void *, unsigned int);
ssize_t sendto(int, const void *, size_t, int, const void *, unsigned int);
struct sockaddr_un { uint8_t sun_len, sun_family; char sun_path[104]; };
#define AF_UNIX 1
#else
#include <sys/un.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/socket.h>
#endif
#include "gmem.h"
#include "syscall.h"
#include "ports.h"
#include "signals.h"
#include "threads.h"

#define MAX_ARGS 1024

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

    snprintf(first, sizeof first, "%s", host_path_follow(path));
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
        snprintf(interp, sizeof interp, "%s", host_path_follow(p));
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

    fflush(NULL);
    if (kind != 1 && !line[0]) ports_before_native_exec();
    if (getenv("RC_LOG")) rc_log("exec %s\n", path);      /* names the pid */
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

#if defined(__APPLE__) || defined(RC_MOCK_KQUEUE)
/* Darwin's 32-bit struct kevent, declared by hand (no SDK). The armv7 host and
 * the PowerPC guest share the layout; only the byte order differs. udata is
 * opaque to the kernel, so the guest's value goes through unchanged. */
struct hkevent { uintptr_t ident; int16_t filter; uint16_t flags;
                 uint32_t fflags; intptr_t data; void *udata; };
struct htimespec { long tv_sec; long tv_nsec; };
int kqueue(void);
int kevent(int, const struct hkevent *, int, struct hkevent *, int,
           const struct htimespec *);

#define MAX_KEVENTS 256
#define KEVENT_SIZE 20

/* kevent(kq, changes, nchanges, events, nevents, timeout); returns an errno */
static int do_kevent(ppc_cpu *c, int64_t *ret)
{
    uint32_t *r = c->gpr;
    struct hkevent in[MAX_KEVENTS], out[MAX_KEVENTS];  /* one set per thread */
    struct htimespec ts;
    int nin = (int)r[5], nout = (int)r[7];
    if (nin < 0 || nin > MAX_KEVENTS || nout < 0) return EINVAL;
    if (nout > MAX_KEVENTS) nout = MAX_KEVENTS;     /* fewer is allowed */
    /* check everything first: an event taken from the queue must not be lost */
    if (nin && !guest_ok(c, r[4], KEVENT_SIZE * nin)) return EFAULT;
    if (nout && !guest_ok(c, r[6], KEVENT_SIZE * nout)) return EFAULT;
    if (r[8] && !guest_ok(c, r[8], 8)) return EFAULT;
    for (int i = 0; i < nin; i++) {
        const uint8_t *p = guest_ptr(c, r[4] + KEVENT_SIZE * i);
        in[i].ident = be32(p);
        in[i].filter = (int16_t)(be32(p + 4) >> 16);
        in[i].flags = (uint16_t)be32(p + 4);
        in[i].fflags = be32(p + 8);
        in[i].data = (int32_t)be32(p + 12);
        in[i].udata = (void *)(uintptr_t)be32(p + 16);
    }
    if (r[8]) {
        ts.tv_sec = (int32_t)be32(guest_ptr(c, r[8]));
        ts.tv_nsec = (int32_t)be32(guest_ptr(c, r[8] + 4));
    }
    int got;
    BLOCKING(got = kevent((int)r[3], in, nin, out, nout, r[8] ? &ts : NULL));
    if (got < 0) return errno;
    for (int i = 0; i < got; i++) {
        uint8_t *p = guest_ptr(c, r[6] + KEVENT_SIZE * i);
        put32(p, out[i].ident);
        put32(p + 4, (uint32_t)(uint16_t)out[i].filter << 16 | out[i].flags);
        put32(p + 8, out[i].fflags);
        put32(p + 12, out[i].data);
        put32(p + 16, (uint32_t)(uintptr_t)out[i].udata);
    }
    *ret = got;
    return 0;
}
#endif

/* A guest sockaddr_un (length, family, path; all bytes) as a host one, with the
 * path looked up under RC_ROOT. Only local sockets: there is no networking. */
static int get_sockaddr(ppc_cpu *c, uint32_t at, uint32_t len, struct sockaddr_un *a)
{
    char path[105];
    if (len < 2 || len > 106) return EINVAL;
    if (!guest_ok(c, at, len)) return EFAULT;
    const uint8_t *g = guest_ptr(c, at);
    if (g[1] != 1) return EAFNOSUPPORT;
    memcpy(path, g + 2, len - 2);
    path[len - 2] = 0;
    const char *host = host_path(path);
    size_t n = strlen(host);
    if (n >= sizeof a->sun_path) return ENAMETOOLONG;
    memset(a, 0, sizeof *a);
    a->sun_family = AF_UNIX;
#ifdef __APPLE__
    a->sun_len = sizeof *a;
#endif
    memcpy(a->sun_path, host, n);
    return 0;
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
        /* Diagnosis, with RC_WITNESS: a process stays behind to say how each
         * forked guest ends, which even SIGKILL cannot hide. The guest then has
         * another pid than its parent was given. */
        if (!pid && getenv("RC_WITNESS")) {
            pid_t guest = fork();
            if (guest > 0) {
                int status = 0;
                rc_log("witness: watching %d\n", (int)guest);
                while (waitpid(guest, &status, 0) < 0 && errno == EINTR) {}
                if (status & 0x7F)
                    rc_log("witness: %d killed by signal %d\n", (int)guest, status & 0x7F);
                else
                    rc_log("witness: %d exited with %d\n", (int)guest, status >> 8);
                _exit(status & 0x7F ? 128 + (status & 0x7F) : status >> 8);
            }
        }
        if (!pid) { signals_child(); threads_child(c); gmem_publish(); }
        /* a MAP_JIT region may not survive fork: the child gets its own */
        if (!pid && jit_init(4u << 20)) _exit(127);
        break;
    }
    case 7: {                                           /* wait4 */
        int host = (r[5] & 1 ? WNOHANG : 0) | (r[5] & 2 ? WUNTRACED : 0);
        if (r[4] && !guest_ok(c, r[4], 4)) { e = EFAULT; break; }
        if (r[6] && !guest_ok(c, r[6], 72)) { e = EFAULT; break; }
        pid_t pid;
        BLOCKING(pid = waitpid((int)r[3], &status, host));
        if (pid > 0 && (status & 0x7F) && (status & 0x7F) != 0x7F)
            rc_log("child %d was killed, host status %x\n", (int)pid, status);
        if (pid < 0) { e = errno; break; }
        if (r[4] && pid) put32(guest_ptr(c, r[4]), status_to_guest(status));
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
        snprintf(a, sizeof a, "%s", number == 57 ? p
                 : number == 15 ? host_path_follow(p) : host_path(p));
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
    case 16: case 364: {                                /* chown, lchown */
        const char *p = guest_str(c, r[3]);
        if (!p) { e = EFAULT; break; }
        if (number == 16 ? chown(host_path_follow(p), r[4], r[5])
                         : lchown(host_path(p), r[4], r[5])) e = errno;
        break;
    }
    case 123: if (fchown(r[3], r[4], r[5])) e = errno; break;
    case 131: {
        int failed;
        BLOCKING(failed = flock(r[3], r[4]));
        if (failed) e = errno;
        break;
    }
    case 96: if (setpriority(r[3], r[4], (int)r[5])) e = errno; break;
    case 135:                                           /* socketpair */
        if (!guest_ok(c, r[6], 8)) { e = EFAULT; break; }
        if (socketpair(r[3], r[4], r[5], fds)) { e = errno; break; }
        put32(guest_ptr(c, r[6]), fds[0]);
        put32(guest_ptr(c, r[6] + 4), fds[1]);
        break;
    case 97: {                                          /* socket: local only */
        if (r[3] != 1) { e = -1; break; }
        int fd = socket(AF_UNIX, r[4], r[5]);
        if (fd < 0) e = errno; else *ret = fd;
        break;
    }
    case 98: case 104: {                                /* connect, bind */
        struct sockaddr_un a;
        if ((e = get_sockaddr(c, r[4], r[5], &a))) break;
        int failed;
        BLOCKING(failed = number == 98 ? connect(r[3], (void *)&a, sizeof a)
                                       : bind(r[3], (void *)&a, sizeof a));
        if (failed) e = errno;
        break;
    }
    case 106: if (listen(r[3], r[4])) e = errno; break;
    case 30: {                                          /* accept */
        if ((r[4] || r[5]) && !guest_ok(c, r[5], 4)) { e = EFAULT; break; }
        uint32_t room = r[4] ? be32(guest_ptr(c, r[5])) : 0;
        if (r[4] && !guest_ok(c, r[4], room)) { e = EFAULT; break; }
        int fd;
        BLOCKING(fd = accept(r[3], NULL, NULL));
        if (fd < 0) { e = errno; break; }
        if (r[4]) {                     /* the peer is reported as unnamed */
            static const uint8_t peer[2] = { 2, 1 };
            memcpy(guest_ptr(c, r[4]), peer, room < 2 ? room : 2);
            put32(guest_ptr(c, r[5]), 2);
        }
        *ret = fd;
        break;
    }
    case 133: {                                         /* sendto */
        struct sockaddr_un a;
        if (!guest_ok(c, r[4], r[5])) { e = EFAULT; break; }
        if (getenv("RC_LOG"))           /* this is where syslog messages go */
            rc_log("sendto: %.*s\n", (int)(r[5] < 400 ? r[5] : 400), guest_ptr(c, r[4]));
        if (r[7] && (e = get_sockaddr(c, r[7], r[8], &a))) break;
        ssize_t n = sendto(r[3], guest_ptr(c, r[4]), r[5], 0,
                           r[7] ? (void *)&a : NULL, r[7] ? sizeof a : 0);
        if (n < 0) e = errno; else *ret = n;
        break;
    }
    case 124: if (fchmod(r[3], r[4])) e = errno; break;
    /* setgroups: the guest's Mac group ids mean nothing on the host, so the
     * emulator keeps its own and reports success */
    case 80: break;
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
        int got;
        BLOCKING(got = select(n, r[4] ? &set[0] : NULL, r[5] ? &set[1] : NULL,
                         r[6] ? &set[2] : NULL, r[7] ? &tv : NULL));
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
#if defined(__APPLE__) || defined(RC_MOCK_KQUEUE)
    case 362: { int fd = kqueue(); if (fd < 0) e = errno; else *ret = fd; break; }
    case 363: e = do_kevent(c, ret); break;
#endif
    default: return 0;
    }
    *err = e < 0 ? 43 : e ? guest_errno(e) : 0;   /* -1: EPROTONOSUPPORT */
    return 1;
}
