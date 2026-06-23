/**
 * @file flash_manager.cpp
 * @brief Non-blocking W25Q128 SPI flash reader implementation.
 *
 * State machine flow per request:
 *   IDLE → READ → DATA_READY  (repeated per chunk)
 *        → DATA_READY → IDLE  (on last chunk, after consume())
 *
 * ERROR is entered if the JEDEC check fails at init or on a retry. Calling
 * flash_manager_request_file() from ERROR resets to INIT for an automatic retry.
 */

#include "flash_manager.h"
#include <Arduino.h>
#include <SPI.h>

#define W25Q_CMD_READ   0x03
#define W25Q_CMD_JEDEC  0x9F
#define W25Q_MFR        0xEF   /* Winbond */
#define W25Q_CAPACITY   0x18   /* 128 Mbit — mem-type byte varies by sub-variant */

#define FRAME_SIZE      300U

static flash_sm_state_t s_state      = FLASH_SM_INIT;
static int8_t           s_cs_pin     = -1;
static uint8_t         *s_buf        = NULL;
static uint16_t         s_buf_size   = 0;
static uint16_t         s_bytes_read = 0;
static uint32_t         s_addr       = 0;
static uint32_t         s_end_addr   = 0;
static bool             s_eof        = false;

/* ATmega32U4 @ 8 MHz: hardware SPI maxes at 4 MHz regardless of this setting. */
static const SPISettings s_spi(8000000UL, MSBFIRST, SPI_MODE0);

/* Reached only on error-retry (flash_manager_request_file resets ERROR→INIT). */
static flash_sm_state_t flash_sm_init(void) {
  if (s_cs_pin < 0) return FLASH_SM_ERROR;
  SPI.beginTransaction(s_spi);
  digitalWrite(s_cs_pin, LOW);
  SPI.transfer(W25Q_CMD_JEDEC);
  uint8_t mfr = SPI.transfer(0x00);   /* manufacturer */
  SPI.transfer(0x00);                  /* memory type — ignored */
  uint8_t cap = SPI.transfer(0x00);   /* capacity */
  digitalWrite(s_cs_pin, HIGH);
  SPI.endTransaction();
  return (mfr == W25Q_MFR && cap == W25Q_CAPACITY) ? FLASH_SM_IDLE : FLASH_SM_ERROR;
}

static flash_sm_state_t flash_sm_idle(void) {
  return FLASH_SM_IDLE;
}

static flash_sm_state_t flash_sm_read(void) {
  uint32_t remaining = s_end_addr - s_addr;
  uint16_t to_read   = s_buf_size;
  if ((uint32_t)to_read >= remaining) {
    to_read = (uint16_t)remaining;
    s_eof   = true;
  }
  SPI.beginTransaction(s_spi);
  digitalWrite(s_cs_pin, LOW);
  SPI.transfer(W25Q_CMD_READ);
  SPI.transfer((uint8_t)(s_addr >> 16));
  SPI.transfer((uint8_t)(s_addr >>  8));
  SPI.transfer((uint8_t)(s_addr));
  for (uint16_t i = 0; i < to_read; i++) s_buf[i] = SPI.transfer(0x00);
  digitalWrite(s_cs_pin, HIGH);
  SPI.endTransaction();
  s_bytes_read  = to_read;
  s_addr       += to_read;
  return FLASH_SM_DATA_READY;
}

static flash_sm_state_t flash_sm_data_ready(void) { return FLASH_SM_DATA_READY; }
static flash_sm_state_t flash_sm_error(void)      { return FLASH_SM_ERROR;      }

static flash_sm_state_t (*s_handlers[])(void) = {
  [FLASH_SM_INIT]       = flash_sm_init,
  [FLASH_SM_IDLE]       = flash_sm_idle,
  [FLASH_SM_READ]       = flash_sm_read,
  [FLASH_SM_DATA_READY] = flash_sm_data_ready,
  [FLASH_SM_ERROR]      = flash_sm_error,
};

void flash_manager_init(uint8_t cs_pin) {
  s_cs_pin = (int8_t)cs_pin;
  digitalWrite(s_cs_pin, HIGH); pinMode(s_cs_pin, OUTPUT);
  SPI.begin();

  /* Check JEDEC here, synchronously, while SPI is freshly initialised and
   * before led_sm_init() / NeoPixel show() can alter port-B or timer state. */
  SPI.beginTransaction(s_spi);
  digitalWrite(s_cs_pin, LOW);
  SPI.transfer(W25Q_CMD_JEDEC);
  uint8_t mfr = SPI.transfer(0x00);
  uint8_t mem = SPI.transfer(0x00);
  uint8_t cap = SPI.transfer(0x00);
  digitalWrite(s_cs_pin, HIGH);
  SPI.endTransaction();

  if (mfr == W25Q_MFR && cap == W25Q_CAPACITY) {
    s_state = FLASH_SM_IDLE;
  } else {
    s_state = FLASH_SM_ERROR;
  }
}

bool flash_manager_request_file(const char *filename, uint8_t *buf, uint16_t buf_size) {
  if (s_state == FLASH_SM_ERROR) s_state = FLASH_SM_INIT;
  if (s_state != FLASH_SM_IDLE) return false;
  /* Extract 1-based frame number from "FRAMEnnn.BIN" positions [5..7]. */
  uint16_t n = (uint16_t)((filename[5] - '0') * 100
                         + (filename[6] - '0') *  10
                         +  filename[7] - '0');
  if (n == 0) return false;
  s_addr     = (uint32_t)(n - 1) * FRAME_SIZE;
  s_end_addr = s_addr + FRAME_SIZE;
  s_buf      = buf;
  s_buf_size = buf_size;
  s_eof      = false;
  s_state    = FLASH_SM_READ;
  return true;
}

flash_sm_state_t flash_manager_run(void) {
  s_state = s_handlers[s_state]();
  return s_state;
}

flash_sm_state_t flash_manager_get_state(void) { return s_state; }
bool             flash_manager_data_ready(void) { return s_state == FLASH_SM_DATA_READY; }
uint16_t         flash_manager_get_bytes_read(void) { return s_bytes_read; }

void flash_manager_consume(void) {
  if (s_state != FLASH_SM_DATA_READY) return;
  s_bytes_read = 0;
  if (s_eof) {
    s_eof   = false;
    s_state = FLASH_SM_IDLE;
  } else {
    s_state = FLASH_SM_READ;
  }
}
