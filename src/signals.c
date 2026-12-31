/* Guest signals. The host handler only records the signal and asks the JIT to
 * stop; the frame is built between instructions, the way xnu-792's sendsig does:
 * jump to the C library's trampoline, which comes back through sigreturn. The
 * interrupted state lives on the guest stack, so longjmp out of a handler is
 * fine. Faults (SEGV and friends) are not turned into guest signals. */
#include <errno.h>
#include <signal.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>
#include "gmem.h"
#include "syscall.h"
#include "signals.h"
#include "threads.h"

#define SA_RESTART_D 0x2
#define SA_RESETHAND_D 0x4
#define SA_NODEFER_D 0x10
#define UC_TRAD 1
#define UC_FLAVOR 30
#define REDZONE 224
/* ucontext (32 bytes), siginfo (64), mcontext: es 32, ss 160, fs 264 */
#define MC 96
#define SS (MC + 32)
#define FS (SS + 160)
#define FRAME (FS + 264)

static volatile uint32_t pending;
static uint32_t blocked, saved_mask;
static int in_suspend;
static uint32_t handler[32], tramp[32], mask[32], flags[32];

/* indexed by Darwin's number */
static const int host_of[32] = {
    0, SIGHUP, SIGINT, SIGQUIT, SIGILL, SIGTRAP, SIGABRT, 0, SIGFPE, SIGKILL,
    SIGBUS, SIGSEGV, SIGSYS, SIGPIPE, SIGALRM, SIGTERM, SIGURG, SIGSTOP,
    SIGTSTP, SIGCONT, SIGCHLD, SIGTTIN, SIGTTOU, SIGIO, SIGXCPU, SIGXFSZ,
    SIGVTALRM, SIGPROF, SIGWINCH, 0, SIGUSR1, SIGUSR2 };

int signal_to_host(uint32_t s) { return s < 32 ? host_of[s] : 0; }

static uint32_t to_guest(int host)
{
    for (uint32_t s = 1; s < 32; s++)
        if (host_of[s] == host) return s;
    return 0;
}

int status_to_guest(int status)
{
    if ((status & 0xFF) == 0x7F)                        /* stopped */
        return (status & 0xFF) | to_guest(status >> 8 & 0xFF) << 8;
    if (status & 0x7F)
        return (status & ~0x7F) | to_guest(status & 0x7F);
    return status;
}

static int catchable(uint32_t s)        /* faults in the emulator stay fatal */
{ return host_of[s] && s != 4 && s != 8 && s != 9 && s != 10 && s != 11 && s != 17; }

static void on_signal(int host)
{
    uint32_t s = to_guest(host);
    __atomic_or_fetch(&pending, 1u << s, __ATOMIC_SEQ_CST);
    threads_interrupt();
}

static void set_host(uint32_t s, void (*fn)(int))
{
    struct sigaction a;
    memset(&a, 0, sizeof a);
    a.sa_handler = fn;                  /* no SA_RESTART: we decide that */
    sigaction(host_of[s], &a, NULL);
}

/* Say that we are dying, then die of the same signal. pc and lr are the guest's
 * as of the last time it left translated code, so they are only approximate. */
static void on_fatal(int host)
{
    ppc_cpu *c = threads_cpu();
    rc_log("killed by signal %d near pc %08x (lr %08x, thread %x)\n",
           (int)to_guest(host), c->pc, c->lr, threads_self());
    signal(host, SIG_DFL);
    raise(host);
}

void signals_init(ppc_cpu *c)
{
    (void)c;
    static const int fatal[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP, SIGABRT };
    for (unsigned i = 0; i < sizeof fatal / sizeof *fatal; i++) signal(fatal[i], on_fatal);
    for (uint32_t s = 1; s < 32; s++) {
        struct sigaction a;
        if (catchable(s) && !sigaction(host_of[s], NULL, &a) && a.sa_handler == SIG_IGN)
            handler[s] = 1;             /* ignored by whoever started us */
    }
}

void signals_child(void) { pending = 0; }

