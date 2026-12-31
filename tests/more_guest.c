/* PowerPC guest: the file, socket and timer calls Dock and its libraries
 * import. Built and run by ports.sh. */
typedef unsigned int u32;

static long err;
static long sc(long n, long a, long b, long c, long d, long e, long f)
{
    register long r0 __asm__("r0") = n, r3 __asm__("r3") = a, r4 __asm__("r4") = b;
    register long r5 __asm__("r5") = c, r6 __asm__("r6") = d, r7 __asm__("r7") = e;
    register long r8 __asm__("r8") = f;
    register long failed __asm__("r9");
    if (n < 0)          /* Mach trap */
        __asm__ volatile("li 9,0\n sc" : "+r"(r0), "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6),
                         "+r"(r7), "+r"(r8), "=r"(failed) : : "r10", "r11", "r12", "cr0", "memory");
    else                /* BSD call: success skips the instruction after sc */
        __asm__ volatile("li 9,0\n sc\n li 9,1" : "+r"(r0), "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6),
                         "+r"(r7), "+r"(r8), "=r"(failed) : : "r10", "r11", "r12", "cr0", "memory");
    err = failed ? r3 : 0;
    return failed ? -1 : r3;
}

static void say(const char *s)
{
    int n = 0;
    while (s[n]) n++;
    sc(4, 1, (long)s, n, 0, 0, 0);
}

static void check(int good, const char *what)
{
    say(good ? "ok   " : "FAIL "); say(what); say("\n");
    if (!good) sc(1, 1, 0, 0, 0, 0, 0);
}

static int same(const char *a, const char *b, int n)
{
    for (int i = 0; i < n; i++) if (a[i] != b[i]) return 0;
    return 1;
}

static char buf[64];
static u32 m[64];

int main(void)
{
    int pair[2];
    check(!sc(135, 1, 1, 0, (long)pair, 0, 0), "socketpair");
    char one[] = "hello ", two[] = "world";
    u32 iov[4] = { (u32)one, 6, (u32)two, 5 };
    u32 msg[7] = { 0, 0, (u32)iov, 2, 0, 0, 0 };
    check(sc(28, pair[0], (long)msg, 0, 0, 0, 0) == 11, "sendmsg");
    check(sc(29, pair[1], (long)buf, 6, 2, 0, 0) == 6 && same(buf, "hello ", 6), "recvfrom, peeking");
    u32 back[4] = { (u32)buf, 4, (u32)(buf + 20), 30 };
    msg[2] = (u32)back;
    check(sc(27, pair[1], (long)msg, 0, 0, 0, 0) == 11 && same(buf, "hell", 4) &&
          same(buf + 20, "o world", 7), "recvmsg, scattered");
    u32 name = 0, length = 4;
    check(!sc(32, pair[0], (long)&name, (long)&length, 0, 0, 0) && length == 2 &&
          name >> 16 == 0x0201, "getsockname");
    u32 type = 0; length = 4;
    check(!sc(118, pair[0], 0xFFFF, 0x1008, (long)&type, (long)&length, 0) && type == 1, "getsockopt");
    u32 bytes = 8192;
    check(!sc(105, pair[0], 0xFFFF, 0x1001, (long)&bytes, 4, 0), "setsockopt");
    check(!sc(134, pair[0], 1, 0, 0, 0, 0), "shutdown");

    static const char path[] = "/tmp/rc-more-test";
    sc(10, (long)path, 0, 0, 0, 0, 0);
    check(!sc(132, (long)path, 0600, 0, 0, 0, 0), "mkfifo");
    u32 times[4] = { 1000000000, 0, 1000000000, 0 };
    check(!sc(138, (long)path, (long)times, 0, 0, 0, 0), "utimes");
    check(!sc(34, (long)path, 0, 0, 0, 0, 0), "chflags");
    sc(10, (long)path, 0, 0, 0, 0, 0);
    long fd = sc(5, (long)path, 0x602, 0600, 0, 0, 0);
    check(fd >= 0 && sc(154, fd, (long)two, 5, 0, 3, 0) == 5 &&
          sc(153, fd, (long)buf, 8, 0, 0, 0) == 8 && same(buf, "\0\0\0world", 8), "pwrite");
    sc(10, (long)path, 0, 0, 0, 0, 0);
    check(sc(223, 0, 0, 0, 0, 0, 0) == -1 && err == 45, "exchangedata is refused");

    long timer = sc(-91, 0, 0, 0, 0, 0, 0);
    check(timer != 0, "mk_timer_create");
    check(!sc(-93, timer, 0, 100, 0, 0, 0), "mk_timer_arm");
    check(!sc(-31, (long)m, 2 | 0x100, 0, sizeof m, timer, 1000) && m[1] == 48, "expiry message");
    u32 armed[2] = { 9, 9 };
    check(!sc(-94, timer, (long)armed, 0, 0, 0, 0) && !armed[0] && armed[1] == 0x1234, "mk_timer_cancel");
    check(!sc(-92, timer, 0, 0, 0, 0, 0), "mk_timer_destroy");
    say("PASS\n");
    return 0;
}
