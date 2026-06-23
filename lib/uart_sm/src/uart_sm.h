/**
 * @file uart_sm.h
 * @brief Line-buffered USB/UART command reader, replacing network_sm when UART_INPUT is defined.
 *
 * Accepts the same payload format as the MQTT path:
 *   "BLK:200"  — set blink interval to 200 ms
 *   "ROT:100"  — set rotation interval to 100 ms
 *   "5"        — load FRAME005.BIN
 * Newline (\n or \r\n) terminates each command.
 */

#ifndef UART_SM_H
#define UART_SM_H

#include <stdint.h>
#include <stdbool.h>

/** @brief Initialise internal buffers; Serial must already be open. */
void uart_sm_init(void);

/** @brief Read available bytes from Serial and buffer lines; call every loop iteration. */
void uart_sm_run(void);

/** @brief True when a complete line (command) is waiting to be consumed. */
bool uart_sm_message_available(void);

/**
 * @brief Copy the pending command into payload and clear the ready flag.
 * @param payload Caller buffer; at least 16 bytes recommended.
 */
void uart_sm_get_message(char *payload);

/**
 * @brief Always false — USB CDC is hardware-buffered so NeoPixel guard not needed.
 *        Provided for API symmetry with network_sm_rx_in_progress().
 */
bool uart_sm_rx_in_progress(void);

#endif
