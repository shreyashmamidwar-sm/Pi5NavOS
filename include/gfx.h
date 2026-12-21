#pragma once
#include "types.h"

typedef struct {
    uint32_t *pixels;
    uint32_t  width;
    uint32_t  height;
    uint32_t  stride_px;
    bool      active;
} fb_surface_t;

typedef struct {
    uint32_t x, y, w, h;
} gfx_rect_t;

typedef struct {
    uint64_t fill_us;
    uint64_t blend_us;
    uint64_t line_us;
    uint64_t tile_us;
    uint64_t total_us;
    uint32_t width;
    uint32_t height;
    bool     used_neon;
} gfx_bench_result_t;

void fb_init_buffer(fb_surface_t *fb, uint32_t *buf, uint32_t w, uint32_t h, uint32_t stride_px);
void gfx_clear(fb_surface_t *fb, uint32_t argb);
void gfx_fill_rect(fb_surface_t *fb, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t argb);
void gfx_blend_rect(fb_surface_t *fb, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t argb);
void gfx_draw_line(fb_surface_t *fb, int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t argb);
void gfx_blit_tile(fb_surface_t *dst, const fb_surface_t *src, int32_t dx, int32_t dy);
void gfx_draw_text8x8(fb_surface_t *fb, int32_t x, int32_t y, const char *s, uint32_t fg);
void gfx_run_benchmark(fb_surface_t *fb, gfx_bench_result_t *out);

/* NEON SIMD fast paths (gfx/raster2d_neon.c) */
bool gfx_neon_available(void);
void gfx_neon_fill_u32(uint32_t *dst, uint32_t count, uint32_t val);
void gfx_neon_blend_row(uint32_t *dst, uint32_t count, uint32_t argb);
