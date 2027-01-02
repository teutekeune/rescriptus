/* Fills the screen with red, green, then blue, using IOMobileFramebuffer and
 * IOSurface. takeover.sh can provide an isolated takeover, but stopping
 * SpringBoard/backboardd is not required by this presentation path:
 *   ./fill [seconds per color]
 * Private frameworks are looked up at run time, so no SDK is needed. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

void *dlopen(const char *, int);
void *dlsym(void *, const char *);
unsigned int sleep(unsigned int);
int atoi(const char *);

typedef const void *CFRef;
typedef void *FB, *Surface;
typedef struct { float x, y; } Point;
typedef struct { float w, h; } Size;
typedef struct { Point origin; Size size; } Rect;

#define F "/System/Library/"
static void *need(void *lib, const char *name)
{
    void *p = lib ? dlsym(lib, name) : 0;
    if (!p) printf("missing %s\n", name);
    return p;
}
#define LOAD(lib, ret, name, ...) \
    ret (*name)(__VA_ARGS__) = need(lib, #name); if (!name) return 1

int main(int argc, char **argv)
{
    int hold = argc > 1 ? atoi(argv[1]) : 3;
    void *cf = dlopen(F "Frameworks/CoreFoundation.framework/CoreFoundation", 2);
    void *io = dlopen(F "PrivateFrameworks/IOSurface.framework/IOSurface", 2);
    void *mf = dlopen(F "PrivateFrameworks/IOMobileFramebuffer.framework/IOMobileFramebuffer", 2);

    LOAD(cf, void *, CFDictionaryCreateMutable, CFRef, long, const void *, const void *);
    LOAD(cf, CFRef, CFNumberCreate, CFRef, long, const void *);
    LOAD(cf, void, CFDictionarySetValue, void *, CFRef, CFRef);
    LOAD(io, Surface, IOSurfaceCreate, CFRef);
    LOAD(io, int, IOSurfaceLock, Surface, uint32_t, uint32_t *);
    LOAD(io, int, IOSurfaceUnlock, Surface, uint32_t, uint32_t *);
    LOAD(io, void *, IOSurfaceGetBaseAddress, Surface);
    LOAD(io, size_t, IOSurfaceGetBytesPerRow, Surface);
    LOAD(mf, int, IOMobileFramebufferGetMainDisplay, FB *);
    LOAD(mf, int, IOMobileFramebufferGetDisplaySize, FB, Size *);
    LOAD(mf, int, IOMobileFramebufferSwapBegin, FB, int *);
    LOAD(mf, int, IOMobileFramebufferSwapSetLayer, FB, int, Surface, Rect, Rect, int);
    LOAD(mf, int, IOMobileFramebufferSwapEnd, FB);

    FB fb = 0;
    Size size = {0, 0};
    int ret = IOMobileFramebufferGetMainDisplay(&fb);
    if (ret || !fb) { printf("GetMainDisplay: 0x%x\n", ret); return 1; }
    IOMobileFramebufferGetDisplaySize(fb, &size);
    int w = size.w, h = size.h;
    printf("display %d x %d\n", w, h);
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return 1;

    void *dict = CFDictionaryCreateMutable(0, 0,
        need(cf, "kCFTypeDictionaryKeyCallBacks"), need(cf, "kCFTypeDictionaryValueCallBacks"));
    const struct { const char *key; int value; } props[] = {
        {"kIOSurfaceWidth", w}, {"kIOSurfaceHeight", h},
        {"kIOSurfaceBytesPerElement", 4}, {"kIOSurfaceBytesPerRow", w * 4},
        {"kIOSurfaceAllocSize", w * h * 4}, {"kIOSurfacePixelFormat", 0x42475241 /* BGRA */},
    };
    for (unsigned i = 0; i < sizeof props / sizeof *props; i++) {
        CFRef *key = need(io, props[i].key);
        if (!key) return 1;
        CFDictionarySetValue(dict, *key, CFNumberCreate(0, 3 /* SInt32 */, &props[i].value));
    }
    Surface s = IOSurfaceCreate(dict);
    if (!s) { printf("IOSurfaceCreate failed\n"); return 1; }

    static const uint32_t colors[3] = { 0xFFFF0000, 0xFF00FF00, 0xFF0000FF };
    static const char *const names[3] = { "red", "green", "blue" };
    Rect all = { {0, 0}, {size.w, size.h} };
    for (int k = 0; k < 3; k++) {
        IOSurfaceLock(s, 0, 0);
        uint8_t *base = IOSurfaceGetBaseAddress(s);
        size_t stride = IOSurfaceGetBytesPerRow(s);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) ((uint32_t *)(base + y * stride))[x] = colors[k];
        IOSurfaceUnlock(s, 0, 0);
        int token = 0;
        int begin = IOMobileFramebufferSwapBegin(fb, &token);
        int set = IOMobileFramebufferSwapSetLayer(fb, 0, s, all, all, 0);
        int end = IOMobileFramebufferSwapEnd(fb);
        printf("%s: begin 0x%x, set 0x%x, end 0x%x\n", names[k], begin, set, end);
        fflush(stdout);
        sleep(hold);
    }
    return 0;
}
