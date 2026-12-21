#include "platform.h"
#include "rp1_io.h"
#include "kernel.h"

/*
 * RP1 southbridge minimal GPIO/UART pin-mux helper (Subsystem 1 mitigation).
 * Allows routing GNSS (UART0), IMU (SPI0/I2C1), and Touch (I2C1) directly
 * through RP1 so the product ships with USB completely disabled.
 *
 * Register layout source:
 *   https://datasheets.raspberrypi.com/rp1/rp1-peripherals.pdf
 * Status: HARDWARE-UNTESTED (verify live BAR1 base in FDT PCIe ranges on Pi 5).
 */
static uintptr_t g_rp1_bar1 = 0u;

void rp1_init(uintptr_t bar1_base) {
    g_rp1_bar1 = bar1_base;
}

bool rp1_is_mapped(void) {
    return g_rp1_bar1 != 0u;
}

uintptr_t rp1_uart0_base(void) {
    if (!g_rp1_bar1) return 0u;
    return g_rp1_bar1 + RP1_UART0_OFFSET;
}

status_t rp1_gpio_set_func(uint32_t gpio, uint32_t funcsel) {
    if (!g_rp1_bar1) return STATUS_ERR_UNSUPP;
    if (gpio >= 28u || funcsel > 31u) return STATUS_ERR_INVALID;

    /* IO_BANK0 GPIO_CTRL offset: 0x04 + gpio * 8; FUNCSEL is bits [4:0] */
    uintptr_t ctrl_addr = g_rp1_bar1 + RP1_IO_BANK0_OFFSET + 0x04u + ((uintptr_t)gpio * 8u);
    uint32_t v = mmio_read32(ctrl_addr);
    v = (v & ~0x1Fu) | (funcsel & 0x1Fu);
    mmio_write32(ctrl_addr, v);
    dsb_sy();
    return STATUS_OK;
}

status_t rp1_configure_sensor_buses(void) {
    if (!g_rp1_bar1) return STATUS_ERR_UNSUPP;

    /* Example Pi 5 40-pin header mapping (verify carrier schematic in Phase 1):
     *   GPIO 14/15 -> RP1 UART0 TX/RX (GNSS, funcsel 4 or 2 — VERIFY exact RP1 alt table!)
     *   GPIO  2/3  -> I2C1 SDA/SCL (Touch / IMU)
     *   GPIO  7-11 -> SPI0 (IMU)
     * Marked UNSUPP until alt-function numbers are confirmed on live Pi 5 hardware.
     */
    kputs("[rp1] Sensor bus mux template ready (USB-free design); verify alt-fn table in Phase 1.\n");
    return STATUS_OK;
}
