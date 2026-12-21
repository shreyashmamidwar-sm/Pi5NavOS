#pragma once
#include "types.h"

/* UART diagnostics */
typedef struct {
    uint64_t tx_bytes;
    uint64_t rx_bytes;
    uint32_t tx_timeouts;
    uint32_t rx_timeouts;
    uint32_t framing_errs;
    uint32_t parity_errs;
    uint32_t break_errs;
    uint32_t overrun_errs;
} uart_stats_t;

status_t pl011_putc_timeout(uintptr_t base, char c, uint32_t max_spins);
status_t pl011_getc_timeout(uintptr_t base, char *out, uint32_t max_spins);
void     pl011_get_stats(uart_stats_t *out);

/* I2C hardened controller seam (RP1 DesignWare I2C — HARDWARE-UNTESTED) */
#define I2C_MAX_XFER 256u
typedef struct {
    uintptr_t base;
    uint32_t  timeout_spins;
    uint32_t  tx_ok;
    uint32_t  nacks;
    uint32_t  timeouts;
    uint32_t  bus_recoveries;
    /* Optional hook for mock/fault-injection testing */
    status_t (*hw_xfer)(void *ctx, uint8_t addr7, const uint8_t *tx, size_t tx_len,
                        uint8_t *rx, size_t rx_len, uint32_t timeout_spins);
    status_t (*hw_recover)(void *ctx);
    void *ctx;
} i2c_bus_t;

status_t i2c_init(i2c_bus_t *bus, uintptr_t base, uint32_t timeout_spins);
status_t i2c_transfer(i2c_bus_t *bus, uint8_t addr7, const uint8_t *tx, size_t tx_len,
                      uint8_t *rx, size_t rx_len);
status_t i2c_recover_bus(i2c_bus_t *bus);

/* SPI hardened controller seam (RP1 PL022 SPI — HARDWARE-UNTESTED) */
#define SPI_MAX_XFER 4096u
typedef struct {
    uintptr_t base;
    uint8_t   mode; /* 0..3 */
    uint32_t  timeout_spins;
    bool      cs_asserted;
    uint32_t  xfer_ok;
    uint32_t  timeouts;
    uint32_t  overruns;
    status_t (*hw_cs)(void *ctx, bool assert_low);
    status_t (*hw_txrx)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len, uint32_t timeout_spins);
    void *ctx;
} spi_bus_t;

status_t spi_init(spi_bus_t *bus, uintptr_t base, uint8_t mode, uint32_t timeout_spins);
status_t spi_transfer(spi_bus_t *bus, const uint8_t *tx, uint8_t *rx, size_t len);

/*
 * CAN 2.0A/2.0B frame validator & ISO 11898-1 error-confinement state machine.
 * NOTE: Raspberry Pi 5 / CM5 (BCM2712 + RP1) has NO integrated CAN controller;
 *       hardware deployment requires an external SPI-CAN transceiver (e.g. MCP2515 / MCP2518FD).
 */
typedef struct {
    uint32_t id;     /* 11-bit standard or 29-bit extended */
    bool     ext_id;
    bool     rtr;
    uint8_t  dlc;    /* 0..8 for CAN 2.0 */
    uint8_t  data[8];
} can_frame_t;

typedef enum {
    CAN_STATE_ERROR_ACTIVE = 0,
    CAN_STATE_ERROR_PASSIVE,
    CAN_STATE_BUS_OFF
} can_state_t;

typedef struct {
    can_state_t state;
    uint16_t    tec; /* Transmit Error Counter */
    uint16_t    rec; /* Receive Error Counter */
    uint32_t    tx_ok;
    uint32_t    rx_ok;
    uint32_t    invalid_frames;
    uint32_t    bus_off_events;
    uint32_t    recovery_events;
    uint32_t    recessive_bits_seen;
} can_ctrl_t;

void     can_ctrl_init(can_ctrl_t *c);
status_t can_validate_frame(const can_frame_t *f);
status_t can_on_tx_result(can_ctrl_t *c, bool ok);
status_t can_on_rx_result(can_ctrl_t *c, const can_frame_t *f, bool bus_ok);
void     can_recovery_tick(can_ctrl_t *c, uint32_t clean_11bit_seq);
