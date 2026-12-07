#include "nmea.h"
#include <stdlib.h>
#include <string.h>

#define MAX_FIELDS 20

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

/** @brief "ddmm.mmmm" / "dddmm.mmmm" plus hemisphere to signed degrees. */
static bool coord(const char *val, const char *hemi, double *out) {
    if (!val[0] || !hemi[0]) return false;
    char *end;
    double raw = strtod(val, &end);
    if (end == val || *end != '\0') return false;
    double deg = (double)(long)(raw / 100.0);
    double v = deg + (raw - deg * 100.0) / 60.0;
    if (hemi[0] == 'S' || hemi[0] == 'W') v = -v;
    else if (hemi[0] != 'N' && hemi[0] != 'E') return false;
    *out = v;
    return true;
}

bool nmea_parse(const char *line, nmea_msg_t *out) {
    memset(out, 0, sizeof(*out));
    if (line[0] != '$') return false;

    const char *star = strchr(line, '*');
    if (!star || hex_val(star[1]) < 0 || hex_val(star[2]) < 0) return false;
    unsigned char sum = 0;
    for (const char *p = line + 1; p < star; p++) sum ^= (unsigned char)*p;
    if (sum != (unsigned char)(hex_val(star[1]) << 4 | hex_val(star[2]))) return false;

    /* Split the body (between '$' and '*') into fields, keeping empty ones. */
    char body[96];
    size_t n = (size_t)(star - line - 1);
    if (n >= sizeof(body)) return false;
    memcpy(body, line + 1, n);
    body[n] = '\0';
    const char *f[MAX_FIELDS];
    int nf = 0;
    char *p = body;
    f[nf++] = p;
    while ((p = strchr(p, ',')) != NULL && nf < MAX_FIELDS) {
        *p++ = '\0';
        f[nf++] = p;
    }
    if (strlen(f[0]) != 5) return true; /* valid, but not a $ttsss sentence we know */
    const char *type = f[0] + 2;        /* skip the talker: GP, GN, GL... */

    if (strcmp(type, "RMC") == 0) {
        if (nf < 7) return false;
        out->type = NMEA_RMC;
        out->fix = f[2][0] == 'A' && coord(f[3], f[4], &out->lat) && coord(f[5], f[6], &out->lon);
    } else if (strcmp(type, "GGA") == 0) {
        if (nf < 8) return false;
        out->type = NMEA_GGA;
        out->sats = atoi(f[7]);
        out->fix = atoi(f[6]) > 0 && coord(f[2], f[3], &out->lat) && coord(f[4], f[5], &out->lon);
    }
    if (!out->fix) out->lat = out->lon = 0;
    return true;
}
