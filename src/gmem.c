#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "gmem.h"
#include "syscall.h"

#define CHUNK (1u << 20)
static uint32_t table[4096];
static uint8_t present[4096];
static uint32_t window;                     /* host address of the window */

void gmem_publish(void)
{
    char path[64];
    if (!window) return;
    snprintf(path, sizeof path, "/tmp/rc-window.%d", (int)getpid());
    unlink(path);
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) { rc_log("share: cannot create %s, errno %d\n", path, errno); return; }
    /* the reader may be another user: WindowServer gives up root */
    fchmod(fd, 0644);
    if (write(fd, &window, sizeof window) != sizeof window) unlink(path);
    close(fd);
}

uint32_t gmem_window_of(int pid)
{
    char path[64];
    uint32_t at = 0;
    snprintf(path, sizeof path, "/tmp/rc-window.%d", pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) { rc_log("share: cannot open %s, errno %d\n", path, errno); return 0; }
    if (read(fd, &at, sizeof at) != sizeof at) at = 0;
    close(fd);
    return at;
}

int gmem_init(ppc_cpu *c, uint8_t *low, uint32_t low_size)
{
    /* unbacked chunks point into a PROT_NONE block, so stray accesses fault */
    uint8_t *guard = mmap(NULL, 2 * CHUNK, PROT_NONE, MAP_PRIVATE|MAP_ANON, -1, 0);
    if (guard == MAP_FAILED) return -1;
    for (uint32_t m = 0; m < 4096; m++) {
        present[m] = m < low_size / CHUNK;
        table[m] = present[m] ? (uint32_t)(uintptr_t)low
                              : (uint32_t)(uintptr_t)guard - (m << 20);
    }
    c->map = table;
    c->present = present;
    /* without the window, only sharing between processes is lost */
    uint8_t *host = mmap(NULL, WINDOW_SIZE, PROT_NONE, MAP_PRIVATE|MAP_ANON, -1, 0);
    if (host != MAP_FAILED) {
        window = (uint32_t)(uintptr_t)host;
        for (uint32_t m = WINDOW_BASE >> 20; m < (WINDOW_BASE + WINDOW_SIZE) >> 20; m++) {
            table[m] = window - WINDOW_BASE;
            present[m] = 1;
        }
        gmem_publish();
    } else {
        rc_log("share: no room for the window, errno %d\n", errno);
    }
    return 0;
}

int gmem_map(ppc_cpu *c, uint32_t addr, uint32_t len)
{
    if (!len) return 0;
    uint32_t last = addr + len - 1;
    if (last < addr) return -1;
    for (uint32_t m = addr >> 20; m <= last >> 20; m++) {
        if (c->present[m]) continue;
        uint32_t end = m + 1;           /* one host block per unbacked run */
        while (end <= last >> 20 && !c->present[end]) end++;
        uint8_t *host = mmap(NULL, (size_t)(end - m) * CHUNK, PROT_READ|PROT_WRITE,
                             MAP_PRIVATE|MAP_ANON, -1, 0);
        if (host == MAP_FAILED) return -1;
        for (uint32_t k = m; k < end; k++) {
            c->map[k] = (uint32_t)(uintptr_t)host - (m << 20);
            c->present[k] = 1;
        }
        m = end - 1;
    }
    return 0;
}

#define SHARE_LO 0x600u             /* guest 0x60000000: clear of images */
#define SHARE_HI (WINDOW_BASE >> 20)

int gmem_share(ppc_cpu *c, int fd, off_t pos, uint32_t len, int prot, uint32_t *addr)
{
    if (len > 64 * CHUNK) return ENOMEM;
    uint32_t n = (len + CHUNK - 1) / CHUNK, run = 0, m;
    for (m = SHARE_LO; m < SHARE_HI && run < n; m++)
        run = c->present[m] ? 0 : run + 1;
    if (run < n) return ENOMEM;
    m -= n;
    /* reserve whole chunks, then put the file over the start of them */
    uint8_t *host = mmap(NULL, (size_t)n * CHUNK, PROT_NONE, MAP_PRIVATE|MAP_ANON, -1, 0);
    if (host == MAP_FAILED) return ENOMEM;
    if (mmap(host, len, prot, MAP_SHARED|MAP_FIXED, fd, pos) == MAP_FAILED) return errno;
    for (uint32_t k = m; k < m + n; k++) {
        c->map[k] = (uint32_t)(uintptr_t)host - (m << 20);
        c->present[k] = 1;
    }
    *addr = m << 20;
    return 0;
}