/* sigset_t has signal n in bit n-1 */
static uint32_t ready(void) { return pending & ~(blocked << 1); }
int signals_pending(void) { return ready() != 0; }

int signals_restartable(void)
{
    uint32_t set = ready();
    return set && (flags[__builtin_ctz(set)] & SA_RESTART_D);
}

int signals_deliver(ppc_cpu *c)
{
    while (ready()) {
        uint32_t s = __builtin_ctz(ready());
        __atomic_and_fetch(&pending, ~(1u << s), __ATOMIC_SEQ_CST);
        if (handler[s] <= 1) continue;  /* changed since it arrived */
        uint32_t sp = (c->gpr[1] - REDZONE - FRAME) & ~15u, low = sp - 96;
        if (!guest_ok(c, low, FRAME + 96)) return 128 + 11;
        uint8_t *f = guest_ptr(c, sp);
        memset(f - 96, 0, FRAME + 96);
        put32(f + 4, in_suspend ? saved_mask : blocked);        /* uc_sigmask */
        put32(f + 24, FRAME - MC);                              /* uc_mcsize */
        put32(f + 28, sp + MC);                                 /* uc_mcontext */
        put32(f + 32, s);                                       /* si_signo */
        put32(f + SS, c->pc);
        for (int i = 0; i < 32; i++) put32(f + SS + 8 + 4 * i, c->gpr[i]);
        put32(f + SS + 136, c->cr);
        put32(f + SS + 140, c->xer_so << 31 | c->xer_ov << 30 | c->xer_ca << 29 | c->xer_bc);
        put32(f + SS + 144, c->lr);
        put32(f + SS + 148, c->ctr);
        for (int i = 0; i < 32; i++) {
            put32(f + FS + 8 * i, c->fpr[i] >> 32);
            put32(f + FS + 8 * i + 4, (uint32_t)c->fpr[i]);
        }
        put32(guest_ptr(c, low), c->gpr[1]);                    /* back chain */

        in_suspend = 0;
        blocked |= mask[s] | (flags[s] & SA_NODEFER_D ? 0 : 1u << (s - 1));
        c->gpr[1] = low;
        c->gpr[3] = handler[s];
        c->gpr[4] = UC_FLAVOR;
        c->gpr[5] = s;
        c->gpr[6] = sp + 32;
        c->gpr[7] = sp;
        c->pc = tramp[s];
        if (flags[s] & SA_RESETHAND_D) { handler[s] = 0; set_host(s, SIG_DFL); }
        break;
    }
    return -1;
}

static void sigreturn_to(ppc_cpu *c, uint32_t uc)
{
    const uint8_t *f = guest_ptr(c, uc);
    const uint8_t *m = guest_ptr(c, be32(f + 28));
    const uint8_t *ss = m + 32, *fs = ss + 160;
    blocked = be32(f + 4);
    c->pc = be32(ss);
    for (int i = 0; i < 32; i++) c->gpr[i] = be32(ss + 8 + 4 * i);
    c->cr = be32(ss + 136);
    uint32_t xer = be32(ss + 140);
    c->xer_so = xer >> 31;
    c->xer_ov = xer >> 30 & 1;
    c->xer_ca = xer >> 29 & 1;
    c->xer_bc = xer & 0x7F;
    c->lr = be32(ss + 144);
    c->ctr = be32(ss + 148);
    for (int i = 0; i < 32; i++)
        c->fpr[i] = (uint64_t)be32(fs + 8 * i) << 32 | be32(fs + 8 * i + 4);
}

static void get_itimer(const struct itimerval *t, uint8_t *p)
{
    put32(p, t->it_interval.tv_sec); put32(p + 4, t->it_interval.tv_usec);
    put32(p + 8, t->it_value.tv_sec); put32(p + 12, t->it_value.tv_usec);
}

