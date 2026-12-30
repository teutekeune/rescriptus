#ifndef SCREEN_H
#define SCREEN_H
#include <stdint.h>
/* Start copying a big-endian xRGB buffer to the panel (iOS, with RC_SCREEN). */
void screen_show(const uint8_t *guest, int width, int height);
#endif
