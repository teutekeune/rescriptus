/* With RC_PORTS set, guest port names are host port names, and messages between
 * guest processes go through the host kernel. Only the header and descriptors
 * change byte order: both ends of a body are PowerPC. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/select.h>
#include <sys/wait.h>
#include <fcntl.h>
#include "gmem.h"
#include "syscall.h"
#include "ports.h"
#include "threads.h"
#include <errno.h>
#include <pthread.h>
#include "hostmach.h"

#define LIFELINE 250                /* the name server exits when all copies close */
#define MAX_MSG (4u << 20)
#define MAX_DESC 64

int ports_on;
uint32_t nameserver_handle(void *buf, port_t original);

static uint32_t swap(uint32_t v)
{ return v >> 24 | (v >> 8 & 0xFF00) | (v << 8 & 0xFF0000) | v << 24; }

/* Temporary diagnosis: which call costs a registered service its receive right */
#define WATCHED 8
#define TYPE_RECEIVE (1u << 17)
static port_t watched[WATCHED];
static int watcher_pid;          /* a forked child has the list, not the rights */

void ports_watch_check(const char *after, uint32_t id, uint32_t a, uint32_t b)
{
    for (int i = 0; i < WATCHED; i++) {
        uint32_t type = 0;
        if (!watched[i] || getpid() != watcher_pid) continue;
        int ret = mach_port_type(mach_task_self_, watched[i], &type);
        if (!ret && (type & TYPE_RECEIVE)) continue;
        rc_log("watch: port %x lost its receive right (ret %x, type %x) after %s %u (%x, %x)\n",
               (unsigned)watched[i], ret, type, after, id, a, b);
        watched[i] = 0;
    }
}

/* looks even when the program makes no port calls, and says it is alive */
static void *watcher(void *arg)
{
    (void)arg;
    for (int tick = 1; tick <= 60; tick++) {
        usleep(500000);
        ports_watch_check("timer", tick, 0, 0);
        if (tick % 10) continue;
        for (int i = 0; i < WATCHED; i++) {
            uint32_t type = 0;
            if (watched[i] && !mach_port_type(mach_task_self_, watched[i], &type))
                rc_log("watch: %u s, port %x type %x\n", tick / 2,
                       (unsigned)watched[i], type);
        }
    }
    return NULL;
}

static void watch(port_t p)
{
    if (getpid() != watcher_pid) {
        pthread_t t;
        watcher_pid = getpid();
        memset(watched, 0, sizeof watched);
        if (pthread_create(&t, NULL, watcher, NULL)) rc_log("watch: no timer\n");
    }
    uint32_t type = 0;
    int ret = mach_port_type(mach_task_self_, p, &type);
    rc_log("watch: registering port %x, ret %x, type %x\n", (unsigned)p, ret, type);
    for (int i = 0; i < WATCHED; i++)
        if (!watched[i]) { watched[i] = p; break; }
}

/* what a refused message named, and what rights we hold for each name */
static void log_port(const char *what, port_t name, uint32_t disposition)
{
    uint32_t type = 0;
    int ret = mach_port_type(mach_task_self_, name, &type);
    rc_log("  %s %x, disposition %u, ret %x, type %x\n", what, (unsigned)name,
           disposition, ret, type);
}

