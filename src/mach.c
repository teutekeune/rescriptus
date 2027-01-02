/* The few Mach RPCs (MIG messages over mach_msg) that process startup makes.
 * There are no ports: a request is answered in place, synchronously. */
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include "gmem.h"
#include "syscall.h"
#include "ports.h"
#include "threads.h"
#include "hostmach.h"
#include "screen.h"

#define MIG_BAD_ID (-303)
#define KERN_NO_SPACE 3

/* Tiger-facing IOKit compatibility. These synthetic guest objects implement
 * the small IOKit/MIG surface WindowServer needs; they are not native iOS
 * service ports. The framebuffer mapping is handed to screen.c, whose ARMv7
 * bridge owns the real IOSurface/IOMobileFramebuffer objects. */
#define IO_ITERATOR 0xF3000000u     /* + slot */
#define IO_FRAMEBUFFER 0xF3000100u
#define IO_HIDSYSTEM 0xF3000101u
#define IO_DISPLAY 0xF3000102u      /* the monitor, the framebuffer's child */
#define IO_NO_DEVICE 0xE00002C0u
#define IO_ITERATORS 64
static struct { uint32_t object; int left; } iterators[IO_ITERATORS];
static unsigned next_iterator;

#define IO_CONNECT 0xF3000200u      /* + which object was opened */
#define IO_ROOT 0xF3000300u
#define IO_NOTIFICATION 0xF3000400u
#define IO_UNSUPPORTED 0xE00002C7u
#define PSET_NAME 0xF5000000u       /* the default processor set */
#define PSET_CONTROL 0xF5000001u
#define IO_NOT_FOUND 0xE00002F0u
#define IO_SHMEM (64u << 10)        /* what most map_memory requests get */

uint32_t screen_at;                 /* guest address of the screen, once mapped */

/* mach_make_memory_entry: a name for a piece of memory. Nothing can alias
 * guest memory, so every mapping of an entry is at the same address, which is
 * enough inside one process. */
#define ENTRY_PORT 0xF4000000u      /* + slot */
#define MAP_MEM_NAMED_CREATE 0x20000u
#define ENTRIES 64
static struct { uint32_t addr, size; port_t host; } entries[ENTRIES];
static unsigned nentries;

/* the screen that is offered to the guest: the iPad mini's, 32-bit xRGB */
#define FB_WIDTH  768
#define FB_HEIGHT 1024
#define FB_BYTES  (FB_WIDTH * FB_HEIGHT * 4u)

/* IOPixelInformation, as Tiger's IOFBGetPixelInformation expects it */
static void pixel_information(uint8_t *p)
{
    memset(p, 0, 172);
    put32(p, FB_WIDTH * 4);                     /* bytes per row */
    put32(p + 8, 32);                           /* bits per pixel */
    put32(p + 12, 2);                           /* direct RGB */
    put32(p + 16, 3);                           /* components */
    put32(p + 20, 8);                           /* bits each */
    put32(p + 24, 0x00FF0000);
    put32(p + 28, 0x0000FF00);
    put32(p + 32, 0x000000FF);
    memcpy(p + 88, "--------RRRRRRRRGGGGGGGGBBBBBBBB", 32);
    put32(p + 156, FB_WIDTH);
    put32(p + 160, FB_HEIGHT);
}

/* io_connect_method_*: answer success. Outputs are zero except where filled in
 * below; the log says which selectors are used. */