int signal_syscall(ppc_cpu *c, uint32_t number, int64_t *ret, int *err)
{
    uint32_t *r = c->gpr;
    int e = 0;
    switch (number) {
    case 37: {                                          /* kill */
        int sig = r[4] ? signal_to_host(r[4]) : 0;
        if (r[4] && !sig) { e = EINVAL; break; }
        int target = (int)r[3];
        if (sig) rc_log("kill(%d, %d)\n", target, (int)r[4]);
        /* guests run as root: never let one signal the whole device */
        if (sig && (target == -1 || target == 1)) {
            rc_log("kill refused\n");
            e = 1;                          /* EPERM */
            break;
        }
        if (kill(target, sig)) e = errno;
        break;
    }
    case 46: {                  /* sigaction: {handler, tramp, mask, flags} */
        uint32_t s = r[3];
        if (!s || s >= 32 || (r[4] && (s == 9 || s == 17))) { e = EINVAL; break; }
        uint32_t old[3] = { handler[s], mask[s], flags[s] };
        if (r[4]) {
            if (!guest_ok(c, r[4], 16)) { e = EFAULT; break; }
            const uint8_t *a = guest_ptr(c, r[4]);
            handler[s] = be32(a);
            tramp[s] = be32(a + 4);
            mask[s] = be32(a + 8);
            flags[s] = be32(a + 12);
            if (catchable(s))
                set_host(s, handler[s] == 0 ? SIG_DFL : handler[s] == 1 ? SIG_IGN : on_signal);
        }
        if (r[5]) {
            if (!guest_ok(c, r[5], 12)) { e = EFAULT; break; }
            for (int k = 0; k < 3; k++) put32(guest_ptr(c, r[5] + 4 * k), old[k]);
        }
        break;
    }
    case 48: {                                          /* sigprocmask */
        uint32_t old = blocked;
        if (r[4]) {
            if (!guest_ok(c, r[4], 4)) { e = EFAULT; break; }
            uint32_t set = be32(guest_ptr(c, r[4]));
            blocked = r[3] == 1 ? blocked | set : r[3] == 2 ? blocked & ~set : set;
        }
        if (r[5] && guest_ok(c, r[5], 4)) put32(guest_ptr(c, r[5]), old);
        break;
    }
    case 52:                                            /* sigpending */
        if (!guest_ok(c, r[3], 4)) e = EFAULT;
        else put32(guest_ptr(c, r[3]), (pending & (blocked << 1)) >> 1);
        break;
    case 111: {                                         /* sigsuspend(mask) */
        sigset_t all, old;
        saved_mask = blocked;
        blocked = r[3];
        in_suspend = 1;
        sigfillset(&all);                   /* no gap between test and sleep */
        sigprocmask(SIG_BLOCK, &all, &old);
        gthread *me = threads_leave();
        while (!ready()) sigsuspend(&old);
        threads_enter(me);
        sigprocmask(SIG_SETMASK, &old, NULL);
        e = EINTR;                  /* the frame restores the saved mask */
        break;
    }
    case 184:                                           /* sigreturn(uc, style) */
        if ((r[4] == UC_TRAD || r[4] == UC_FLAVOR) && guest_ok(c, r[3], FRAME)) {
            sigreturn_to(c, r[3]);
            return 2;
        }
        break;                  /* libc's longjmp: only an alt-stack reset */
    case 83: case 86: {                                 /* setitimer, getitimer */
        struct itimerval in, out;
        uint32_t at = number == 83 ? r[5] : r[4];
        if (number == 83 && r[4]) {
            if (!guest_ok(c, r[4], 16)) { e = EFAULT; break; }
            const uint8_t *p = guest_ptr(c, r[4]);
            in.it_interval.tv_sec = be32(p); in.it_interval.tv_usec = be32(p + 4);
            in.it_value.tv_sec = be32(p + 8); in.it_value.tv_usec = be32(p + 12);
            if (setitimer(r[3], &in, &out)) { e = errno; break; }
        } else if (getitimer(r[3], &out)) { e = errno; break; }
        if (at) {
            if (!guest_ok(c, at, 16)) e = EFAULT;
            else get_itimer(&out, guest_ptr(c, at));
        }
        break;
    }
    default: return 0;
    }
    (void)ret;
    *err = e ? guest_errno(e) : 0;
    return 1;
}
