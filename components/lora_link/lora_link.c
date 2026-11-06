/**
 * @file lora_link.c
 * @brief See lora_link.h.
 *
 * Packet: header (15 bytes) | payload | MIC (4 bytes, HMAC-SHA256 truncated).
 */

#include <string.h>
#include <stdlib.h>
#include <sys/time.h>
#include "lora_link.h"
#include "sx127x.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "nvs.h"
#include "esp_console.h"
#include "mbedtls/md.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

ESP_EVENT_DEFINE_BASE(LORA_EVENT);

static const char *TAG = "lora_link";

#define PROTO_VERSION   1
#define TYPE_BEACON     1
#define TYPE_SCENE      2
#define TYPE_STATUS_REQ 3
#define TYPE_STATUS     4

#define MIC_LEN          4
#define MAX_UNITS        24
#define IDLE_WAKE_MS     1000 /* longest sleep with nothing scheduled: also re-checks the radio if a DIO0 edge was missed */
#define STATUS_WAIT_MS   1200 /* request TX + slave reads sensors (~160 ms) + reply TX (~210 ms at SF7) */
#define MISSES_OFFLINE   2
#define LARGE_CORRECTION_US 50000

typedef struct __attribute__((packed)) {
    uint8_t  ver;
    uint8_t  type;
    uint8_t  flags;
    uint16_t inst;
    uint16_t src_group;
    uint8_t  src_unit;
    uint16_t dst_group;
    uint8_t  dst_unit;
    uint16_t boot;
    uint16_t seq;
} hdr_t;

/** BEACON and SCENE payload. */
typedef struct __attribute__((packed)) {
    int64_t      clock_ms; /**< Master clock right before TX started */
    lora_scene_t scene;
} scene_payload_t;

_Static_assert(sizeof(hdr_t) == 15, "LoRa header is a wire format");
_Static_assert(sizeof(hdr_t) + sizeof(scene_payload_t) + MIC_LEN <= 200, "scene packet too long");
_Static_assert(sizeof(hdr_t) + sizeof(lora_unit_status_t) + MIC_LEN <= 200, "status packet too long");

typedef enum { Q_SCENE, Q_STATUS, Q_ROLLCALL } qtype_t;
typedef struct {
    qtype_t type;
    uint8_t unit;
    lora_scene_t scene;
} qitem_t;

static lora_role_t s_role;
static uint16_t s_inst, s_group;
static uint8_t s_unit;
static uint16_t s_boot;
static uint16_t s_seq;
static uint8_t s_key[16];
static uint32_t s_freq;
static QueueHandle_t s_queue;
static lora_scene_provider_t s_scene_provider;
static lora_status_builder_t s_status_builder;
static bool s_started;

/* Slave clock alignment. */
static volatile int64_t s_offset_us;
static volatile bool s_synced;
static volatile int16_t s_last_correction_ms;
static volatile int16_t s_last_rssi;
static volatile int8_t s_last_snr;
static bool s_utc;

/* Diagnostics (`lora` shell command). */
static struct {
    uint32_t sent[5];          /**< By packet type (TYPE_*) */
    uint32_t tx_fail;
    uint32_t accepted;
    uint32_t rej_short, rej_mic, rej_header, rej_replay;
} s_stats;

/* Replay protection: last (boot, seq) per sender unit (0 = master). */
static struct { bool seen; uint16_t boot; uint16_t seq; } s_replay[MAX_UNITS + 1];

/* ------------------------------------------------------------------ */

int64_t lora_link_clock_ms(void) {
    if (s_started && s_role == LORA_ROLE_SLAVE) {
        return (esp_timer_get_time() + s_offset_us) / 1000;
    }
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

void lora_link_set_clock_is_utc(bool utc) { s_utc = utc; }
bool lora_link_clock_synced(void) { return s_role == LORA_ROLE_MASTER ? true : s_synced; }
int16_t lora_link_last_clock_correction_ms(void) { return s_last_correction_ms; }
uint32_t lora_link_frequency_hz(void) { return s_freq; }

void lora_link_last_signal(int16_t *rssi_dbm, int8_t *snr_db) {
    if (rssi_dbm) *rssi_dbm = s_last_rssi;
    if (snr_db) *snr_db = s_last_snr;
}

static void mic(const uint8_t *data, size_t len, uint8_t out[MIC_LEN]) {
    uint8_t full[32];
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), s_key, sizeof(s_key), data, len, full);
    memcpy(out, full, MIC_LEN);
}

