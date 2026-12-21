#include "crypto.h"
#include "kernel.h"

/*
 * Fixed-width RSA-2048 (e = 65537) PKCS#1 v1.5 SHA-256 signature verifier.
 * Zero heap allocation, CIOS Montgomery multiplication, constant-time compare.
 */
static const uint8_t DIGEST_INFO_SHA256[19] = {
    0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86,
    0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01, 0x05,
    0x00, 0x04, 0x20
};

static bool ge_limbs(const uint32_t a[RSA2048_LIMBS], const uint32_t b[RSA2048_LIMBS]) {
    for (int i = (int)RSA2048_LIMBS - 1; i >= 0; i--) {
        if (a[i] != b[i]) return a[i] > b[i];
    }
    return true;
}

static void mont_mul(
    uint32_t out[RSA2048_LIMBS],
    const uint32_t a[RSA2048_LIMBS],
    const uint32_t b[RSA2048_LIMBS],
    const uint32_t n[RSA2048_LIMBS],
    uint32_t n0inv) {
    uint32_t t[RSA2048_LIMBS + 2u];
    kmemset(t, 0, sizeof(t));

    for (uint32_t i = 0u; i < RSA2048_LIMBS; i++) {
        uint64_t carry = 0u;
        for (uint32_t j = 0u; j < RSA2048_LIMBS; j++) {
            uint64_t sum = (uint64_t)a[j] * (uint64_t)b[i] + (uint64_t)t[j] + carry;
            t[j] = (uint32_t)(sum & 0xFFFFFFFFu);
            carry = sum >> 32;
        }
        uint64_t top = (uint64_t)t[RSA2048_LIMBS] + carry;
        t[RSA2048_LIMBS] = (uint32_t)(top & 0xFFFFFFFFu);
        t[RSA2048_LIMBS + 1u] = (uint32_t)(top >> 32);

        uint32_t m = t[0] * n0inv;
        uint64_t c2 = ((uint64_t)m * (uint64_t)n[0] + (uint64_t)t[0]) >> 32;
        for (uint32_t j = 1u; j < RSA2048_LIMBS; j++) {
            uint64_t s = (uint64_t)m * (uint64_t)n[j] + (uint64_t)t[j] + c2;
            t[j - 1u] = (uint32_t)(s & 0xFFFFFFFFu);
            c2 = s >> 32;
        }
        uint64_t s_top = (uint64_t)t[RSA2048_LIMBS] + c2;
        t[RSA2048_LIMBS - 1u] = (uint32_t)(s_top & 0xFFFFFFFFu);
        t[RSA2048_LIMBS] = t[RSA2048_LIMBS + 1u] + (uint32_t)(s_top >> 32);
        t[RSA2048_LIMBS + 1u] = 0u;
    }

    uint32_t diff[RSA2048_LIMBS];
    uint64_t borrow = 0u;
    for (uint32_t i = 0u; i < RSA2048_LIMBS; i++) {
        uint64_t d = (uint64_t)t[i] - (uint64_t)n[i] - borrow;
        diff[i] = (uint32_t)(d & 0xFFFFFFFFu);
        borrow = (d >> 63) & 1u;
    }
    uint32_t use_diff = (t[RSA2048_LIMBS] != 0u || borrow == 0u) ? 0xFFFFFFFFu : 0u;
    for (uint32_t i = 0u; i < RSA2048_LIMBS; i++) {
        out[i] = (diff[i] & use_diff) | (t[i] & ~use_diff);
    }
}

status_t rsa2048_verify_pkcs1_sha256(
    const rsa2048_pubkey_t *pub,
    const uint8_t digest[32],
    const uint8_t sig_be[256]) {
    if (!pub || !digest || !sig_be) return STATUS_ERR_INVALID;
    if ((pub->n[0] & 1u) == 0u || pub->n[RSA2048_LIMBS - 1u] == 0u) {
        return STATUS_ERR_INVALID;
    }

    /* Decode big-endian signature into little-endian 32-bit limbs */
    uint32_t sig[RSA2048_LIMBS];
    for (uint32_t i = 0u; i < RSA2048_LIMBS; i++) {
        sig[i] = read_be32(sig_be + (252u - i * 4u));
    }
    if (ge_limbs(sig, pub->n)) {
        return STATUS_ERR_AUTH;
    }

    uint32_t one[RSA2048_LIMBS];
    kmemset(one, 0, sizeof(one));
    one[0] = 1u;

    /* xR = sig * R mod n; compute sig^(2^16 + 1) mod n */
    uint32_t xR[RSA2048_LIMBS];
    uint32_t acc[RSA2048_LIMBS];
    mont_mul(xR, sig, pub->r2, pub->n, pub->n0inv);
    kmemcpy(acc, xR, sizeof(acc));
    for (uint32_t sq = 0u; sq < 16u; sq++) {
        mont_mul(acc, acc, acc, pub->n, pub->n0inv);
    }
    mont_mul(acc, acc, xR, pub->n, pub->n0inv);
    mont_mul(acc, acc, one, pub->n, pub->n0inv);

    /* Encode result to big-endian EM */
    uint8_t em_actual[256];
    for (uint32_t i = 0u; i < RSA2048_LIMBS; i++) {
        uint32_t v = acc[RSA2048_LIMBS - 1u - i];
        em_actual[i * 4u + 0u] = (uint8_t)((v >> 24) & 0xFFu);
        em_actual[i * 4u + 1u] = (uint8_t)((v >> 16) & 0xFFu);
        em_actual[i * 4u + 2u] = (uint8_t)((v >> 8) & 0xFFu);
        em_actual[i * 4u + 3u] = (uint8_t)(v & 0xFFu);
    }

    /* Construct expected PKCS#1 v1.5 EMSA encoding for SHA-256 */
    uint8_t em_expect[256];
    em_expect[0] = 0x00u;
    em_expect[1] = 0x01u;
    size_t ps_len = 256u - 3u - sizeof(DIGEST_INFO_SHA256) - 32u;
    kmemset(em_expect + 2u, 0xFF, ps_len);
    em_expect[2u + ps_len] = 0x00u;
    kmemcpy(em_expect + 3u + ps_len, DIGEST_INFO_SHA256, sizeof(DIGEST_INFO_SHA256));
    kmemcpy(em_expect + 3u + ps_len + sizeof(DIGEST_INFO_SHA256), digest, 32u);

    if (ct_memcmp(em_actual, em_expect, 256u) != 0) {
        return STATUS_ERR_AUTH;
    }
    return STATUS_OK;
}
