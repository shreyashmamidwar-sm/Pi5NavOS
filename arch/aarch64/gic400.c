#include "platform.h"
#include "kernel.h"

/*
 * ARM GIC-400 (GICv2) driver.
 * Verified for BCM2712 (Pi 5): GICD=0x10_7FFF_9000, GICC=0x10_7FFF_A000.
 * Source: raspberrypi/linux arch/arm64/boot/dts/broadcom/bcm2712.dtsi
 */
#define GICD_CTLR       (GICD_BASE + 0x000u)
#define GICD_TYPER      (GICD_BASE + 0x004u)
#define GICD_ISENABLER  (GICD_BASE + 0x100u)
#define GICD_ICENABLER  (GICD_BASE + 0x180u)
#define GICD_IPRIORITYR (GICD_BASE + 0x400u)
#define GICD_ITARGETSR  (GICD_BASE + 0x800u)
#define GICD_ICFGR      (GICD_BASE + 0xC00u)

#define GICC_CTLR       (GICC_BASE + 0x000u)
#define GICC_PMR        (GICC_BASE + 0x004u)
#define GICC_IAR        (GICC_BASE + 0x00Cu)
#define GICC_EOIR       (GICC_BASE + 0x010u)

void gic_init(void) {
    /* Disable distributor while configuring */
    mmio_write32(GICD_CTLR, 0u);

    uint32_t typer = mmio_read32(GICD_TYPER);
    uint32_t max_irqs = ((typer & 0x1Fu) + 1u) * 32u;
    if (max_irqs > 1020u) {
        max_irqs = 1020u;
    }

    /* Clear & lower-prioritize all interrupts */
    for (uint32_t i = 0; i < max_irqs; i += 32u) {
        mmio_write32(GICD_ICENABLER + (i / 8u), 0xFFFFFFFFu);
    }
    for (uint32_t i = 32u; i < max_irqs; i += 4u) {
        mmio_write32(GICD_IPRIORITYR + i, 0xA0A0A0A0u);
        mmio_write32(GICD_ITARGETSR + i, 0x01010101u); /* Route SPIs to CPU 0 */
    }
    /* Configure SPIs as level-triggered by default */
    for (uint32_t i = 32u; i < max_irqs; i += 16u) {
        mmio_write32(GICD_ICFGR + (i / 4u), 0u);
    }

    /* Enable Distributor (Group 0/non-secure) */
    mmio_write32(GICD_CTLR, 1u);

    /* Enable CPU interface, accept all priorities < 0xF0 */
    mmio_write32(GICC_PMR, 0xF0u);
    mmio_write32(GICC_CTLR, 1u);
    dsb_sy();
    isb();
}

void gic_enable_irq(uint32_t intid, uint8_t priority, uint8_t target_cpu_mask) {
    if (intid >= 1020u) {
        return;
    }
    /* Priority byte */
    uintptr_t prio_reg = GICD_IPRIORITYR + (intid & ~3u);
    uint32_t shift = (intid & 3u) * 8u;
    uint32_t v = mmio_read32(prio_reg);
    v = (v & ~(0xFFu << shift)) | ((uint32_t)priority << shift);
    mmio_write32(prio_reg, v);

    /* Target CPU mask applies only to SPIs (intid >= 32) */
    if (intid >= 32u) {
        uintptr_t tgt_reg = GICD_ITARGETSR + (intid & ~3u);
        uint32_t t = mmio_read32(tgt_reg);
        t = (t & ~(0xFFu << shift)) | ((uint32_t)target_cpu_mask << shift);
        mmio_write32(tgt_reg, t);
    }

    mmio_write32(GICD_ISENABLER + ((intid / 32u) * 4u), 1u << (intid & 31u));
    dsb_sy();
}

uint32_t gic_ack_irq(void) {
    return mmio_read32(GICC_IAR);
}

void gic_eoi_irq(uint32_t intid) {
    mmio_write32(GICC_EOIR, intid);
}
