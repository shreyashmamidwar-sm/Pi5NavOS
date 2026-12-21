#include "gfx.h"
#include "kernel.h"

/*
 * Linear framebuffer surface abstraction (Subsystem 3 Track A).
 * Accepts firmware-provided simplefb buffer or RAM test surface for benchmarks.
 */
void fb_init_buffer(fb_surface_t *fb, uint32_t *buf, uint32_t w, uint32_t h, uint32_t stride_px) {
    if (!fb || !buf || w == 0u || h == 0u || stride_px < w) return;
    fb->pixels = buf;
    fb->width = w;
    fb->height = h;
    fb->stride_px = stride_px;
    fb->active = true;
}
