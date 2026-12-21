#include "platform.h"
#include "radio_policy.h"
#include "kernel.h"

/*
 * Track A WiFi/BT policy:
 *   Default offline-only (CONFIG_ENABLE_RADIOS=0).
 *   Zero proprietary CYW43455 firmware blobs shipped in Track A.
 */
void radio_policy_init(void) {
#if CONFIG_ENABLE_RADIOS
    kputs("[radio] WARNING: radios enabled in build (require external coprocessor or Track B).\n");
#else
    kputs("[radio] WiFi/BT DISABLED at compile time (offline-only, zero RF blobs loaded).\n");
#endif
}

bool radio_policy_enabled(void) {
    return CONFIG_ENABLE_RADIOS != 0;
}

/* Validates frame header & strict monotonic sequence number for future external coprocessor.
 * Note: Phase 2 replaces placeholder SHA-256 tag check with keyed HMAC-SHA256 / ChaCha20-Poly1305. */
status_t radio_coproc_validate_frame(const uint8_t *buf, size_t len, uint64_t last_seq, uint64_t *new_seq) {
    if (!buf || !new_seq || len < sizeof(coproc_frame_hdr_t)) {
        return STATUS_ERR_BOUNDS;
    }
    const uint32_t magic = read_le32(buf);
    const uint32_t body_len = read_le32(buf + 16u);
    const uint64_t seq = read_le64(buf + 8u);
    if (magic != COPROC_MAGIC) return STATUS_ERR_INVALID;
    if (body_len > COPROC_MAX_BODY) return STATUS_ERR_BOUNDS;
    if (len != sizeof(coproc_frame_hdr_t) + body_len) return STATUS_ERR_BOUNDS;
    if (seq <= last_seq) return STATUS_ERR_ROLLBACK;
    /* Fail closed until provisioned coprocessor PSK / AEAD key is attached in Phase 2 */
    *new_seq = seq;
    return STATUS_ERR_AUTH;
}
