
/* Present the guest framebuffer on an iOS device using IOSurface.
 *
 * RC_SCREEN enables presentation.
 * The guest framebuffer contains big-endian xRGB pixels.
 * IOSurface is populated with BGRA bytes.
 */
#include <stdint.h>
#include <stdlib.h>
#include <fcntl.h>
#include "screen.h"
#include "syscall.h"

#ifdef __APPLE__
#include <pthread.h>
#include <unistd.h>

void *dlopen(const char *, int);
void *dlsym(void *, const char *);

typedef const void *CFRef;
typedef struct { float x, y, w, h; } Rect;
typedef struct { float w, h; } Size;

static struct {
    const uint8_t *guest;
    int w, h;

    void *fb;
    void *surface;

    int (*lock)(void *, uint32_t, uint32_t *);
    int (*unlock)(void *, uint32_t, uint32_t *);
    void *(*base)(void *);
    size_t (*stride)(void *);

    int (*begin)(void *, int *);
    int (*set)(void *, int, void *, Rect, Rect, int);
    int (*end)(void *);
} s;

static int setup(void)
{
#define F "/System/Library/"

    void *cf = dlopen(
        F "Frameworks/CoreFoundation.framework/CoreFoundation", 2);
    void *io = dlopen(
        F "PrivateFrameworks/IOSurface.framework/IOSurface", 2);
    void *mf = dlopen(
        F "PrivateFrameworks/IOMobileFramebuffer.framework/IOMobileFramebuffer",
        2);

    if (!cf || !io || !mf) {
        rc_log("screen: framework loading failed\n");
        return -1;
    }

    void *(*dict_new)(CFRef, long, const void *, const void *) =
        dlsym(cf, "CFDictionaryCreateMutable");

    CFRef (*number)(CFRef, long, const void *) =
        dlsym(cf, "CFNumberCreate");

    void (*dict_set)(void *, CFRef, CFRef) =
        dlsym(cf, "CFDictionarySetValue");

    void *(*surface_new)(CFRef) =
        dlsym(io, "IOSurfaceCreate");

    int (*display)(void **) =
        dlsym(mf, "IOMobileFramebufferGetMainDisplay");

    int (*display_size)(void *, Size *) =
        dlsym(mf, "IOMobileFramebufferGetDisplaySize");

    s.lock = dlsym(io, "IOSurfaceLock");
    s.unlock = dlsym(io, "IOSurfaceUnlock");
    s.base = dlsym(io, "IOSurfaceGetBaseAddress");
    s.stride = dlsym(io, "IOSurfaceGetBytesPerRow");

    s.begin = dlsym(mf, "IOMobileFramebufferSwapBegin");
    s.set = dlsym(mf, "IOMobileFramebufferSwapSetLayer");
    s.end = dlsym(mf, "IOMobileFramebufferSwapEnd");

    if (!dict_new || !number || !dict_set || !surface_new ||
        !display || !display_size ||
        !s.lock || !s.unlock || !s.base || !s.stride ||
        !s.begin || !s.set || !s.end) {
        rc_log("screen: required framework symbol missing\n");
        return -1;
    }

    if (display(&s.fb) || !s.fb) {
        rc_log("screen: GetMainDisplay failed\n");
        return -1;
    }

    Size panel = { 0, 0 };

    if (display_size(s.fb, &panel) ||
        panel.w <= 0 || panel.h <= 0) {
        rc_log("screen: GetDisplaySize failed\n");
        return -1;
    }

    if ((int)panel.w != s.w || (int)panel.h != s.h) {
        rc_log("screen: framebuffer %dx%d, panel %.0fx%.0f\n",
               s.w, s.h, panel.w, panel.h);
        return -1;
    }

    if (s.w <= 0 || s.h <= 0 ||
        s.w > 4096 || s.h > 4096) {
        rc_log("screen: invalid framebuffer dimensions\n");
        return -1;
    }

    void *dict = dict_new(
        0, 0,
        dlsym(cf, "kCFTypeDictionaryKeyCallBacks"),
        dlsym(cf, "kCFTypeDictionaryValueCallBacks"));

    if (!dict) {
        rc_log("screen: dictionary creation failed\n");
        return -1;
    }

    const struct {
        const char *key;
        int value;
    } props[] = {
        { "kIOSurfaceWidth", s.w },
        { "kIOSurfaceHeight", s.h },
        { "kIOSurfaceBytesPerElement", 4 },
        { "kIOSurfaceBytesPerRow", s.w * 4 },
        { "kIOSurfaceAllocSize", s.w * s.h * 4 },
        { "kIOSurfacePixelFormat", 0x42475241 }
    };

    for (unsigned i = 0; i < sizeof props / sizeof *props; i++) {
        CFRef *key = dlsym(io, props[i].key);

        if (!key || !*key) {
            rc_log("screen: missing IOSurface property %s\n",
                   props[i].key);
            return -1;
        }

        CFRef value = number(0, 3, &props[i].value);

        if (!value) {
            rc_log("screen: CFNumberCreate failed\n");
            return -1;
        }

        dict_set(dict, *key, value);
    }

    s.surface = surface_new(dict);

    if (!s.surface) {
        rc_log("screen: IOSurfaceCreate failed\n");
        return -1;
    }

    size_t stride = s.stride(s.surface);

    if (stride < (size_t)s.w * 4) {
        rc_log("screen: invalid IOSurface stride %u\n",
               (unsigned)stride);
        return -1;
    }

    rc_log("screen: native display ready, %dx%d, stride %u\n",
           s.w, s.h, (unsigned)stride);

    return 0;
}

