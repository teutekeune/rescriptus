#ifndef SCREEN_H
#define SCREEN_H
#include <stddef.h>
#include <stdint.h>
/* Native ARMv7 display bridge. The guest supplies a big-endian xRGB VRAM
 * mapping; on iOS, RC_SCREEN copies it into an IOSurface and presents it via
 * IOMobileFramebuffer. Non-iOS builds provide a no-op implementation. */
void screen_memory(const uint8_t *base, size_t size);   /* for dumps */
void screen_show(const uint8_t *guest, int width, int height);
#endif