static bool parse_key(const char *hex) {
    if (strlen(hex) != 32) return false;
    for (int i = 0; i < 16; ++i) {
        char b[3] = { hex[2 * i], hex[2 * i + 1], 0 };
        char *end = NULL;
        long v = strtol(b, &end, 16);
        if (*end) return false;
        s_key[i] = (uint8_t)v;
    }
    return true;
}

static uint16_t next_boot_counter(void) {
    nvs_handle_t h;
    uint16_t boot = 0;
    if (nvs_open("lora", NVS_READWRITE, &h) == ESP_OK) {
        nvs_get_u16(h, "boot", &boot);
        boot++;
        nvs_set_u16(h, "boot", boot);
        nvs_commit(h);
        nvs_close(h);
    } else {
        boot = (uint16_t)esp_random();
    }
    return boot;
}

/** @brief Build header + payload + MIC into @p buf; returns total length. */
static size_t build(uint8_t *buf, uint8_t type, uint8_t dst_unit, const void *payload, size_t plen) {
    hdr_t h = {
        .ver = PROTO_VERSION, .type = type, .flags = 0,
        .inst = s_inst, .src_group = s_group, .src_unit = s_unit,
        .dst_group = s_group, .dst_unit = dst_unit,
        .boot = s_boot, .seq = ++s_seq,
    };
    memcpy(buf, &h, sizeof(h));
    if (plen) memcpy(buf + sizeof(h), payload, plen);
    size_t len = sizeof(h) + plen;
    mic(buf, len, buf + len);
    return len + MIC_LEN;
}

static void send_and_listen(const uint8_t *buf, size_t len) {
    uint32_t timeout = sx127x_airtime_us(len) / 1000 + 200;
    esp_err_t err = sx127x_transmit(buf, len, timeout, NULL);
    uint8_t type = ((const hdr_t *)buf)->type;
    if (err != ESP_OK) {
        s_stats.tx_fail++;
        ESP_LOGW(TAG, "TX failed: %s", esp_err_to_name(err));
    } else if (type < 5) {
        s_stats.sent[type]++;
    }
    sx127x_start_rx();
}

/** @brief Master: BEACON/SCENE with the current clock stamped in last. */
static void send_scene_packet(uint8_t type, const lora_scene_t *scene) {
    scene_payload_t p = { .scene = *scene };
    uint8_t buf[sizeof(hdr_t) + sizeof(p) + MIC_LEN];
    p.clock_ms = lora_link_clock_ms();
    size_t len = build(buf, type, 0xFF, &p, sizeof(p));
    send_and_listen(buf, len);
    ESP_LOGI(TAG, "Sent %s v%lu (%u bytes)", type == TYPE_BEACON ? "beacon" : "scene",
             (unsigned long)scene->state.version, (unsigned)len);
}

