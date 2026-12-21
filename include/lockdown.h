#pragma once
#include "types.h"

typedef struct {
    bool usb_disabled;
    bool radios_disabled;
    bool jtag_disabled;
    bool debug_uart_locked;
    bool root_key_provisioned;
    bool prod_lockdown_build;
    uint32_t fail_count;
} lockdown_report_t;

void lockdown_audit(lockdown_report_t *out);
void lockdown_print(const lockdown_report_t *r);
