/* The few Mach RPCs (MIG messages over mach_msg) that process startup makes.
 * There are no ports: a request is answered in place, synchronously. */
#include <stdio.h>
#include <string.h>
#include "gmem.h"
#include "syscall.h"

#define MIG_BAD_ID (-303)
#define KERN_NO_SPACE 3

static void put32(uint8_t *p, uint32_t v)
{ p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

/* returns the trap's result: 0, or a mach_msg error */
uint32_t mach_message(ppc_cpu *c, uint32_t msg, uint32_t rcv_size)
{
    if (!guest_ok(c, msg, 24)) return 0x10000003;   /* MACH_SEND_INVALID_DEST */
    uint8_t *m = guest_ptr(c, msg);
    uint32_t local = be32(m + 12), id = be32(m + 20), size = 36, ret = 0;
    uint32_t arg[4] = {0}, out[4] = {0};
    for (int i = 0; i < 4; i++)                     /* body after NDR */
        if (guest_ok(c, msg + 32 + 4 * i, 4)) arg[i] = be32(m + 32 + 4 * i);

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
    case 3206:                                      /* mach_port_deallocate */
        break;
    case 205: case 206:                            /* host io master, clock port */
    case 3418: case 3419:                          /* semaphore create/destroy */
    case 3409:                                      /* task_get_special_port */
        if (rcv_size < 40 || !guest_ok(c, msg, 40)) return 0x10004004;
        put32(m, 0x80001200); put32(m + 4, 40); put32(m + 8, 0);
        put32(m + 12, local); put32(m + 16, 0); put32(m + 20, id + 100);
        put32(m + 24, 1); put32(m + 28, 0x503); put32(m + 32, 0);
        put32(m + 36, 0x00110000);                  /* MOVE_SEND port */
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
        fprintf(stderr, "unimplemented mach message %u\n", id);
        ret = (uint32_t)MIG_BAD_ID;
    }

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
