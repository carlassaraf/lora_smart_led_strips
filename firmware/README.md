# Firmware — LoRa Smart LED Strips

ESP-IDF firmware for an ESP32 driving 3 addressable RGB LED strips, connected
via an A76XX-family cellular modem, controlled over MQTT with an SMS backup
channel. For how the system is designed (tasks, state machines, command
grammar, known sharp edges), see [`docs/ARCHITECTURE.md`](../docs/ARCHITECTURE.md).
For the client-facing command/test guide (Spanish), see
[`docs/release-testing/GUIA_PRUEBAS_CLIENTE.md`](../docs/release-testing/GUIA_PRUEBAS_CLIENTE.md).

## Toolchain

- **ESP-IDF v6.0.2**, target `esp32`. Recorded in [`dependencies.lock`](dependencies.lock)
  (`idf: 6.0.2`) and in `.vscode/settings.json` (`idf.currentSetup`) — keep
  both pointed at the same install, they're read independently (the VSCode
  ESP-IDF extension vs. whatever `idf.py` resolves to in a plain terminal)
  and drifting apart is a real source of confusing build errors (see below).
- Install/select it via the usual `install.sh`/`export.sh` under the IDF
  install directory (e.g. `~/.espressif/v6.0.2/esp-idf/export.sh`), or via
  the VSCode ESP-IDF extension's "Select ESP-IDF version" command.

### ESP-IDF 6.0 migration notes

This project was originally built against an older IDF 6.0.x and hit two
breaking changes when the install moved to 6.0.2. Both are already fixed in
this repo's CMakeLists/manifests, documented here in case they resurface
(e.g. after an IDF upgrade, or if you ever build against an older/newer IDF):

- **`esp-mqtt` is no longer bundled in IDF core.** As of IDF v6.0 it moved to
  the Component Registry. Symptom: `Failed to resolve component 'mqtt'
  required by component 'cellular': unknown name`. Fixed by adding
  `espressif/mqtt: "^1.0.0"` to
  [`components/cellular/idf_component.yml`](components/cellular/idf_component.yml)
  — no CMakeLists change needed, the managed component still registers
  itself as `mqtt`.
- **The monolithic `driver` component was split into per-peripheral
  components** (`esp_driver_rmt`, `esp_driver_gpio`, etc.). Symptom:
  `fatal error: driver/rmt_encoder.h: No such file or directory` (or
  `driver/gpio.h`, etc.) even though the include path itself
  (`#include "driver/..."`) hasn't changed. Fixed by requiring the specific
  new component instead of `driver` in the CMakeLists of whichever component
  hit it:
  - `components/rgb_strip/CMakeLists.txt`: `REQUIRES esp_driver_rmt` (for
    `driver/rmt_tx.h`, `driver/rmt_encoder.h`)
  - `components/cellular/CMakeLists.txt`: `REQUIRES esp_driver_gpio` (for
    `driver/gpio.h`)

  If a future header-not-found error follows this same pattern, find which
  `esp_driver_*` component now owns the header (`find $IDF_PATH/components
  -iname <header>.h`) and swap it into the offending component's `REQUIRES`.

## Build

```bash
source /path/to/esp-idf/export.sh   # or the matching version under ~/.espressif
idf.py set-target esp32             # first time only
idf.py build
```

## Flashing a fresh device

Two independent things need flashing: the firmware/partition table, and the
LED frame data. Do (1) before (2) — `parttool.py` in step 2 needs the
partition table that step 1 writes.

### 1. Bootloader + partition table + app

```bash
idf.py -p <PORT> flash
```

Writes, per [`partitions.csv`](partitions.csv) and
[`build/flasher_args.json`](build/flasher_args.json):

| Offset | File | Contents |
|---|---|---|
| `0x1000` | `bootloader/bootloader.bin` | Second-stage bootloader |
| `0x8000` | `partition_table/partition-table.bin` | Partition table (from `partitions.csv`) |
| `0x10000` | `lora_rgb_controller.bin` | The app (`factory` partition) |

`nvs` starts empty and is seeded at first boot (e.g. `frame_partition`'s
provisioned frame count, from `FRAME_PARTITION_INITIAL_FRAME_COUNT`). `phy_init`
isn't partition-backed in this config (`CONFIG_ESP_PHY_INIT_DATA_IN_PARTITION`
is off), so nothing to preload there either.

### 2. Provision the `frames` data partition

The LED frame images are **not** part of the app image — they're written
directly to the dedicated `frames` partition (see
[`docs/ARCHITECTURE.md` §6](../docs/ARCHITECTURE.md)):

```bash
cd tools
python3 gen_frames.py                 # writes FRAME001.BIN..FRAME022.BIN (gitignored, regenerate locally)
python3 build_frames_blob.py          # concatenates them into frames_blob.bin per the partition layout
python3 $IDF_PATH/components/partition_table/parttool.py \
    --port <PORT> write_partition --partition-name=frames --input frames_blob.bin
```

Re-run all three steps any time the source `FRAME*.BIN` files change.

> **Note:** [`tools/flash_programmer.py`](tools/flash_programmer.py) and the
> `.vscode/` C/C++ IntelliSense config are leftovers from an earlier
> PlatformIO/AVR + external W25Q128-SPI-flash hardware revision. They don't
> apply to the current design (on-chip `frames` partition via
> `frame_partition`) — use the `gen_frames.py` / `build_frames_blob.py` /
> `parttool.py` workflow above instead.

## Partition table

```
# Name,   Type, SubType, Offset,  Size, Flags
nvs,      data, nvs,     ,        0x6000,
phy_init, data, phy,     ,        0x1000,
factory,  app,  factory, ,        1M,
frames,   data, 0x40,    ,        0x10000,
```
