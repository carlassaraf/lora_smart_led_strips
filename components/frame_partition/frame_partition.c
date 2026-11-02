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
#include "nvs_flash.h"
#include "nvs.h"
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "frame_partition";

/** NOR flash erase granularity; esp_partition_erase_range() requires this alignment. */
#define SECTOR_SIZE 4096U

/** NVS namespace/key persisting the provisioned frame count across reboots. */
#define NVS_NAMESPACE "frame_part"
#define NVS_KEY_COUNT "count"

static const esp_partition_t *s_partition;
/** Serializes frame_partition_read()/frame_partition_write() against each other —
 *  a write erases a sector (all bits -> 1) before rewriting it, so a read
 *  landing in that window would see garbage without this lock. Also guards
 *  s_frame_count, kept in step with the NVS-persisted value. */
static SemaphoreHandle_t s_lock;
static uint16_t s_frame_count;

static esp_err_t persist_frame_count(uint16_t count) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;
    err = nvs_set_u16(handle, NVS_KEY_COUNT, count);
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    return err;
}

esp_err_t frame_partition_init(void) {
    s_partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "frames_0");
    if (!s_partition) {
        ESP_LOGE(TAG, "\"frames_0\" partition not found - check partitions.csv");
        return ESP_ERR_NOT_FOUND;
    }
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    nvs_handle_t handle;
    esp_err_t open_err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (open_err == ESP_OK) {
        esp_err_t get_err = nvs_get_u16(handle, NVS_KEY_COUNT, &s_frame_count);
        nvs_close(handle);
        if (get_err == ESP_ERR_NVS_NOT_FOUND) {
            uint16_t cap = frame_partition_capacity();
            uint16_t initial = CONFIG_FRAME_PARTITION_INITIAL_FRAME_COUNT;
            s_frame_count = initial > cap ? cap : initial;
            persist_frame_count(s_frame_count);
            ESP_LOGI(TAG, "No frame count stored yet, seeding %u from Kconfig default", (unsigned)s_frame_count);
        } else if (get_err != ESP_OK) {
            ESP_LOGE(TAG, "nvs_get_u16(count) failed: %s", esp_err_to_name(get_err));
        }
    } else {
        ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(open_err));
    }

    ESP_LOGI(TAG, "\"frames\" partition: %u bytes, capacity %u frames, %u provisioned",
             (unsigned)s_partition->size, (unsigned)frame_partition_capacity(), (unsigned)s_frame_count);
    return ESP_OK;
}

uint16_t frame_partition_frame_count(void) {
    return s_frame_count;
}

esp_err_t frame_partition_set_frame_count(uint16_t count) {
    if (!s_partition) return ESP_ERR_INVALID_STATE;
    if (count > frame_partition_capacity()) return ESP_ERR_INVALID_ARG;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_frame_count = count;
    esp_err_t err = persist_frame_count(count);
    xSemaphoreGive(s_lock);
    return err;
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

    if (err == ESP_OK && frame_num > s_frame_count) {
        frame_partition_set_frame_count(frame_num);
    }
    return err;
}
