/**
 * @file main.cpp
 * @brief LoRa32u4II LED controller — W25Q128 flash + 3× NeoPixel strips.
 *
 * UART (USB-CDC) and MQTT (LoRa GPRS) are both always active. Commands from
 * either source are treated identically.
 *
 * Behaviour:
 *   No MQTT connection    — FRAME022 (yellow) plays with 200 ms blink.
 *                           UART commands still work and override the yellow frame.
 *   Connection establishes — FRAME003 plays; random frame rotates every 60 s.
 *                            FRAME021 is excluded from the random pool.
 *   Any command received  — executed immediately; random cycling is cancelled.
 *
 * Command format (UART or MQTT):
 *   "1".."22"   — load and display that frame
 *   "BLK:<ms>"  — set blink interval (0 = off)
 *   "ROT:<ms>"  — set rotation interval (0 = off)
 *
 * Hardware (custom PCB, ATmega32U4 @ 8 MHz):
 *   D4        LoRa SX1276 RST  (pulse LOW for POR before SPI)
 *   D8        LoRa SX1276 NSS  (active-LOW; keep HIGH before SPI init)
 *   D12       W25Q128 /CS
 *   D14/15/16 SPI MISO/SCK/MOSI (shared: flash + LoRa)
 *   D18/19/20 NeoPixel data (3 strips × 100 LEDs, BRG order)
 *   D9        Green status LED (active-LOW)
 *   D10       Red status LED   (active-LOW)
 *   D11       External status LED (active-LOW)
 */

#include <Arduino.h>
#include "uart_sm.h"
#include "network_sm.h"
#include "flash_manager.h"
#include "led_sm.h"
#include <avr/wdt.h>

/* Runs before main() in the AVR startup sequence. Clears MCUSR and disables
 * the watchdog so the Caterina bootloader doesn't see WDRF on the next reset
 * and mistakenly enter DFU mode. */
void wdt_init(void) __attribute__((naked, used, section(".init3")));
void wdt_init(void) { MCUSR = 0; wdt_disable(); }

#define FLASH_CS_PIN        12
#define CHUNK_SIZE          32
#define FRAME_COUNT         22
#define PIN_LED_GREEN        9
#define PIN_LED_RED         10
#define PIN_OUT_LED         11
#define STATUS_BLINK_MS    500
#define RANDOM_INTERVAL_MS  (60UL * 1000UL)
#define NO_CONN_TIMEOUT_MS  (60UL * 1000UL)   /* max wait for MQTT before starting anyway */
#define RANDOM_SKIP_FRAME    21

static uint8_t  s_chunk[CHUNK_SIZE];
static bool     s_loading        = false;
static char     s_last_file[16]  = {0};
static uint32_t s_led_ts         = 0;
static bool     s_led_on         = false;
static bool     s_no_conn_active = false;
static uint32_t s_no_conn_ts     = 0;
static bool     s_random_armed   = false;
static uint32_t s_random_ts      = 0;

static void request_file(const char *filename) {
  if (flash_manager_request_file(filename, s_chunk, CHUNK_SIZE)) {
    strncpy(s_last_file, filename, sizeof(s_last_file) - 1);
    s_last_file[sizeof(s_last_file) - 1] = '\0';
    led_sm_start();
    s_loading = true;
  }
}

static void handle_payload(const char *payload) {
  s_random_armed = false;
  if (strncmp(payload, "BLK:", 4) == 0) {
    led_sm_set_blink((uint16_t)atoi(payload + 4));
  } else if (strncmp(payload, "ROT:", 4) == 0) {
    led_sm_set_rot((uint16_t)atoi(payload + 4));
  } else if (!s_loading) {
    uint16_t n = (uint16_t)atoi(payload);
    if (n < 1 || n > FRAME_COUNT) return;
    led_sm_clear_animation();   /* stop inherited blink/rot before loading new frame */
    char filename[] = "FRAME000.BIN";
    filename[7] = '0' + (n % 10);
    filename[6] = '0' + ((n / 10) % 10);
    filename[5] = '0' + ((n / 100) % 10);
    request_file(filename);
  }
}

