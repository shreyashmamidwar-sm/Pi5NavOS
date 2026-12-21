#include "bus_drivers.h"
#include "kernel.h"

/*
 * Hardened SPI transaction wrapper (RP1 ARM PL022 SSP).
 * Guarantees chip-select (CS) deassertion on EVERY error/timeout path so
 * a failed IMU or SPI-CAN transfer can never leave CS wedged low.
 * HARDWARE-UNTESTED without live Pi 5 / SPI bench.
 */
status_t spi_init(spi_bus_t *bus, uintptr_t base, uint8_t mode, uint32_t timeout_spins) {
    if (!bus || mode > 3u) return STATUS_ERR_INVALID;
    kmemset(bus, 0, sizeof(*bus));
    bus->base = base;
    bus->mode = mode;
    bus->timeout_spins = timeout_spins ? timeout_spins : 100000u;
    bus->cs_asserted = false;
    return STATUS_OK;
}

status_t spi_transfer(spi_bus_t *bus, const uint8_t *tx, uint8_t *rx, size_t len) {
    if (!bus) return STATUS_ERR_INVALID;
    if (len == 0u) return STATUS_OK;
    if (len > SPI_MAX_XFER) return STATUS_ERR_BOUNDS;
    if (!tx && !rx) return STATUS_ERR_INVALID;
    if (!bus->hw_cs || !bus->hw_txrx) return STATUS_ERR_UNSUPP;

    status_t st = bus->hw_cs(bus->ctx, true);
    if (st != STATUS_OK) {
        bus->cs_asserted = false;
        return st;
    }
    bus->cs_asserted = true;

    st = bus->hw_txrx(bus->ctx, tx, rx, len, bus->timeout_spins);
    /* Always deassert CS even when transfer times out or hits RX overrun */
    (void)bus->hw_cs(bus->ctx, false);
    bus->cs_asserted = false;

    if (st == STATUS_OK) {
        bus->xfer_ok++;
    } else if (st == STATUS_ERR_TIMEOUT) {
        bus->timeouts++;
    } else if (st == STATUS_ERR_IO) {
        bus->overruns++;
    }
    return st;
}