static uint32_t connect_method(ppc_cpu *c, uint32_t msg, uint32_t rcv_size)
{
    if (!guest_ok(c, msg, 40)) return 0x10000003;
    uint8_t *m = guest_ptr(c, msg);
    uint32_t local = be32(m + 12), id = be32(m + 20), to = be32(m + 8);
    uint32_t selector = be32(m + 32), in = be32(m + 36), at = 40;
    /* the output count follows the input: words, or bytes padded to words */
    if (in > 4096) return 0x10000003;
    at += id == 2825 ? (in + 3) & ~3u : 4 * in;
    if (id == 2824) {                   /* scalars then a structure: no outputs */
        rc_log("IOKit method %u on %x: selector %u, %u scalars in\n", id, to, selector, in);
        at = 0;
    }
    uint32_t out = 0, size = 36;
    if (at) {
        if (!guest_ok(c, msg + at, 4) || (out = be32(m + at)) > 4096) return 0x10000003;
        rc_log("IOKit method %u on %x: selector %u, %u in, %u out\n", id, to, selector, in, out);
        size = 40 + (id == 2822 ? 4 * out : (out + 3) & ~3u);
    }
    if (rcv_size < size || !guest_ok(c, msg, size)) return 0x10004004;
    memset(m, 0, size);
    put32(m, 0x1200); put32(m + 4, size); put32(m + 12, local); put32(m + 20, id + 100);
    if (size > 36) put32(m + 36, out);
    if (to == IO_CONNECT) {                     /* the framebuffer */
        if (id == 2822 && selector == 2 && out == 2) put32(m + 40, 1);  /* mode 1, depth 0 */
        if (id == 2823 && selector == 1 && out == 172) pixel_information(m + 40);
        /* selector 8, the aperture's offset into VRAM, is right as zero */
    }
    return 0;
}

/* a reply that carries one port */
static uint32_t reply_port(ppc_cpu *c, uint32_t msg, uint32_t rcv_size, uint32_t name)
{
    if (rcv_size < 40 || !guest_ok(c, msg, 40)) return 0x10004004;
    uint8_t *m = guest_ptr(c, msg);
    uint32_t local = be32(m + 12), id = be32(m + 20);
    put32(m, 0x80001200); put32(m + 4, 40); put32(m + 8, 0);
    put32(m + 12, local); put32(m + 16, 0); put32(m + 20, id + 100);
    put32(m + 24, 1); put32(m + 28, name); put32(m + 32, 0);
    put32(m + 36, 0x1100);                      /* MOVE_SEND */
    return 0;
}

/* the kernel's entry for one of ours, made on first use; a kern_return_t */
static int back_entry(ppc_cpu *c, uint32_t i)
{
    uint32_t whole = (entries[i].size + 4095) & ~4095u;
    if (!entries[i].addr && darwin_vm_allocate(c, &entries[i].addr, whole, 0))
        return KERN_NO_SPACE;
    if (!guest_ok(c, entries[i].addr, whole)) return 1;
    if (entries[i].host) return 0;
    uint64_t size = whole;
    int ret = mach_make_memory_entry_64(mach_task_self_, &size,
                  (uintptr_t)guest_ptr(c, entries[i].addr), 3, &entries[i].host, 0);
    rc_log("share: entry for %u bytes at %x -> %x, %u bytes\n", whole,
           entries[i].addr, ret, (unsigned)size);
    if (ret || size < whole) { entries[i].host = 0; return ret ? ret : 4; }
    return 0;
}

/* a message is about to carry "name": the real port if it is an entry, else 0 */
uint32_t mach_entry_port(ppc_cpu *c, uint32_t name)
{
    uint32_t i = name - ENTRY_PORT;
    return i < nentries && !back_entry(c, i) ? entries[i].host : 0;
}

/* Where entries from other processes are mapped, so that vm_deallocate can
 * take the shared pages out before the addresses are used again. */
#define RECEIVED 128
static struct { uint32_t at, len; } received[RECEIVED];