static uint32_t send_msg(ppc_cpu *c, uint32_t at, uint32_t option, uint32_t size,
                         uint32_t timeout)
{
    if (size < 24 || size > MAX_MSG || (size & 3) || !guest_ok(c, at, size))
        return 0x10000002;                              /* SEND_INVALID_DATA */
    uint32_t *w = malloc(size + 4), ndesc = 0, ret = 0x10000002;
    uint32_t *port_copies[MAX_DESC] = {0};
    struct { uint32_t at, len; } release[MAX_DESC];
    int nrelease = 0;
    if (!w) return 0x1000000D;                          /* SEND_NO_BUFFER */
    memcpy(w, guest_ptr(c, at), size);
    for (int i = 0; i < 6; i++) w[i] = swap(w[i]);
    w[0] &= COMPLEX | 0xFFFF;
    w[1] = size;

    if (w[0] & COMPLEX) {
        if (size < 28) goto out;
        ndesc = swap(w[6]);
        if (ndesc > MAX_DESC || 28 + 12 * ndesc > size) goto out;
        w[6] = ndesc;
        for (uint32_t i = 0; i < ndesc; i++) {
            uint32_t *d = w + 7 + 3 * i;
            uint32_t a = swap(d[0]), n = swap(d[1]), k = swap(d[2]);
            uint32_t type = k & 0xFF, disp = k >> 8 & 0xFF, dealloc = k >> 24;
            if (type == 0) {                            /* one port */
                /* The task name we made up means nothing to the kernel: the
                 * receiver gets this process's real task port. A move would
                 * take our own right away, so copy instead. */
                if (a == FAKE_TASK) {
                    a = mach_task_self_;
                    if (disp == MOVE_SEND) disp = COPY_SEND;
                }
                uint32_t entry = mach_entry_port(c, a);     /* shared memory */
                if (entry) {
                    a = entry;
                    if (disp == MOVE_SEND) disp = COPY_SEND;
                }
                d[0] = a; d[1] = 0; d[2] = disp << 16;
                continue;
            }
            uint32_t bytes = type == 2 ? 4 * n : n;
            if (type > 3 || n > MAX_MSG || (bytes && !guest_ok(c, a, bytes))) goto out;
            void *data = bytes ? guest_ptr(c, a) : NULL;
            if (type == 2 && bytes) {                   /* array of port names */
                uint32_t *v = port_copies[i] = malloc(bytes);
                if (!v) goto out;
                for (uint32_t j = 0; j < n; j++) v[j] = be32(guest_ptr(c, a + 4 * j));
                data = v;
            }
            d[0] = (uint32_t)(uintptr_t)data;
            d[1] = n;
            /* always a copy: guest pages are not the kernel's to take */
            d[2] = (type == 2 ? disp << 16 : 0) | type << 24;
            if (dealloc && bytes) { release[nrelease].at = a; release[nrelease++].len = bytes; }
        }
    }
    if (w[5] == 403 && (w[0] & COMPLEX) && size >= 40)      /* bootstrap_register */
        watch(w[7]);
    if (w[5] == MSG_THREAD_DEAD && (w[3] & 0xFFFFFF00u) == THREAD_NAME) {
        w[5] = MSG_DEAD_TAG | (w[3] & 0xFF);
        w[3] = 0;
        w[0] &= ~0xFF00u;                       /* no reply right */
    }
    uint32_t sent_id = w[5], sent_to = w[2], sent_reply = w[3];
    BLOCKING(ret = mach_msg(w, SEND | (option & SEND_TIMEOUT), size, 0, 0, timeout, 0));
    if (getenv("RC_MSGS"))
        rc_log("msg send %u to %x, reply %x, %u bytes -> %x\n", sent_id, sent_to,
               sent_reply, size, ret);
    if (ret) {
        static int logged;                  /* the first few are enough */
        if (logged < 20 && ++logged)
        {
            rc_log("mach send of message %u to %x failed: %x\n", w[5], w[2], ret);
            rc_backtrace(c, "send stack");
            log_port("destination", w[2], w[0] & 0xFF);
            if (w[3]) log_port("reply", w[3], w[0] >> 8 & 0xFF);
            for (uint32_t i = 0; i < ndesc; i++) {
                const uint32_t *d = w + 7 + 3 * i;
                uint32_t type = d[2] >> 24, disposition = d[2] >> 16 & 0xFF;
                if (type == 0) log_port("carried", d[0], disposition);
                else if (type == 2 && port_copies[i])
                    for (uint32_t j = 0; j < d[1] && j < 4; j++)
                        log_port("in array", port_copies[i][j], disposition);
            }
        }
    }
    if (!ret)
        for (int i = 0; i < nrelease; i++) darwin_vm_free(c, release[i].at, release[i].len);
out:
    for (uint32_t i = 0; i < MAX_DESC; i++) free(port_copies[i]);
    free(w);
    return ret;
}

