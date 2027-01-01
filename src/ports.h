#ifndef PORTS_H
#define PORTS_H
#include "ppc.h"

/* Names the guest gets for things we emulate. Real port names are small. */
#define FAKE_THREAD 0xF0000203u
#define FAKE_TASK   0xF0000303u
#define FAKE_HOST   0xF0000403u
#define FAKE_PORT   0xF0000503u

extern int ports_on;                /* RC_PORTS: guest ports are host ports */
void ports_init(void);
void ports_watch_check(const char *after, uint32_t id, uint32_t a, uint32_t b);
uint32_t ports_msg(ppc_cpu *c, uint32_t msg, uint32_t option, uint32_t send_size,
                   uint32_t rcv_size, uint32_t rcv_name, uint32_t timeout);
void ports_before_native_exec(void);
/* mach.c: the real port behind a memory entry name, or 0 */
uint32_t mach_entry_port(ppc_cpu *c, uint32_t name);
int ports_other_task(uint32_t name);
uint32_t ports_timer_create(void);
uint32_t ports_timer_destroy(uint32_t name);
uint32_t ports_timer_arm(uint32_t name, uint64_t host_time);
uint32_t ports_timer_cancel(uint32_t name, uint64_t *host_time);
uint32_t ports_task_for_pid(uint32_t pid, uint32_t *task);
uint32_t ports_task_pid(uint32_t task, uint32_t *pid);
#endif
