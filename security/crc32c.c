#include "crypto.h"

/* Castagnoli CRC32C (reflected polynomial 0x82F63B78).
 * ARMv8 crc32c HW instruction hook can replace inner loop on Cortex-A76 (-march=armv8-a+crc). */
uint32_t crc32c_update(uint32_t crc, const uint8_t *data, size_t len) {
    uint32_t c = ~crc;
    for (size_t i = 0u; i < len; i++) {
        c ^= (uint32_t)data[i];
        for (uint32_t b = 0u; b < 8u; b++) {
            uint32_t mask = (uint32_t)-(int32_t)(c & 1u);
            c = (c >> 1) ^ (0x82F63B78u & mask);
        }
    }
    return ~c;
}

uint32_t crc32c_compute(const uint8_t *data, size_t len) {
    return crc32c_update(0u, data, len);
}
