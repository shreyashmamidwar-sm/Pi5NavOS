#include "gfx.h"
#include "kernel.h"

/* Minimal 8x8 ASCII marker glyph (Phase 3 replaces with FreeType/HarfBuzz atlas) */
static const uint8_t g_glyph_box[8] = {
    0x7E, 0x81, 0xA5, 0x81, 0x99, 0x81, 0x7E, 0x00
};

static bool clip_rect(const fb_surface_t *fb, int32_t *x, int32_t *y, int32_t *w, int32_t *h) {
    if (!fb || !fb->active || !fb->pixels || *w <= 0 || *h <= 0) return false;
    int32_t x0 = *x, y0 = *y, x1 = *x + *w, y1 = *y + *h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int32_t)fb->width)  x1 = (int32_t)fb->width;
    if (y1 > (int32_t)fb->height) y1 = (int32_t)fb->height;
    if (x0 >= x1 || y0 >= y1) return false;
    *x = x0; *y = y0; *w = x1 - x0; *h = y1 - y0;
    return true;
}

void gfx_clear(fb_surface_t *fb, uint32_t argb) {
    if (!fb || !fb->active) return;
    for (uint32_t y = 0u; y < fb->height; y++) {
        gfx_neon_fill_u32(fb->pixels + (size_t)y * fb->stride_px, fb->width, argb);
    }
}

void gfx_fill_rect(fb_surface_t *fb, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t argb) {
    if (!clip_rect(fb, &x, &y, &w, &h)) return;
    for (int32_t row = 0; row < h; row++) {
        uint32_t *p = fb->pixels + (size_t)(y + row) * fb->stride_px + (uint32_t)x;
        gfx_neon_fill_u32(p, (uint32_t)w, argb);
    }
}

void gfx_blend_rect(fb_surface_t *fb, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t argb) {
    if (!clip_rect(fb, &x, &y, &w, &h)) return;
    for (int32_t row = 0; row < h; row++) {
        uint32_t *p = fb->pixels + (size_t)(y + row) * fb->stride_px + (uint32_t)x;
        gfx_neon_blend_row(p, (uint32_t)w, argb);
    }
}

void gfx_draw_line(fb_surface_t *fb, int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t argb) {
    if (!fb || !fb->active) return;
    int32_t dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    int32_t sx = (x0 < x1) ? 1 : -1;
    int32_t dy = (y1 > y0) ? (y0 - y1) : (y1 - y0);
    int32_t sy = (y0 < y1) ? 1 : -1;
    int32_t err = dx + dy;
    for (;;) {
        if (x0 >= 0 && y0 >= 0 && (uint32_t)x0 < fb->width && (uint32_t)y0 < fb->height) {
            fb->pixels[(size_t)y0 * fb->stride_px + (uint32_t)x0] = argb;
        }
        if (x0 == x1 && y0 == y1) break;
        int32_t e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void gfx_blit_tile(fb_surface_t *dst, const fb_surface_t *src, int32_t dx, int32_t dy) {
    if (!dst || !src || !dst->active || !src->active) return;
    int32_t x = dx, y = dy, w = (int32_t)src->width, h = (int32_t)src->height;
    int32_t sx0 = 0, sy0 = 0;
    if (x < 0) { sx0 = -x; w += x; x = 0; }
    if (y < 0) { sy0 = -y; h += y; y = 0; }
    if (x + w > (int32_t)dst->width)  w = (int32_t)dst->width - x;
    if (y + h > (int32_t)dst->height) h = (int32_t)dst->height - y;
    if (w <= 0 || h <= 0) return;
    for (int32_t row = 0; row < h; row++) {
        kmemmove(dst->pixels + (size_t)(y + row) * dst->stride_px + (uint32_t)x,
                 src->pixels + (size_t)(sy0 + row) * src->stride_px + (uint32_t)sx0,
                 (size_t)w * sizeof(uint32_t));
    }
}

void gfx_draw_text8x8(fb_surface_t *fb, int32_t x, int32_t y, const char *s, uint32_t fg) {
    if (!fb || !fb->active || !s) return;
    int32_t cx = x;
    while (*s) {
        for (int32_t ry = 0; ry < 8; ry++) {
            uint8_t bits = g_glyph_box[ry];
            for (int32_t rx = 0; rx < 8; rx++) {
                if ((bits & (uint8_t)(0x80u >> rx)) != 0u) {
                    int32_t px = cx + rx, py = y + ry;
                    if (px >= 0 && py >= 0 && (uint32_t)px < fb->width && (uint32_t)py < fb->height) {
                        fb->pixels[(size_t)py * fb->stride_px + (uint32_t)px] = fg;
                    }
                }
            }
        }
        cx += 9;
        s++;
    }
}

void gfx_run_benchmark(fb_surface_t *fb, gfx_bench_result_t *out) {
    if (!fb || !fb->active || !out) return;
    kmemset(out, 0, sizeof(*out));
    out->width = fb->width;
    out->height = fb->height;
    out->used_neon = gfx_neon_available();

    uint64_t t0 = timer_get_counter();
    gfx_clear(fb, 0xFF1A242Fu);
    uint64_t t1 = timer_get_counter();

    for (int i = 0; i < 64; i++) {
        gfx_blend_rect(fb, (i * 11) % (int32_t)fb->width, (i * 7) % (int32_t)fb->height,
                       120, 80, 0x802E86C1u);
    }
    uint64_t t2 = timer_get_counter();

    for (int i = 0; i < 256; i++) {
        gfx_draw_line(fb, 0, (i * 3) % (int32_t)fb->height,
                      (int32_t)fb->width - 1, ((i * 17) + 40) % (int32_t)fb->height,
                      0xFFD5DBDBu);
    }
    uint64_t t3 = timer_get_counter();

    gfx_blit_tile(fb, fb, 0, 0);
    uint64_t t4 = timer_get_counter();

    out->fill_us  = timer_ticks_to_us(t1 - t0);
    out->blend_us = timer_ticks_to_us(t2 - t1);
    out->line_us  = timer_ticks_to_us(t3 - t2);
    out->tile_us  = timer_ticks_to_us(t4 - t3);
    out->total_us = timer_ticks_to_us(t4 - t0);
}