static bool accept_replay(uint8_t unit, uint16_t boot, uint16_t seq) {
    if (unit > MAX_UNITS) return false;
    if (!s_replay[unit].seen || s_replay[unit].boot != boot || (int16_t)(seq - s_replay[unit].seq) > 0) {
        s_replay[unit].seen = true;
        s_replay[unit].boot = boot;
        s_replay[unit].seq = seq;
        return true;
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* Slave side                                                          */
/* ------------------------------------------------------------------ */

static void slave_align_clock(const scene_payload_t *p, size_t pkt_len, const sx127x_rx_info_t *info) {
    int64_t master_at_rx_us = p->clock_ms * 1000 + sx127x_airtime_us(pkt_len);
    int64_t target = master_at_rx_us - info->rx_done_us;
    int64_t corr = target - s_offset_us;
    if (!s_synced || llabs(corr) > LARGE_CORRECTION_US) {
        s_offset_us = target; /* first sync, or a jump (master rebooted / SNTP stepped) */
    } else {
        s_offset_us += corr / 4; /* smooth small corrections */
    }
    s_last_correction_ms = (int16_t)(corr / 1000 > 32767 ? 32767 : (corr / 1000 < -32768 ? -32768 : corr / 1000));
    if (!s_synced) {
        s_synced = true;
        ESP_LOGI(TAG, "Clock aligned to master");
        esp_event_post(LORA_EVENT, LORA_EVENT_LINK_UP, NULL, 0, pdMS_TO_TICKS(50));
    }
}

static void slave_handle(const uint8_t *buf, size_t len, const sx127x_rx_info_t *info) {
    const hdr_t *h = (const hdr_t *)buf;
    if (h->src_unit != 0) return; /* slaves only listen to their master */
    size_t plen = len - sizeof(hdr_t) - MIC_LEN;
    const uint8_t *payload = buf + sizeof(hdr_t);

    if ((h->type == TYPE_BEACON || h->type == TYPE_SCENE) && plen == sizeof(scene_payload_t)) {
        scene_payload_t p;
        memcpy(&p, payload, sizeof(p));
        s_last_rssi = info->rssi_dbm;
        s_last_snr = info->snr_db;
        ESP_LOGI(TAG, "Got %s v%lu from master, RSSI %d dBm, SNR %d dB", h->type == TYPE_BEACON ? "beacon" : "scene",
                 (unsigned long)p.scene.state.version, info->rssi_dbm, info->snr_db);
        slave_align_clock(&p, len, info);
        esp_event_post(LORA_EVENT, LORA_EVENT_SCENE, &p.scene, sizeof(p.scene), pdMS_TO_TICKS(50));
    } else if (h->type == TYPE_STATUS_REQ && h->dst_unit == s_unit) {
        lora_unit_status_t st = {0};
        if (s_status_builder) s_status_builder(&st);
        uint8_t out[sizeof(hdr_t) + sizeof(st) + MIC_LEN];
        size_t n = build(out, TYPE_STATUS, 0, &st, sizeof(st));
        vTaskDelay(pdMS_TO_TICKS(5)); /* let the master switch back to RX */
        send_and_listen(out, n);
    }
}

/* ------------------------------------------------------------------ */
/* Master side                                                         */
/* ------------------------------------------------------------------ */

static struct {
    uint32_t to_poll;      /**< Bit u = unit u still to poll this round */
    uint8_t  current;      /**< Unit being waited on (0 = none) */
    int64_t  deadline_us;
    bool     answered_ever[MAX_UNITS + 1];
    uint8_t  misses[MAX_UNITS + 1];
} s_poll;

static void master_unit_answered(uint8_t unit) {
    s_poll.answered_ever[unit] = true;
    s_poll.misses[unit] = 0;
    if (s_poll.current == unit) s_poll.current = 0;
}

static void master_handle(const uint8_t *buf, size_t len, const sx127x_rx_info_t *info) {
    const hdr_t *h = (const hdr_t *)buf;
    size_t plen = len - sizeof(hdr_t) - MIC_LEN;
    if (h->type != TYPE_STATUS || h->dst_unit != 0 || h->src_unit == 0 || h->src_unit > MAX_UNITS) return;
    if (plen != sizeof(lora_unit_status_t)) return;
    lora_status_event_t ev = { .unit = h->src_unit, .rssi_dbm = info->rssi_dbm, .snr_db = info->snr_db };
    memcpy(&ev.status, buf + sizeof(hdr_t), sizeof(ev.status));
    master_unit_answered(h->src_unit);
    esp_event_post(LORA_EVENT, LORA_EVENT_STATUS, &ev, sizeof(ev), pdMS_TO_TICKS(50));
}

/** @brief Give up on the unit being polled once its reply window has passed.
 *         Runs every loop, so a pending scene can never leave a poll stuck. */
static void master_poll_timeout(void) {
    if (!s_poll.current || esp_timer_get_time() < s_poll.deadline_us) return;
    uint8_t u = s_poll.current;
    s_poll.current = 0;
    if (s_poll.misses[u] < 255) s_poll.misses[u]++;
    if (s_poll.answered_ever[u] && s_poll.misses[u] == MISSES_OFFLINE) {
        esp_event_post(LORA_EVENT, LORA_EVENT_UNIT_OFFLINE, &u, sizeof(u), pdMS_TO_TICKS(50));
    }
}

/** @brief Send the next status request, if none is in flight. */
static void master_poll_start(void) {
    if (s_poll.current || !s_poll.to_poll) return;
    uint8_t u = (uint8_t)__builtin_ctz(s_poll.to_poll);
    s_poll.to_poll &= ~(1UL << u);
    uint8_t out[sizeof(hdr_t) + MIC_LEN];
    size_t n = build(out, TYPE_STATUS_REQ, u, NULL, 0);
    send_and_listen(out, n);
    s_poll.current = u;
    s_poll.deadline_us = esp_timer_get_time() + (int64_t)STATUS_WAIT_MS * 1000;
}

/* ------------------------------------------------------------------ */

/** @brief Earliest time the link task has something to do, given the master's schedule. */
static int64_t next_wake_us(int64_t now, int scene_repeats_left, int64_t next_repeat,
                            int64_t next_beacon, int64_t next_rollcall) {
    int64_t wake = now + (int64_t)IDLE_WAKE_MS * 1000;
    if (uxQueueMessagesWaiting(s_queue)) return now;
    if (s_role != LORA_ROLE_MASTER) return wake;
    if (s_poll.current) {
        /* Scenes, beacons and polls wait for the reply (an RX wakes us) or its deadline. */
        return s_poll.deadline_us < wake ? s_poll.deadline_us : wake;
    }
    if (scene_repeats_left > 0 && next_repeat < wake) wake = next_repeat;
    if (next_beacon < wake) wake = next_beacon;
    if (scene_repeats_left == 0) {
        if (s_poll.to_poll) return now;
        if (next_rollcall < wake) wake = next_rollcall;
    }
    return wake;
}

/** @brief Integrity, addressing and replay checks. Rejections are logged:
 *         they're how a wrong key, installation or group shows up. */
static bool verify(const uint8_t *buf, size_t len, const sx127x_rx_info_t *info) {
    if (len < sizeof(hdr_t) + MIC_LEN) {
        s_stats.rej_short++;
        ESP_LOGW(TAG, "Rejected %u-byte packet: too short (RSSI %d)", (unsigned)len, info->rssi_dbm);
        return false;
    }
    uint8_t m[MIC_LEN];
    mic(buf, len - MIC_LEN, m);
    if (memcmp(m, buf + len - MIC_LEN, MIC_LEN) != 0) {
        s_stats.rej_mic++;
        ESP_LOGW(TAG, "Rejected packet: bad MIC (another network key, or foreign traffic; RSSI %d)", info->rssi_dbm);
        return false;
    }
    const hdr_t *h = (const hdr_t *)buf;
    if (h->dst_unit != 0xFF && h->dst_unit != s_unit) return false; /* for another unit: normal, not counted */
    if (h->ver != PROTO_VERSION || h->inst != s_inst || h->dst_group != s_group || h->src_group != s_group) {
        s_stats.rej_header++;
        ESP_LOGW(TAG, "Rejected packet from %u/G%02u/U%02u (ver %u, type %u): not this installation/group",
                 h->inst, h->src_group, h->src_unit, h->ver, h->type);
        return false;
    }
    if (!accept_replay(h->src_unit, h->boot, h->seq)) {
        s_stats.rej_replay++;
        ESP_LOGD(TAG, "Dropped repeat from U%02u (boot %u, seq %u)", h->src_unit, h->boot, h->seq);
        return false;
    }
    s_stats.accepted++;
    return true;
}

static void link_task(void *arg) {
    (void)arg;
    uint8_t rx[SX127X_MAX_PAYLOAD];
    int64_t now = esp_timer_get_time();
    int64_t next_beacon = now + 2000000;
    int64_t next_rollcall = now + 15000000;
    int scene_repeats_left = 0;
    int64_t next_repeat = 0;
    lora_scene_t pending_scene;

    sx127x_start_rx();
    while (1) {
        now = esp_timer_get_time();

        qitem_t item;
        while (xQueueReceive(s_queue, &item, 0) == pdTRUE) {
            if (item.type == Q_SCENE) {
                pending_scene = item.scene;
                scene_repeats_left = CONFIG_LORA_SCENE_REPEATS;
                next_repeat = now;
            } else if (item.type == Q_STATUS) {
                if (item.unit >= 1 && item.unit <= MAX_UNITS) s_poll.to_poll |= 1UL << item.unit;
            } else if (item.type == Q_ROLLCALL) {
                s_poll.to_poll |= 0x1FFFFFEUL; /* units 1..24 */
            }
        }

        if (s_role == LORA_ROLE_MASTER) {
            master_poll_timeout();
            if (scene_repeats_left > 0 && now >= next_repeat && !s_poll.current) {
                send_scene_packet(TYPE_SCENE, &pending_scene);
                scene_repeats_left--;
                next_repeat = esp_timer_get_time() + (150 + (esp_random() % 150)) * 1000LL;
            } else if (now >= next_beacon && !s_poll.current) {
                lora_scene_t sc;
                if (s_scene_provider && s_scene_provider(&sc)) send_scene_packet(TYPE_BEACON, &sc);
                next_beacon = now + (int64_t)CONFIG_LORA_BEACON_MS * 1000;
            } else if (scene_repeats_left == 0) {
                if (now >= next_rollcall) {
                    s_poll.to_poll |= 0x1FFFFFEUL;
                    next_rollcall = now + (int64_t)CONFIG_LORA_ROLLCALL_MS * 1000;
                }
                master_poll_start();
            }
        }

        /* Sleep until a packet (DIO0), new work (sx127x_wake) or the next scheduled action. */
        now = esp_timer_get_time();
        int64_t wake = next_wake_us(now, scene_repeats_left, next_repeat, next_beacon, next_rollcall);
        uint32_t wait_ms = wake <= now ? 0 : (uint32_t)((wake - now + 999) / 1000);
        size_t len = 0;
        sx127x_rx_info_t info;
        esp_err_t err = sx127x_receive(rx, sizeof(rx), &len, &info, wait_ms);
        if (err == ESP_OK) {
            if (verify(rx, len, &info)) {
                if (s_role == LORA_ROLE_MASTER) master_handle(rx, len, &info);
                else slave_handle(rx, len, &info);
            }
        } else if (err == ESP_ERR_INVALID_CRC) {
            ESP_LOGD(TAG, "Dropped packet with bad CRC");
        }
    }
}

static int cmd_lora(int argc, char **argv) {
    if (argc >= 2 && strcmp(argv[1], "poll") == 0) {
        sx127x_set_polling(true);
        printf("LORA polling=1 (DIO0 ignored until 'lora irq' or reboot)\n");
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "irq") == 0) {
        sx127x_set_polling(false);
        printf("LORA polling=%d\n", sx127x_dio0_status() == SX127X_DIO0_OK ? 0 : 1);
        return 0;
    }
    if (argc >= 2) {
        printf("Usage: lora | lora poll | lora irq\n");
        return 1;
    }
    static const char *const dio0_names[] = { "unused", "ok", "fault" };
    sx127x_diag_t d;
    sx127x_get_diag(&d);
    printf("LORA role=%s inst=%u group=%u unit=%u freq=%lu sf=%d synced=%d rssi=%d snr=%d\n",
           s_role == LORA_ROLE_MASTER ? "master" : "slave", s_inst, s_group, s_unit, (unsigned long)s_freq,
           CONFIG_LORA_SF, lora_link_clock_synced(), s_last_rssi, s_last_snr);
    printf("LORA sent beacon=%lu scene=%lu status_req=%lu status=%lu tx_fail=%lu\n",
           (unsigned long)s_stats.sent[TYPE_BEACON], (unsigned long)s_stats.sent[TYPE_SCENE],
           (unsigned long)s_stats.sent[TYPE_STATUS_REQ], (unsigned long)s_stats.sent[TYPE_STATUS],
           (unsigned long)s_stats.tx_fail);
    printf("LORA received accepted=%lu rej_short=%lu rej_mic=%lu rej_header=%lu repeats=%lu\n",
           (unsigned long)s_stats.accepted, (unsigned long)s_stats.rej_short, (unsigned long)s_stats.rej_mic,
           (unsigned long)s_stats.rej_header, (unsigned long)s_stats.rej_replay);
    printf("LORA radio tx_ok=%lu tx_timeout=%lu rx_ok=%lu rx_crc=%lu resets=%lu restore_failures=%lu\n",
           (unsigned long)d.tx_ok, (unsigned long)d.tx_timeout, (unsigned long)d.rx_ok, (unsigned long)d.rx_crc,
           (unsigned long)d.radio_resets, (unsigned long)d.restore_failures);
    printf("LORA dio0 test=%s polling=%d edges=%lu level=%d\n",
           dio0_names[d.dio0 <= SX127X_DIO0_FAULT ? d.dio0 : 0], d.polling, (unsigned long)d.dio0_edges, d.dio0_level);
    printf("LORA regs opmode=0x%02x irqflags=0x%02x diomap1=0x%02x\n", d.op_mode, d.irq_flags, d.dio_mapping1);
    return 0;
}

esp_err_t lora_link_init(lora_role_t role, uint16_t inst, uint16_t group, uint8_t unit,
                         lora_scene_provider_t scene_provider, lora_status_builder_t status_builder) {
    if (!sx127x_present()) return ESP_ERR_INVALID_STATE;
    if (!parse_key(CONFIG_LORA_NETWORK_KEY)) {
        ESP_LOGE(TAG, "CONFIG_LORA_NETWORK_KEY must be 32 hex digits");
        return ESP_ERR_INVALID_ARG;
    }
    s_role = role;
    s_inst = inst;
    s_group = group;
    s_unit = unit;
    s_scene_provider = scene_provider;
    s_status_builder = status_builder;
    s_boot = next_boot_counter();
    s_seq = (uint16_t)esp_random();

    uint32_t ch = (uint32_t)((group - 1) % CONFIG_LORA_GROUP_CHANNELS);
    s_freq = (uint32_t)CONFIG_LORA_BASE_FREQ_HZ + ch * 200000U;
    sx127x_config_t cfg = {
        .freq_hz = s_freq,
        .sf = CONFIG_LORA_SF,
        .bw_hz = CONFIG_LORA_BW_HZ,
        .cr = 5,
        .tx_power_dbm = CONFIG_LORA_TX_POWER_DBM,
        .sync_word = 0x12,
        .preamble = 8,
    };
    esp_err_t err = sx127x_configure(&cfg);
    if (err != ESP_OK) return err;

    s_queue = xQueueCreate(8, sizeof(qitem_t));
    if (!s_queue) return ESP_ERR_NO_MEM;
    s_started = true;
    const esp_console_cmd_t lora_cmd = {
        .command = "lora",
        .help = "LoRa link diagnostics: lora | lora poll (ignore DIO0) | lora irq (use DIO0 again)",
        .func = cmd_lora,
    };
    esp_console_cmd_register(&lora_cmd);
    if (xTaskCreate(link_task, "lora_link", 6144, NULL, 6, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    ESP_LOGI(TAG, "%s of %u/G%02u on %lu Hz (ch %lu), SF%d BW%d",
             role == LORA_ROLE_MASTER ? "Master" : "Slave", inst, group,
             (unsigned long)s_freq, (unsigned long)ch, CONFIG_LORA_SF, CONFIG_LORA_BW_HZ);
    return ESP_OK;
}

static esp_err_t enqueue(const qitem_t *item) {
    if (xQueueSend(s_queue, item, pdMS_TO_TICKS(50)) != pdTRUE) return ESP_ERR_TIMEOUT;
    sx127x_wake(); /* the link task may be asleep in sx127x_receive() */
    return ESP_OK;
}

esp_err_t lora_link_send_scene(const lora_scene_t *scene) {
    if (!s_queue || !scene || s_role != LORA_ROLE_MASTER) return ESP_ERR_INVALID_STATE;
    qitem_t item = { .type = Q_SCENE, .scene = *scene };
    return enqueue(&item);
}

esp_err_t lora_link_request_status(uint8_t unit) {
    if (!s_queue || s_role != LORA_ROLE_MASTER) return ESP_ERR_INVALID_STATE;
    qitem_t item = { .type = Q_STATUS, .unit = unit };
    return enqueue(&item);
}

esp_err_t lora_link_request_rollcall(void) {
    if (!s_queue || s_role != LORA_ROLE_MASTER) return ESP_ERR_INVALID_STATE;
    qitem_t item = { .type = Q_ROLLCALL };
    return enqueue(&item);
}
