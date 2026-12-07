/**
 * @file frame_partition.c
 * @brief See frame_partition.h. A/B frames slots with a self-describing
 *        header, active slot persisted in NVS.
 */

#include <string.h>
#include "frame_partition.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_rom_crc.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "frame_partition";

#define NVS_NAMESPACE  "frame_part"
#define NVS_KEY_ACTIVE "active"

/** Chunk size for CRC passes over flash (stack buffer). */
#define CRC_CHUNK 512U

static const esp_partition_t *s_slot[2];
static SemaphoreHandle_t s_lock;
static uint8_t s_active;              /**< Index into s_slot of the image being read. */
static bool s_active_valid;           /**< False if neither slot held a valid image. */
static frame_partition_header_t s_hdr; /**< Header of the active image (valid if s_active_valid). */

/** @brief Read and fully validate one slot's image. */
static esp_err_t validate_slot(uint8_t slot, frame_partition_header_t *out) {
    const esp_partition_t *p = s_slot[slot];
    if (!p) return ESP_ERR_NOT_FOUND;
    frame_partition_header_t hdr;
    esp_err_t err = esp_partition_read(p, 0, &hdr, sizeof(hdr));
    if (err != ESP_OK) return err;
    if (hdr.magic != FRAME_PARTITION_MAGIC || hdr.format != FRAME_PARTITION_FORMAT ||
        hdr.frame_size != FRAME_PARTITION_FRAME_SIZE) {
        return ESP_ERR_INVALID_VERSION;
    }
    size_t data_len = (size_t)hdr.count * FRAME_PARTITION_FRAME_SIZE;
    if (hdr.count == 0 || FRAME_PARTITION_HEADER_SIZE + data_len > p->size) {
        return ESP_ERR_INVALID_SIZE;
    }
    uint8_t buf[CRC_CHUNK];
    uint32_t crc = 0;
    for (size_t off = 0; off < data_len; off += CRC_CHUNK) {
        size_t n = (data_len - off) < CRC_CHUNK ? (data_len - off) : CRC_CHUNK;
        err = esp_partition_read(p, FRAME_PARTITION_HEADER_SIZE + off, buf, n);
        if (err != ESP_OK) return err;
        crc = esp_rom_crc32_le(crc, buf, n);
    }
    if (crc != hdr.crc32) return ESP_ERR_INVALID_CRC;
    if (out) *out = hdr;
    return ESP_OK;
}

static esp_err_t persist_active(uint8_t slot) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_u8(h, NVS_KEY_ACTIVE, slot);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

esp_err_t frame_partition_init(void) {
    s_slot[0] = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "frames_0");
    s_slot[1] = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "frames_1");
    if (!s_slot[0] || !s_slot[1]) {
        ESP_LOGE(TAG, "frames_0/frames_1 partitions not found - check partitions.csv");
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

    uint8_t preferred = 0;
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, NVS_KEY_ACTIVE, &preferred);
        nvs_close(h);
    }
    preferred = preferred ? 1 : 0;

    s_active_valid = false;
    for (int attempt = 0; attempt < 2 && !s_active_valid; ++attempt) {
        uint8_t slot = attempt == 0 ? preferred : (uint8_t)(1 - preferred);
        err = validate_slot(slot, &s_hdr);
        if (err == ESP_OK) {
            s_active = slot;
            s_active_valid = true;
            if (attempt == 1) {
                ESP_LOGW(TAG, "frames_%u invalid, falling back to frames_%u", preferred, slot);
                persist_active(slot);
            }
        } else {
            ESP_LOGW(TAG, "frames_%u has no valid image (%s)", slot, esp_err_to_name(err));
        }
    }
    if (!s_active_valid) {
        s_active = preferred;
        memset(&s_hdr, 0, sizeof(s_hdr));
        ESP_LOGE(TAG, "No valid frames image in either slot");
    } else {
        ESP_LOGI(TAG, "frames_%u active: %u frames, version %lu, crc %08lx",
                 s_active, s_hdr.count, (unsigned long)s_hdr.version, (unsigned long)s_hdr.crc32);
    }
    return ESP_OK;
}

uint16_t frame_partition_frame_count(void) { return s_active_valid ? s_hdr.count : 0; }
uint32_t frame_partition_version(void) { return s_active_valid ? s_hdr.version : 0; }
uint32_t frame_partition_crc(void) { return s_active_valid ? s_hdr.crc32 : 0; }
uint8_t frame_partition_active_slot(void) { return s_active; }

uint16_t frame_partition_capacity(void) {
    if (!s_slot[0]) return 0;
    return (uint16_t)((s_slot[0]->size - FRAME_PARTITION_HEADER_SIZE) / FRAME_PARTITION_FRAME_SIZE);
}

esp_err_t frame_partition_read(uint16_t frame_num, uint8_t *buf, size_t buf_size) {
    if (!s_lock || !s_active_valid) return ESP_ERR_INVALID_STATE;
    if (frame_num < 1 || frame_num > s_hdr.count || !buf || buf_size < FRAME_PARTITION_FRAME_SIZE) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t offset = FRAME_PARTITION_HEADER_SIZE + (size_t)(frame_num - 1) * FRAME_PARTITION_FRAME_SIZE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = esp_partition_read(s_slot[s_active], offset, buf, FRAME_PARTITION_FRAME_SIZE);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t frame_partition_inactive_begin(size_t total_size) {
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    const esp_partition_t *p = s_slot[1 - s_active];
    if (total_size > p->size) return ESP_ERR_INVALID_SIZE;
    size_t erase = (total_size + p->erase_size - 1) / p->erase_size * p->erase_size;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = esp_partition_erase_range(p, 0, erase);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t frame_partition_inactive_write(size_t offset, const uint8_t *data, size_t len) {
    if (!s_lock || !data) return ESP_ERR_INVALID_ARG;
    const esp_partition_t *p = s_slot[1 - s_active];
    if (offset + len > p->size) return ESP_ERR_INVALID_SIZE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = esp_partition_write(p, offset, data, len);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t frame_partition_inactive_validate(uint32_t *out_version) {
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    frame_partition_header_t hdr;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = validate_slot((uint8_t)(1 - s_active), &hdr);
    xSemaphoreGive(s_lock);
    if (err == ESP_OK && out_version) *out_version = hdr.version;
    return err;
}

uint32_t frame_partition_inactive_version(void) {
    uint32_t v = 0;
    return frame_partition_inactive_validate(&v) == ESP_OK ? v : 0;
}

esp_err_t frame_partition_activate_inactive(void) {
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    uint8_t next = (uint8_t)(1 - s_active);
    frame_partition_header_t hdr;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = validate_slot(next, &hdr);
    if (err == ESP_OK) {
        err = persist_active(next);
        if (err == ESP_OK) {
            s_active = next;
            s_hdr = hdr;
            s_active_valid = true;
        }
    }
    xSemaphoreGive(s_lock);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Activated frames_%u (version %lu, %u frames)", next, (unsigned long)hdr.version, hdr.count);
    }
    return err;
}
