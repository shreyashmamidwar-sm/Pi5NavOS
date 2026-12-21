#include "platform.h"
#include "kernel.h"

/*
 * Baseline identity-mapped L1 translation table (4 KiB granule, T0SZ=25 -> 39-bit VA,
 * 512 x 1 GiB block descriptors, IPS=40-bit PA covering RP1 at 0x1F_0000_0000).
 *
 * MAIR indices:
 *   0: 0x00 = Device-nGnRnE (MMIO)
 *   1: 0xFF = Normal Inner/Outer Write-Back Read/Write Allocate
 */
extern uint8_t _pgtables_start[];

#define PTE_BLOCK       (1UL << 0)
#define PTE_ATTR_IDX(i) (((uint64_t)(i)) << 2)
#define PTE_AP_RW_EL1   (0UL << 6)
#define PTE_SH_INNER    (3UL << 8)
#define PTE_AF          (1UL << 10)
#define PTE_PXN         (1UL << 53)
#define PTE_UXN         (1UL << 54)

#define DESC_NORMAL_WB(pa) \
    (((pa) & 0x0000FFFFC0000000UL) | PTE_BLOCK | PTE_ATTR_IDX(1) | PTE_AP_RW_EL1 | PTE_SH_INNER | PTE_AF)

#define DESC_DEVICE_NGNRNE(pa) \
    (((pa) & 0x0000FFFFC0000000UL) | PTE_BLOCK | PTE_ATTR_IDX(0) | PTE_AP_RW_EL1 | PTE_AF | PTE_PXN | PTE_UXN)

void mmu_init_identity(void) {
    uint64_t *l1 = (uint64_t *)(uintptr_t)_pgtables_start;
    for (size_t i = 0; i < 512u; i++) {
        l1[i] = 0UL;
    }

#if defined(TARGET_RPI5)
    /* 0x00_0000_0000 - 0x00_3FFF_FFFF: Primary RAM (1 GiB baseline) */
    l1[0]   = DESC_NORMAL_WB(0x0000000000UL);
    /* 0x10_0000_0000 - 0x10_3FFF_FFFF: BCM2712 sdio1 (0x10_00FFF000) */
    l1[64]  = DESC_DEVICE_NGNRNE(0x1000000000UL);
    /* 0x10_4000_0000 - 0x10_7FFF_FFFF: BCM2712 uart10 (0x10_7D00_1000) + GIC-400 (0x10_7FFF_8000) */
    l1[65]  = DESC_DEVICE_NGNRNE(0x1040000000UL);
    /* 0x1F_0000_0000 - 0x1F_3FFF_FFFF: RP1 BAR1 window (verify against FDT ranges) */
    l1[124] = DESC_DEVICE_NGNRNE(0x1F00000000UL);
#elif defined(TARGET_QEMU_VIRT)
    /* 0x0000_0000 - 0x3FFF_FFFF: GICv2 (0x0800_0000) + PL011 (0x0900_0000) */
    l1[0]   = DESC_DEVICE_NGNRNE(0x00000000UL);
    /* 0x4000_0000 - 0x7FFF_FFFF: RAM (1 GiB) */
    l1[1]   = DESC_NORMAL_WB(0x40000000UL);
#endif

    uint64_t mair = (0x00UL << 0) | (0xFFUL << 8);
    uint64_t tcr  = (25UL << 0)   /* T0SZ = 25 (39-bit VA) */
                  | (1UL  << 8)   /* IRGN0 = WB WA */
                  | (1UL  << 10)  /* ORGN0 = WB WA */
                  | (3UL  << 12)  /* SH0 = Inner Shareable */
                  | (0UL  << 14)  /* TG0 = 4 KiB */
                  | (1UL  << 23)  /* EPD1 = 1 (disable TTBR1) */
                  | (2UL  << 32); /* IPS = 40-bit PA (1 TiB) */

    __asm__ volatile("msr mair_el1, %0" : : "r"(mair));
    __asm__ volatile("msr tcr_el1, %0"  : : "r"(tcr));
    __asm__ volatile("msr ttbr0_el1, %0": : "r"((uintptr_t)l1));
    __asm__ volatile("dsb ishst" : : : "memory");
    __asm__ volatile("tlbi vmalle1" : : : "memory");
    __asm__ volatile("dsb ish" : : : "memory");
    isb();

    uint64_t sctlr;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    sctlr |= (1UL << 0)  /* M: MMU enable */
           | (1UL << 2)  /* C: D-cache enable */
           | (1UL << 12);/* I: I-cache enable */
    sctlr &= ~(1UL << 1);/* A: keep strict unaligned traps off for NEON/C safety */
    __asm__ volatile("msr sctlr_el1, %0" : : "r"(sctlr));
    isb();
}
