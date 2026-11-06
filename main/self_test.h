/**
 * @file self_test.h
 * @brief Self-tests run by the serial shell's `id check` (flashing station
 *        and bench): radio, frames, and modem-vs-role consistency.
 */
#pragma once

/** @brief Register all checks with identity. Call after identity_init(). */
void self_test_register(void);
