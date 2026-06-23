/**
 * flash_programmer.cpp
 *
 * Receives FRAME*.BIN data over USB/Serial and writes it to the W25Q128.
 * Run the companion host script to send the frames:
 *
 *   pip install pyserial
 *   python3 tools/flash_programmer.py /dev/ttyACM0   (Linux/Mac)
 *   python3 tools/flash_programmer.py COM3            (Windows)
 *
 * Build and upload with:   pio run -e flash_programmer -t upload
 */

#include <Arduino.h>
#include <SPI.h>

#define FLASH_CS_PIN  12

#define FRAME_SIZE    300U
#define FRAME_COUNT   22U
#define PAGE_SIZE     256U
#define SECTOR_SIZE   4096U

#define SYNC1  0xAA
#define SYNC2  0x55

static SPISettings s_spi(8000000UL, MSBFIRST, SPI_MODE0);
static uint8_t s_buf[FRAME_SIZE];

/* ---- W25Q128 helpers ---- */

static void flash_select(void)   { SPI.beginTransaction(s_spi); digitalWrite(FLASH_CS_PIN, LOW);  }
static void flash_deselect(void) { digitalWrite(FLASH_CS_PIN, HIGH); SPI.endTransaction(); }

static uint8_t flash_status(void) {
  flash_select();
  SPI.transfer(0x05);
  uint8_t s = SPI.transfer(0x00);
  flash_deselect();
  return s;
}

static void flash_wait_busy(void) { while (flash_status() & 0x01); }

static void flash_write_enable(void) {
  flash_select();
  SPI.transfer(0x06);
  flash_deselect();
}

static bool flash_check_jedec(void) {
  flash_select();
  SPI.transfer(0x9F);
  uint8_t mfr = SPI.transfer(0x00);
  uint8_t mem = SPI.transfer(0x00);
  uint8_t cap = SPI.transfer(0x00);
  flash_deselect();
  Serial.print(F("JEDEC: 0x")); Serial.print(mfr, HEX);
  Serial.print(F(" 0x"));       Serial.print(mem, HEX);
  Serial.print(F(" 0x"));       Serial.println(cap, HEX);
  /* 0xEF = Winbond; 0x18 = 128 Mbit.  Accept mem-type 0x40 and 0x70 (JV-DTR). */
  return (mfr == 0xEF && cap == 0x18);
}

static void flash_sector_erase(uint32_t addr) {
  flash_write_enable();
  flash_select();
  SPI.transfer(0x20);
  SPI.transfer((uint8_t)(addr >> 16));
  SPI.transfer((uint8_t)(addr >>  8));
  SPI.transfer((uint8_t) addr);
  flash_deselect();
  flash_wait_busy();
}

static void flash_page_program(uint32_t addr, const uint8_t *data, uint16_t len) {
  flash_write_enable();
  flash_select();
  SPI.transfer(0x02);
  SPI.transfer((uint8_t)(addr >> 16));
  SPI.transfer((uint8_t)(addr >>  8));
  SPI.transfer((uint8_t) addr);
  for (uint16_t i = 0; i < len; i++) SPI.transfer(data[i]);
  flash_deselect();
  flash_wait_busy();
}

/* Write across 256-byte page boundaries as required. */
static void flash_write(uint32_t addr, const uint8_t *data, uint16_t len) {
  uint16_t offset = 0;
  while (offset < len) {
    uint16_t page_space = PAGE_SIZE - (uint16_t)(addr % PAGE_SIZE);
    uint16_t chunk = (page_space < (uint16_t)(len - offset)) ? page_space : (uint16_t)(len - offset);
    flash_page_program(addr, data + offset, chunk);
    addr   += chunk;
    offset += chunk;
  }
}

/* ---- UART helpers ---- */

/* Blocking single-byte read; returns -1 on timeout. */
static int16_t read_byte(uint16_t timeout_ms) {
  uint32_t start = millis();
  while (!Serial.available()) {
    if ((uint32_t)(millis() - start) >= timeout_ms) return -1;
  }
  return Serial.read();
}

