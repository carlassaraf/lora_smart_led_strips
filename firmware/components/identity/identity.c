/**
 * @file identity.c
 * @brief See identity.h.
 *
 * Shell output is meant for both people and the flashing script: lines that
 * start with "ID " or "CHECK " are machine-readable (key=value pairs).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "identity.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_app_desc.h"
#include "esp_console.h"
#include "nvs_flash.h"
#include "nvs.h"

static const char *TAG = "identity";

#define PARTITION       "identity"
#define NAMESPACE       "identity"
/** Writes from the shell are only accepted this long after boot, so changing
 *  a unit's identity takes a deliberate power-cycle (§12.3.2). */
#define WRITE_WINDOW_US (60LL * 1000 * 1000)
#define MAX_CHECKS      8

static identity_t s_id;
static bool s_provisioned;
static char s_hwid[13];
static char s_label[32];

static struct {
    const char *name;
    identity_check_fn fn;
} s_checks[MAX_CHECKS];
static int s_check_count;

static const char *role_name(identity_role_t r) {
    return r == IDENTITY_ROLE_MASTER ? "master" : r == IDENTITY_ROLE_SLAVE ? "slave" : "none";
}

/** @brief Field-level validation shared by boot-time load and `id set`. */
static bool identity_valid(const identity_t *id, char *why, size_t why_len) {
    if (id->inst == 0 || id->inst == 0xFFFF) { snprintf(why, why_len, "inst must be 1..65534"); return false; }
    if (id->group == 0 || id->group == 0xFFFF) { snprintf(why, why_len, "group must be 1..65534"); return false; }
    if (id->unit > IDENTITY_MAX_UNIT) { snprintf(why, why_len, "unit must be 0..%d", IDENTITY_MAX_UNIT); return false; }
    if (id->role != IDENTITY_ROLE_MASTER && id->role != IDENTITY_ROLE_SLAVE) { snprintf(why, why_len, "role must be master or slave"); return false; }
    if ((id->unit == 0) != (id->role == IDENTITY_ROLE_MASTER)) {
        snprintf(why, why_len, "unit 0 must be the master and units 1..%d slaves", IDENTITY_MAX_UNIT);
        return false;
    }
    if (id->leds != 100 && id->leds != 300) { snprintf(why, why_len, "leds must be 100 or 300"); return false; }
    return true;
}

static void make_label(void) {
    if (s_provisioned) {
        snprintf(s_label, sizeof(s_label), "%u/G%02u/U%02u", s_id.inst, s_id.group, s_id.unit);
    } else {
        snprintf(s_label, sizeof(s_label), "UNPROV-%s", s_hwid);
    }
}

