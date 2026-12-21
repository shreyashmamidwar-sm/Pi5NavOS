#pragma once
#include "types.h"

typedef struct {
    int32_t  lat_e6;   /* degrees * 1e6 (+N, -S) */
    int32_t  lon_e6;   /* degrees * 1e6 (+E, -W) */
    uint32_t fix_quality;
    uint32_t sats;
    bool     valid;
} nmea_fix_t;

/* Hardened NMEA-0183 line parser ($GNGGA / $GPGGA). Enforces max 82-byte length & XOR checksum. */
status_t nmea_parse_gga(const char *line, size_t len, nmea_fix_t *out);
status_t nmea_self_test(void);
