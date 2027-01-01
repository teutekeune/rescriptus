/* One-process stand-in for the Mach calls in src/hostmach.h, so the message
 * translation and name server can be tested without Mach. Rights are not
 * modelled: a port is a queue. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "hostmach.h"

uint32_t nameserver_handle(void *buf, port_t original);

#define BOOT 0x707
#define QUEUED 32
port_t mach_task_self_ = 0x103;
static port_t next = 0x1003;
static struct { port_t to; uint32_t size, *msg; } queue[QUEUED];

port_t mach_reply_port(void) { return next += 0x100; }
int mach_port_allocate(port_t t, int r, port_t *n) { (void)t; (void)r; *n = next += 0x100; return 0; }
int mach_port_destroy(port_t t, port_t n) { (void)t; (void)n; return 0; }
int mach_port_rename(port_t t, port_t o, port_t n) { (void)t; (void)o; (void)n; return 0; }
int mach_port_type(port_t t, port_t n, uint32_t *y) { (void)t; (void)n; *y = 1u << 17; return 0; }
int mach_port_deallocate(port_t t, port_t n) { (void)t; (void)n; return 0; }
int mach_port_mod_refs(port_t t, port_t n, int r, int d) { (void)t; (void)n; (void)r; (void)d; return 0; }
int mach_port_move_member(port_t t, port_t a, port_t b) { (void)t; (void)a; (void)b; return 0; }
int mach_port_get_attributes(port_t t, port_t n, int flavor, int *info, uint32_t *count)
{
    (void)t; (void)n;
    if (flavor != 1 || !*count) return 4;       /* only the queue limit */
    info[0] = 5;
    *count = 1;
    return 0;
}
int mach_port_insert_member(port_t t, port_t a, port_t b) { (void)t; (void)a; (void)b; return 0; }
int mach_port_extract_member(port_t t, port_t a, port_t b) { (void)t; (void)a; (void)b; return 0; }
int mach_port_get_refs(port_t t, port_t n, int r, uint32_t *c) { (void)t; (void)n; (void)r; *c = 7; return 0; }
int mach_port_insert_right(port_t t, port_t n, port_t p, int d) { (void)t; (void)n; (void)p; (void)d; return 0; }
int pid_for_task(port_t t, int *p) { (void)t; *p = getpid(); return 0; }
int task_for_pid(port_t t, int p, port_t *n) { (void)t; (void)p; (void)n; return 5; }
static void *entry_source;
int mach_make_memory_entry_64(port_t t, uint64_t *s, uint64_t o, int p, port_t *e, port_t x)
{ (void)t; (void)s; (void)p; (void)x; entry_source = (void *)(uintptr_t)o; *e = 0x5005; return 0; }
int vm_map(port_t t, uintptr_t *a, uintptr_t s, uintptr_t k, int f, port_t e, uintptr_t o,
           int c, int p, int m, int i)
{
    (void)t; (void)k; (void)f; (void)e; (void)c; (void)p; (void)m; (void)i;
    if (mprotect((void *)*a, s, PROT_READ | PROT_WRITE)) return 1;
    memcpy((void *)*a, (char *)entry_source + o, s);    /* a copy, not a share */
    return 0;
}
int task_get_special_port(port_t t, int w, port_t *p) { (void)t; (void)w; *p = BOOT; return 0; }
int task_set_special_port(port_t t, int w, port_t p) { (void)t; (void)w; (void)p; return 0; }
int vm_deallocate(port_t t, uintptr_t a, uintptr_t n) { (void)t; (void)n; free((void *)a); return 0; }
void mach_msg_destroy(void *m) { (void)m; }

static int enqueue(port_t to, const uint32_t *m, uint32_t size)
{
    for (int i = 0; i < QUEUED; i++)
        if (!queue[i].msg) {
            queue[i].to = to;
            queue[i].size = size;
            queue[i].msg = malloc(size);
            memcpy(queue[i].msg, m, size);
            return 0;
        }
    return 0x10000004;
}

int mach_msg(void *buf, int option, uint32_t send_size, uint32_t rcv_size,
             port_t name, uint32_t timeout, port_t notify)
{
    (void)timeout; (void)notify;
    uint32_t *m = buf;
    if (option & SEND) {
        uint32_t *c = calloc(1, send_size + 4096);
        memcpy(c, m, send_size);
        if (c[0] & COMPLEX)                     /* out-of-line data is copied */
            for (uint32_t i = 0; i < c[6]; i++) {
                uint32_t *d = c + 7 + 3 * i, type = d[2] >> 24;
                if (!type || !d[1]) continue;
                uint32_t bytes = type == 2 ? 4 * d[1] : d[1];
                void *copy = malloc(bytes);
                memcpy(copy, (void *)(uintptr_t)d[0], bytes);
                d[0] = (uint32_t)(uintptr_t)copy;
            }
        /* what the receiver sees: reply port in remote, destination in local */
        port_t to = c[2];
        c[0] = (c[0] & COMPLEX) | (c[0] >> 8 & 0xFF) | (c[0] & 0xFF) << 8;
        c[2] = c[3];
        c[3] = to;
        c[1] = send_size;
        int err;
        if (to == BOOT) {
            uint32_t n = nameserver_handle(c, BOOT);
            if (n) { port_t back = c[2]; c[2] = 0; c[3] = back; c[0] &= ~0xFFu; err = enqueue(back, c, n); }
            else err = 0;
        } else {
            err = enqueue(to, c, send_size);
        }
        free(c);
        if (err) return err;
    }
    if (option & RCV) {
        for (int i = 0; i < QUEUED; i++)
            if (queue[i].msg && queue[i].to == name) {
                uint32_t size = queue[i].size;
                if (size + 8 > rcv_size) return 0x10004004;
                memcpy(m, queue[i].msg, size);
                m[size / 4] = 0;                /* trailer: format 0, 8 bytes */
                m[size / 4 + 1] = 8;
                free(queue[i].msg);
                queue[i].msg = NULL;
                return 0;
            }
        return 0x10004003;                      /* timed out */
    }
    return 0;
}

port_t mk_timer_create(void) { return next += 0x100; }
int mk_timer_destroy(port_t n) { (void)n; return 0; }
int mk_timer_arm(port_t n, uint64_t t)
{
    uint32_t m[12] = { 0x11, sizeof m, 0, n };      /* as received */
    (void)t;
    return enqueue(n, m, sizeof m);
}
int mk_timer_cancel(port_t n, uint64_t *t) { (void)n; *t = 0x1234; return 0; }