static uint32_t receive_msg(ppc_cpu *c, uint32_t at, uint32_t option, uint32_t max,
                            uint32_t name, uint32_t timeout)
{
    if (max > MAX_MSG) max = MAX_MSG;
    if (max < 24 || !guest_ok(c, at, max)) return 0x10004008;   /* RCV_INVALID_DATA */
    uint32_t *w = calloc(1, max + 8);
    if (!w) return 0x10004008;
    /* keep timeout, large and trailer options */
    uint32_t ret;
    BLOCKING(ret = mach_msg(w, RCV | (option & 0xFF000104), 0, max, name, timeout, 0));
    if (ret) {
        if (ret == 0x10004004) put32(guest_ptr(c, at + 4), w[1]);   /* TOO_LARGE */
        free(w);
        return ret;
    }
    uint32_t size = w[1], complex = w[0] & COMPLEX;
    if (getenv("RC_MSGS"))
        rc_log("msg got %u on %x, %u bytes\n", w[5], w[3], size);
    uint32_t body = (size + 3) & ~3u, total = body;
    if (body + 8 <= max) total = body + w[body / 4 + 1];        /* trailer */
    if (total > max) total = max;

    if (complex) {
        uint32_t ndesc = w[6];
        for (uint32_t i = 0; i < ndesc && 28 + 12 * (i + 1) <= size; i++) {
            uint32_t *d = w + 7 + 3 * i;
            uint32_t a = d[0], n = d[1], k = d[2], type = k >> 24;
            if (type == 0) {
                if (a == 0xFFFFFFFFu) rc_log("message %u carried a dead port\n", w[5]);
                d[0] = swap(a); d[1] = 0; d[2] = swap((k >> 16 & 0xFF) << 8);
                continue;
            }
            uint32_t bytes = type == 2 ? 4 * n : n, guest = 0;
            if (bytes) {
                if (darwin_vm_allocate(c, &guest, bytes, 0) || !guest_ok(c, guest, bytes)) {
                    ret = 0x10004008;           /* the rest of the message is lost */
                } else if (type == 2) {
                    for (uint32_t j = 0; j < n; j++)
                        put32(guest_ptr(c, guest + 4 * j), ((uint32_t *)(uintptr_t)a)[j]);
                } else {
                    memcpy(guest_ptr(c, guest), (void *)(uintptr_t)a, bytes);
                }
                vm_deallocate(mach_task_self_, a, bytes);
            }
            d[0] = swap(guest);
            d[1] = swap(n);
            d[2] = swap(1u << 24 | (type == 2 ? (k >> 16 & 0xFF) << 8 : 0) | type);
        }
        w[6] = swap(ndesc);
    }
    w[0] &= COMPLEX | 0xFFFF;
    w[4] = 0;                                           /* no voucher */
    if ((w[5] & 0xFFFF0000u) == MSG_DEAD_TAG) {
        w[2] = THREAD_NAME | (w[5] & 0xFF);
        w[5] = MSG_THREAD_DEAD;
    }
    for (int i = 0; i < 6; i++) w[i] = swap(w[i]);
    for (uint32_t i = body / 4; i < total / 4; i++) w[i] = swap(w[i]);
    memcpy(guest_ptr(c, at), w, total);
    free(w);
    return ret;
}

/* pid_for_task: 0 or a kern_return_t */
uint32_t ports_task_pid(uint32_t task, uint32_t *pid)
{
    int host = 0;
    if (task == FAKE_TASK || task == 0x303) { *pid = getpid(); return 0; }
    if (!ports_on) return 5;                            /* KERN_FAILURE */
    int ret = pid_for_task(task, &host);
    *pid = host;
    rc_log("pid_for_task(%x) -> %d, ret %x\n", (unsigned)task, host, ret);
    return ret;
}

/* task ports of other processes that we have been sent and asked about */
#define TASKS 16
static struct { int pid; uint32_t name; } tasks[TASKS];
static unsigned next_task;

/* task_for_pid: 0 or a kern_return_t. The host may refuse (iOS wants an
 * entitlement, and WindowServer is no longer root), so a port the process
 * sent us earlier will do. */
uint32_t ports_task_for_pid(uint32_t pid, uint32_t *task)
{
    if (pid == (uint32_t)getpid()) { *task = ports_on ? FAKE_TASK : 0x303; return 0; }
    if (!ports_on) return 5;                            /* KERN_FAILURE */
    port_t name = 0;
    int ret = task_for_pid(mach_task_self_, pid, &name);
    rc_log("task_for_pid(%u) -> %x, ret %x\n", pid, (unsigned)name, ret);
    for (int i = 0; ret && i < TASKS; i++)
        if (tasks[i].pid == (int)pid &&
            !mach_port_mod_refs(mach_task_self_, tasks[i].name, 0, 1)) {  /* send */
            name = tasks[i].name;
            ret = 0;
            rc_log("task_for_pid(%u): using %x, sent earlier\n", pid, (unsigned)name);
        }
    if (!ret) *task = name;
    return ret;
}

/* the pid behind a task port that is not our own, or 0 */
int ports_other_task(uint32_t name)
{
    int pid = 0;
    if (!ports_on || name >= 0xF0000000u || name == mach_task_self_) return 0;
    if (pid_for_task(name, &pid)) return 0;
    int i = 0;
    while (i < TASKS && tasks[i].pid != pid) i++;
    if (i == TASKS) i = next_task++ % TASKS;
    tasks[i].pid = pid;
    tasks[i].name = name;
    return pid;
}

/* Mach timers, which run loops wait on: the host's own, so that their expiry
 * messages arrive on real ports */
