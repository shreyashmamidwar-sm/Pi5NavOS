#pragma once
#include "types.h"

/*
 * Salted iterated SHA-256 authentication + rate limiting / exponential lockout
 * for maintenance/admin commands in DEV builds (CONFIG_LOCKDOWN=0).
 * Production builds (CONFIG_LOCKDOWN=1) disable the UART shell completely.
 *
 * NOTE: Never store plaintext passwords in source or flash. Default hash is
 * unprovisioned (all zeros) which FAILS CLOSED on admin commands until provisioned.
 */
#define AUTH_SALT_LEN     16u
#define AUTH_HASH_LEN     32u
#define AUTH_ROUNDS       2048u
#define AUTH_MAX_FREE     3u

typedef struct {
    uint8_t  salt[AUTH_SALT_LEN];
    uint8_t  digest[AUTH_HASH_LEN];
    bool     provisioned;
    bool     authenticated;
    uint32_t failed_attempts;
    uint64_t lockout_until_tick;
} auth_state_t;

void     auth_init(auth_state_t *st);
void     auth_hash_passphrase(const uint8_t salt[AUTH_SALT_LEN], const char *pass, size_t pass_len, uint8_t out[AUTH_HASH_LEN]);
status_t auth_try_login(auth_state_t *st, const char *pass, size_t pass_len, uint64_t now_tick);
void     auth_logout(auth_state_t *st);
bool     auth_is_admin(const auth_state_t *st);
