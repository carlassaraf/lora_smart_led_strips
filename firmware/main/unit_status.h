/**
 * @file unit_status.h
 * @brief This unit's status report (lora_unit_status_t), and its JSON form
 *        as published retained on <prefix>/<inst>/<group>/<unit>/status
 *        (docs/ARCHITECTURE.md §12.9). The backend reads these instead of
 *        parsing the text STA report.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "lora_link.h"

/** @brief Fill @p out from this unit's sensors, display state and link. */
void unit_status_build(lora_unit_status_t *out);

/** @brief Remember the latest error (reported with the next status). */
void unit_status_set_last_error(const char *msg);

/**
 * @brief JSON for one unit's status.
 * @param heard_rssi/heard_snr How the master heard this unit (slaves; 0 for the master itself).
 * @param extra More members, already JSON ("\"k\":v,..."), appended at the end; NULL for none.
 * @return Length written (snprintf semantics).
 */
int unit_status_to_json(char *buf, size_t len, uint16_t inst, uint16_t group, uint8_t unit,
                        const lora_unit_status_t *st, int16_t heard_rssi, int8_t heard_snr, const char *extra);

/** @brief JSON marking a unit offline (stopped answering roll calls). */
int unit_status_offline_json(char *buf, size_t len, uint16_t inst, uint16_t group, uint8_t unit);
