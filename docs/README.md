# Documentation

| Document | Contents |
|---|---|
| [`ARCHITECTURE.md`](ARCHITECTURE.md) | Firmware architecture: tasks, state machines, command grammar, LoRa installations (§12) |
| [`MQTT_GUIDE.md`](MQTT_GUIDE.md) ([PDF](MQTT_GUIDE.pdf)) / [`GUIA_MQTT.md`](GUIA_MQTT.md) | Every MQTT topic and command of firmware 2.x (English / Spanish) |
| [`BACKEND_CHANGES.md`](BACKEND_CHANGES.md) | What the MQTT app has to implement for firmware 2.x |

## Subdirectories

| Directory | Contents |
|---|---|
| [`release-testing/`](release-testing/) | [`RELEASE.md`](release-testing/RELEASE.md) (release procedure), [`GUIA_GRABACION_Y_PRUEBAS.md`](release-testing/GUIA_GRABACION_Y_PRUEBAS.md) (flashing and testing the units), [`GUIA_PRUEBAS_CLIENTE.md`](release-testing/GUIA_PRUEBAS_CLIENTE.md) (client command and test guide) |
| [`datasheets/`](datasheets/) | Vendor datasheets and manuals: SX1276 (LoRa), A76XX AT commands and MQTT note, ESP32 pinout |
| [`anteproyecto/`](anteproyecto/) | Anteproyecto (LaTeX sources and PDF) |
| [`latex/`](latex/) | UTNLSE LaTeX class and logos shared by the thesis documents |

The MQTT app has its own documentation in [`../app/docs/`](../app/docs/).
