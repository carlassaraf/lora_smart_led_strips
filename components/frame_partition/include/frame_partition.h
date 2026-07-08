/**
 * @file frame_partition.h
 * @brief Read/write access to fixed-size LED frames stored in the "frames"
 *        data partition on the ESP32's own flash (see ../../../partitions.csv).
 *
 * Frames are 1-indexed and packed back to back: frame N occupies bytes
 * `[(N-1) * FRAME_PARTITION_FRAME_SIZE, N * FRAME_PARTITION_FRAME_SIZE)` of the
 * partition — same addressing scheme the old AVR firmware used against its
 * external W25Q128 (see the top-level README's "Frame storage" section),
 * just against an on-chip partition instead of an external SPI chip.
 *
 * @note Thread-safe: frame_partition_read()/frame_partition_write() may be called
 *       from different tasks concurrently (e.g. an LED task reading the
 *       current frame while a future MQTT handler writes an updated one) —
 *       see the @note on frame_partition_write() for why that needs a lock.
 */

#ifndef FRAME_PARTITION_H
#define FRAME_PARTITION_H

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Bytes per frame: 100 LEDs x 3 bytes (BRG), matching the old firmware's layout. */
#define FRAME_PARTITION_FRAME_SIZE 300U

/**
 * @brief Locate the "frames" partition. Call once before any read/write.
 * @return ESP_OK on success; ESP_ERR_NOT_FOUND if partitions.csv doesn't
 *         define a "frames" data partition (subtype 0x40).
 */
esp_err_t frame_partition_init(void);

/**
 * @brief Number of FRAME_PARTITION_FRAME_SIZE-byte slots the partition can hold.
 * @return 0 if frame_partition_init() hasn't been called successfully yet.
 */
uint16_t frame_partition_capacity(void);

/**
 * @brief Number of frames currently considered valid/provisioned, out of the
 *        partition's total ::frame_partition_capacity().
 *
 * Persisted in NVS so it survives reboots; seeded from
 * CONFIG_FRAME_PARTITION_INITIAL_FRAME_COUNT the first time the device boots
 * with nothing stored yet. Callers that pick a frame to display without an
 * explicit frame number (e.g. frame_mngr's disconnected random-rotation
 * loop) should bound their pick with this, not frame_partition_capacity() --
 * frames beyond this count have never been written and just read back
 * whatever is left over in erased flash.
 *
 * @return 0 if frame_partition_init() hasn't been called successfully yet,
 *         or if nothing has ever been provisioned.
 */
uint16_t frame_partition_frame_count(void);

/**
 * @brief Explicitly set the provisioned frame count and persist it to NVS.
 *
 * frame_partition_write() already bumps this automatically whenever it
 * writes a frame number past the current count (the common case: frames are
 * always provisioned contiguously starting at 1). Call this directly only
 * when that assumption doesn't hold -- e.g. a future command that needs to
 * shrink the count after frames are considered stale, or to set it in one
 * shot after a bulk write.
 *
 * @param count New provisioned count, 0..frame_partition_capacity().
 * @return ESP_OK, ESP_ERR_INVALID_STATE (not initialized), ESP_ERR_INVALID_ARG
 *         (count > capacity), or an NVS error.
 */
esp_err_t frame_partition_set_frame_count(uint16_t count);

/**
 * @brief Read one frame into a caller-owned RAM buffer.
 * @param frame_num 1-indexed frame number.
 * @param buf       Destination buffer, at least FRAME_PARTITION_FRAME_SIZE bytes.
 * @param buf_size  Size of @p buf; must be >= FRAME_PARTITION_FRAME_SIZE.
 * @return ESP_OK, ESP_ERR_INVALID_STATE (not initialized), or
 *         ESP_ERR_INVALID_ARG (frame_num out of range or buf_size too small).
 */
esp_err_t frame_partition_read(uint16_t frame_num, uint8_t *buf, size_t buf_size);

/**
 * @brief Overwrite one frame's data in flash.
 *
 * NOR flash can only be erased a whole sector (4096 bytes) at a time, and
 * FRAME_PARTITION_FRAME_SIZE (300) doesn't divide it evenly — some frames
 * straddle a sector boundary. This function reads every sector the frame
 * touches into RAM, patches in the new frame bytes, erases those sectors,
 * and writes the patched content back, so neighbouring frames sharing a
 * sector are preserved.
 *
 * @note Takes an internal lock for the whole read-patch-erase-write
 *       sequence, so a concurrent frame_partition_read() never observes a
 *       half-erased sector.
 *
 * @param frame_num 1-indexed frame number.
 * @param data      Exactly FRAME_PARTITION_FRAME_SIZE bytes of new frame data.
 * @param len       Must equal FRAME_PARTITION_FRAME_SIZE.
 * @return ESP_OK, ESP_ERR_INVALID_STATE, ESP_ERR_INVALID_ARG, ESP_ERR_NO_MEM,
 *         or an esp_partition_erase_range()/esp_partition_write() error.
 */
esp_err_t frame_partition_write(uint16_t frame_num, const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif

#endif // FRAME_PARTITION_H
