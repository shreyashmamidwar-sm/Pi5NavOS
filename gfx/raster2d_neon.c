#include "gfx.h"

/*
 * ARM64 NEON SIMD fast paths for software 2D map rasterizer (Subsystem 3 Track A).
 * Falls back cleanly to portable C when compiled without NEON.
 */
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>

bool gfx_neon_available(void) {
    return true;
}

void gfx_neon_fill_u32(uint32_t *dst, uint32_t count, uint32_t val) {
    uint32x4_t v = vdupq_n_u32(val);
    uint32_t i = 0u;
    for (; i + 4u <= count; i += 4u) {
        vst1q_u32(dst + i, v);
    }
    for (; i < count; i++) {
        dst[i] = val;
    }
}

void gfx_neon_blend_row(uint32_t *dst, uint32_t count, uint32_t argb) {
    uint32_t sa = (argb >> 24) & 0xFFu;
    if (sa == 0u) return;
    if (sa == 255u) {
        gfx_neon_fill_u32(dst, count, argb);
        return;
    }
    uint32_t inv_a = 255u - sa;
    uint16x8_t vsa  = vdupq_n_u16((uint16_t)sa);
    uint16x8_t vinva = vdupq_n_u16((uint16_t)inv_a);
    uint8x8_t src_px = vreinterpret_u8_u32(vdup_n_u32(argb));
    uint16x8_t src_wide = vmovl_u8(src_px); /* 2 pixels (BGRA/ARGB byte lanes) */
    uint16x8_t src_mul = vmulq_u16(src_wide, vsa);

    uint32_t i = 0u;
    for (; i + 2u <= count; i += 2u) {
        uint8x8_t d8 = vreinterpret_u8_u32(vld1_u32(dst + i));
        uint16x8_t d16 = vmovl_u8(d8);
        uint16x8_t out16 = vaddq_u16(src_mul, vmulq_u16(d16, vinva));
        /* Approximate divide by 255: (x + 128) >> 8 for fast preview blend */
        out16 = vshrq_n_u16(vaddq_u16(out16, vdupq_n_u16(128u)), 8);
        vst1_u32(dst + i, vreinterpret_u32_u8(vmovn_u16(out16)));
    }
    for (; i < count; i++) {
        uint32_t d = dst[i];
        uint32_t r = ((((argb >> 16) & 0xFFu) * sa + ((d >> 16) & 0xFFu) * inv_a + 128u) >> 8) & 0xFFu;
        uint32_t g = ((((argb >> 8)  & 0xFFu) * sa + ((d >> 8)  & 0xFFu) * inv_a + 128u) >> 8) & 0xFFu;
        uint32_t b = (((argb & 0xFFu) * sa + (d & 0xFFu) * inv_a + 128u) >> 8) & 0xFFu;
        dst[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
}

#else

bool gfx_neon_available(void) {
    return false;
}

void gfx_neon_fill_u32(uint32_t *dst, uint32_t count, uint32_t val) {
    for (uint32_t i = 0u; i < count; i++) {
        dst[i] = val;
    }
}

void gfx_neon_blend_row(uint32_t *dst, uint32_t count, uint32_t argb) {
    uint32_t sa = (argb >> 24) & 0xFFu;
    if (sa == 0u) return;
    if (sa == 255u) {
        gfx_neon_fill_u32(dst, count, argb);
        return;
    }
    uint32_t inv_a = 255u - sa;
    for (uint32_t i = 0u; i < count; i++) {
        uint32_t d = dst[i];
        uint32_t r = ((((argb >> 16) & 0xFFu) * sa + ((d >> 16) & 0xFFu) * inv_a + 128u) >> 8) & 0xFFu;
        uint32_t g = ((((argb >> 8)  & 0xFFu) * sa + ((d >> 8)  & 0xFFu) * inv_a + 128u) >> 8) & 0xFFu;
        uint32_t b = (((argb & 0xFFu) * sa + (d & 0xFFu) * inv_a + 128u) >> 8) & 0xFFu;
        dst[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
}

#endif
