/* PowerPC guest: delivery, masks, sigreturn state, EINTR and restart. */
typedef unsigned int u32;

static long sc4(long n, long a, long b, long c, long d)
{
    register long r0 __asm__("r0") = n, r3 __asm__("r3") = a, r4 __asm__("r4") = b;
    register long r5 __asm__("r5") = c, r6 __asm__("r6") = d;
    __asm__ volatile("sc\n li 3,-1" : "+r"(r0), "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6)
                     : : "r7", "r8", "r9", "r10", "r11", "r12", "cr0", "memory");
    return r3;
}
static long sc(long n, long a, long b, long c) { return sc4(n, a, b, c, 0); }

static void say(const char *s)
{
    int n = 0;
    while (s[n]) n++;
    sc(4, 1, (long)s, n);
}

static void check(int ok, const char *what)
{
    say(ok ? "ok   " : "FAIL ");
    say(what);
    say("\n");
    if (!ok) sc(1, 1, 0, 0);
}

static volatile u32 hits, last;
static void count(int sig) { hits++; last = sig; }

/* libc's _sigtramp: handler(sig), then sigreturn(uc, style) */
__asm__(".globl tramp\n"
        "tramp:\n"
        " mr 30,7\n mr 31,4\n mtctr 3\n mr 3,5\n stwu 1,-64(1)\n bctrl\n"
        " mr 3,30\n mr 4,31\n li 0,184\n sc\n trap\n");
extern void tramp(void);

static void catch(int sig, u32 flags)
{
    u32 act[4] = { (u32)count, (u32)tramp, 0, flags };
    check(!sc(46, sig, (long)act, 0), "sigaction");
}

static void alarm_in(u32 usec)
{
    u32 it[4] = { 0, 0, 0, usec };
    sc(83, 0, (long)it, 0);
}

int main(void)
{
    u32 me = sc(20, 0, 0, 0);
    catch(30, 0);                                       /* SIGUSR1 */
    sc(37, me, 30, 0);
    check(hits == 1 && last == 30, "handler runs and returns");

    u32 set = 1u << 29, old, pend = 0;
    sc(48, 1, (long)&set, (long)&old);                  /* block */
    sc(37, me, 30, 0);
    sc(52, (long)&pend, 0, 0);
    check(hits == 1 && pend == set, "blocked signal stays pending");
    sc(48, 3, (long)&old, 0);
    check(hits == 2, "delivered when unblocked");

    /* a busy loop: registers must survive being interrupted */
    catch(14, 0);                                       /* SIGALRM */
    u32 a = 0x12345678, b = 1;
    alarm_in(100000);
    while (hits == 2) { a = a * 1664525u + 1013904223u; b++; }
    u32 again = 0x12345678;
    for (u32 i = 1; i < b; i++) again = again * 1664525u + 1013904223u;
    check(hits == 3 && again == a, "a busy loop is interrupted and resumed intact");

    int fd[2];
    long rd = sc(42, 0, 0, 0), wr;
    __asm__ volatile("mr %0,4" : "=r"(wr));
    fd[0] = rd; fd[1] = wr;
    char ch;
    alarm_in(100000);
    check(sc(3, fd[0], (long)&ch, 1) == -1 && hits == 4, "read gives EINTR");

    catch(20, 2);                                       /* SIGCHLD, SA_RESTART */
    catch(14, 2);
    long pid = sc(2, 0, 0, 0), child;
    __asm__ volatile("mr %0,4" : "=r"(child));
    if (child) {
        alarm_in(300000);
        while (hits == 4) { }
        sc(4, fd[1], (long)"x", 1);
        sc(1, 0, 0, 0);
    }
    alarm_in(50000);
    check(sc(3, fd[0], (long)&ch, 1) == 1 && ch == 'x' && hits >= 5, "read restarts");
    int status = -1;
    sc(7, pid, (long)&status, 0);
    check(status == 0, "child ended");

    pid = sc(2, 0, 0, 0);
    __asm__ volatile("mr %0,4" : "=r"(child));
    if (child) for (;;) { }
    sc(37, pid, 15, 0);
    status = 0;
    sc(7, pid, (long)&status, 0);
    check((status & 0x7f) == 15, "killed child reports Darwin's signal number");
    say("PASS\n");
    return 0;
}
