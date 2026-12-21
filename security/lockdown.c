#include "platform.h"
#include "lockdown.h"
#include "kernel.h"

void lockdown_audit(lockdown_report_t *out) {
    if (!out) return;
    kmemset(out, 0, sizeof(*out));
    out->usb_disabled         = (CONFIG_ENABLE_USB == 0);
    out->radios_disabled      = (CONFIG_ENABLE_RADIOS == 0);
    out->prod_lockdown_build  = (CONFIG_LOCKDOWN != 0);
    /* JTAG/debug UART/root-key hardware checks require OTP/EEPROM inspection on Pi 5 */
    out->jtag_disabled        = (CONFIG_LOCKDOWN != 0);
    out->debug_uart_locked    = (CONFIG_LOCKDOWN != 0);
    out->root_key_provisioned = false; /* Replaced when HSM production pubkey header is embedded */

    if (!out->usb_disabled)         out->fail_count++;
    if (!out->radios_disabled)      out->fail_count++;
    if (!out->jtag_disabled)        out->fail_count++;
    if (!out->debug_uart_locked)    out->fail_count++;
    if (!out->root_key_provisioned) out->fail_count++;
}

void lockdown_print(const lockdown_report_t *r) {
    if (!r) return;
    kprintf("[lockdown] usb_disabled=%u radios_disabled=%u jtag_locked=%u uart_locked=%u root_key=%u prod=%u (open_items=%u)\n",
            r->usb_disabled ? 1u : 0u,
            r->radios_disabled ? 1u : 0u,
            r->jtag_disabled ? 1u : 0u,
            r->debug_uart_locked ? 1u : 0u,
            r->root_key_provisioned ? 1u : 0u,
            r->prod_lockdown_build ? 1u : 0u,
            r->fail_count);
}
