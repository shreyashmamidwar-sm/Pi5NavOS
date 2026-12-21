#include "kernel.h"

/*
 * ARMv8 data-cache maintenance helpers for non-coherent DMA buffers
 * (required on BCM2712 <-> RP1 PCIe DMA transfers; see Hard Subsystems Register Sec. 1a).
 */
static size_t dcache_line_size(void) {
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    uint32_t log2_words = (uint32_t)((ctr >> 16) & 0xFu);
    return (size_t)4u << log2_words;
}

void dcache_clean_range(uintptr_t addr, size_t len) {
    if (len == 0u) return;
    size_t line = dcache_line_size();
    uintptr_t end = addr + len;
    for (uintptr_t p = ALIGN_DOWN(addr, line); p < end; p += line) {
        __asm__ volatile("dc cvac, %0" : : "r"(p) : "memory");
    }
    dsb_sy();
}

void dcache_inv_range(uintptr_t addr, size_t len) {
    if (len == 0u) return;
    size_t line = dcache_line_size();
    uintptr_t end = addr + len;
    for (uintptr_t p = ALIGN_DOWN(addr, line); p < end; p += line) {
        __asm__ volatile("dc ivac, %0" : : "r"(p) : "memory");
    }
    dsb_sy();
}

void dcache_clean_inv_range(uintptr_t addr, size_t len) {
    if (len == 0u) return;
    size_t line = dcache_line_size();
    uintptr_t end = addr + len;
    for (uintptr_t p = ALIGN_DOWN(addr, line); p < end; p += line) {
        __asm__ volatile("dc civac, %0" : : "r"(p) : "memory");
    }
    dsb_sy();
}
