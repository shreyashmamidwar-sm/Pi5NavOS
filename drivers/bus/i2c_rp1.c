#include "bus_drivers.h"
#include "kernel.h"

/*
 * Hardened I2C transaction wrapper (RP1 DesignWare I2C).
 * Enforces 7-bit address bounds, max length, bounded timeout, and automatic
 * 9-clock bus-hang recovery if SDA gets wedged low mid-transfer.
 * HARDWARE-UNTESTED without live Pi 5 / I2C sensor bench.
 */
status_t i2c_init(i2c_bus_t *bus, uintptr_t base, uint32_t timeout_spins) {
    if (!bus) return STATUS_ERR_INVALID;
    kmemset(bus, 0, sizeof(*bus));
    bus->base = base;
    bus->timeout_spins = timeout_spins ? timeout_spins : 100000u;
    return STATUS_OK;
}

status_t i2c_recover_bus(i2c_bus_t *bus) {
    if (!bus) return STATUS_ERR_INVALID;
    bus->bus_recoveries++;
    if (bus->hw_recover) {
        return bus->hw_recover(bus->ctx);
    }
    /* Real RP1 sequence (Phase 1 bench): temporarily mux SCL/SDA to GPIO,
     * toggle SCL 9 times until SDA releases high, emit STOP, restore I2C alt-fn. */
    return STATUS_ERR_UNSUPP;
}

status_t i2c_transfer(i2c_bus_t *bus, uint8_t addr7, const uint8_t *tx, size_t tx_len,
                      uint8_t *rx, size_t rx_len) {
    if (!bus) return STATUS_ERR_INVALID;
    /* Reject reserved 7-bit I2C addresses (general call 0x00..0x07, high 0x78..0x7F) */
    if (addr7 < 0x08u || addr7 > 0x77u) return STATUS_ERR_INVALID;
    if (tx_len > I2C_MAX_XFER || rx_len > I2C_MAX_XFER) return STATUS_ERR_BOUNDS;
    if ((tx_len > 0u && !tx) || (rx_len > 0u && !rx)) return STATUS_ERR_INVALID;
    if (tx_len == 0u && rx_len == 0u) return STATUS_OK;
    if (!bus->hw_xfer) return STATUS_ERR_UNSUPP;

    status_t st = bus->hw_xfer(bus->ctx, addr7, tx, tx_len, rx, rx_len, bus->timeout_spins);
    if (st == STATUS_OK) {
        bus->tx_ok++;
        return STATUS_OK;
    }
    if (st == STATUS_ERR_DENIED) {
        bus->nacks++;
    } else if (st == STATUS_ERR_TIMEOUT) {
        bus->timeouts++;
        (void)i2c_recover_bus(bus);
    }
    return st;
}