void setup() {
  Serial.begin(115200);
  /* Do NOT use while(!Serial) — on macOS the CDC SET_CONTROL_LINE_STATE
   * request is sometimes never sent, causing an infinite hang.
   * Instead we broadcast "READY" every 2 s so the host can connect late. */
  delay(500);

  /* Pre-load PORT HIGH before making D4 output so the RST pulse is clean. */
  digitalWrite(4, HIGH); pinMode(4, OUTPUT);
  digitalWrite(4, LOW);
  delay(10);
  digitalWrite(4, HIGH);
  delay(50);

  /* Pre-load HIGH before OUTPUT to prevent the brief LOW glitch that would
   * select the LoRa (D8) or flash (D7) and latch MISO LOW. */
  digitalWrite(8, HIGH); pinMode(8, OUTPUT);
  digitalWrite(FLASH_CS_PIN, HIGH); pinMode(FLASH_CS_PIN, OUTPUT);
  SPI.begin();

  Serial.println(F("=== W25Q128 Flash Programmer ==="));

  /* Retry JEDEC until it passes — never go silent.  Python looks for READY
   * but will also see and report any "JEDEC FAIL" line printed here. */
  bool flash_ok = flash_check_jedec();
  while (!flash_ok) {
    Serial.println(F("JEDEC FAIL — retrying in 2 s (check CS=D12 / MISO / MOSI / SCK)"));
    delay(2000);
    flash_ok = flash_check_jedec();
  }
  Serial.println(F("Flash: W25Q128 OK"));

  uint8_t  frames_done   = 0;
  uint32_t last_ready_ms = 0;
  bool     connected     = false;
  bool     erased        = false;   /* erase on first frame, not at startup */

  while (frames_done < FRAME_COUNT) {

    /* Broadcast READY every 2 s until the host sends the first packet. */
    if (!connected && (uint32_t)(millis() - last_ready_ms) >= 2000) {
      Serial.println(F("READY"));
      last_ready_ms = millis();
    }

    /* Non-blocking check for sync byte. */
    if (!Serial.available()) continue;
    int16_t b = (int16_t)(uint8_t)Serial.read();
    if ((uint8_t)b != SYNC1) continue;
    connected = true;   /* stop READY broadcasts — host is now active */

    /* Erase on first contact so an accidental reset never silently wipes flash. */
    if (!erased) {
      flash_sector_erase(0x000000UL);
      flash_sector_erase(0x001000UL);
      erased = true;
    }

    b = read_byte(500);
    if (b < 0 || (uint8_t)b != SYNC2) continue;

    /* Frame number, length. */
    b = read_byte(500);
    if (b < 0) continue;
    uint8_t frame_num = (uint8_t)b;

    int16_t lh = read_byte(500);
    int16_t ll = read_byte(500);
    if (lh < 0 || ll < 0) continue;
    uint16_t len = ((uint16_t)lh << 8) | (uint8_t)ll;

    if (frame_num < 1 || frame_num > FRAME_COUNT || len != FRAME_SIZE) {
      /* Drain remaining data+checksum bytes to keep sync. */
      for (uint16_t i = 0; i < FRAME_SIZE + 1; i++) read_byte(200);
      Serial.println(F("E"));
      continue;
    }

    /* Receive data, accumulate checksum. */
    uint8_t checksum = frame_num;
    bool    timed_out = false;
    for (uint16_t i = 0; i < FRAME_SIZE; i++) {
      b = read_byte(500);
      if (b < 0) { timed_out = true; break; }
      s_buf[i]  = (uint8_t)b;
      checksum ^= s_buf[i];
    }
    if (timed_out) { Serial.println(F("E")); continue; }

    /* Checksum byte. */
    b = read_byte(500);
    if (b < 0 || (uint8_t)b != checksum) {
      Serial.println(F("E"));
      continue;
    }

    /* Write to flash, then send a single line response: "K:<frame>/<total>" */
    uint32_t addr = (uint32_t)(frame_num - 1) * FRAME_SIZE;
    flash_write(addr, s_buf, FRAME_SIZE);
    frames_done++;

    Serial.print(F("K:"));
    Serial.print(frame_num);
    Serial.print(F("/"));
    Serial.println(FRAME_COUNT);
  }

  Serial.println(F("=== All frames written. Done! ==="));
}

void loop() { /* nothing */ }
