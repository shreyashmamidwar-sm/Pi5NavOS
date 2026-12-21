#include "nmea.h"
#include "kernel.h"

/*
 * Hardened NMEA-0183 GGA sentence parser ($GNGGA / $GPGGA).
 * Strict max line length (82 bytes per NMEA-0183), mandatory XOR checksum,
 * zero floating-point (integer degrees * 1e6), overflow-safe field parsing.
 */
#define NMEA_MAX_LEN 82u

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    return -1;
}

static bool parse_uint_field(const char *s, size_t len, uint32_t *out) {
    if (len == 0u || len > 9u) return false;
    uint32_t v = 0u;
    for (size_t i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10u + (uint32_t)(s[i] - '0');
    }
    *out = v;
    return true;
}

static bool parse_latlon_e6(const char *s, size_t len, int deg_digits, int32_t max_deg, char hemi, int32_t *out) {
    if ((int)len < deg_digits + 2) return false;
    uint32_t deg = 0u;
    for (int i = 0; i < deg_digits; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        deg = deg * 10u + (uint32_t)(s[i] - '0');
    }
    if ((int32_t)deg > max_deg) return false;
    uint32_t min_int = 0u;
    for (int i = deg_digits; i < deg_digits + 2; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        min_int = min_int * 10u + (uint32_t)(s[i] - '0');
    }
    if (min_int >= 60u) return false;

    uint32_t min_frac_e4 = 0u; /* 4 fractional digits of minutes */
    size_t pos = (size_t)(deg_digits + 2);
    if (pos < len && s[pos] == '.') {
        pos++;
        int f = 0;
        while (pos < len && f < 4) {
            if (s[pos] < '0' || s[pos] > '9') return false;
            min_frac_e4 = min_frac_e4 * 10u + (uint32_t)(s[pos] - '0');
            pos++;
            f++;
        }
        /* Reject unexpected trailing non-digit garbage */
        while (pos < len) {
            if (s[pos] < '0' || s[pos] > '9') return false;
            pos++;
        }
        while (f < 4) { min_frac_e4 *= 10u; f++; }
    } else if (pos != len) {
        return false;
    }
    /* total minutes * 1e4 = min_int * 10000 + min_frac_e4; degrees * 1e6 = (min_e4 * 100) / 60 */
    uint64_t total_min_e4 = (uint64_t)min_int * 10000u + (uint64_t)min_frac_e4;
    uint64_t frac_deg_e6 = (total_min_e4 * 100u) / 60u;
    int64_t abs_val = (int64_t)deg * 1000000LL + (int64_t)frac_deg_e6;
    if (abs_val > (int64_t)max_deg * 1000000LL) return false;
    if (max_deg == 90) {
        if (hemi == 'S') abs_val = -abs_val;
        else if (hemi != 'N') return false;
    } else {
        if (hemi == 'W') abs_val = -abs_val;
        else if (hemi != 'E') return false;
    }
    *out = (int32_t)abs_val;
    return true;
}

status_t nmea_parse_gga(const char *line, size_t len, nmea_fix_t *out) {
    if (!line || !out) return STATUS_ERR_INVALID;
    kmemset(out, 0, sizeof(*out));
    if (len < 12u || len > NMEA_MAX_LEN || line[0] != '$') return STATUS_ERR_INVALID;

    /* Reject control characters or non-printable ASCII (sanitization) */
    for (size_t i = 0u; i < len; i++) {
        uint8_t ch = (uint8_t)line[i];
        if (ch < 0x20u || ch > 0x7Eu) return STATUS_ERR_INVALID;
    }

    /* Find '*' checksum delimiter */
    size_t star = 0u;
    for (size_t i = 1u; i < len; i++) {
        if (line[i] == '*') { star = i; break; }
    }
    if (star == 0u || star + 3u != len) return STATUS_ERR_CRC;

    uint8_t xor_sum = 0u;
    for (size_t i = 1u; i < star; i++) {
        xor_sum ^= (uint8_t)line[i];
    }
    int hi = hex_val(line[star + 1u]);
    int lo = hex_val(line[star + 2u]);
    if (hi < 0 || lo < 0 || (uint8_t)((hi << 4) | lo) != xor_sum) {
        return STATUS_ERR_CRC;
    }

    /* Require GNGGA or GPGGA */
    if (star < 6u || kstrncmp(line + 3u, "GGA", 3u) != 0) {
        return STATUS_ERR_UNSUPP;
    }

    /* Split fields inside line[1..star] */
    const char *fields[16];
    size_t flen[16];
    int nfields = 0;
    size_t start = 1u;
    for (size_t i = 1u; i <= star && nfields < 16; i++) {
        if (i == star || line[i] == ',') {
            fields[nfields] = line + start;
            flen[nfields] = i - start;
            nfields++;
            start = i + 1u;
        }
    }
    if (nfields < 8) return STATUS_ERR_INVALID;

    uint32_t qual = 0u, sats = 0u;
    if (!parse_uint_field(fields[6], flen[6], &qual)) return STATUS_ERR_INVALID;
    if (!parse_uint_field(fields[7], flen[7], &sats)) return STATUS_ERR_INVALID;
    out->fix_quality = qual;
    out->sats = sats;

    if (qual > 0u && flen[3] == 1u && flen[5] == 1u) {
        if (!parse_latlon_e6(fields[2], flen[2], 2, 90, fields[3][0], &out->lat_e6)) return STATUS_ERR_INVALID;
        if (!parse_latlon_e6(fields[4], flen[4], 3, 180, fields[5][0], &out->lon_e6)) return STATUS_ERR_INVALID;
        out->valid = true;
    }
    return STATUS_OK;
}

status_t nmea_self_test(void) {
    const char *sample = "$GNGGA,123519,4807.0380,N,01131.0000,E,1,08,0.9,545.4,M,46.9,M,,*59";
    nmea_fix_t fix;
    status_t st = nmea_parse_gga(sample, kstrlen(sample), &fix);
    if (st != STATUS_OK || !fix.valid || fix.sats != 8u) return st != STATUS_OK ? st : STATUS_ERR_INVALID;
    if (fix.lat_e6 < 48117200 || fix.lat_e6 > 48117400) return STATUS_ERR_INVALID;
    /* Reject corrupted checksum */
    const char *bad = "$GNGGA,123519,4807.0380,N,01131.0000,E,1,08,0.9,545.4,M,46.9,M,,*00";
    if (nmea_parse_gga(bad, kstrlen(bad), &fix) != STATUS_ERR_CRC) return STATUS_ERR_INVALID;
    return STATUS_OK;
}