static int map_received(ppc_cpu *c, port_t object, uint64_t offset, uint32_t len,
                        int fixed, uint32_t *at)
{
    unsigned k = 0;
    while (k < RECEIVED && received[k].len) k++;
    len = (len + 4095) & ~4095u;
    if (!len || k == RECEIVED) return KERN_NO_SPACE;
    if (darwin_vm_allocate(c, at, len, fixed)) return KERN_NO_SPACE;
    /* the host pages must be in one piece */
    for (uint32_t m = *at >> 20; m <= (*at + len - 1) >> 20; m++)
        if (c->map[m] != c->map[*at >> 20]) return KERN_NO_SPACE;
    uintptr_t host = (uintptr_t)guest_ptr(c, *at);
    /* VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE; shared */
    int ret = vm_map(mach_task_self_, &host, len, 0, 0x4000, object, offset, 0, 3, 3, 0);
    rc_log("share: received entry %x, %u bytes at %x -> %x\n", object, len, *at, ret);
    if (ret) { darwin_vm_free(c, *at, len); return ret; }
    received[k].at = *at;
    received[k].len = len;
    return 0;
}

static void drop_received(ppc_cpu *c, uint32_t at, uint32_t len)
{
    for (unsigned k = 0; k < RECEIVED; k++) {
        if (!received[k].len || received[k].at < at ||
            received[k].at + received[k].len > at + len) continue;
        mmap(guest_ptr(c, received[k].at), received[k].len, PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0);
        received[k].len = 0;
    }
}

/* vm_map of one of our entries into another guest process: share the pages
 * behind it with that process's window. Returns a kern_return_t. */
static int map_into(ppc_cpu *c, int pid, port_t task, uint32_t i, uint64_t offset,
                    uint32_t len, uint32_t *at)
{
    static struct { int pid; uint32_t used; } clients[16];
    static unsigned next_client;
    uint32_t whole = (entries[i].size + 4095) & ~4095u;
    len = (len + 4095) & ~4095u;
    if (!len || (offset & 4095) || offset > whole || len > whole - offset) return 4;
    int made = back_entry(c, i);
    if (made) return made;
    uint32_t base = gmem_window_of(pid), k = 0;
    if (!base) { rc_log("share: pid %d has no window\n", pid); return 4; }
    while (k < 16 && clients[k].pid != pid) k++;
    if (k == 16) {
        k = next_client++ % 16;
        clients[k].pid = pid;
        clients[k].used = 0;
    }
    if (len > WINDOW_SIZE - clients[k].used) return KERN_NO_SPACE;
    uintptr_t host = base + clients[k].used;
    /* VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE, over the reservation; shared */
    int ret = vm_map(task, &host, len, 0, 0x4000, entries[i].host, offset, 0, 3, 3, 0);
    rc_log("share: map %u bytes into pid %d at %x -> %x\n", len, pid, (unsigned)host, ret);
    if (ret) return ret;
    *at = WINDOW_BASE + clients[k].used;
    clients[k].used += len;
    return 0;
}

