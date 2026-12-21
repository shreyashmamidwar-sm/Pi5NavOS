#pragma once
#include "types.h"

/*
 * Track A Radio Policy (Subsystem 2 - WiFi & Bluetooth).
 * Implementing 802.11 + WPA3 + BT from scratch is AVOID in Track A.
 * Radios stay disabled by default (CONFIG_ENABLE_RADIOS=0).
 * Optional future external coprocessor speaks authenticated fixed frames.
 */
#define COPROC_MAGIC      0x52414431u /* "RAD1" */
#define COPROC_MAX_BODY   512u

typedef struct PACKED {
    uint32_t magic;
    uint16_t version;
    uint16_t msg_type;
    uint64_t seq_nonce;  /* strictly monotonic anti-replay */
    uint32_t body_len;
    uint8_t  sha256_tag[32]; /* placeholder HMAC/AEAD tag boundary */
} coproc_frame_hdr_t;

void radio_policy_init(void);
bool radio_policy_enabled(void);
status_t radio_coproc_validate_frame(const uint8_t *buf, size_t len, uint64_t last_seq, uint64_t *new_seq);
