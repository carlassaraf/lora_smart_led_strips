/**
 * @file frame_partition.h
 * @brief Read access to LED frames stored in two A/B data partitions
 *        ("frames_0"/"frames_1", see ../../../partitions.csv), plus the write
 *        side used to load new frames into the inactive slot over the air.
 *
 * Each slot holds one **frames image**: a 32-byte header followed by
 * `count` frames packed back to back. Frame N (1-indexed) is at
 * `FRAME_PARTITION_HEADER_SIZE + (N-1) * FRAME_PARTITION_FRAME_SIZE`.
 * The header makes the slot self-describing (count, content version,
 * CRC32 of the frame data), so the frame count lives with the content
 * rather than in NVS. tools/build_frames_blob.py builds images in this
 * format. See docs/ARCHITECTURE.md §12.11 and §12.12.4.
 *
 * Which slot is active is stored in NVS. At boot the active slot's CRC is
 * checked; if it's corrupt, the other slot is used instead.
 *
 * @note Thread-safe: reads, inactive-slot writes and activation are
 *       serialized by an internal lock.
 */

#ifndef FRAME_PARTITION_H
#define FRAME_PARTITION_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Bytes per frame: 100 logical LEDs x 3 bytes (BRG). */
#define FRAME_PARTITION_FRAME_SIZE 300U

/** @brief Size of the frames image header at the start of each slot. */
#define FRAME_PARTITION_HEADER_SIZE 32U

/** @brief Header magic: "FRMS" little-endian. */
#define FRAME_PARTITION_MAGIC 0x534D5246UL

/** @brief Header format version understood by this firmware. */
#define FRAME_PARTITION_FORMAT 1U

/** @brief On-flash header layout (little-endian, 32 bytes). */
typedef struct __attribute__((packed)) {
    uint32_t magic;       /**< FRAME_PARTITION_MAGIC */
    uint16_t format;      /**< FRAME_PARTITION_FORMAT */
    uint16_t frame_size;  /**< Must equal FRAME_PARTITION_FRAME_SIZE */
    uint16_t count;       /**< Number of frames in the image */
    uint16_t reserved0;
    uint32_t version;     /**< Content version, chosen by whoever builds the image */
    uint32_t crc32;       /**< CRC-32 (zlib) of the count * frame_size bytes after the header */
    uint8_t  reserved[12];
} frame_partition_header_t;

_Static_assert(sizeof(frame_partition_header_t) == FRAME_PARTITION_HEADER_SIZE, "header must be 32 bytes");

/**
 * @brief Locate both slots, pick the active one (from NVS, falling back to
 *        the other slot if the active one fails its CRC). Initializes the
 *        default NVS partition if nobody has yet.
 * @return ESP_OK if the partitions exist (even if neither holds valid
 *         frames -- then the frame count is 0); ESP_ERR_NOT_FOUND if
 *         partitions.csv lacks them.
 */
esp_err_t frame_partition_init(void);

/** @brief Frames in the active image (0 if no valid image). */
uint16_t frame_partition_frame_count(void);

/** @brief How many frames one slot could hold. */
uint16_t frame_partition_capacity(void);

/** @brief Content version of the active image (0 if none). */
uint32_t frame_partition_version(void);

/** @brief CRC32 of the active image's frame data (0 if none). */
uint32_t frame_partition_crc(void);

/** @brief Active slot index (0 or 1). */
uint8_t frame_partition_active_slot(void);

/**
 * @brief Read one frame of the active image into a caller-owned buffer.
 * @param frame_num 1-indexed, 1..frame_partition_frame_count().
 * @param buf       At least FRAME_PARTITION_FRAME_SIZE bytes.
 * @param buf_size  Size of @p buf.
 * @return ESP_OK, ESP_ERR_INVALID_STATE (no valid image) or ESP_ERR_INVALID_ARG.
 */
esp_err_t frame_partition_read(uint16_t frame_num, uint8_t *buf, size_t buf_size);

/**
 * @brief Erase the inactive slot to receive a new image of @p total_size
 *        bytes (header included).
 * @return ESP_OK, ESP_ERR_INVALID_SIZE if it doesn't fit, or a flash error.
 */
esp_err_t frame_partition_inactive_begin(size_t total_size);

/** @brief Write a chunk of the new image into the (already erased) inactive slot, at any offset. */
esp_err_t frame_partition_inactive_write(size_t offset, const uint8_t *data, size_t len);

/**
 * @brief Validate the image in the inactive slot (header + CRC).
 * @param out_version Optional: the image's content version.
 * @return ESP_OK if valid, ESP_ERR_INVALID_CRC / ESP_ERR_INVALID_VERSION otherwise.
 */
esp_err_t frame_partition_inactive_validate(uint32_t *out_version);

/**
 * @brief Version of a valid image waiting in the inactive slot, or 0. Units
 *        report it so the backend knows when every unit has new frames
 *        ready to activate (§12.12.4).
 */
uint32_t frame_partition_inactive_version(void);

/**
 * @brief Make the inactive slot active (only if it validates), persisting
 *        the choice in NVS. Takes effect for every following read.
 */
esp_err_t frame_partition_activate_inactive(void);

#ifdef __cplusplus
}
#endif

#endif // FRAME_PARTITION_H
