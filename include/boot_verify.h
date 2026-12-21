#pragma once
#include "types.h"
#include "crypto.h"

#define NAVIMG_MAGIC      "NAVIMG1\0"
#define NAVIMG_HDR_SIZE   288u
#define NAVIMG_TYPE_KERN  1u
#define NAVIMG_TYPE_MAP   2u
#define NAVIMG_TYPE_CFG   3u

typedef struct PACKED {
    uint8_t  magic[8];
    uint32_t header_ver;
    uint32_t img_type;
    uint32_t arb_version;
    uint32_t flags;
    uint64_t payload_len;
    uint8_t  sig_be[256];
} navimg_hdr_t;

typedef struct {
    uint32_t img_type;
    uint32_t arb_version;
    uint32_t flags;
    const uint8_t *payload;
    uint64_t payload_len;
} navimg_result_t;

/* Fail-closed verification: rejects missing key, bad magic, bounds overflow, rollback, bad sig. */
status_t boot_verify_navimg(
    const rsa2048_pubkey_t *root_pub,
    const uint8_t *buf, size_t buf_len,
    uint32_t min_arb_version,
    navimg_result_t *out);

status_t boot_verify_self_test(void);
