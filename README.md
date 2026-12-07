# LoRa Smart LED Strips

Final project (proyecto final): a system of smart LED columns. Each unit is
an ESP32 driving three addressable RGB LED strips; units are grouped into
installations that synchronize over LoRa, with a master per group connected
to an MQTT broker through a cellular modem (SMS as a backup channel). A
touchscreen app on a Raspberry Pi controls the installations over MQTT.

## Repository layout

| Path | Contents |
|---|---|
| [`firmware/`](firmware/) | ESP-IDF firmware for the units, plus flashing and test tooling ([`firmware/README.md`](firmware/README.md)) |
| [`app/`](app/) | LoRa Smart LED Strips App, the MQTT control app (git submodule, [carlassaraf/mqtt-app](https://github.com/carlassaraf/mqtt-app)) |
| [`hardware/`](hardware/) | KiCAD schematic of the control board ([`hardware/README.md`](hardware/README.md)) |
| [`docs/`](docs/) | Architecture, MQTT guides, release and test guides, datasheets and thesis documents ([`docs/README.md`](docs/README.md)) |

## Getting started

Clone with the submodule:

```bash
git clone --recurse-submodules https://github.com/carlassaraf/lora_smart_led_strips.git
# or, in an existing clone:
git submodule update --init
```

- Build and flash the firmware: [`firmware/README.md`](firmware/README.md)
- Run the app locally: [`app/README.md`](app/README.md)
- Build the anteproyecto PDF: [`docs/anteproyecto/README.md`](docs/anteproyecto/README.md)

To move the app to the latest commit of its `main` branch:

```bash
git submodule update --remote app
git add app && git commit -m "chore(app): bump submodule"
```
