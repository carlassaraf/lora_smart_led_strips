/**
 * @file frame_partition.c
 * @brief See frame_partition.h. Sector-safe read/write against the "frames"
 *        data partition (esp_partition API — no external flash chip).
 */

#include <stdlib.h>
#include <string.h>
#include "frame_partition.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "frame_partition";

/** NOR flash erase granularity; esp_partition_erase_range() requires this alignment. */
#define SECTOR_SIZE 4096U

static const esp_partition_t *s_partition;
/** Serializes frame_partition_read()/frame_partition_write() against each other —
 *  a write erases a sector (all bits -> 1) before rewriting it, so a read
 *  landing in that window would see garbage without this lock. */
static SemaphoreHandle_t s_lock;

esp_err_t frame_partition_init(void) {
    s_partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "frames");
    if (!s_partition) {
        ESP_LOGE(TAG, "\"frames\" partition not found - check partitions.csv");
        return ESP_ERR_NOT_FOUND;
    }
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;
    ESP_LOGI(TAG, "\"frames\" partition: %u bytes, capacity %u frames",
             (unsigned)s_partition->size, (unsigned)frame_partition_capacity());
    return ESP_OK;
}

uint16_t frame_partition_capacity(void) {
    if (!s_partition) return 0;
    return (uint16_t)(s_partition->size / FRAME_PARTITION_FRAME_SIZE);
}

static esp_err_t validate(uint16_t frame_num, size_t buf_len, size_t *out_offset) {
    if (!s_partition) return ESP_ERR_INVALID_STATE;
    if (frame_num < 1 || frame_num > frame_partition_capacity()) return ESP_ERR_INVALID_ARG;
    if (buf_len < FRAME_PARTITION_FRAME_SIZE) return ESP_ERR_INVALID_ARG;
    *out_offset = (size_t)(frame_num - 1) * FRAME_PARTITION_FRAME_SIZE;
    return ESP_OK;
}

esp_err_t frame_partition_read(uint16_t frame_num, uint8_t *buf, size_t buf_size) {
    size_t offset;
    esp_err_t err = validate(frame_num, buf_size, &offset);
    if (err != ESP_OK) return err;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    err = esp_partition_read(s_partition, offset, buf, FRAME_PARTITION_FRAME_SIZE);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t frame_partition_write(uint16_t frame_num, const uint8_t *data, size_t len) {
    if (len != FRAME_PARTITION_FRAME_SIZE) return ESP_ERR_INVALID_ARG;
    size_t offset;
    esp_err_t err = validate(frame_num, len, &offset);
    if (err != ESP_OK) return err;

    /* The frame may straddle a sector boundary (300 doesn't divide 4096
     * evenly) - read/erase/write every sector it touches, not just one. */
    size_t first_sector = (offset / SECTOR_SIZE) * SECTOR_SIZE;
    size_t last_sector   = ((offset + FRAME_PARTITION_FRAME_SIZE - 1) / SECTOR_SIZE) * SECTOR_SIZE;
    size_t span          = last_sector - first_sector + SECTOR_SIZE;

    uint8_t *sector_buf = malloc(span);
    if (!sector_buf) return ESP_ERR_NO_MEM;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    err = esp_partition_read(s_partition, first_sector, sector_buf, span);
    if (err == ESP_OK) {
        memcpy(sector_buf + (offset - first_sector), data, FRAME_PARTITION_FRAME_SIZE);
        err = esp_partition_erase_range(s_partition, first_sector, span);
    }
    if (err == ESP_OK) {
        err = esp_partition_write(s_partition, first_sector, sector_buf, span);
    }
    xSemaphoreGive(s_lock);

    free(sector_buf);
    return err;
}
