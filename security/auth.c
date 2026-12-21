#include "auth.h"
#include "crypto.h"
#include "kernel.h"

/*
 * Salted iterated SHA-256 verifier (2,048 rounds) + constant-time compare +
 * exponential backoff rate-limiter for admin shell commands.
 * Unprovisioned auth state FAILS CLOSED.
 */
void auth_init(auth_state_t *st) {
    if (!st) return;
    kmemset(st, 0, sizeof(*st));
    st->provisioned = false;
    st->authenticated = false;
}

void auth_hash_passphrase(const uint8_t salt[AUTH_SALT_LEN], const char *pass, size_t pass_len, uint8_t out[AUTH_HASH_LEN]) {
    sha256_ctx_t ctx;
    uint8_t buf[AUTH_HASH_LEN];

    sha256_init(&ctx);
    sha256_update(&ctx, salt, AUTH_SALT_LEN);
    if (pass && pass_len > 0u) {
        sha256_update(&ctx, (const uint8_t *)pass, pass_len);
    }
    sha256_final(&ctx, buf);

    for (uint32_t r = 1u; r < AUTH_ROUNDS; r++) {
        uint8_t round_le[4];
        write_le32(round_le, r);
        sha256_init(&ctx);
        sha256_update(&ctx, buf, AUTH_HASH_LEN);
        sha256_update(&ctx, salt, AUTH_SALT_LEN);
        sha256_update(&ctx, round_le, 4u);
        sha256_final(&ctx, buf);
    }
    kmemcpy(out, buf, AUTH_HASH_LEN);
    kmemset(buf, 0, sizeof(buf));
}

status_t auth_try_login(auth_state_t *st, const char *pass, size_t pass_len, uint64_t now_tick) {
    if (!st || !pass || pass_len == 0u || pass_len > 128u) return STATUS_ERR_INVALID;
    if (!st->provisioned) return STATUS_ERR_DENIED;
    if (now_tick < st->lockout_until_tick) return STATUS_ERR_TIMEOUT;

    uint8_t candidate[AUTH_HASH_LEN];
    auth_hash_passphrase(st->salt, pass, pass_len, candidate);
    int diff = ct_memcmp(candidate, st->digest, AUTH_HASH_LEN);
    kmemset(candidate, 0, sizeof(candidate));

    if (diff == 0) {
        st->authenticated = true;
        st->failed_attempts = 0u;
        st->lockout_until_tick = 0u;
        return STATUS_OK;
    }

    st->authenticated = false;
    st->failed_attempts++;
    if (st->failed_attempts >= AUTH_MAX_FREE) {
        uint32_t shift = st->failed_attempts - AUTH_MAX_FREE;
        if (shift > 6u) shift = 6u; /* Cap exponential backoff at 64 * 500 ticks */
        st->lockout_until_tick = now_tick + (500ULL << shift);
    }
    return STATUS_ERR_AUTH;
}

void auth_logout(auth_state_t *st) {
    if (!st) return;
    st->authenticated = false;
}

bool auth_is_admin(const auth_state_t *st) {
    return st && st->provisioned && st->authenticated;
}
