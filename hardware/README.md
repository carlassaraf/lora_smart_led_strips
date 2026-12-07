# Hardware

Circuito del equipo (placa de control de la columna): ESP32 NodeMCU, módem celular
A7670, radio LoRa RFM95W/SX1276, GPS NEO-6M, sensor AHT10 y salidas a las
tiras LED (regulador AP1117, optoacoplador PC817). Es el circuito inicial de partida, revisión **D4.2**
(`V2.3.1.D4.2`, 2026-11-13), para seguir modificándolo acá.

| Archivo | Contenido |
|---|---|
| `kicad/lora-smart-led-strips.pro` | Proyecto KiCAD |
| `kicad/lora-smart-led-strips.sch` | Esquemático |
| `kicad/lora-smart-led-strips-cache.lib` | Caché de símbolos usados (permite abrirlo sin las librerías originales) |
| `kicad/lora-smart-led-strips.kicad_pcb` | PCB (vacío por ahora) |
| `lora-smart-led-strips-D4.2.pdf` | Esquemático exportado de la revisión D4.2 |

## Abrir

El proyecto está en el formato de KiCAD 4/5 (esquemático `.sch`). Abrirlo con
KiCAD 5 para editarlo tal cual, o con KiCAD 6+ que lo convierte al formato
nuevo (`.kicad_sch`/`.kicad_pro`) al guardar: si se convierte, commitear los
archivos nuevos y borrar los `.sch`/`.pro` viejos en el mismo commit.

Al publicar una revisión nueva, exportar el PDF del esquemático junto al
proyecto con la revisión en el nombre.

Pinout y datasheets de los componentes: [`../docs/datasheets/`](../docs/datasheets/).
