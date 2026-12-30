/* Sparse guest address space, backed in 1 MiB chunks. */
#ifndef GMEM_H
#define GMEM_H
#include <sys/types.h>
#include "ppc.h"

/* Start with guest [0, low_size) at cpu->mem. 0 on success. */
int gmem_init(ppc_cpu *cpu, uint8_t *low, uint32_t low_size);
/* Back [addr, addr+len). Chunks already present are kept. 0 on success. */
int gmem_map(ppc_cpu *cpu, uint32_t addr, uint32_t len);
/* A real shared mapping of a host file, in chunks of its own. 0 or an errno. */
int gmem_share(ppc_cpu *cpu, int fd, off_t pos, uint32_t len, int prot, uint32_t *addr);
#endif
