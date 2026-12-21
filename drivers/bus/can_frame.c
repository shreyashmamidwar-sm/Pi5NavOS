#include "bus_drivers.h"
#include "kernel.h"

/*
 * CAN 2.0A/2.0B frame validator & ISO 11898-1 error-confinement state machine.
 * Note: BCM2712 + RP1 have NO native CAN controller; use external SPI-CAN
 * (e.g. MCP2515 / MCP2518FD) on RP1 SPI0.
 */
void can_ctrl_init(can_ctrl_t *c) {
    if (!c) return;
    kmemset(c, 0, sizeof(*c));
    c->state = CAN_STATE_ERROR_ACTIVE;
}

status_t can_validate_frame(const can_frame_t *f) {
    if (!f) return STATUS_ERR_INVALID;
    if (f->dlc > 8u) return STATUS_ERR_BOUNDS;
    if (f->ext_id) {
        if (f->id > 0x1FFFFFFFu) return STATUS_ERR_BOUNDS; /* 29-bit max */
    } else {
        if (f->id > 0x7FFu) return STATUS_ERR_BOUNDS;      /* 11-bit max */
    }
    return STATUS_OK;
}

static void update_state(can_ctrl_t *c) {
    if (c->tec >= 256u) {
        if (c->state != CAN_STATE_BUS_OFF) {
            c->state = CAN_STATE_BUS_OFF;
            c->bus_off_events++;
            c->recessive_bits_seen = 0u;
        }
    } else if (c->tec >= 128u || c->rec >= 128u) {
        c->state = CAN_STATE_ERROR_PASSIVE;
    } else {
        c->state = CAN_STATE_ERROR_ACTIVE;
    }
}

status_t can_on_tx_result(can_ctrl_t *c, bool ok) {
    if (!c) return STATUS_ERR_INVALID;
    if (c->state == CAN_STATE_BUS_OFF) return STATUS_ERR_DENIED;
    if (ok) {
        c->tx_ok++;
        if (c->tec > 0u) c->tec--;
    } else {
        c->tec = (uint16_t)(c->tec + 8u);
    }
    update_state(c);
    return ok ? STATUS_OK : STATUS_ERR_IO;
}

status_t can_on_rx_result(can_ctrl_t *c, const can_frame_t *f, bool bus_ok) {
    if (!c) return STATUS_ERR_INVALID;
    if (!bus_ok) {
        if (c->rec < 255u) c->rec++;
        update_state(c);
        return STATUS_ERR_IO;
    }
    if (can_validate_frame(f) != STATUS_OK) {
        c->invalid_frames++;
        if (c->rec < 255u) c->rec++;
        update_state(c);
        return STATUS_ERR_INVALID;
    }
    c->rx_ok++;
    if (c->rec > 0u) c->rec--;
    update_state(c);
    return STATUS_OK;
}

/* ISO 11898-1 bus-off recovery: 128 occurrences of 11 consecutive recessive bits */
void can_recovery_tick(can_ctrl_t *c, uint32_t clean_11bit_seq) {
    if (!c || c->state != CAN_STATE_BUS_OFF) return;
    c->recessive_bits_seen += clean_11bit_seq;
    if (c->recessive_bits_seen >= 128u) {
        c->tec = 0u;
        c->rec = 0u;
        c->recessive_bits_seen = 0u;
        c->state = CAN_STATE_ERROR_ACTIVE;
        c->recovery_events++;
    }
}
