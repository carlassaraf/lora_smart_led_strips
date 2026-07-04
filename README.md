# LoRa RGB Controller — Firmware Feature Reference

> **Migration note:** This document is a full feature inventory of the ATmega32U4
> (LoRa32u4II) PlatformIO firmware, written ahead of a planned port to ESP32. The
> PlatformIO project itself is scheduled for deletion once the ESP32 rewrite lands —
> use this file as the spec of "what the old firmware did" rather than relying on
> project structure that will no longer exist.

## Hardware target

- **Board:** custom PCB built around a LoRa32u4II module (ATmega32U4 @ 8 MHz,
  integrated SX1276 LoRa radio), programmed via the Caterina USB bootloader.
- **Storage:** Winbond W25Q128 SPI NOR flash (128 Mbit), used as a lookup table of
  pre-rendered LED frames.
- **Modem:** external A76XX-series (A7600/SIMCOM-compatible) GPRS/LTE module wired
  to `Serial1`, used for MQTT-over-cellular connectivity (this is *not* the SX1276
  LoRa radio — see [Dead / unused code](#dead--unused-code)).
- **LEDs:** 3× WS2812/NeoPixel-compatible strips, 100 LEDs each, wired in parallel
  to separate data pins but driven as a single shared pixel buffer (all 3 strips
  always show the same content).
- **Status LEDs:** 3 discrete indicator LEDs (green / red / external), active-LOW.

### Pinout (ATmega32U4 side)

| Pin | Function |
|-----|----------|
| D4  | LoRa SX1276 `RST` (pulsed low at boot for POR before any SPI use) |
| D8  | LoRa SX1276 `NSS` (kept deselected/HIGH — radio is unused in the main app) |
| D12 | W25Q128 flash `/CS` |
| D14/D15/D16 | Shared SPI bus: MISO / SCK / MOSI (flash + LoRa share this bus) |
| D18/D19/D20 | NeoPixel data out, strip 1/2/3 (100 LEDs each, BRG color order) |
| D9  | Status LED — green (active-LOW) |
| D10 | Status LED — red (active-LOW) |
| D11 | Status LED — external (active-LOW) |
| Serial (USB CDC) | Host command interface (115200 baud) |
| Serial1 | A76XX modem AT command interface |

## High-level behavior

The firmware displays one of 22 pre-rendered "frames" (a static or animated color
pattern across all 100×3 LEDs) at a time, selected either automatically or by an
external command sent over USB-serial or MQTT.

- **No network connection yet:** FRAME022 (solid yellow) is shown, blinking every
  200 ms, until either an MQTT connection is established or 60 seconds elapse
  (whichever comes first).
- **Connection established (or timeout reached):** FRAME003 (rainbow) is loaded
  and rotated (1-LED shift every 100 ms). Every 60 seconds thereafter, a new
  random frame (1–22, excluding FRAME021) is loaded automatically.
- **Any command received (UART or MQTT), at any time:** it is executed
  immediately and cancels the automatic random-rotation behavior.
- UART and MQTT command channels are always active simultaneously and are
  treated identically — whichever sends a command first "wins" for that action.

## Features

### 1. Frame storage on external SPI flash
- 22 frames are pre-rendered off-device by [`tools/gen_frames.py`](tools/gen_frames.py)
  into fixed-size 300-byte binary files (100 LEDs × 3 bytes/LED, BRG order).
- Frames are laid out at fixed addresses on the W25Q128: frame *N* (1-indexed)
  starts at `(N-1) × 300` bytes. All 22 frames fit inside the first two 4 KB
  sectors.
- On-device flash reads are handled by a **non-blocking state machine**
  ([`lib/flash_manager`](lib/flash_manager/src/flash_manager.cpp)) that streams a
  frame in fixed-size chunks (32 bytes at a time) rather than blocking the main
  loop, verifying the W25Q128 JEDEC ID (`0xEF` / capacity `0x18`) at startup with
  automatic retries.
- **One-time provisioning workflow** (frames only need to be (re)written when
  their content changes; they persist across power cycles):
  1. `python3 tools/gen_frames.py` — generates `FRAME001.BIN … FRAME022.BIN`.
  2. Flash the `flash_programmer` firmware environment to the board.
  3. Run `python3 tools/flash_programmer.py <serial-port>` — a host-side script
     that transfers each frame over USB using a small framed protocol (sync
     bytes, frame number, length, payload, XOR checksum) with automatic retry
     (up to 3 attempts/frame) and erase-on-first-contact safety (flash is only
     erased once the programmer firmware actually hears from the host, so an
     accidental reset never silently wipes it).

### 2. Predefined frame patterns
Defined in `gen_frames.py`; a human-readable catalogue of the 22 built-in looks:

| # | Pattern | # | Pattern |
|---|---------|---|---------|
| 1 | Cyan → green gradient | 12 | Blue sine wave |
| 2 | Red gradient | 13 | Phase-shifted RGB sine wave |
| 3 | **Rainbow** (startup / connected default) | 14 | Half red / half green |
| 4 | Solid red | 15 | Three-zone RGB bands |
| 5 | Solid green | 16 | Red → blue gradient |
| 6 | Solid blue | 17 | Green → magenta gradient |
| 7 | Alternating red/blue | 18 | Bright center "spotlight" |
| 8 | Alternating green/black | 19 | Random noise |
| 9 | Black → white gradient | 20 | Inverted rainbow |
| 10 | White → black gradient | 21 | Argentina flag (excluded from random rotation) |
| 11 | Red sine wave | 22 | **Solid yellow** (no-connection indicator) |

### 3. NeoPixel LED state machine
[`lib/led_sm`](lib/led_sm/led_sm.cpp) drives all 3 strips from one shared 300-byte
pixel buffer (a custom `StaticNeoPixel` subclass of `Adafruit_NeoPixel` that points
at a static buffer instead of a heap allocation, avoiding heap fragmentation on the
ATmega32U4's 2.5 KB of SRAM). Capabilities:
- **Chunked loading** — frame bytes are fed in as they stream off flash rather
  than requiring the whole frame in memory at once, then shown atomically.
- **Blink animation** — configurable on/off interval (`BLK:<ms>`); the frame is
  blanked, then reloaded from flash for the next "on" phase.
- **Rotation animation** — configurable interval (`ROT:<ms>`) that shifts the
  entire buffer 1 LED to the right per tick (a "chase"/marquee effect), wrapping
  the last LED to the front.
- Blink and rotation are **mutually exclusive**; setting one clears the other.
- Loading is guarded against overlapping with modem UART receive (see
  `network_sm_rx_in_progress()`) so that disabling interrupts during
  `strip.show()` never corrupts an in-flight AT command response.

### 4. Command interface (UART + MQTT, unified format)
Both transports accept the same plain-text command grammar, newline-terminated
for UART:
| Command | Effect |
|---|---|
| `"1"` – `"22"` | Load and display that frame number |
| `"BLK:<ms>"` | Set blink interval in ms (`0` disables blink) |
| `"ROT:<ms>"` | Set rotation interval in ms (`0` disables rotation) |

- **UART path** ([`lib/uart_sm`](lib/uart_sm/src/uart_sm.cpp)): line-buffered
  reader over USB-CDC (`Serial`, 115200 baud), 16-byte line buffer, accepts
  `\n` or `\r\n` termination.
- **MQTT path** ([`lib/network_sm`](lib/network_sm/src/network_sm.cpp)): payload
  of any message received on the subscribed topic is treated as a command.

### 5. Cellular MQTT connectivity (A76XX modem)
[`lib/network_sm`](lib/network_sm/src/network_sm.cpp) is a non-blocking AT-command
state machine that autonomously drives the entire connection sequence over
`Serial1`:
1. **Init** — locks the modem to 9600 baud (`AT+IPR=9600`) and disables echo
   (`ATE0`), with retry.
2. **Modem stabilization** — fixed 5 s settle delay after boot.
3. **Network registration** — polls `AT+CEREG?` every 5 s until registered
   (handles both `+CEREG: <stat>` and `+CEREG: <n>,<stat>` reply formats).
4. **GPRS/PDP context** — sets the APN via `AT+CGDCONT`, then polls
   `AT+CGPADDR` until a non-zero IP is assigned.
5. **MQTT connect** — starts the modem's MQTT service (`AT+CMQTTSTART`),
   acquires a client (`AT+CMQTTACCQ`), and connects to the broker
   (`AT+CMQTTCONNECT`, port 1883, 60 s keepalive).
6. **Subscribe** — subscribes to the configured topic (`AT+CMQTTSUB`),
   handling the modem's raw `>` prompt protocol.
7. **Ready** — parses incoming message URCs
   (`+CMQTTRXSTART/RXTOPIC/RXPAYLOAD`) into a topic/payload pair exposed via
   `network_sm_mqtt_message_available()` / `_get_message()`.
- **Automatic reconnection** on `+CMQTTCONNLOST` / `+CMQTTNONET` or any stage
  timeout, restarting from the GPRS-connect stage; after 3 consecutive failed
  reconnect attempts the modem itself is power-cycled via `AT+CRESET`
  (soft reset) before retrying from the top.
- Configuration currently hardcoded in `main.cpp::setup()`: client ID
  `columna-master`, APN `datos.personal.com`, broker `broker.hivemq.com`, topic
  `columna/led` (no MQTT auth).

### 6. No-connection fallback / offline behavior
- While MQTT is not yet `READY`, the yellow no-connection frame (FRAME022)
  is shown blinking at 200 ms, but UART commands still work and immediately
  override it.
- A 60-second timeout (`NO_CONN_TIMEOUT_MS`) prevents waiting forever for a
  network — after this the device proceeds into its normal "connected" default
  behavior even if the modem never finished connecting.

### 7. Automatic random frame rotation
- Once connected (or after the no-connection timeout), a random frame from
  1–22 is loaded every 60 seconds (FRAME021, the Argentina flag, is excluded
  from the random pool).
- Cancelled immediately by any incoming command (UART or MQTT) and re-armed
  only by the connection-established transition.

### 8. Status LEDs
- Green + external LED blink together at 500 ms when the network state machine
  reports `NETWORK_SM_READY`.
- Red LED blinks at 500 ms whenever the network is *not* ready.
- All status LEDs are active-LOW and fully independent of the NeoPixel/frame
  state.

### 9. Startup safety / watchdog
- A `.init3`-section hook clears `MCUSR` and disables the watchdog immediately
  on boot, before `main()` runs — this prevents the Caterina bootloader from
  misinterpreting a watchdog-triggered reset as a request to enter DFU mode.
- The main app enables an 8-second watchdog after setup and pets it every loop
  iteration (`wdt_reset()`), so a hang anywhere in the loop causes an automatic
  reset.
- If `network_sm_set_configuration()` fails during setup (should only happen on
  a null config), the device deliberately hangs and lets a 15 ms watchdog
  reset it, rather than continuing in an invalid state.
- Deliberate GPIO sequencing (write pin HIGH *before* setting it to `OUTPUT`,
  and pulsing the SX1276 reset pin low for 10 ms at boot) works around a
  hardware glitch that otherwise latches the shared SPI `MISO` line low.

### 10. Build environments (PlatformIO)
Defined in [`platformio.ini`](platformio.ini); three independent firmware images
built from the same source tree via `build_src_filter`:
| Environment | Entry point | Purpose |
|---|---|---|
| `lora32u4II` | `src/main.cpp` | Main application described above |
| `diag` | `src/diag.cpp` | Standalone hardware self-test: flash JEDEC check + hex dump of all 22 frame headers + NeoPixel red/green/blue/off cycle. Does not include `main.cpp`. |
| `flash_programmer` | `src/flash_programmer.cpp` | One-shot frame-provisioning firmware; receives `FRAME*.BIN` over USB and writes them to the W25Q128 (see feature 1). Does not include `main.cpp`. |

## Command quick reference

```
1..22       Load and display frame N
BLK:<ms>    Set blink interval (0 = disable)
ROT:<ms>    Set rotation interval (0 = disable)
```
Send via USB-serial (115200 baud, newline-terminated) or by publishing to the
MQTT topic `columna/led` on `broker.hivemq.com`.

## Dead / unused code

Present in the repository but **not compiled into any current build
environment** — useful context for the ESP32 migration (either port intentionally
or leave behind):

- **`lib/lora_sm`** — a full state machine for the SX1276's native LoRa radio
  (point-to-point packet framing with dst/src/ttl/type header, send queue,
  receive parsing with `#ifdef DEBUG` packet dumps). Message processing on
  receipt is an explicit `/** @todo */` stub. Not referenced by `main.cpp`,
  `diag.cpp`, or `flash_programmer.cpp` — connectivity in the current firmware
  is entirely via the A76XX cellular modem (`network_sm`), not this radio.
- **`lib/sd_manager`** — a non-blocking SD-card file reader (SdFat-based) with
  the same chunked-read interface as `flash_manager`. Superseded by
  `flash_manager` (its header explicitly calls itself a "drop-in replacement
  for sd_manager"); not included in any build.
- **`lib/led_sm/light_ws2812.h`** / **`ws2812_config.h`** — an older
  interrupt-driven WS2812 bit-banging library (config'd for pin `F7`), replaced
  by the `Adafruit_NeoPixel`-based implementation in `led_sm.cpp`. Not
  `#include`d anywhere.

## Repository layout

```
src/
  main.cpp              Main application (env: lora32u4II)
  diag.cpp              Hardware diagnostic (env: diag)
  flash_programmer.cpp   Frame flashing firmware (env: flash_programmer)
lib/
  flash_manager/        W25Q128 SPI flash chunked reader (active)
  led_sm/                NeoPixel frame/blink/rotate state machine (active)
  uart_sm/               USB-serial command reader (active)
  network_sm/            A76XX cellular MQTT state machine (active)
  lora_sm/               SX1276 native LoRa radio SM (unused, see above)
  sd_manager/            SD card reader (unused, see above)
tools/
  gen_frames.py          Generates the 22 FRAME*.BIN files
  flash_programmer.py    Host-side script to upload frames over serial
  FRAME001.BIN … FRAME022.BIN
docs/                    Datasheets/reference PDFs (LoRa32u4II, ATmega32U4, A76XX AT/MQTT, SX1276)
```