uint32_t ports_timer_create(void) { return ports_on ? mk_timer_create() : 0; }
uint32_t ports_timer_destroy(uint32_t name) { return ports_on ? mk_timer_destroy(name) : 4; }
uint32_t ports_timer_arm(uint32_t name, uint64_t t) { return ports_on ? mk_timer_arm(name, t) : 4; }
uint32_t ports_timer_cancel(uint32_t name, uint64_t *t)
{ return ports_on ? mk_timer_cancel(name, t) : 4; }

uint32_t ports_msg(ppc_cpu *c, uint32_t msg, uint32_t option, uint32_t send_size,
                   uint32_t rcv_size, uint32_t rcv_name, uint32_t timeout)
{
    uint32_t ret = 0;
    if (option & SEND) ret = send_msg(c, msg, option, send_size, timeout);
    if (!ret && (option & RCV))
        ret = receive_msg(c, msg, option, rcv_size, rcv_name, timeout);
    ports_watch_check("mach_msg option", option, rcv_name, ret);
    return ret;
}

#ifndef RC_MOCK_MACH
/* a send right from a one-port message */
static port_t take_port(port_t from, uint32_t timeout)
{
    uint32_t w[32] = {0};
    if (mach_msg(w, RCV | RCV_TIMEOUT, 0, sizeof w, from, timeout, 0)) return 0;
    return (w[0] & COMPLEX) ? w[7] : 0;
}

static void serve(int lifeline)
{
    static uint32_t buf[1024];
    port_t self = mach_task_self_, inbox, parent, original = 0;
    if (task_get_special_port(self, BOOTSTRAP_PORT, &parent) ||
        mach_port_allocate(self, RECEIVE_RIGHT, &inbox) ||
        mach_port_insert_right(self, inbox, inbox, MAKE_SEND)) _exit(1);

    /* hand the parent our port, then learn the original bootstrap port */
    uint32_t hello[10] = { COMPLEX | COPY_SEND, 40, parent, 0, 0, 1,
                           1, inbox, 0, (uint32_t)COPY_SEND << 16 };
    if (mach_msg(hello, SEND, 40, 0, 0, 0, 0)) _exit(1);
    if (!(original = take_port(inbox, 5000))) _exit(1);

    for (;;) {
        fd_set set;
        struct timeval now = {0};
        FD_ZERO(&set);
        FD_SET(lifeline, &set);
        if (select(lifeline + 1, &set, NULL, NULL, &now) > 0) _exit(0);
        memset(buf, 0, sizeof buf);
        if (mach_msg(buf, RCV | RCV_TIMEOUT, 0, sizeof buf, inbox, 1000, 0)) continue;
        uint32_t n = nameserver_handle(buf, original);
        if (n && mach_msg(buf, SEND | SEND_TIMEOUT, n, 0, 0, 1000, 0)) mach_msg_destroy(buf);
    }
}

static int start_server(void)
{
    port_t self = mach_task_self_, original, inbox, server;
    int pipes[2];
    if (task_get_special_port(self, BOOTSTRAP_PORT, &original) ||
        mach_port_allocate(self, RECEIVE_RIGHT, &inbox) ||
        mach_port_insert_right(self, inbox, inbox, MAKE_SEND) || pipe(pipes) ||
        task_set_special_port(self, BOOTSTRAP_PORT, inbox)) return -1;
    fflush(NULL);
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() != 0) _exit(0);      /* so the guest's wait() never sees it */
        close(pipes[1]);
        int null = open("/dev/null", O_RDWR);
        for (int fd = 0; fd < 3; fd++) dup2(null, fd);  /* hold no guest pipes */
        serve(pipes[0]);
    }
    task_set_special_port(self, BOOTSTRAP_PORT, original);
    close(pipes[0]);
    dup2(pipes[1], LIFELINE);
    close(pipes[1]);
    if (pid < 0) return -1;
    waitpid(pid, NULL, 0);
    server = take_port(inbox, 5000);
    mach_port_destroy(self, inbox);
    if (!server) return -1;
    uint32_t tell[10] = { COMPLEX | COPY_SEND, 40, server, 0, 0, 2,
                          1, original, 0, (uint32_t)COPY_SEND << 16 };
    if (mach_msg(tell, SEND, 40, 0, 0, 0, 0)) return -1;
    return task_set_special_port(self, BOOTSTRAP_PORT, server);
}
#endif