/* returns the trap's result: 0, or a mach_msg error */
uint32_t mach_message(ppc_cpu *c, uint32_t msg, uint32_t rcv_size)
{
    if (!guest_ok(c, msg, 24)) return 0x10000003;   /* MACH_SEND_INVALID_DEST */
    uint8_t *m = guest_ptr(c, msg);
    uint32_t local = be32(m + 12), id = be32(m + 20), size = 36, ret = 0;
    uint32_t arg[4] = {0}, out[12] = {0};
    for (int i = 0; i < 4; i++)                     /* body after NDR */
        if (guest_ok(c, msg + 32 + 4 * i, 4)) arg[i] = be32(m + 32 + 4 * i);

    if (ports_on) {                 /* port rights are real: ask the host kernel */
        port_t self = mach_task_self_, name = 0;
        int handled = 1;
        switch (id) {
        case 3204: ret = mach_port_allocate(self, arg[0], &name); out[0] = name;
            if (!ret) size = 40;
            break;
        case 3202: ret = mach_port_rename(self, arg[0], arg[1]); break;
        case 3205: ret = mach_port_destroy(self, arg[0]); break;
        case 3206:                                  /* synthetic names are ours */
            /* Fake IOKit objects are guest-side names, not host Mach ports.
             * Passing them to the host kernel returns KERN_INVALID_NAME. */
            ret = ((arg[0] & 0xFFFFFF00u) == THREAD_NAME ||
                   (arg[0] & 0xFFFF0000u) == 0xF3000000u)
                ? 0 : mach_port_deallocate(self, arg[0]);
            break;
        case 3208: ret = mach_port_mod_refs(self, arg[0], arg[1], arg[2]); break;
        case 3212: ret = mach_port_move_member(self, arg[0], arg[1]); break;
        case 3226: ret = mach_port_insert_member(self, arg[0], arg[1]); break;
        case 3227: ret = mach_port_extract_member(self, arg[0], arg[1]); break;
        case 3201:                                  /* mach_port_type */
            if ((arg[0] & 0xFFFFFF00u) != THREAD_NAME)
                ret = mach_port_type(self, arg[0], &out[0]);
            else if (threads_alive(arg[0]))
                out[0] = 0x10000;                   /* a send right */
            else
                ret = 15;                           /* KERN_INVALID_NAME */
            if (!ret) size = 40;
            break;
        case 3207:                                  /* mach_port_get_refs */
            ret = mach_port_get_refs(self, arg[0], arg[1], &out[0]);
            if (!ret) size = 40;
            break;
        case 3214:                  /* one descriptor, NDR, then the new name */
            if (!guest_ok(c, msg, 52)) { ret = 4; break; }
            ret = mach_port_insert_right(self, be32(m + 48), be32(m + 28),
                                         be32(m + 36) >> 8 & 0xFF);
            break;
        case 3213: case 3218: break;            /* notifications, limits: no */
        case 3217: {    /* mach_port_get_attributes(name, flavor, count) */
            int info[10] = {0};             /* the longest is receive status */
            uint32_t count = arg[2] < 10 ? arg[2] : 10;
            ret = mach_port_get_attributes(self, arg[0], arg[1], info, &count);
            rc_log("port attributes(%x, flavor %u) -> %x\n", arg[0], arg[1], ret);
            if (ret) break;
            if (count > 10) count = 10;
            out[0] = count;
            for (uint32_t i = 0; i < count; i++) out[1 + i] = info[i];
            size = 40 + 4 * count;
            break;
        }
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
        if (handled) {
            ports_watch_check("port op", id, arg[0], arg[1]);
            /* who made or dropped a right: 3204 allocate, 3205 destroy,
             * 3206 deallocate, 3208 mod_refs, 3212 move, 3214 insert, 3226 and
             * 3227 into and out of a set */
            if ((id >= 3204 && id <= 3214) || id == 3226 || id == 3227)
                rc_log("port op %u(%x, %x, %x) -> %x, new %x\n", id, arg[0], arg[1],
                       arg[2], ret, (unsigned)name);
            goto reply;
        }
    }

    int other = id >= 3800 && id < 3900 ? ports_other_task(be32(m + 8)) : 0;
    if (other) {
        ret = 4;
        if ((id == 3812 || id == 3826) && guest_ok(c, msg, id == 3826 ? 72 : 68)) {
            uint32_t i = be32(m + 28) - ENTRY_PORT, at = 0;
            uint64_t offset = be32(m + 64);
            if (id == 3826) offset = offset << 32 | be32(m + 68);
            if (i < nentries && (be32(m + 60) & 1))         /* anywhere only */
                ret = map_into(c, other, be32(m + 8), i, offset, be32(m + 52), &at);
            if (!ret) { out[0] = at; size = 40; }
        } else if (id == 3802) {
            ret = 0;                        /* the window is not reused */
        }
        if (ret) rc_log("share: vm message %u for pid %d -> %x\n", id, other, ret);
        goto reply;
    }

    switch (id) {
    case 2802: case 2803: {                 /* io_iterator_next, _reset */
        uint32_t i = be32(m + 8) - IO_ITERATOR;
        if (i >= IO_ITERATORS) { ret = 4; break; }
        if (id == 2803) { iterators[i].left = !!iterators[i].object; break; }
        if (!iterators[i].left) { ret = IO_NO_DEVICE; break; }
        iterators[i].left--;
        return reply_port(c, msg, rcv_size, iterators[i].object);
    }
    case 2801: {            /* io_object_conforms_to(class name) */
        uint32_t n = guest_ok(c, msg + 36, 4) ? be32(m + 36) : 0;
        if (!n || n > 128 || !guest_ok(c, msg + 40, n)) { ret = 4; break; }
        out[0] = be32(m + 8) == IO_DISPLAY && n >= 9 && !memcmp(m + 40, "IODisplay", 9);
        size = 40;
        break;
    }
    case 2833: {            /* io_registry_entry_create_iterator */
        /* IOKit calls a framebuffer online when it finds an IODisplay below it */
        unsigned i = next_iterator++ % IO_ITERATORS;
        iterators[i].object = be32(m + 8) == IO_FRAMEBUFFER ? IO_DISPLAY : 0;
        iterators[i].left = !!iterators[i].object;
        return reply_port(c, msg, rcv_size, IO_ITERATOR + i);
    }
    case 2815: {                            /* io_service_open */
        uint32_t object = be32(m + 8);
        uint32_t type = guest_ok(c, msg + 48, 4) ? be32(m + 48) : 0;
        uint32_t connection = IO_CONNECT + (object & 0xFF);
        rc_log("IOKit open %x, type %u -> connection %x\n", object, type, connection);
        return reply_port(c, msg, rcv_size, connection);
    }
    case 2817: {                            /* io_connect_get_service */
        uint32_t connection = be32(m + 8);
        uint32_t which = connection - IO_CONNECT;
        rc_log("IOKit get_service on %x (index %u)\n", connection, which);
        if (which > 1) { ret = 4; break; }
        return reply_port(c, msg, rcv_size, IO_FRAMEBUFFER + which);
    }
    case 2821:              /* io_connect_set_properties: accepted, result 0 */
        size = 40;
        break;
    case 2816: case 2818: case 2820: case 2853: /* close, notify port, add client, unmap */
        rc_log("IOKit call %u on %x\n", id, be32(m + 8));
        break;
    case 2819: {        /* io_connect_map_memory: port, NDR, type, at, size, options */
        if (!guest_ok(c, msg, 64)) { ret = 4; break; }
        uint32_t connection = be32(m + 8);
        uint32_t type = be32(m + 48);
        uint32_t requested_at = be32(m + 52);
        uint32_t requested_size = be32(m + 56);
        uint32_t options = be32(m + 60);
        uint32_t at = 0;

        /* kIOMapAnywhere is bit 0. Without it, atAddress is an input as well
         * as an output: WindowServer may have reserved this range already. */
        const uint32_t IO_MAP_ANYWHERE = 1u;
        int screen = connection == IO_CONNECT && (type == 110 || type == 0);
        uint32_t len = screen ? FB_BYTES : IO_SHMEM;

        rc_log("IOKit map request on %x: type %u, at %x, size %u, options %x\n",
               connection, type, requested_at, requested_size, options);

        if (screen && screen_at) {
            /* Repeated requests for this synthetic framebuffer return the
             * same guest mapping, rather than allocating a second buffer.
             * WindowServer may have deallocated the range just before asking,
             * so claim it again; this fails harmlessly if it is still ours. */
            at = screen_at;
            darwin_vm_allocate(c, &at, len, 1);
            if (!(options & IO_MAP_ANYWHERE) && requested_at && requested_at != at)
                rc_log("IOKit framebuffer: caller requested %x, existing map is %x\n",
                       requested_at, at);
        } else {
            /* The caller may pass an address it reserved and then released.
             * Use it only if the allocator can hand it to us: pages that are
             * not marked used get given out again and overwrite the screen. */
            int fixed = screen && requested_at && !(requested_at & 4095u) &&
                        !(options & IO_MAP_ANYWHERE) &&
                        guest_ok(c, requested_at, len);
            at = fixed ? requested_at : 0;
            if (!fixed || darwin_vm_allocate(c, &at, len, 1)) {
                at = 0;
                if (darwin_vm_allocate(c, &at, len, 0)) {
                    ret = KERN_NO_SPACE;
                    break;
                }
            }
        }

        rc_log("IOKit map memory type %u on %x: %u bytes at %x\n",
               type, connection, len, at);
        if (screen) {
            screen_at = at;
            screen_show(guest_ptr(c, at), FB_WIDTH, FB_HEIGHT);
        }
        out[0] = at;
        out[1] = len;
        size = 44;
        break;
    }
    case 2822: case 2823: case 2824: case 2825:
        return connect_method(c, msg, rcv_size);
    case 2827:                              /* io_registry_get_root_entry */
        return reply_port(c, msg, rcv_size, IO_ROOT);
    case 2805: case 2809: case 2812: {      /* a property or path by name */
        uint32_t n = guest_ok(c, msg + 36, 4) ? be32(m + 36) : 0;
        if (id == 2809) {                   /* io_registry_entry_from_path */
            if (!n || n > 512 || !guest_ok(c, msg + 40, n)) {
                ret = 4;
                break;
            }

            char path[513];
            memcpy(path, m + 40, n);
            path[n] = 0;

            /* Return the same synthetic service object used by matching
             * IOHIDSystem. Returning a successful port descriptor containing
             * name 0 makes the caller send later IOKit RPCs to port 0. */
            uint32_t object = 0;
            if (!strcmp(path, "IOService:/IOResources/IOHIDSystem"))
                object = IO_HIDSYSTEM;

            if (object) {
                rc_log("IOKit path on %x: %s -> %x\n", be32(m + 8), path, object);
                return reply_port(c, msg, rcv_size, object);
            }

            rc_log("IOKit path on %x: %s -> not found\n", be32(m + 8), path);
            ret = IO_NOT_FOUND;
            break;
        }
        if (n && n <= 512 && guest_ok(c, msg + 40, n))
            rc_log("IOKit property on %x: %.*s\n", be32(m + 8), (int)n,
                   (char *)m + 40);
        ret = IO_NOT_FOUND;
        break;
    }
    case 2804: {            /* io_service_get_matching_services(XML string) */
        uint32_t n = guest_ok(c, msg + 36, 4) ? be32(m + 36) : 0;
        if (!n || n > 512 || !guest_ok(c, msg + 40, n)) { ret = 4; break; }
        char want[513];
        memcpy(want, m + 40, n);
        want[n] = 0;
        rc_log("IOKit matching: %s\n", want);
        unsigned i = next_iterator++ % IO_ITERATORS;
        iterators[i].object = strstr(want, ">IOHIDSystem<") ? IO_HIDSYSTEM
                            : strstr(want, ">IOFramebuffer<") ? IO_FRAMEBUFFER : 0;
        iterators[i].left = !!iterators[i].object;
        return reply_port(c, msg, rcv_size, IO_ITERATOR + i);
    }
    case 200: {                     /* host_info: basic, scheduler, priority */
        static const uint32_t basic[12] =
            { 1, 1, 512u << 20, 18, 10, 0, 1, 1, 1, 1, 0, 512u << 20 };
        static const uint32_t prio[8] = { 80, 80, 64, 31, 0, 0, 0, 79 };
        static const uint32_t sched[2] = { 10, 10 };    /* timeout, quantum: ms */
        const uint32_t *info = arg[0] == 5 ? prio : arg[0] == 3 ? sched : basic;
        uint32_t max = arg[0] == 5 ? 8 : arg[0] == 3 ? 2 : 12, n = arg[1] > max ? max : arg[1];
        if (arg[0] != 1 && arg[0] != 3 && arg[0] != 5) { ret = 4; break; }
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
    case 3212:                  /* move_member: real only with RC_PORTS */
    case 3205:                                      /* mach_port_destroy */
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
    case 3405: {                    /* task_info(flavor, count): times are zero */
        if (ports_other_task(be32(m + 8))) { ret = 4; break; }
        /* TASK_EVENTS_INFO, TASK_THREAD_TIMES_INFO, TASK_BASIC_INFO */
        uint32_t n = arg[0] == 2 ? 8 : arg[0] == 3 ? 4 : arg[0] == 4 ? 8 : 0;
        if (!n || arg[1] < n) {
            rc_log("task_info flavor %u, count %u\n", arg[0], arg[1]);
            ret = 4;
            break;
        }
        out[0] = n;
        if (arg[0] == 4) {          /* suspend, virtual, resident, times, policy */
            out[2] = out[3] = darwin_vm_size();
            out[8] = 1;             /* POLICY_TIMESHARE */
        }
        size = 40 + 4 * n;
        break;
    }
    case 3800: {                    /* vm_region(address, flavor, count) */
        uint32_t at = arg[0], len;
        if (arg[1] != 10 || arg[2] < 8) {           /* VM_REGION_BASIC_INFO */
            rc_log("vm_region flavor %u, count %u\n", arg[1], arg[2]);
            ret = 4;
            break;
        }
        if (darwin_vm_region(&at, &len)) { ret = 1; break; }    /* INVALID_ADDRESS */
        if (rcv_size < 92 || !guest_ok(c, msg, 92)) return 0x10004004;
        put32(m, 0x80001200); put32(m + 4, 92); put32(m + 8, 0);
        put32(m + 12, local); put32(m + 16, 0); put32(m + 20, id + 100);
        put32(m + 24, 1); put32(m + 28, 0); put32(m + 32, 0);   /* no object name */
        put32(m + 36, 0x1100);
        memset(m + 40, 0, 52);                      /* NDR, results */
        put32(m + 48, at); put32(m + 52, len); put32(m + 56, 8);
        put32(m + 60, 7); put32(m + 64, 7);         /* protection, maximum */
        put32(m + 68, 1);                           /* VM_INHERIT_COPY */
        return 0;
    }
    case 3810:                      /* vm_msync(address, size, flags) */
        /* private file mappings are never written back; shared ones are real
         * host mappings, already coherent */
        if ((arg[2] & 3) == 3) ret = 4;             /* both async and sync */
        else if (arg[1] && !guest_ok(c, arg[0], arg[1])) ret = 1;
        break;
    case 3801: {                                    /* vm_allocate */
        uint32_t at = arg[0];
        if (darwin_vm_allocate(c, &at, arg[1], !(arg[2] & 1))) ret = KERN_NO_SPACE;
        else { out[0] = at; size = 40; }
        break;
    }
    case 3802:                                      /* vm_deallocate */
        drop_received(c, arg[0], arg[1]);
        darwin_vm_free(c, arg[0], arg[1]);
        break;
    case 3803:                                      /* vm_protect: not enforced */
    case 3804:                                      /* vm_inherit: nor this */
        break;
    case 3816: case 3825: { /* make_memory_entry(_64): parent, size, offset, perm */
        /* size and offset are 4 bytes each in the old form, 8 in the new */
        uint32_t w = id == 3825 ? 8 : 4, end = 52 + 2 * w;
        if (!guest_ok(c, msg, end) || rcv_size < 48 + w) { ret = 4; break; }
        uint32_t bytes = be32(m + 44 + w), offset = be32(m + 44 + 2 * w);
        uint32_t perm = be32(m + 48 + 2 * w);
        if (nentries == ENTRIES || (w == 8 && (be32(m + 48) || be32(m + 56)))) { ret = 4; break; }
        entries[nentries].size = bytes;
        entries[nentries].host = 0;
        entries[nentries].addr = perm & MAP_MEM_NAMED_CREATE ? 0 : offset;
        put32(m, 0x80001200); put32(m + 4, 48 + w); put32(m + 8, 0);
        put32(m + 12, local); put32(m + 16, 0); put32(m + 20, id + 100);
        put32(m + 24, 1); put32(m + 28, ENTRY_PORT + nentries++); put32(m + 32, 0);
        put32(m + 36, 0x1100);
        memset(m + 40, 0, 8); memset(m + 48, 0, w); put32(m + 44 + w, bytes);
        return 0;
    }
    case 3812: case 3826: {                         /* vm_map(_64) */
        /* the 64-bit form differs only after the flags, in the offset */
        if (!guest_ok(c, msg, 64)) { ret = 4; break; }
        uint32_t object = be32(m + 28), at = be32(m + 48), len = be32(m + 52);
        int fixed = !(be32(m + 60) & 1);
        if (ports_on && object && object < 0xF0000000u) {   /* another's entry */
            if (!guest_ok(c, msg, id == 3826 ? 72 : 68)) { ret = 4; break; }
            uint64_t offset = be32(m + 64);
            if (id == 3826) offset = offset << 32 | be32(m + 68);
            if ((ret = map_received(c, object, offset, len, fixed, &at))) break;
        } else if (object) {            /* an entry of our own */
            uint32_t i = object - ENTRY_PORT;
            if (i >= nentries || fixed || len > entries[i].size) { ret = 4; break; }
            if (!entries[i].addr &&
                darwin_vm_allocate(c, &entries[i].addr, entries[i].size, 0)) {
                ret = KERN_NO_SPACE;
                break;
            }
            at = entries[i].addr;
        } else if (darwin_vm_allocate(c, &at, len, fixed)) {
            ret = KERN_NO_SPACE;
            break;
        }
        out[0] = at; size = 40;
        break;
    }
    case 213:                                       /* processor_set_default */
        return reply_port(c, msg, rcv_size, PSET_NAME);
    case 420:                                       /* host_processor_set_priv */
        return reply_port(c, msg, rcv_size, PSET_CONTROL);
    case 3420: case 3617: case 3624:    /* scheduling policy: accepted, ignored */
        break;
    case 2806: case 2813: case 2814: {  /* registry iterators: nothing there */
        unsigned i = next_iterator++ % IO_ITERATORS;
        iterators[i].object = 0;
        iterators[i].left = 0;
        return reply_port(c, msg, rcv_size, IO_ITERATOR + i);
    }
    case 2811: case 2826:       /* all properties, path: not provided */
        ret = IO_UNSUPPORTED;
        break;
    case 2850:          /* add_interest_notification: registered, never sent */
        return reply_port(c, msg, rcv_size, IO_NOTIFICATION);
    case 3612: {    /* thread_info: times are zero, and it is always running */
        static const uint32_t basic[10] = { 0, 0, 0, 0, 0, 1, 1 };  /* policy, state */
        static const uint32_t share[5] = { 63, 31, 31, 0, 0 };      /* priorities */
        uint32_t n = arg[0] == 3 ? 10 : arg[0] == 10 ? 5 : 0;
        if (!n || arg[1] < n) { rc_log("thread_info flavor %u\n", arg[0]); ret = 4; break; }
        out[0] = n;
        memcpy(out + 1, arg[0] == 3 ? basic : share, 4 * n);
        size = 40 + 4 * n;
        break;
    }
    case 3808:                          /* vm_copy: source, size, destination */
        if (!arg[1]) break;
        if (!guest_ok(c, arg[0], arg[1]) || !guest_ok(c, arg[2], arg[1])) { ret = 1; break; }
        memmove(guest_ptr(c, arg[2]), guest_ptr(c, arg[0]), arg[1]);
        break;
    case 3830:      /* vm_purgable_control: nothing is ever purged */
        out[0] = 0;                                 /* VM_PURGABLE_NONVOLATILE */
        size = 40;
        break;
    default:
        rc_log("unimplemented mach message %u to %x\n", id, be32(m + 8));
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
