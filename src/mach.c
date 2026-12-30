/* The few Mach RPCs (MIG messages over mach_msg) that process startup makes.
 * There are no ports: a request is answered in place, synchronously. */
#include <stdio.h>
#include <string.h>
#include "gmem.h"
#include "syscall.h"
#include "ports.h"
#include "threads.h"
#include "hostmach.h"

#define MIG_BAD_ID (-303)
#define KERN_NO_SPACE 3

/* returns the trap's result: 0, or a mach_msg error */
uint32_t mach_message(ppc_cpu *c, uint32_t msg, uint32_t rcv_size)
{
    if (!guest_ok(c, msg, 24)) return 0x10000003;   /* MACH_SEND_INVALID_DEST */
    uint8_t *m = guest_ptr(c, msg);
    uint32_t local = be32(m + 12), id = be32(m + 20), size = 36, ret = 0;
    uint32_t arg[4] = {0}, out[4] = {0};
    for (int i = 0; i < 4; i++)                     /* body after NDR */
        if (guest_ok(c, msg + 32 + 4 * i, 4)) arg[i] = be32(m + 32 + 4 * i);

    if (ports_on) {                 /* port rights are real: ask the host kernel */
        port_t self = mach_task_self_, name = 0;
        int handled = 1;
        switch (id) {
        case 3204: ret = mach_port_allocate(self, arg[0], &name); out[0] = name;
            if (!ret) size = 40;
            break;
        case 3205: ret = mach_port_destroy(self, arg[0]); break;
        case 3206: ret = mach_port_deallocate(self, arg[0]); break;
        case 3208: ret = mach_port_mod_refs(self, arg[0], arg[1], arg[2]); break;
        case 3212: ret = mach_port_move_member(self, arg[0], arg[1]); break;
        case 3214:                  /* one descriptor, NDR, then the new name */
            if (!guest_ok(c, msg, 52)) { ret = 4; break; }
            ret = mach_port_insert_right(self, be32(m + 48), be32(m + 28),
                                         be32(m + 36) >> 8 & 0xFF);
            break;
        case 3213: case 3218: break;            /* notifications, limits: no */
        case 3410:      /* task_set_special_port: descriptor, NDR, which */
            if (!guest_ok(c, msg, 52) || be32(m + 48) != BOOTSTRAP_PORT) { ret = 4; break; }
            ret = task_set_special_port(self, BOOTSTRAP_PORT, be32(m + 28));
            break;
        case 3409:
            if (arg[0] == BOOTSTRAP_PORT && !task_get_special_port(self, BOOTSTRAP_PORT, &name)) {
                if (rcv_size < 40 || !guest_ok(c, msg, 40)) return 0x10004004;
                put32(m, 0x80001200); put32(m + 4, 40); put32(m + 8, 0);
                put32(m + 12, local); put32(m + 16, 0); put32(m + 20, id + 100);
                put32(m + 24, 1); put32(m + 28, name); put32(m + 32, 0);
                put32(m + 36, MOVE_SEND << 8);
                return 0;
            }
            handled = 0;
            break;
        default: handled = 0;
        }
        if (handled) goto reply;
    }

    switch (id) {
    case 200: {                             /* host_info: basic, priority */
        static const uint32_t basic[12] =
            { 1, 1, 512u << 20, 18, 10, 0, 1, 1, 1, 1, 0, 512u << 20 };
        static const uint32_t prio[8] = { 80, 80, 64, 31, 0, 0, 0, 79 };
        const uint32_t *info = arg[0] == 5 ? prio : basic;
        uint32_t max = arg[0] == 5 ? 8 : 12, n = arg[1] > max ? max : arg[1];
        if (arg[0] != 1 && arg[0] != 5) { ret = 4; break; }
        uint32_t total = 40 + 4 * n;
        if (rcv_size < total || !guest_ok(c, msg, total)) return 0x10004004;
        put32(m, 0x1200); put32(m + 4, total); put32(m + 8, 0);
        put32(m + 12, local); put32(m + 16, 0); put32(m + 20, id + 100);
        memset(m + 24, 0, 8); put32(m + 32, 0); put32(m + 36, n);
        for (uint32_t i = 0; i < n; i++) put32(m + 40 + 4 * i, info[i]);
        return 0;
    }
    case 202:                                       /* host_page_size */
        out[0] = 4096;
        size = 40;
        break;
    case 3204: {                                    /* mach_port_allocate */
        static uint32_t port = 0x1003;
        out[0] = port += 0x100;
        size = 40;
        break;
    }
    case 3214:                                      /* mach_port_insert_right */
    case 404:                   /* bootstrap_look_up: BOOTSTRAP_UNKNOWN_SERVICE */
        ret = 1102;
        break;
    case 3404:          /* mach_ports_lookup, thread policy: not offered */
    case 3616:
        ret = (uint32_t)MIG_BAD_ID;
        break;
    case 3410:      /* task_set_special_port: without RC_PORTS, nothing to set */
    case 3206:                                      /* mach_port_deallocate */
        break;
    case 3411:                                      /* thread_create: suspended */
    case 3412: {                                    /* thread_create_running */
        uint32_t state[40] = {0}, name;
        if (id == 3412) {                           /* flavor, count, state */
            if (arg[0] != 1 || arg[1] != 40 || !guest_ok(c, msg, 200)) { ret = 4; break; }
            for (int i = 0; i < 40; i++) state[i] = be32(m + 40 + 4 * i);
        }
        if (!(name = threads_create(id == 3412 ? state : NULL, id == 3411))) {
            ret = 6;                                /* RESOURCE_SHORTAGE */
            break;
        }
        if (rcv_size < 40 || !guest_ok(c, msg, 40)) return 0x10004004;
        put32(m, 0x80001200); put32(m + 4, 40); put32(m + 8, 0);
        put32(m + 12, local); put32(m + 16, 0); put32(m + 20, id + 100);
        put32(m + 24, 1); put32(m + 28, name); put32(m + 32, 0);
        put32(m + 36, 0x1100);
        return 0;
    }
    case 3600:                                      /* thread_terminate */
        if (threads_terminate(be32(m + 8))) ret = 4;
        break;
    case 3604: {                                    /* thread_set_state */
        uint32_t state[40];
        if (arg[0] != 1 || arg[1] != 40 || !guest_ok(c, msg, 200)) { ret = 4; break; }
        for (int i = 0; i < 40; i++) state[i] = be32(m + 40 + 4 * i);
        if (threads_set_state(be32(m + 8), state)) ret = 4;
        break;
    }
    case 3606:                                      /* thread_resume */
        if (threads_resume(be32(m + 8))) ret = 4;
        break;
    case 3419:                                      /* semaphore_destroy */
        if (!guest_ok(c, msg, 40)) { ret = 4; break; }
        semaphore_free(be32(m + 28));               /* a port descriptor */
        break;
    case 3418:                                      /* semaphore_create */
        if (rcv_size < 40 || !guest_ok(c, msg, 40)) return 0x10004004;
        {
            uint32_t name = semaphore_new((int)arg[1]);
            put32(m, 0x80001200); put32(m + 4, 40); put32(m + 8, 0);
            put32(m + 12, local); put32(m + 16, 0); put32(m + 20, id + 100);
            put32(m + 24, 1); put32(m + 28, name); put32(m + 32, 0);
            put32(m + 36, 0x1100);
        }
        return 0;
    case 205: case 206:                            /* host io master, clock port */
    case 3409:                                      /* task_get_special_port */
        if (rcv_size < 40 || !guest_ok(c, msg, 40)) return 0x10004004;
        put32(m, 0x80001200); put32(m + 4, 40); put32(m + 8, 0);
        put32(m + 12, local); put32(m + 16, 0); put32(m + 20, id + 100);
        put32(m + 24, 1); put32(m + 28, ports_on ? FAKE_PORT : 0x503); put32(m + 32, 0);
        put32(m + 36, MOVE_SEND << 8);              /* disposition, type */
        return 0;
    case 3801: {                                    /* vm_allocate */
        uint32_t at = arg[0];
        if (darwin_vm_allocate(c, &at, arg[1], !(arg[2] & 1))) ret = KERN_NO_SPACE;
        else { out[0] = at; size = 40; }
        break;
    }
    case 3802:                                      /* vm_deallocate */
        darwin_vm_free(c, arg[0], arg[1]);
        break;
    case 3803:                                      /* vm_protect: not enforced */
        break;
    case 3812: {                                    /* vm_map, anonymous only */
        if (!guest_ok(c, msg, 64) || be32(m + 28)) { ret = 4; break; }
        uint32_t at = be32(m + 48);
        if (darwin_vm_allocate(c, &at, be32(m + 52), !(be32(m + 60) & 1)))
            ret = KERN_NO_SPACE;
        else { out[0] = at; size = 40; }
        break;
    }
    default:
        rc_log("unimplemented mach message %u\n", id);
        ret = (uint32_t)MIG_BAD_ID;
    }

reply:
    if (rcv_size < size || !guest_ok(c, msg, size)) return 0x10004004;
    put32(m, 0x1200);                               /* MOVE_SEND_ONCE */
    put32(m + 4, size);
    put32(m + 8, 0);
    put32(m + 12, local);
    put32(m + 16, 0);
    put32(m + 20, id + 100);
    memset(m + 24, 0, 8);                           /* NDR: big-endian */
    put32(m + 32, ret);
    for (uint32_t i = 0; 36 + 4 * i < size; i++) put32(m + 36 + 4 * i, out[i]);
    return 0;
}