void ports_init(void)
{
#if !defined(__APPLE__) && !defined(RC_MOCK_MACH)
    return;
#endif
    if (!getenv("RC_PORTS")) return;
#ifndef RC_MOCK_MACH
    if (!getenv("RC_NAMESERVER")) {
        if (start_server()) { fprintf(stderr, "ppcrun: no name server, RC_PORTS off\n"); return; }
        setenv("RC_NAMESERVER", "1", 1);
    }
#endif
    ports_on = 1;
}

/* programs that are not ours expect the system's bootstrap port */
void ports_before_native_exec(void)
{
    port_t self = mach_task_self_, server, reply = mach_reply_port();
    uint32_t w[32] = { COPY_SEND | 21 << 8, 24, 0, reply, 0, NS_ORIGINAL };
    if (!ports_on || task_get_special_port(self, BOOTSTRAP_PORT, &server)) return;
    w[2] = server;
    if (mach_msg(w, SEND | SEND_TIMEOUT, 24, 0, 0, 1000, 0)) return;
    memset(w, 0, sizeof w);
    if (!mach_msg(w, RCV | RCV_TIMEOUT, 0, sizeof w, reply, 1000, 0) && (w[0] & COMPLEX))
        task_set_special_port(self, BOOTSTRAP_PORT, w[7]);
}

#if !defined(__APPLE__) && !defined(RC_MOCK_MACH)
/* no Mach on this host: ports_on is never set, so none of these are reached */
port_t mach_task_self_;
port_t mach_reply_port(void) { return 0; }
int mach_port_allocate(port_t t, int r, port_t *n) { (void)t; (void)r; (void)n; return 4; }
int mach_port_destroy(port_t t, port_t n) { (void)t; (void)n; return 4; }
int mach_port_rename(port_t t, port_t o, port_t n) { (void)t; (void)o; (void)n; return 4; }
int mach_port_type(port_t t, port_t n, uint32_t *y) { (void)t; (void)n; (void)y; return 4; }
int mach_port_deallocate(port_t t, port_t n) { (void)t; (void)n; return 4; }
int mach_port_mod_refs(port_t t, port_t n, int r, int d) { (void)t; (void)n; (void)r; (void)d; return 4; }
int mach_port_move_member(port_t t, port_t a, port_t b) { (void)t; (void)a; (void)b; return 4; }
int mach_port_insert_member(port_t t, port_t a, port_t b) { (void)t; (void)a; (void)b; return 4; }
int mach_port_extract_member(port_t t, port_t a, port_t b) { (void)t; (void)a; (void)b; return 4; }
int mach_port_get_refs(port_t t, port_t n, int r, uint32_t *c) { (void)t; (void)n; (void)r; (void)c; return 4; }
int mach_port_get_attributes(port_t t, port_t n, int f, int *i, uint32_t *c) { (void)t; (void)n; (void)f; (void)i; (void)c; return 4; }
int mach_port_insert_right(port_t t, port_t n, port_t p, int d) { (void)t; (void)n; (void)p; (void)d; return 4; }
int pid_for_task(port_t t, int *p) { (void)t; (void)p; return 4; }
int task_for_pid(port_t t, int p, port_t *n) { (void)t; (void)p; (void)n; return 4; }
port_t mk_timer_create(void) { return 0; }
int mk_timer_destroy(port_t n) { (void)n; return 4; }
int mk_timer_arm(port_t n, uint64_t t) { (void)n; (void)t; return 4; }
int mk_timer_cancel(port_t n, uint64_t *t) { (void)n; (void)t; return 4; }
int task_get_special_port(port_t t, int w, port_t *p) { (void)t; (void)w; (void)p; return 4; }
int task_set_special_port(port_t t, int w, port_t p) { (void)t; (void)w; (void)p; return 4; }
int mach_msg(void *m, int o, uint32_t s, uint32_t r, port_t n, uint32_t t, port_t x)
{ (void)m; (void)o; (void)s; (void)r; (void)n; (void)t; (void)x; return 0x10000003; }
void mach_msg_destroy(void *m) { (void)m; }
int vm_deallocate(port_t t, uintptr_t a, uintptr_t n) { (void)t; (void)a; (void)n; return 4; }
int mach_make_memory_entry_64(port_t t, uint64_t *s, uint64_t o, int p, port_t *e, port_t x)
{ (void)t; (void)s; (void)o; (void)p; (void)e; (void)x; return 4; }
int vm_map(port_t t, uintptr_t *a, uintptr_t s, uintptr_t k, int f, port_t e, uintptr_t o,
           int c, int p, int m, int i)
{ (void)t; (void)a; (void)s; (void)k; (void)f; (void)e; (void)o; (void)c; (void)p; (void)m;
  (void)i; return 4; }
#endif
