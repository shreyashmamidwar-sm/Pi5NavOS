#include "platform.h"
#include "kernel.h"

/*
 * Exception & IRQ dispatcher with bounded IRQ storm protection.
 * Prevents a stuck peripheral interrupt line from locking CPU 0 indefinitely.
 */
#define MAX_IRQS_PER_ENTRY 8u

static void dump_trap_frame(const trap_frame_t *tf) {
    kprintf("  ELR_EL1  = 0x%016lx  SPSR_EL1 = 0x%016lx\n", tf->elr, tf->spsr);
    kprintf("  ESR_EL1  = 0x%016lx  FAR_EL1  = 0x%016lx\n", tf->esr, tf->far);
    kprintf("  EC=0x%02x ISS=0x%07x  SP=0x%016lx\n",
            (uint32_t)((tf->esr >> 26) & 0x3Fu),
            (uint32_t)(tf->esr & 0x01FFFFFFu),
            tf->sp);
    for (int i = 0; i < 30; i += 2) {
        kprintf("  x%02d=0x%016lx  x%02d=0x%016lx\n", i, tf->x[i], i + 1, tf->x[i + 1]);
    }
    kprintf("  x30=0x%016lx\n", tf->x[30]);
}

void exc_handle_sync(trap_frame_t *tf, uint64_t slot) {
    kprintf("\n[EXCEPTION] Sync slot=%lu\n", slot);
    dump_trap_frame(tf);
    kpanic("Unhandled synchronous exception");
}

void exc_handle_irq(trap_frame_t *tf) {
    UNUSED(tf);
    for (uint32_t handled = 0u; handled < MAX_IRQS_PER_ENTRY; handled++) {
        uint32_t iar = gic_ack_irq();
        uint32_t intid = iar & 0x3FFu;
        if (intid >= 1020u) {
            if (handled == 0u) irq_stats_record_spurious();
            return;
        }
        if (intid == TIMER_PHYS_IRQ) {
            timer_handle_irq();
            gic_eoi_irq(iar);
            sched_tick();
            return;
        }
        /* Unhandled/unknown external IRQ: EOI cleanly and count storm guard */
        gic_eoi_irq(iar);
        if (handled + 1u == MAX_IRQS_PER_ENTRY) {
            irq_stats_record_storm_drop();
        }
    }
}

void exc_handle_fiq(trap_frame_t *tf) {
    kprintf("\n[EXCEPTION] Unexpected FIQ\n");
    dump_trap_frame(tf);
    kpanic("Unexpected FIQ");
}

void exc_handle_serror(trap_frame_t *tf) {
    kprintf("\n[EXCEPTION] SError (possible bad PCIe/RP1 or bus abort)\n");
    dump_trap_frame(tf);
    kpanic("Fatal SError");
}
