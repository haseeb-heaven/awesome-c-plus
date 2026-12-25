/* fb_rgba.h — 0x00RRGGBB framebuffer pixels -> RGBA8888 bytes for a canvas. */
#ifndef CP_FB_RGBA_H
#define CP_FB_RGBA_H
#include <stdint.h>

static inline void cp_flush_rgba(const uint32_t *px, int n, uint8_t *dst) {
    for (int i = 0; i < n; i++) {
        uint32_t c = px[i];
        dst[i * 4 + 0] = (uint8_t)((c >> 16) & 255);
        dst[i * 4 + 1] = (uint8_t)((c >> 8) & 255);
        dst[i * 4 + 2] = (uint8_t)(c & 255);
        dst[i * 4 + 3] = 255;
    }
}
#endif