static esp_err_t load(void) {
    nvs_handle_t h;
    esp_err_t err = nvs_open_from_partition(PARTITION, NAMESPACE, NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_ERR_NOT_FOUND; /* empty partition */
    if (err != ESP_OK) return err;
    identity_t id = {0};
    uint8_t role = 0;
    err = nvs_get_u16(h, "inst", &id.inst);
    if (err == ESP_OK) err = nvs_get_u16(h, "group", &id.group);
    if (err == ESP_OK) err = nvs_get_u8(h, "unit", &id.unit);
    if (err == ESP_OK) err = nvs_get_u8(h, "role", &role);
    if (err == ESP_OK) err = nvs_get_u16(h, "leds", &id.leds);
    nvs_close(h);
    if (err != ESP_OK) return err;
    id.role = (identity_role_t)role;
    char why[64];
    if (!identity_valid(&id, why, sizeof(why))) {
        ESP_LOGE(TAG, "Stored identity is invalid: %s", why);
        return ESP_ERR_INVALID_STATE;
    }
    s_id = id;
    return ESP_OK;
}

static esp_err_t store(const identity_t *id) {
    nvs_handle_t h;
    esp_err_t err = nvs_open_from_partition(PARTITION, NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_u16(h, "inst", id->inst);
    if (err == ESP_OK) err = nvs_set_u16(h, "group", id->group);
    if (err == ESP_OK) err = nvs_set_u8(h, "unit", id->unit);
    if (err == ESP_OK) err = nvs_set_u8(h, "role", (uint8_t)id->role);
    if (err == ESP_OK) err = nvs_set_u16(h, "leds", id->leds);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static void print_identity(void) {
    if (s_provisioned) {
        printf("ID provisioned=1 inst=%u group=%u unit=%u role=%s leds=%u hwid=%s fw=%s\n",
               s_id.inst, s_id.group, s_id.unit, role_name(s_id.role), s_id.leds, s_hwid,
               esp_app_get_description()->version);
        printf("ID sticker=\"INST %u · G%02u · U%02u · %s · %u\"\n",
               s_id.inst, s_id.group, s_id.unit, s_id.role == IDENTITY_ROLE_MASTER ? "MASTER" : "SLAVE", s_id.leds);
    } else {
        printf("ID provisioned=0 hwid=%s fw=%s\n", s_hwid, esp_app_get_description()->version);
    }
}

static bool write_window_open(void) {
    if (esp_timer_get_time() <= WRITE_WINDOW_US) return true;
    printf("ID error=\"writes are only accepted in the first 60 s after power-up; power-cycle the unit and retry\"\n");
    return false;
}

/** @brief `id set inst=7 group=3 unit=12 role=slave leds=300` */
static int cmd_set(int argc, char **argv) {
    if (!write_window_open()) return 1;
    identity_t id = s_provisioned ? s_id : (identity_t){0};
    for (int i = 2; i < argc; ++i) {
        char *eq = strchr(argv[i], '=');
        if (!eq) { printf("ID error=\"expected key=value, got '%s'\"\n", argv[i]); return 1; }
        *eq = '\0';
        const char *k = argv[i], *v = eq + 1;
        long n = strtol(v, NULL, 10);
        if (strcmp(k, "inst") == 0) id.inst = (uint16_t)n;
        else if (strcmp(k, "group") == 0) id.group = (uint16_t)n;
        else if (strcmp(k, "unit") == 0) id.unit = (uint8_t)n;
        else if (strcmp(k, "leds") == 0) id.leds = (uint16_t)n;
        else if (strcmp(k, "role") == 0) {
            if (strcmp(v, "master") == 0) id.role = IDENTITY_ROLE_MASTER;
            else if (strcmp(v, "slave") == 0) id.role = IDENTITY_ROLE_SLAVE;
            else { printf("ID error=\"role must be master or slave\"\n"); return 1; }
        } else { printf("ID error=\"unknown key '%s'\"\n", k); return 1; }
    }
    char why[64];
    if (!identity_valid(&id, why, sizeof(why))) { printf("ID error=\"%s\"\n", why); return 1; }
    esp_err_t err = store(&id);
    if (err != ESP_OK) { printf("ID error=\"write failed: %s\"\n", esp_err_to_name(err)); return 1; }
    printf("ID saved=1 (reboot to apply: type 'reboot')\n");
    return 0;
}

static int cmd_erase(void) {
    if (!write_window_open()) return 1;
    nvs_handle_t h;
    esp_err_t err = nvs_open_from_partition(PARTITION, NAMESPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_erase_all(h);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        printf("ID error=\"erase failed: %s\"\n", esp_err_to_name(err));
        return 1;
    }
    printf("ID erased=1 (reboot to apply: type 'reboot')\n");
    return 0;
}

static int cmd_check(void) {
    bool all_ok = s_provisioned;
    printf("CHECK identity=%s %s\n", s_provisioned ? "OK" : "FAIL", s_label);
    for (int i = 0; i < s_check_count; ++i) {
        char detail[96] = {0};
        bool ok = s_checks[i].fn(detail, sizeof(detail));
        printf("CHECK %s=%s %s\n", s_checks[i].name, ok ? "OK" : "FAIL", detail);
        all_ok = all_ok && ok;
    }
    printf("CHECK result=%s\n", all_ok ? "PASS" : "FAIL");
    return all_ok ? 0 : 1;
}

static int cmd_id(int argc, char **argv) {
    if (argc < 2 || strcmp(argv[1], "show") == 0) { print_identity(); return 0; }
    if (strcmp(argv[1], "set") == 0) return cmd_set(argc, argv);
    if (strcmp(argv[1], "check") == 0) return cmd_check();
    if (strcmp(argv[1], "erase") == 0) return cmd_erase();
    printf("usage: id [show|set k=v...|check|erase]\n");
    return 1;
}

static int cmd_reboot(int argc, char **argv) {
    (void)argc; (void)argv;
    printf("Rebooting...\n");
    fflush(stdout);
    esp_restart();
    return 0;
}

static void start_console(void) {
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t repl_cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_cfg.prompt = "columna>";
    repl_cfg.task_stack_size = 6144;
    esp_console_dev_uart_config_t uart_cfg = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    esp_err_t err = esp_console_new_repl_uart(&uart_cfg, &repl_cfg, &repl);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Console failed to start: %s", esp_err_to_name(err));
        return;
    }
    const esp_console_cmd_t id_cmd = {
        .command = "id",
        .help = "Unit identity: id show | id set inst=N group=N unit=N role=master|slave leds=100|300 | id check | id erase",
        .func = cmd_id,
    };
    const esp_console_cmd_t reboot_cmd = { .command = "reboot", .help = "Restart the unit", .func = cmd_reboot };
    esp_console_cmd_register(&id_cmd);
    esp_console_cmd_register(&reboot_cmd);
    esp_console_start_repl(repl);
}

esp_err_t identity_init(void) {
    uint8_t mac[6] = {0};
    esp_efuse_mac_get_default(mac);
    snprintf(s_hwid, sizeof(s_hwid), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    esp_err_t err = nvs_flash_init_partition(PARTITION);
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "identity partition unreadable (%s), erasing it", esp_err_to_name(err));
        nvs_flash_erase_partition(PARTITION);
        err = nvs_flash_init_partition(PARTITION);
    }
    if (err == ESP_ERR_NOT_FOUND) {
        ESP_LOGE(TAG, "No \"identity\" partition - check partitions.csv");
    } else if (err == ESP_OK) {
        s_provisioned = (load() == ESP_OK);
    } else {
        ESP_LOGE(TAG, "nvs_flash_init_partition: %s", esp_err_to_name(err));
    }
    if (!s_provisioned) {
        memset(&s_id, 0, sizeof(s_id));
        s_id.leds = 100;
    }
    make_label();
    if (s_provisioned) {
        ESP_LOGI(TAG, "Unit %s, role %s, %u LEDs/strip, hwid %s", s_label, role_name(s_id.role), s_id.leds, s_hwid);
    } else {
        ESP_LOGW(TAG, "UNPROVISIONED (hwid %s): running standalone. Use 'id set' on the console.", s_hwid);
    }
    start_console();
    return err == ESP_ERR_NOT_FOUND ? err : ESP_OK;
}

bool identity_provisioned(void) { return s_provisioned; }
const identity_t *identity_get(void) { return &s_id; }
identity_role_t identity_role(void) { return s_provisioned ? s_id.role : IDENTITY_ROLE_NONE; }
uint16_t identity_led_count(void) { return s_provisioned ? s_id.leds : 100; }
const char *identity_hwid(void) { return s_hwid; }
const char *identity_label(void) { return s_label; }

void identity_register_check(const char *name, identity_check_fn fn) {
    if (s_check_count < MAX_CHECKS && name && fn) {
        s_checks[s_check_count].name = name;
        s_checks[s_check_count].fn = fn;
        s_check_count++;
    }
}
