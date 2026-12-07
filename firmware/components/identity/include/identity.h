/**
 * @file identity.h
 * @brief Who this unit is: installation, group, unit number, role and LED
 *        variant, written once at flash time into the dedicated "identity"
 *        NVS partition and printed on the case sticker. Also runs the serial
 *        shell (`id show`, `id set`, `id check`, `id erase`) used by the
 *        flashing station and at the bench. See docs/ARCHITECTURE.md §12.3.
 *
 * NVS layout (partition "identity", namespace "identity") -- the flashing
 * script generates exactly these keys with nvs_partition_gen.py:
 *
 * | key   | type | meaning                              |
 * |-------|------|--------------------------------------|
 * | inst  | u16  | installation number                  |
 * | group | u16  | group number within the installation |
 * | unit  | u8   | 0 = master, 1..24 = slaves           |
 * | role  | u8   | 1 = master, 2 = slave                |
 * | leds  | u16  | LEDs per strip: 100 or 300           |
 */

#ifndef IDENTITY_H
#define IDENTITY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define IDENTITY_MAX_UNIT 24

typedef enum {
    IDENTITY_ROLE_NONE   = 0, /**< Unprovisioned (empty identity partition) */
    IDENTITY_ROLE_MASTER = 1,
    IDENTITY_ROLE_SLAVE  = 2,
} identity_role_t;

typedef struct {
    uint16_t inst;
    uint16_t group;
    uint8_t  unit;
    identity_role_t role;
    uint16_t leds;
} identity_t;

/**
 * @brief Optional self-test registered by another module (modem, radio,
 *        frames...) and run by `id check`.
 * @param detail Short human-readable result, e.g. "version=0x12".
 * @return true if the check passed.
 */
typedef bool (*identity_check_fn)(char *detail, size_t detail_len);

/**
 * @brief Read the identity partition and start the serial shell on UART0.
 *        Call first thing in app_main().
 * @return ESP_OK even if unprovisioned (check identity_provisioned());
 *         ESP_ERR_NOT_FOUND if the partition table lacks "identity".
 */
esp_err_t identity_init(void);

/** @brief True if a complete, valid identity was found. */
bool identity_provisioned(void);

/** @brief The identity (all zeros / ROLE_NONE if unprovisioned). */
const identity_t *identity_get(void);

/** @brief Role, or IDENTITY_ROLE_NONE. */
identity_role_t identity_role(void);

/** @brief LEDs per strip; 100 when unprovisioned. */
uint16_t identity_led_count(void);

/** @brief The chip's factory MAC as 12 hex digits, e.g. "A0B1C2D3E4F5". */
const char *identity_hwid(void);

/** @brief Short label for logs and messages, e.g. "7/G03/U12", or "UNPROV-<hwid>". */
const char *identity_label(void);

/** @brief Register a self-test for `id check` (up to 8). Call before checks are run. */
void identity_register_check(const char *name, identity_check_fn fn);

#ifdef __cplusplus
}
#endif

#endif // IDENTITY_H
