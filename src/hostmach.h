/* The few host Mach calls ports.c and nameserver.c use, declared by hand (no
 * SDK). tests/machmock.c implements them for hosts without Mach. */
#ifndef HOSTMACH_H
#define HOSTMACH_H
#include <stdint.h>

typedef uint32_t port_t;
extern port_t mach_task_self_;
port_t mach_reply_port(void);
int mach_port_allocate(port_t, int, port_t *);
int mach_port_destroy(port_t, port_t);
int mach_port_rename(port_t, port_t, port_t);
int mach_port_type(port_t task, port_t name, uint32_t *type);
int mach_port_deallocate(port_t, port_t);
int mach_port_mod_refs(port_t, port_t, int, int);
int mach_port_move_member(port_t, port_t, port_t);
int mach_port_insert_member(port_t, port_t, port_t);
int mach_port_extract_member(port_t, port_t, port_t);
int mach_port_get_refs(port_t, port_t, int right, uint32_t *refs);
int mach_port_get_attributes(port_t, port_t, int, int *, uint32_t *);
int mach_port_insert_right(port_t, port_t, port_t, int);
int pid_for_task(port_t, int *);
int task_for_pid(port_t, int, port_t *);
port_t mk_timer_create(void);
int mk_timer_destroy(port_t);
int mk_timer_arm(port_t, uint64_t);
int mk_timer_cancel(port_t, uint64_t *);
int task_get_special_port(port_t, int, port_t *);
int task_set_special_port(port_t, int, port_t);
int mach_msg(void *, int, uint32_t, uint32_t, port_t, uint32_t, port_t);
void mach_msg_destroy(void *);
int vm_deallocate(port_t, uintptr_t, uintptr_t);
int mach_make_memory_entry_64(port_t, uint64_t *size, uint64_t offset, int prot,
                              port_t *entry, port_t parent);
int vm_map(port_t, uintptr_t *at, uintptr_t size, uintptr_t mask, int flags,
           port_t entry, uintptr_t offset, int copy, int prot, int max, int inherit);

/* message header: host byte order. Descriptors are three words each. */
struct hmsg { uint32_t bits, size, remote, local, reserved, id; };

#define BOOTSTRAP_PORT 4
#define RECEIVE_RIGHT 1
#define MOVE_RECEIVE 16
#define MOVE_SEND 17
#define MOVE_SEND_ONCE 18
#define COPY_SEND 19
#define MAKE_SEND 20
#define COMPLEX 0x80000000u
#define SEND 1
#define RCV 2
#define SEND_TIMEOUT 0x10
#define RCV_TIMEOUT 0x100
#define NS_ORIGINAL 0x52430001u     /* private: "what was the bootstrap port?" */
#endif
