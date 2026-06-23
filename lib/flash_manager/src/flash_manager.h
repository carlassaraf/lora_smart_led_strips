/**
 * @file flash_manager.h
 * @brief Non-blocking W25Q128 SPI flash reader, streaming in fixed-size chunks.
 *
 * Drop-in replacement for sd_manager. Frames are stored at fixed addresses:
 *   frame N (1-indexed) starts at (N-1) * 300 bytes.
 *
 * Typical usage (identical to sd_manager):
 *   flash_manager_init(cs_pin);
 *   flash_manager_request_file("FRAME001.BIN", buf, sizeof(buf));
 *   // In loop():
 *   flash_manager_run();
 *   if (flash_manager_data_ready()) {
 *     process(buf, flash_manager_get_bytes_read());
 *     flash_manager_consume();
 *   }
 */

#ifndef FLASH_MANAGER_H
#define FLASH_MANAGER_H

#include <stdint.h>
#include <stdbool.h>

typedef enum {
  FLASH_SM_INIT = 0,   /**< Verify W25Q128 JEDEC ID over SPI. */
  FLASH_SM_IDLE,       /**< Waiting for a file request. */
  FLASH_SM_READ,       /**< Reading next chunk from flash into caller's buffer. */
  FLASH_SM_DATA_READY, /**< Chunk ready; caller must call consume() before next read. */
  FLASH_SM_ERROR       /**< JEDEC mismatch or bad CS pin; resets to INIT on next request. */
} flash_sm_state_t;

/**
 * @brief Initialise the flash manager (does not touch SPI hardware yet).
 * @param cs_pin Chip-select pin wired to W25Q128 /CS.
 */
void flash_manager_init(uint8_t cs_pin);

/**
 * @brief Request a frame file to be read in chunks.
 * @param filename "FRAMEnnn.BIN" — frame number extracted from characters [5..7].
 * @param buf      Caller-owned buffer; must stay valid until last consume().
 * @param buf_size Bytes per chunk.
 * @return true if accepted; false if busy, not idle, or filename unparseable.
 */
bool flash_manager_request_file(const char *filename, uint8_t *buf, uint16_t buf_size);

/** @brief Advance the state machine one step; call every loop iteration. */
flash_sm_state_t flash_manager_run(void);

/** @brief Current state without advancing. */
flash_sm_state_t flash_manager_get_state(void);

/** @brief True when a chunk is ready in the caller's buffer. */
bool flash_manager_data_ready(void);

/** @brief Bytes written by the last read; valid only while data_ready() is true. */
uint16_t flash_manager_get_bytes_read(void);

/**
 * @brief Consume the current chunk and schedule the next read or return to IDLE at EOF.
 */
void flash_manager_consume(void);

#endif
