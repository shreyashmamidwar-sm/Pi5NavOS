#include "boot_verify.h"
#include "kernel.h"

/*
 * Track A next-stage signed image verifier (NAVIMG1).
 * Fail-closed: rejects missing root key, bad magic, version mismatch, integer
 * overflow, length mismatch, monotonic anti-rollback violation, or bad RSA sig.
 */
status_t boot_verify_navimg(
    const rsa2048_pubkey_t *root_pub,
    const uint8_t *buf, size_t buf_len,
    uint32_t min_arb_version,
    navimg_result_t *out) {
    if (!root_pub || !buf || !out) return STATUS_ERR_INVALID;
    kmemset(out, 0, sizeof(*out));
    if (buf_len < NAVIMG_HDR_SIZE) return STATUS_ERR_BOUNDS;

    if (kmemcmp(buf, NAVIMG_MAGIC, 8u) != 0) return STATUS_ERR_INVALID;

    uint32_t hdr_ver     = read_le32(buf + 8u);
    uint32_t img_type    = read_le32(buf + 12u);
    uint32_t arb_version = read_le32(buf + 16u);
    uint32_t flags       = read_le32(buf + 20u);
    uint64_t payload_len = read_le64(buf + 24u);
    const uint8_t *sig   = buf + 32u;

    if (hdr_ver != 1u) return STATUS_ERR_UNSUPP;
    if (img_type != NAVIMG_TYPE_KERN && img_type != NAVIMG_TYPE_MAP && img_type != NAVIMG_TYPE_CFG) {
        return STATUS_ERR_INVALID;
    }
    if (payload_len > (uint64_t)(buf_len - NAVIMG_HDR_SIZE) ||
        (uint64_t)(buf_len - NAVIMG_HDR_SIZE) != payload_len) {
        return STATUS_ERR_BOUNDS;
    }
    if (arb_version < min_arb_version) {
        return STATUS_ERR_ROLLBACK;
    }

    /* Digest covers first 32 bytes of header (magic..payload_len) + payload */
    sha256_ctx_t ctx;
    uint8_t digest[32];
    sha256_init(&ctx);
    sha256_update(&ctx, buf, 32u);
    sha256_update(&ctx, buf + NAVIMG_HDR_SIZE, (size_t)payload_len);
    sha256_final(&ctx, digest);

    status_t st = rsa2048_verify_pkcs1_sha256(root_pub, digest, sig);
    if (st != STATUS_OK) {
        return st;
    }

    out->img_type = img_type;
    out->arb_version = arb_version;
    out->flags = flags;
    out->payload = buf + NAVIMG_HDR_SIZE;
    out->payload_len = payload_len;
    return STATUS_OK;
}

status_t boot_verify_self_test(void) {
    /* FIPS 180-4 test vector: SHA-256("abc") */
    static const uint8_t expect[32] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,
        0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,
        0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
    };
    uint8_t actual[32];
    sha256_compute((const uint8_t *)"abc", 3u, actual);
    if (ct_memcmp(actual, expect, 32u) != 0) return STATUS_ERR_CRC;

    /* Ensure unsigned / truncated buffers fail closed */
    navimg_result_t res;
    rsa2048_pubkey_t dummy;
    kmemset(&dummy, 0, sizeof(dummy));
    uint8_t bad[16];
    kmemset(bad, 0, sizeof(bad));
    if (boot_verify_navimg(&dummy, bad, sizeof(bad), 1u, &res) == STATUS_OK) {
        return STATUS_ERR_AUTH;
    }
    return STATUS_OK;
}