static const uint8_t *memory;
static size_t memory_size;

void screen_memory(const uint8_t *base, size_t size)
{
    memory = base;
    memory_size = size;
}

/* "touch /var/mobile/dumpmem" writes the guest's low memory out, once. */
static void dump_memory(void)
{
    if (!memory || unlink("/var/mobile/dumpmem"))
        return;
    int fd = open("/var/mobile/mem.raw", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    size_t done = 0;
    while (fd >= 0 && done < memory_size) {
        ssize_t n = write(fd, memory + done, memory_size - done);
        if (n <= 0)
            break;
        done += (size_t)n;
    }
    if (fd >= 0)
        close(fd);
    rc_log("screen: dumped %u of %u bytes, framebuffer at offset %x\n", (unsigned)done,
           (unsigned)memory_size, (unsigned)(s.guest - memory));
}

static void *present(void *arg)
{
    (void)arg;

    uint32_t last = 0;
    int have_last = 0;
    int error_reported = 0;

    for (;;) {
        usleep(50000);
        dump_memory();

        const uint32_t *g = (const uint32_t *)s.guest;

        if (!g)
            continue;

        /* Avoid copying a frame that has not changed. */
        uint32_t sum = 1;

        for (int i = 0; i < s.w * s.h; i++)
            sum = sum * 31 + g[i];

        if (have_last && sum == last)
            continue;

        last = sum;
        have_last = 1;

        if (s.lock(s.surface, 0, 0)) {
            if (!error_reported) {
                rc_log("screen: IOSurfaceLock failed\n");
                error_reported = 1;
            }
            continue;
        }

        uint8_t *out = s.base(s.surface);
        size_t stride = s.stride(s.surface);

        if (!out || stride < (size_t)s.w * 4) {
            s.unlock(s.surface, 0, 0);

            if (!error_reported) {
                rc_log("screen: invalid IOSurface memory\n");
                error_reported = 1;
            }
            continue;
        }

        int lit = 0;
        uint32_t first_pixel = 0;
        uint32_t first_index = 0xFFFFFFFFu;

        for (int y = 0; y < s.h; y++) {
            uint32_t *row = (uint32_t *)(out + y * stride);

            for (int x = 0; x < s.w; x++) {
                uint32_t pixel = __builtin_bswap32(
                    g[y * s.w + x]);

                if (pixel & 0x00FFFFFF) {
                    lit++;
                    if (first_index == 0xFFFFFFFFu) {
                        first_index = (uint32_t)(y * s.w + x);
                        first_pixel = g[y * s.w + x];
                    }
                }

                /* Big-endian xRGB -> BGRA in little-endian memory. */
                row[x] = pixel | 0xFF000000u;
            }
        }

        /* RC_DUMP=file: keep the latest guest frame, as it is in memory */
        const char *dump = getenv("RC_DUMP");
        if (dump) {
            int fd = open(dump, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd < 0 || write(fd, g, (size_t)s.w * s.h * 4) != s.w * s.h * 4)
                rc_log("screen: could not write %s\n", dump);
            if (fd >= 0)
                close(fd);
        }

        if (s.unlock(s.surface, 0, 0)) {
            if (!error_reported) {
                rc_log("screen: IOSurfaceUnlock failed\n");
                error_reported = 1;
            }
            continue;
        }

        int token = 0;
        Rect all = { 0, 0, s.w, s.h };

        int begin = s.begin(s.fb, &token);

        if (begin) {
            if (!error_reported) {
                rc_log("screen: SwapBegin failed: 0x%x\n", begin);
                error_reported = 1;
            }
            continue;
        }

        int set = s.set(s.fb, 0, s.surface, all, all, 0);
        int end = s.end(s.fb);

        if (set || end) {
            if (!error_reported) {
                rc_log("screen: SwapSetLayer 0x%x, SwapEnd 0x%x\n",
                       set, end);
                error_reported = 1;
            }
            continue;
        }

        error_reported = 0;

        if (first_index == 0xFFFFFFFFu)
            rc_log("screen: frame presented, 0/%d pixels not black; guest=%p\n",
                   s.w * s.h, s.guest);
        else
            rc_log("screen: frame presented, %d/%d pixels not black; first=%u raw=%08x guest=%p\n",
                   lit, s.w * s.h, first_index, first_pixel, s.guest);
    }

    return NULL;
}

void screen_show(const uint8_t *guest, int width, int height)
{
    static int started;

    if (started || !getenv("RC_SCREEN"))
        return;

    if (!guest || width <= 0 || height <= 0) {
        rc_log("screen: invalid guest framebuffer\n");
        return;
    }

    s.guest = guest;
    rc_log("screen: guest framebuffer pointer %p, %dx%d\n", guest, width, height);
    s.w = width;
    s.h = height;

    if (setup())
        return;

    pthread_t thread;

    if (pthread_create(&thread, NULL, present, NULL)) {
        rc_log("screen: pthread_create failed\n");
        return;
    }

    pthread_detach(thread);
    started = 1;

    rc_log("screen: showing the guest framebuffer\n");
}

#else

void screen_memory(const uint8_t *base, size_t size)
{
    (void)base;
    (void)size;
}

void screen_show(const uint8_t *guest, int width, int height)
{
    (void)guest;
    (void)width;
    (void)height;
}

#endif

