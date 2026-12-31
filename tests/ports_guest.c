/* PowerPC guest: register a service, look it up, send it a message carrying a
 * port, out-of-line memory and out-of-line ports, and get an answer. With
 * -DFORK the sender is a child process (needs real Mach). */
typedef unsigned int u32;

static long sc(long n, long a, long b, long c, long d, long e, long f, long g)
{
    register long r0 __asm__("r0") = n, r3 __asm__("r3") = a, r4 __asm__("r4") = b;
    register long r5 __asm__("r5") = c, r6 __asm__("r6") = d, r7 __asm__("r7") = e;
    register long r8 __asm__("r8") = f, r9 __asm__("r9") = g;
    if (n < 0)          /* Mach trap */
        __asm__ volatile("sc" : "+r"(r0), "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6),
                         "+r"(r7), "+r"(r8), "+r"(r9) : : "r10", "r11", "r12", "cr0", "memory");
    else                /* BSD call: success skips the instruction after sc */
        __asm__ volatile("sc\n li 3,-1" : "+r"(r0), "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6),
                         "+r"(r7), "+r"(r8), "+r"(r9) : : "r10", "r11", "r12", "cr0", "memory");
    return r3;
}

static void say(const char *s)
{
    int n = 0;
    while (s[n]) n++;
    sc(4, 1, (long)s, n, 0, 0, 0, 0);
}

static void die(const char *s)
{
    say("FAIL "); say(s); say("\n");
    sc(1, 1, 0, 0, 0, 0, 0, 0);
}

static u32 m[64], data[1250], names[1];

static void zero(void) { for (int i = 0; i < 64; i++) m[i] = 0; }
static u32 reply_port(void) { return sc(-26, 0, 0, 0, 0, 0, 0, 0); }
static u32 task(void) { return sc(-28, 0, 0, 0, 0, 0, 0, 0); }

static void msg(int option, u32 send, u32 rcv, u32 name, const char *what)
{
    u32 err = sc(-31, (long)m, option, send, rcv, name, 10000, 0);
    if (err) {
        char hex[] = "mach_msg 0x00000000: ";
        for (int i = 0; i < 8; i++) hex[11 + i] = "0123456789abcdef"[err >> (28 - 4 * i) & 15];
        say(hex);
        die(what);
    }
}

static void call(u32 to, u32 id, u32 size, u32 complex, const char *what)
{
    u32 reply = reply_port();
    m[0] = complex | 19 | 21 << 8;
    m[1] = size; m[2] = to; m[3] = reply; m[4] = 0; m[5] = id;
    msg(3 | 0x100, size, sizeof m, reply, what);
    if (m[5] != id + 100) die(what);
}

static u32 bootstrap(void)
{
    zero(); m[7] = 1; m[8] = 4;                 /* task_get_special_port(BOOTSTRAP) */
    call(task(), 3409, 36, 0, "get bootstrap");
    return m[7];
}

static void put_name(u32 at, const char *s)     /* name_t: 128 characters */
{
    int n = 0;
    do ((char *)&m[at])[n] = s[n]; while (s[n++]);
}

static u32 look_up(u32 bp, const char *name, u32 *err)
{
    zero(); m[7] = 1;
    put_name(8, name);
    call(bp, 404, 32 + 128, 0, "look up");
    *err = m[0] & 0x80000000u ? 0 : m[8];
    return m[0] & 0x80000000u ? m[7] : 0;
}

static u32 new_port(void)
{
    zero(); m[7] = 1; m[8] = 1;                 /* mach_port_allocate(RECEIVE) */
    call(task(), 3204, 36, 0, "allocate");
    u32 p = m[9];
    zero(); m[6] = 1; m[7] = p; m[9] = 20 << 8; m[11] = 1; m[12] = p;
    call(task(), 3214, 52, 0x80000000u, "insert right");
    return p;
}

#ifndef FORK
static u32 *map_entry(u32 to, u32 entry)        /* vm_map_64, anywhere */
{
    zero(); m[6] = 1; m[7] = entry; m[9] = 19 << 8;
    m[13] = 8192; m[15] = 1;
    call(to, 3826, 88, 0x80000000u, "map entry");
    if (m[8]) die("map entry refused");
    return (u32 *)m[9];
}
#endif

static void client_send(u32 service, u32 reply)
{
    for (int i = 0; i < 1250; i++) data[i] = i * 2654435761u;
    names[0] = new_port();
    u32 extra = new_port();
    zero();
    m[0] = 0x80000000u | 19 | 21 << 8;
    m[1] = 68; m[2] = service; m[3] = reply; m[5] = 7000;
    m[6] = 3;
    m[7] = extra; m[9] = 20 << 8;                       /* a port */
    m[10] = (u32)data; m[11] = sizeof data; m[12] = 1;  /* memory */
    m[13] = (u32)names; m[14] = 1; m[15] = 20 << 8 | 2; /* ports */
    m[16] = 0x11223344;
    msg(1, 68, 0, 0, "client send");
}

