/**
 * @file nmea.h
 * @brief Minimal NMEA 0183 parsing for the sentences gps.c uses ($GxRMC,
 *        $GxGGA). No ESP-IDF dependencies, so it can be tested on a host.
 */
#pragma once

#include <stdbool.h>

typedef enum { NMEA_OTHER, NMEA_RMC, NMEA_GGA } nmea_type_t;

typedef struct {
    nmea_type_t type;
    bool fix;   /**< RMC: status 'A'. GGA: fix quality > 0. */
    double lat; /**< Degrees, south negative. Only meaningful when fix. */
    double lon; /**< Degrees, west negative. Only meaningful when fix. */
    int sats;   /**< GGA only: satellites used. */
} nmea_msg_t;

/**
 * @brief Parse one sentence ("$...*HH", trailing CR/LF allowed).
 * @return false for a bad checksum or a malformed sentence; true otherwise,
 *         with out->type NMEA_OTHER for valid sentences it doesn't decode.
 */
bool nmea_parse(const char *line, nmea_msg_t *out);
