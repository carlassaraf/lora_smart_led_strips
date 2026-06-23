/**
 * @file diag.cpp
 * @brief Standalone hardware diagnostic — flash JEDEC + frame dump + NeoPixel colour cycle.
 *
 * Build and upload with the dedicated PlatformIO environment:
 *   pio run -e diag -t upload
 *
 * Open the serial monitor at 115200 baud. After a 5-second countdown the sketch:
 *   1. Reads the W25Q128 JEDEC ID (expects 0xEF ?? 0x18).
 *   2. Dumps the first 30 bytes of all 22 frames in hex.
 *   3. Cycles all three NeoPixel strips: red → green → blue → off.
 *
 * This environment is self-contained — it does not include main.cpp or flash_programmer.cpp.
 */

#include <Arduino.h>
#include <SPI.h>
#include <Adafruit_NeoPixel.h>

#define LED_COUNT  100
#define FLASH_CS   12
#define FRAME_SIZE 300
#define FRAME_COUNT 22

static const uint8_t PINS[]  = {18, 19, 20};
static const uint8_t N_PINS  = sizeof(PINS);

static Adafruit_NeoPixel strip(LED_COUNT, PINS[0], NEO_BRG + NEO_KHZ800);
static SPISettings       spi_cfg(4000000UL, MSBFIRST, SPI_MODE0);

static void flash_init() {
    /* Pulse LoRa RST (D4) — write HIGH before OUTPUT to avoid glitch. */
    digitalWrite(4, HIGH); pinMode(4, OUTPUT);
    digitalWrite(4, LOW);  delay(10);
    digitalWrite(4, HIGH); delay(50);

    /* Deselect LoRa NSS (D8) and flash CS — write HIGH before OUTPUT. */
    digitalWrite(8, HIGH); pinMode(8, OUTPUT);
    digitalWrite(FLASH_CS, HIGH); pinMode(FLASH_CS, OUTPUT);

    SPI.begin();
}

static bool flash_jedec() {
    SPI.beginTransaction(spi_cfg);
    digitalWrite(FLASH_CS, LOW);
    SPI.transfer(0x9F);
    uint8_t mfr = SPI.transfer(0x00);
    uint8_t mem = SPI.transfer(0x00);
    uint8_t cap = SPI.transfer(0x00);
    digitalWrite(FLASH_CS, HIGH);
    SPI.endTransaction();

    Serial.print(F("JEDEC: 0x")); Serial.print(mfr, HEX);
    Serial.print(F(" 0x"));      Serial.print(mem, HEX);
    Serial.print(F(" 0x"));      Serial.println(cap, HEX);
    return (mfr == 0xEF && cap == 0x18);
}

static void read_frame_header(uint8_t frame_num) {
    uint32_t addr = (uint32_t)(frame_num - 1) * FRAME_SIZE;

    SPI.beginTransaction(spi_cfg);
    digitalWrite(FLASH_CS, LOW);
    SPI.transfer(0x03);
    SPI.transfer((uint8_t)(addr >> 16));
    SPI.transfer((uint8_t)(addr >>  8));
    SPI.transfer((uint8_t) addr);

    Serial.print(F("  FRAME")); if (frame_num < 10) Serial.print('0');
    Serial.print(frame_num); Serial.print(F(": "));
    for (uint8_t i = 0; i < 30; i++) {
        uint8_t b = SPI.transfer(0x00);
        if (b < 0x10) Serial.print('0');
        Serial.print(b, HEX);
        Serial.print(i < 29 ? ' ' : '\n');
    }

    digitalWrite(FLASH_CS, HIGH);
    SPI.endTransaction();
}

void setup() {
    Serial.begin(115200);

    for (uint8_t i = 5; i > 0; i--) {
        delay(1000);
        if (Serial) { Serial.print(F("Starting in ")); Serial.print(i); Serial.println(F("s...")); }
    }

    /* ---- Flash test ---- */
    Serial.println(F("\n=== FLASH (CS=D12) ==="));
    flash_init();

    if (!flash_jedec()) {
        Serial.println(F("ERROR: JEDEC mismatch — check wiring"));
    } else {
        Serial.println(F("W25Q128 OK — reading frame headers:"));
        for (uint8_t f = 1; f <= FRAME_COUNT; f++) read_frame_header(f);
    }

    SPI.end();
    Serial.println(F("=== FLASH DONE ==="));

    /* ---- NeoPixel test ---- */
    Serial.println(F("\n=== NEOPIXEL TEST ==="));
    Serial.println(F("Red 2s -> Green 2s -> Blue 2s -> Off"));

    strip.begin();
    strip.setBrightness(40);

    auto show_all = [&]() {
        for (uint8_t p = 0; p < N_PINS; p++) { strip.setPin(PINS[p]); strip.show(); }
    };

    for (uint16_t i = 0; i < LED_COUNT; i++) strip.setPixelColor(i, strip.Color(255, 0, 0));
    show_all(); Serial.println(F("Red")); delay(2000);

    for (uint16_t i = 0; i < LED_COUNT; i++) strip.setPixelColor(i, strip.Color(0, 255, 0));
    show_all(); Serial.println(F("Green")); delay(2000);

    for (uint16_t i = 0; i < LED_COUNT; i++) strip.setPixelColor(i, strip.Color(0, 0, 255));
    show_all(); Serial.println(F("Blue")); delay(2000);

    strip.clear();
    show_all();
    Serial.println(F("Off\n=== DIAG COMPLETE ==="));
}

void loop() { /* nothing */ }
