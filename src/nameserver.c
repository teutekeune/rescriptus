/* Tiger's bootstrap protocol (MIG subsystem 400) for one tree of guest
 * processes. Headers arrive in host order, bodies are still big-endian. */
#include <string.h>
#include "hostmach.h"
#include "gmem.h"
#include "syscall.h"

#define SERVICES 128
#define UNKNOWN_SERVICE 1102
#define SERVICE_ACTIVE 1103
#define NO_MEMORY 1105

static struct { char name[128]; port_t port; } table[SERVICES];

static int find(const char *name)
{
    for (int i = 0; i < SERVICES; i++)
        if (table[i].port && !strcmp(table[i].name, name)) return i;
    return -1;
}

static int insert(const char *name, port_t port)
{
    for (int i = 0; i < SERVICES; i++)
        if (!table[i].port) {
            strcpy(table[i].name, name);
            table[i].port = port;
            return 0;
        }
    return -1;
}

/* name_t as Tiger sends it: a fixed array of 128 characters */
static int get_name(const uint8_t *p, const uint8_t *end, char *out)
{
    if (end - p < 128) return -1;
    memcpy(out, p, 128);
    out[127] = 0;
    return 0;
}

/* Turns the request in buf into its reply. Returns the size to send, or 0. */
uint32_t nameserver_handle(void *buf, port_t original)
{
    struct hmsg *h = buf;
    uint8_t *m = buf, *end = m + h->size;
    uint32_t *w = buf, id = h->id, reply = h->remote, ret = 0;
    port_t give = 0;
    int disposition = COPY_SEND;
    char name[128];
    if (!reply) { mach_msg_destroy(buf); return 0; }

    if (id == NS_ORIGINAL) {
        give = original;
    } else if (id == 402 || id == 404) {                /* check_in, look_up */
        if (get_name(m + 32, end, name)) goto bad;
        int i = find(name);
        rc_log("bootstrap %s %s: %s\n", id == 404 ? "look up" : "check in", name,
               i < 0 ? "new name" : "registered");
        if (id == 404) {
            if (i < 0) ret = UNKNOWN_SERVICE; else give = table[i].port;
            static int shown;
            uint32_t type = 0;
            if (give && shown < 6 && ++shown) {
                int r = mach_port_type(mach_task_self_, give, &type);
                rc_log("watch: name server holds %x for %s, ret %x, type %x\n",
                       (unsigned)give, name, r, type);
            }
        } else if (i >= 0) {
            ret = SERVICE_ACTIVE;
        } else {                        /* new: the caller gets the receive side */
            port_t p, self = mach_task_self_;
            if (mach_port_allocate(self, RECEIVE_RIGHT, &p) ||
                mach_port_insert_right(self, p, p, MAKE_SEND) || insert(name, p))
                ret = NO_MEMORY;
            else { give = p; disposition = MOVE_RECEIVE; }
        }
    } else if (id == 403) {                             /* register */
        if (!(h->bits & COMPLEX) || get_name(m + 48, end, name)) goto bad;
        port_t p = w[7];
        int i = find(name);
        rc_log("bootstrap register %s: port %x%s\n", name, (unsigned)p,
               i < 0 ? "" : ", name already there");
        if (i >= 0) {
            if (p) { ret = SERVICE_ACTIVE; mach_port_deallocate(mach_task_self_, p); }
            else { mach_port_deallocate(mach_task_self_, table[i].port); table[i].port = 0; }
        } else if (p && insert(name, p)) ret = NO_MEMORY;
        uint32_t type = 0;
        if (p) {
            int r = mach_port_type(mach_task_self_, p, &type);
            rc_log("watch: name server received %x for %s, ret %x, type %x\n",
                   (unsigned)p, name, r, type);
        }
    } else if (id == 409) {                             /* subset */
        /* One flat name space: the subset is this server again. The port
         * that would end the subset's life is not watched, so drop it. */
        if (!(h->bits & COMPLEX)) goto bad;
        if (w[7]) mach_port_deallocate(mach_task_self_, w[7]);
        give = h->local;                /* the port the request came in on */
        disposition = MAKE_SEND;
    } else {
        goto bad;
    }

    h->remote = reply;
    h->local = 0;
    h->reserved = 0;
    h->id = id + 100;
    if (give && !ret) {
        h->bits = COMPLEX | MOVE_SEND_ONCE;
        h->size = 40;
        w[6] = 1;
        w[7] = give;
        w[8] = 0;
        w[9] = (uint32_t)disposition << 16;
    } else {
        h->bits = MOVE_SEND_ONCE;
        h->size = 36;
        memset(m + 24, 0, 8);                           /* NDR: big-endian */
        put32(m + 32, ret);
    }
    return h->size;
bad:
    h->remote = reply;
    h->local = h->reserved = 0;
    h->id = id + 100;
    h->bits = MOVE_SEND_ONCE;
    h->size = 36;
    memset(m + 24, 0, 8);
    put32(m + 32, (uint32_t)-303);                      /* MIG_BAD_ID */
    return h->size;
}
