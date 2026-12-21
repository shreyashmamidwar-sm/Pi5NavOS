#include "kernel.h"
#include "bus_drivers.h"

/*
 * Hardened ARM PrimeCell PL011 UART driver.
 * Tracks framing/parity/break/overrun errors (DR bits [11:8] + RSR/ECR)
 * and bounded TX/RX timeouts so a stalled peripheral cannot hang the CPU.
 */
#define PL011_DR   0x00u
#define PL011_RSR  0x04u
#define PL011_FR   0x18u
#define PL011_IBRD 0x24u
#define PL011_FBRD 0x28u
#define PL011_LCRH 0x2Cu
#define PL011_CR   0x30u
#define PL011_IMSC 0x38u
#define PL011_ICR  0x44u

#define FR_RXFE    (1u << 4)
#define FR_TXFF    (1u << 5)
#define DR_ERR_MSK (0xFu << 8) /* OE|BE|PE|FE */

static uart_stats_t g_uart_stats;

void pl011_init(uintptr_t base, uint32_t clk_hz, uint32_t baud) {
    kmemset(&g_uart_stats, 0, sizeof(g_uart_stats));
    mmio_write32(base + PL011_CR, 0u);
    mmio_write32(base + PL011_ICR, 0x7FFu);
    mmio_write32(base + PL011_RSR, 0u);

#if defined(TARGET_QEMU_VIRT)
    if (clk_hz > 0u && baud > 0u) {
        uint64_t div16 = ((uint64_t)clk_hz * 4u) / baud;
        mmio_write32(base + PL011_IBRD, (uint32_t)(div16 >> 6));
        mmio_write32(base + PL011_FBRD, (uint32_t)(div16 & 0x3Fu));
    }
#else
    UNUSED(clk_hz);
    UNUSED(baud);
#endif
    mmio_write32(base + PL011_LCRH, (3u << 5) | (1u << 4));
    mmio_write32(base + PL011_IMSC, 0u);
    mmio_write32(base + PL011_CR, (1u << 0) | (1u << 8) | (1u << 9));
}

status_t pl011_putc_timeout(uintptr_t base, char c, uint32_t max_spins) {
    uint32_t guard = max_spins;
    while ((mmio_read32(base + PL011_FR) & FR_TXFF) != 0u) {
        if (guard-- == 0u) {
            g_uart_stats.tx_timeouts++;
            return STATUS_ERR_TIMEOUT;
        }
    }
    mmio_write32(base + PL011_DR, (uint32_t)(uint8_t)c);
    g_uart_stats.tx_bytes++;
    return STATUS_OK;
}

void pl011_putc(uintptr_t base, char c) {
    (void)pl011_putc_timeout(base, c, 200000u);
}

int pl011_getc_nonblock(uintptr_t base) {
    if ((mmio_read32(base + PL011_FR) & FR_RXFE) != 0u) {
        return -1;
    }
    uint32_t dr = mmio_read32(base + PL011_DR);
    if ((dr & DR_ERR_MSK) != 0u) {
        if (dr & (1u << 8))  g_uart_stats.framing_errs++;
        if (dr & (1u << 9))  g_uart_stats.parity_errs++;
        if (dr & (1u << 10)) g_uart_stats.break_errs++;
        if (dr & (1u << 11)) g_uart_stats.overrun_errs++;
        mmio_write32(base + PL011_RSR, 0u); /* Clear latched error bits */
        return -1; /* Drop corrupted byte instead of feeding NMEA/shell */
    }
    g_uart_stats.rx_bytes++;
    return (int)(dr & 0xFFu);
}

status_t pl011_getc_timeout(uintptr_t base, char *out, uint32_t max_spins) {
    if (!out) return STATUS_ERR_INVALID;
    uint32_t guard = max_spins;
    for (;;) {
        int c = pl011_getc_nonblock(base);
        if (c >= 0) {
            *out = (char)c;
            return STATUS_OK;
        }
        if (guard-- == 0u) {
            g_uart_stats.rx_timeouts++;
            return STATUS_ERR_TIMEOUT;
        }
    }
}

char pl011_getc(uintptr_t base) {
    int c;
    while ((c = pl011_getc_nonblock(base)) < 0) {
        /* Interactive shell polls politely */
    }
    return (char)c;
}

void pl011_get_stats(uart_stats_t *out) {
    if (!out) return;
    *out = g_uart_stats;
}