static void status_led_run(void) {
  if ((uint32_t)(millis() - s_led_ts) < STATUS_BLINK_MS) return;
  s_led_ts = millis();
  s_led_on = !s_led_on;
  bool ready = (network_sm_get_state() == NETWORK_SM_READY);
  digitalWrite(PIN_LED_GREEN,  ready && s_led_on ? LOW : HIGH);
  digitalWrite(PIN_OUT_LED,    ready && s_led_on ? LOW : HIGH);
  digitalWrite(PIN_LED_RED,   !ready && s_led_on ? LOW : HIGH);
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_LED_GREEN, OUTPUT);
  pinMode(PIN_OUT_LED,   OUTPUT);
  pinMode(PIN_LED_RED,   OUTPUT);

  /* Write HIGH before OUTPUT on LoRa pins to prevent the glitch that latches
   * MISO LOW. Pulse D4 LOW to force SX1276 POR before any SPI transaction. */
  digitalWrite(4, HIGH); pinMode(4, OUTPUT);
  digitalWrite(4, LOW);  delay(10);
  digitalWrite(4, HIGH); delay(50);
  digitalWrite(8, HIGH); pinMode(8, OUTPUT);   /* LoRa NSS deselect */

  randomSeed(micros());
  flash_manager_init(FLASH_CS_PIN);
  uart_sm_init();

  network_configuration_t network_config = {0};
  strcpy(network_config.id,     "columna-master");
  strcpy(network_config.apn,    "datos.personal.com");
  strcpy(network_config.broker, "broker.hivemq.com");
  strcpy(network_config.topic,  "columna/led");
  if (!network_sm_set_configuration(&network_config)) {
    wdt_enable(WDTO_15MS);
    while (1);   /* watchdog resets the device */
  }

  led_sm_init();
  wdt_enable(WDTO_8S);
}

void loop() {
  wdt_reset();

  uart_sm_run();
  network_sm_run();

  bool is_ready = (network_sm_get_state() == NETWORK_SM_READY);
  bool timed_out = (uint32_t)(millis() - s_no_conn_ts) >= NO_CONN_TIMEOUT_MS;

  if (!is_ready && !s_no_conn_active && !s_loading && !timed_out) {
    /* No connection — load yellow frame and blink. */
    request_file("FRAME022.BIN");
    if (s_loading) {
      s_no_conn_active = true;
      s_no_conn_ts     = millis();
      s_random_armed   = false;
      led_sm_set_blink(200);
    }
  }

  if (s_no_conn_active && !s_loading) {
    if (is_ready || timed_out) {
      s_no_conn_active = false;
      led_sm_reset();
      request_file("FRAME003.BIN");
      led_sm_set_rot(100);
      s_random_ts    = millis();
      s_random_armed = true;
    }
  }

  if (uart_sm_message_available()) {
    char payload[16];
    uart_sm_get_message(payload);
    handle_payload(payload);
  }

  if (network_sm_mqtt_message_available()) {
    char topic[16], payload[16];
    network_sm_mqtt_get_message(topic, payload);
    handle_payload(payload);
  }

  /* Random frame rotation — cancelled by any incoming command. */
  if (s_random_armed && !s_loading
      && (uint32_t)(millis() - s_random_ts) >= RANDOM_INTERVAL_MS) {
    uint8_t n;
    do { n = (uint8_t)random(1, FRAME_COUNT + 1); } while (n == RANDOM_SKIP_FRAME);
    char filename[] = "FRAME000.BIN";
    filename[5] = '0' + (n / 100) % 10;
    filename[6] = '0' + (n / 10)  % 10;
    filename[7] = '0' + (n        % 10);
    request_file(filename);
    s_random_ts = millis();
  }

  status_led_run();

  if (!s_loading && led_sm_blink_reload_needed() && s_last_file[0] != '\0') {
    request_file(s_last_file);
  }

  flash_manager_run();
  if (s_loading && flash_manager_data_ready()) {
    uint16_t n = flash_manager_get_bytes_read();
    led_sm_feed(s_chunk, n);
    flash_manager_consume();
    if (flash_manager_get_state() == FLASH_SM_IDLE) {
      led_sm_finish();
      s_loading = false;
    }
  } else if (s_loading && (flash_manager_get_state() == FLASH_SM_IDLE
                         || flash_manager_get_state() == FLASH_SM_ERROR)) {
    led_sm_reset();
    s_loading = false;
  }

  if (!network_sm_rx_in_progress()) led_sm_run();
  if (led_sm_done()) led_sm_reset();
}