static void serve(u32 service)
{
    zero();
    msg(2 | 0x100, 0, sizeof m, service, "server receive");
    if (m[5] != 7000 || !(m[0] & 0x80000000u) || m[6] != 3) die("header");
    if (m[16] != 0x11223344) die("inline body");
    if (!m[7] || (m[9] & 0xFF) != 0) die("port descriptor");
    const u32 *d = (const u32 *)m[10];
    if (m[11] != sizeof data || (m[12] & 0xFF) != 1) die("memory descriptor");
    for (u32 i = 0; i < 1250; i++)
        if (d[i] != i * 2654435761u) die("memory contents");
    if (m[14] != 1 || (m[15] & 0xFF) != 2 || !*(const u32 *)m[13]) die("port array");
    say("ok   server got port, 5000 bytes and port array\n");
    u32 to = m[2];
    zero();
    m[0] = 18; m[1] = 28; m[2] = to; m[5] = 7100; m[6] = 0x55667788;
    msg(1, 28, 0, 0, "server reply");
}

static void client_receive(u32 reply)
{
    zero();
    msg(2 | 0x100, 0, sizeof m, reply, "client receive");
    if (m[5] != 7100 || m[6] != 0x55667788) die("reply");
    say("ok   client got the answer\n");
}

int main(void)
{
    u32 err, bp = bootstrap(), service = new_port();
    zero(); m[6] = 1; m[7] = service; m[9] = 19 << 8; m[11] = 1;
    put_name(12, "test.service");
    call(bp, 403, 48 + 128, 0x80000000u, "register");
    if (m[8]) die("register refused");
    look_up(bp, "no.such.service", &err);
    if (err != 1102) die("unknown name");
    say("ok   registered; unknown names are refused\n");
    zero(); m[8] = service; m[9] = 1; m[10] = 1;    /* port limits */
    call(task(), 3217, 44, 0, "port attributes");
    if (m[1] != 44 || m[8] || m[9] != 1 || m[10] != 5) die("queue limit");
    say("ok   port attributes\n");
    for (u32 id = 3226; id <= 3227; id++) {             /* into and out of a set */
        zero(); m[8] = service; m[9] = 0x1234;
        call(task(), id, 40, 0, "port set member");
        if (m[1] != 36 || m[8]) die("port set member refused");
    }
    zero(); m[8] = service; call(task(), 3201, 36, 0, "port type");
    if (m[1] != 40 || m[8] || !m[9]) die("port type");
    zero(); m[8] = service; call(task(), 3207, 40, 0, "port refs");
    if (m[1] != 40 || m[8] || m[9] != 7) die("port refs");
    say("ok   port set members, type and refs\n");
    zero(); m[6] = 1; m[7] = task(); m[9] = 19 << 8;    /* carry task_self */
    m[0] = 0x80000000u | 19; m[1] = 40; m[2] = service; m[5] = 7200;
    msg(1, 40, 0, 0, "send task");
    zero();
    msg(2 | 0x100, 0, sizeof m, service, "receive task");
    if (m[5] != 7200 || !m[7] || m[7] == task()) die("task port not translated");
    u32 self = 0;
    if (sc(-46, task(), (long)&self, 0, 0, 0, 0, 0) || self != (u32)sc(20, 0, 0, 0, 0, 0, 0, 0))
        die("pid_for_task");
    say("ok   task port carried; pid_for_task\n");
    u32 mine_again = 0;
    if (sc(-45, task(), self, (long)&mine_again, 0, 0, 0, 0) || mine_again != task())
        die("task_for_pid");
    say("ok   task_for_pid\n");
#ifndef FORK
    zero(); m[6] = 1; m[9] = 19 << 8;           /* make_memory_entry_64 */
    m[13] = 8192; m[16] = 0x20003;              /* new memory, read and write */
    call(task(), 3825, 68, 0x80000000u, "memory entry");
    u32 entry = m[7];
    u32 *mine = map_entry(task(), entry);
    mine[1500] = 0xCAFEF00D;
    u32 *theirs = map_entry(0x9999, entry);     /* stands for another task */
    if ((u32)theirs < 0x78000000u || theirs == mine) die("window address");
    if (theirs[1500] != 0xCAFEF00D) die("window contents");
    say("ok   entry mapped into another task's window\n");
#endif
#ifdef FORK
    long parent = sc(20, 0, 0, 0, 0, 0, 0, 0);
    long pid = sc(2, 0, 0, 0, 0, 0, 0, 0), child;
    __asm__ volatile("mr %0,4" : "=r"(child));
    if (pid < 0) die("fork");
    if (child) {                /* r4 is 1 in the child */
        if (sc(39, 0, 0, 0, 0, 0, 0, 0) != parent) die("child role: not the parent's child");
        say("ok   sending from the child process\n");
        u32 p = look_up(bootstrap(), "test.service", &err), reply = reply_port();
        if (!p) die("child look up");
        client_send(p, reply);
        client_receive(reply);
        sc(1, 0, 0, 0, 0, 0, 0, 0);
    }
    serve(service);
    int status = 0;
    sc(7, pid, (long)&status, 0, 0, 0, 0, 0);
    if (status) die("child");
#else
    u32 p = look_up(bp, "test.service", &err), reply = reply_port();
    if (!p) die("look up");
    client_send(p, reply);
    serve(service);
    client_receive(reply);
#endif
    say("PASS\n");
    return 0;
}
