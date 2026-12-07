# Firmware — LoRa Smart LED Strips

ESP-IDF firmware for the LoRa Smart LED Strips units: an ESP32 driving 3
addressable RGB LED strips. Units form installations that stay in sync over
LoRa; each group's master connects to MQTT through an A76XX cellular modem,
with SMS as a backup channel. Current version: [`version.txt`](version.txt).

- How it is designed (components, installations, LoRa protocol, known sharp
  edges): [`docs/ARCHITECTURE.md`](../docs/ARCHITECTURE.md)
- Every MQTT topic and command: [`docs/MQTT_GUIDE.md`](../docs/MQTT_GUIDE.md)
- Frames image, releases, flashing station, serial shell: [`tools/README.md`](tools/README.md)
- Releasing: [`docs/release-testing/RELEASE.md`](../docs/release-testing/RELEASE.md)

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
cd firmware
source /path/to/esp-idf/export.sh   # or the matching version under ~/.espressif
idf.py set-target esp32             # first time only
idf.py build
```

## Flashing a unit

A unit needs three things in flash: the firmware (bootloader, partition table,
`otadata`, app in `ota_0`), its **identity** (`identity` partition: inst,
group, unit, role, LED variant) and the **frames image** (`frames_0`). The
flashing station writes all three in one go with `tools/flash_unit.py`, from a
release built by `tools/make_release.py`: see [`tools/README.md`](tools/README.md)
for the offsets and the procedure.

During development, `idf.py -p <PORT> flash` writes the firmware only. The
identity can then be set from the serial shell (`id set ...`, first 60 s after
power-up) and the frames image written with `parttool.py`:

```bash
cd tools && python3 build_frames_blob.py --version 1 && cd ..
python3 $IDF_PATH/components/partition_table/parttool.py \
    --port <PORT> write_partition --partition-name=frames_0 --input tools/frames_blob.bin
```

An unprovisioned unit (empty identity) runs standalone on the default scene
(frame 3, loop off) with no radio and no cellular.

## Partition table

[`partitions.csv`](partitions.csv), described in
[`docs/ARCHITECTURE.md` §12.11](../docs/ARCHITECTURE.md): `nvs`, `otadata`,
`phy_init`, `identity`, two app slots (`ota_0`/`ota_1`, with rollback), two
frames slots (`frames_0`/`frames_1`) and `coredump`. It must be on every unit
before deployment: a partition table can't be changed safely over the air.

The CMake project, and so the app binary, is still called
`lora_rgb_controller` (`build/lora_rgb_controller.bin`). The release scripts
read the binary name from `build/flasher_args.json`, so it can be renamed
without touching them.
