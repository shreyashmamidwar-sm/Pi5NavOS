#include "platform.h"
#include "kernel.h"
#include "fdt.h"
#include "rp1_io.h"
#include "nmea.h"
#include "usb_guard.h"
#include "radio_policy.h"
#include "boot_verify.h"
#include "lockdown.h"
#include "storage.h"
#include "map_engine.h"
#include "robot_nav.h"

extern uint8_t _kernel_end[];

static void heartbeat_task(void *arg) {
    UNUSED(arg);
    for (;;) {
        sched_yield();
        wfi();
    }
}

NORETURN void kmain(uintptr_t dtb_phys) {
    console_init();
    kputs("\n====================================================\n");
    kputs("  Pi5NavOS (Track A freestanding AArch64 kernel)\n");
    kprintf("  Target : %s\n", PLATFORM_NAME);
    kputs("  Phase 0: Hard Subsystems Register baseline\n");
    kputs("====================================================\n");

    fdt_info_t fdt;
    if (fdt_parse(dtb_phys, &fdt) == STATUS_OK && fdt.valid) {
        kprintf("[fdt] model='%s' mem=0x%lx (+%lu MiB) stdout='%s'\n",
                fdt.model[0] ? fdt.model : "(unset)",
                (unsigned long)fdt.mem_base,
                (unsigned long)(fdt.mem_size / (1024u * 1024u)),
                fdt.stdout_path[0] ? fdt.stdout_path : "(unset)");
    } else {
        kprintf("[fdt] no valid DTB @ 0x%lx (using compiled defaults)\n", (unsigned long)dtb_phys);
    }

    uintptr_t pmm_start = ALIGN_UP((uintptr_t)_kernel_end, PAGE_SIZE);
    size_t pmm_bytes = 64u * 1024u * 1024u;
    mm_init(pmm_start, pmm_bytes);
    kprintf("[mm] PMM ready @ 0x%lx (%lu MiB managed)\n",
            (unsigned long)pmm_start, (unsigned long)(pmm_bytes / (1024u * 1024u)));

    gic_init();
    timer_init(100u); /* 100 Hz tick */
    sched_init();
    (void)sched_create("heartbeat", heartbeat_task, NULL, 20u);

    /* Subsystem 1: USB disabled; RP1 sensor-bus template + hardened descriptor/NMEA guards */
#if defined(TARGET_RPI5)
    rp1_init(RP1_BAR1_DEFAULT);
    (void)rp1_configure_sensor_buses();
#endif
    kprintf("[sub1] usb_guard=%s nmea_parser=%s\n",
            usb_guard_self_test() == STATUS_OK ? "PASS" : "FAIL",
            nmea_self_test() == STATUS_OK ? "PASS" : "FAIL");

    /* Subsystem 2: WiFi/BT policy */
    radio_policy_init();

    /* Subsystem 4: Boot verify & lockdown audit */
    kprintf("[sub4] boot_verify=%s\n",
            boot_verify_self_test() == STATUS_OK ? "PASS" : "FAIL");
    lockdown_report_t rep;
    lockdown_audit(&rep);
    lockdown_print(&rep);

    /* Subsystem 5: Storage probe (non-destructive) + power-fail KV + offline map pack */
#if defined(TARGET_RPI5)
    (void)sdhci_bcm2712_init(BCM2712_SDIO1_BASE);
#endif
    kprintf("[sub5] pfkv_self_test=%s map_self_test=%s robot_nav=%s\n",
            pfkv_self_test() == STATUS_OK ? "PASS" : "FAIL",
            map_self_test() == STATUS_OK ? "PASS" : "FAIL",
            robot_nav_self_test() == STATUS_OK ? "PASS" : "FAIL");

    /* Enable IRQs after GIC + timer initialized */
    __asm__ volatile("msr daifclr, #2" : : : "memory");
    isb();

    shell_run();
}
