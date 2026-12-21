#pragma once
#include "types.h"

/* SHA-256 (FIPS 180-4) */
typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  data[64];
    uint32_t datalen;
} sha256_ctx_t;

void sha256_init(sha256_ctx_t *ctx);
void sha256_update(sha256_ctx_t *ctx, const uint8_t *data, size_t len);
void sha256_final(sha256_ctx_t *ctx, uint8_t hash[32]);
void sha256_compute(const uint8_t *data, size_t len, uint8_t hash[32]);

/* CRC32C (Castagnoli, poly 0x82F63B78) */
uint32_t crc32c_update(uint32_t crc, const uint8_t *data, size_t len);
uint32_t crc32c_compute(const uint8_t *data, size_t len);

/* Fixed-width RSA-2048 (e=65537) PKCS#1 v1.5 + SHA-256 verifier */
#define RSA2048_LIMBS 64u /* 64 * 32 = 2048 bits, little-endian limbs */
typedef struct {
    uint32_t n[RSA2048_LIMBS];
    uint32_t r2[RSA2048_LIMBS]; /* (2^2048)^2 mod n */
    uint32_t n0inv;             /* -n[0]^-1 mod 2^32 */
} rsa2048_pubkey_t;

status_t rsa2048_verify_pkcs1_sha256(
    const rsa2048_pubkey_t *pub,
    const uint8_t digest[32],
    const uint8_t sig_be[256]);
