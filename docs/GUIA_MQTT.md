# Guía MQTT (firmware 2.x)

Cómo operar y monitorear una instalación por MQTT: todos los temas que usa el
firmware, todos los comandos que acepta y cómo leer lo que publica. Reemplaza
los temas de la 1.x (`columna/led`, `columna/log`) descritos en partes
antiguas de `ARCHITECTURE.md`. Esos temas ya no se usan.

Todo lo que sigue sale del código del firmware 2.x (`main/main.c`,
`components/frame_mngr`, `components/cellular`, `components/lora_link`). Si
el firmware cambia, revisar esos archivos.

## 1. Conceptos básicos

| Parámetro | Valor | Kconfig |
|---|---|---|
| Broker | `mqtt://broker.hivemq.com` (público, puerto 1883, sin usuario) | `CELLULAR_MQTT_URI`, `_USERNAME`, `_PASSWORD` |
| Prefijo de tema `<p>` | `columna` | `APP_TOPIC_PREFIX` |
| Client ID del maestro | `columna-<inst>-<group>-0` | — |
| Sesión | Persistente (`clean_session = false`), keepalive 15 s | `CELLULAR_MQTT_KEEPALIVE_S` |

**Quién habla MQTT.** Solo los maestros (unidad 0 de cada grupo) tienen
módem y hablan MQTT. A los esclavos (unidades 1–24) se llega a través de su
maestro por LoRa. Todo tema referido a un esclavo lo publica o lo atiende su
maestro.

**Direccionamiento.** `<inst>`, `<group>` y `<unit>` son los números tal
como figuran en la etiqueta de la unidad (`INST 1 · G01 · U00` → inst `1`,
grupo `1`, unidad `0`). Los temas usan los números sin ceros a la izquierda:
`columna/1/1/0/status`, no `columna/1/01/00/status`. Las líneas de log usan
la forma de etiqueta `1/G01/U00`.

> En el broker público cualquiera puede leer y publicar bajo `columna/`. En
> instalaciones reales, usar un prefijo difícil de adivinar o un broker
> privado (`ARCHITECTURE.md` §12.4.2).

## 2. Mapa de temas

| Tema | Dirección | QoS / retenido | Contenido |
|---|---|---|---|
| `<p>/<inst>/cmd` | usuario/backend → maestros | 1 / **nunca** | Orden numerada, JSON (§3) |
| `<p>/<inst>/scene` | maestros → todos | 1 / sí | Estado actual de la pantalla, JSON + hex (§5.1) |
| `<p>/<inst>/<group>/<unit>/cmd` | usuario/backend → maestro | cualquiera / no | Comando de mantenimiento, texto plano (§4) |
| `<p>/<inst>/<group>/<unit>/status` | maestro → backend | 1 / sí | Estado de la unidad, JSON (§5.2) |
| `<p>/<inst>/<group>/0/hello` | maestro → backend | 1 / sí | Identidad del maestro en cada conexión (§5.3) |
| `<p>/<inst>/<group>/0/online` | maestro → backend | 1 / sí | `1` mientras está conectado, `0` (Last Will) cuando se cae |
| `<p>/<inst>/log` | maestros → backend | 0 / no | Líneas de log legibles (§5.4) |
| `<p>/<inst>/cmd/in` | maestro → backend | 1 / no | Orden recibida por SMS, para numerar (§6) |

Un maestro se suscribe a `<p>/<inst>/cmd`, `<p>/<inst>/scene` y
`<p>/<inst>/<group>/+/cmd`. Ignora los mensajes **retenidos** en todos los
temas salvo `scene`, así un comando retenido viejo nunca se ejecuta al
reconectar.

## 3. Órdenes de pantalla: `<p>/<inst>/cmd`

Todo lo que cambia lo que muestran los LEDs va acá, como un único objeto
JSON. Lo reciben todos los grupos de la instalación y todas las unidades
cambian en el mismo instante.

```json
{"v": 30, "at": 1793808400000, "cmds": ["FRM5", "BRI70"]}
```

| Campo | Regla |
|---|---|
| `v` | Versión de la orden: un número ≥ 1, uno más que la versión actual de la instalación |
| `at` | Cuándo entra en vigor la orden: milisegundos UTC, normalmente ahora + 3000 |
| `cmds` | Arreglo de comandos en texto (§3.2). Hasta 8: las entradas de más y las que no son texto se descartan |

Publicar con **QoS 1 y sin retener**.

### 3.1 Cómo se tratan `v` y `at`

`v` se compara con la versión actual del maestro (el `v` de la escena
retenida o de cualquier status):

| `v` recibido | Resultado |
|---|---|
| `v ≤ actual` | Se ignora sin aviso (ya aplicada) |
| `v = actual + 1` | Se aplica. Log: `Order v30 accepted (2 cmds), effective at …` |
| `v > actual + 1` | Se aplica igual. Log: `Order gap: got v35 while at v29; applying anyway` |

Mantener `v` chico y secuencial. Se guarda como entero sin signo de 32 bits,
así que no usar un timestamp como versión.

`at` se respeta solo si el reloj del maestro está sincronizado por SNTP y
`at` está dentro de ±60 s de ese reloj. Si no, el maestro aplica la orden a
su propio ahora + 1,5 s (`APP_LOCAL_ORDER_LEAD_MS`) y registra
`Order v30: 'at' not usable (clock differs >60 s), applying at local now+1500ms`.
Para pruebas manuales rápidas sirve `"at": 0`. Solo se pierde la
sincronización exacta entre grupos.

Una orden nunca se programa antes que la orden sobre la que se apoya. Cada
maestro guarda hasta **4** órdenes esperando su `at`. Una quinta orden hace
que la más vieja en espera entre en vigor de inmediato. Con
`at = ahora + 3000`, más de cuatro órdenes en 3 s harán que una cambie antes
de tiempo, así que conviene espaciar las pruebas manuales.

Toda orden aceptada avanza la versión, aunque se hayan rechazado todos sus
comandos (así la numeración no tiene huecos). Un comando rechazado se saltea
igual en todas las unidades, se registra en `<p>/<inst>/log` y queda
guardado en el `last_error` de esa unidad. Los demás comandos de la misma
orden se aplican igual.

Las reglas de numeración del backend (una sola fuente de numeración por
instalación, contador persistente) están en `BACKEND_CHANGES.md` §3.

### 3.2 Comandos de pantalla

Cada comando son tres letras mayúsculas seguidas directamente de su valor,
sin espacio: `BRI70`, `PPCFF0000`, `INV`. Por MQTT las letras deben ir en
mayúsculas (por SMS da igual).

| Cmd | Efecto | Valor | Pausa el loop |
|---|---|---|---|
| `FRM` | Muestra un frame guardado | `1` … cantidad de frames cargados | sí |
| `BRI` | Brillo, en % | `0` … `100` | sí |
| `BLK` | Parpadeo: período encendido/apagado en ms (`0` = sin parpadeo) | `0` … `3600000` | sí |
| `ROT` | Intervalo de paso en ms para la rotación, y velocidad de ping-pong, relleno y colores rotativos (`0` = sin rotación) | `0` … `3600000` | sí |
| `INV` | Invierte el sentido de rotación, y desde qué extremo empieza el relleno | sin valor | sí |
| `AUT` | Arranca o reanuda el loop automático. También sale de ping-pong, colores rotativos y relleno | sin valor | — |
| `CLR` | Deshacer: restaura la escena previa al último `FRM`, `PPG` o `FIL` (un solo nivel) | sin valor | — |
| `PPG` | Modo ping-pong: una pelotita de 1 píxel que rebota de punta a punta | `0` / `1` | sí (`1`) |
| `PPC` | Color de la pelotita (también es el color del relleno) | `RRGGBB` hex | no |
| `PPK` | Color de fondo del ping-pong | `RRGGBB` hex | no |
| `SCR` | Modo colores rotativos: cada una de las 3 tiras en un color sólido, y los colores rotan entre tiras | `0` / `1` | sí (`1`) |
| `SCL` | Los 3 colores de las tiras, uno tras otro | 18 dígitos hex `RRGGBBRRGGBBRRGGBB` | no |
| `FIL` | Modo relleno: los LEDs se encienden de a uno en el color de la pelotita y después vuelve a empezar | `0` / `1` | sí (`1`) |
| `OUT` | Salida del LED de estado / luminaria encendida o apagada | `0` / `1` | no |
| `OVR` | Anula la entrada de habilitación de la luminaria: `1` = siempre habilitada, `0` = respetar la entrada | `0` / `1` | no |

Notas:

- **Modos.** `PPG1`, `SCR1` y `FIL1` reemplazan el modo que estuviera activo
  (solo corre uno a la vez) y arrancan desde el principio. `PPG0`, `SCR0` y
  `FIL0` apagan su modo y vuelven al frame fijo o rotando. No reinician el
  loop; para eso usar `AUT`.
- **Velocidades por defecto.** Con `ROT` en `0`, el ping-pong avanza cada
  100 ms, el relleno cada 200 ms y los colores rotativos cada 1000 ms.
- **Al arrancar** (versión 0, antes de cualquier orden) todas las unidades
  muestran el frame 3 con brillo 70 y `ROT` 100, y el loop **apagado**, como
  si se hubiera enviado `FRM3` (desde el firmware 2.1.0; antes el loop corría
  desde el arranque). Enviar `AUT` para arrancar el loop.
- **El loop** cambia cada 120 s a un frame pseudoaleatorio. El frame 21 nunca
  se elige, y todas las unidades de la instalación eligen el mismo frame.
  `AUT` lo arranca desde el frame que se está mostrando y mantiene el brillo,
  el parpadeo y el `ROT` actuales.
- **`CLR`** falla (`Rejected CLR: no previous scenario to restore`) si no
  había nada guardado, o si la escena guardada ya se restauró. `SCR` no
  guarda escena para deshacer.
- **`BRI0`** apaga las tiras pero mantiene todas las animaciones corriendo.
- **La entrada física de habilitación.** Mientras la entrada de la luminaria
  está inactiva y `OVR` es `0`, las tiras y el LED de estado quedan apagados,
  diga lo que diga la escena. La escena sigue corriendo por debajo.
- **`OUT` y `OVR`** viajan con la escena y cambian en el `at` de la orden,
  igual que los comandos de pantalla.
- `CON` y `DIS` son internos y se rechazan si se envían.

### 3.3 Ejemplos

```sh
B=broker.hivemq.com
AT=$(( $(date +%s) * 1000 + 3000 ))   # ahora + 3 s, ms UTC

# Frame 5 con brillo al máximo
mosquitto_pub -h $B -q 1 -t columna/1/cmd -m "{\"v\":30,\"at\":$AT,\"cmds\":[\"FRM5\",\"BRI100\"]}"

# Pelotita roja sobre fondo negro, 50 ms por paso
mosquitto_pub -h $B -q 1 -t columna/1/cmd -m "{\"v\":31,\"at\":$AT,\"cmds\":[\"PPCFF0000\",\"PPK000000\",\"ROT50\",\"PPG1\"]}"

# Tiras rojo/verde/azul, rotando cada segundo
mosquitto_pub -h $B -q 1 -t columna/1/cmd -m "{\"v\":32,\"at\":$AT,\"cmds\":[\"SCLFF000000FF000000FF\",\"ROT1000\",\"SCR1\"]}"

# Parpadeo cada 500 ms
mosquitto_pub -h $B -q 1 -t columna/1/cmd -m "{\"v\":33,\"at\":$AT,\"cmds\":[\"BLK500\"]}"

# Volver al loop automático, LED de estado apagado
mosquitto_pub -h $B -q 1 -t columna/1/cmd -m "{\"v\":34,\"at\":$AT,\"cmds\":[\"AUT\",\"OUT0\"]}"
```

Recalcular `AT` antes de cada publicación. Un valor de hace más de 60 s pasa
a temporización local (§3.1).

Los comandos de una orden se aplican de izquierda a derecha. Configurar
colores y velocidad antes de activar el modo, como en los ejemplos, para que
se apliquen desde su primer paso.

## 4. Comandos de mantenimiento: `<p>/<inst>/<group>/<unit>/cmd`

Son contenidos en texto plano (no JSON) para una unidad. No se numeran y no
cambian la pantalla. Los comandos de pantalla enviados acá se rechazan con
`Rejected maintenance command '…' for unit N (display orders go to …/cmd)`.

| Contenido | Enviar a | Efecto |
|---|---|---|
| `STA` | `…/<group>/0/cmd` | El maestro vuelve a publicar su propio status en el momento |
| `STA` | `…/<group>/<n>/cmd` (n = 1–24) | El maestro consulta al esclavo *n* por LoRa y publica su status |
| `ROL` | cualquier unidad del grupo | Pase de lista: el maestro publica su propio status y después consulta a cada esclavo (1–24) por turno |
| `NET0` | solo `…/<group>/0/cmd` | El maestro corta su conexión de datos y queda desconectado |
| `NET1` | solo `…/<group>/0/cmd` | Reactiva la conexión de datos (sin efecto si ya está conectado) |

```sh
mosquitto_pub -h broker.hivemq.com -t columna/1/1/0/cmd -m ROL
mosquitto_pub -h broker.hivemq.com -t columna/1/1/3/cmd -m STA
```

**Consultas.** El maestro espera 1,2 s la respuesta de cada esclavo, así que
un pase de lista completo tarda hasta unos 30 s. Los status llegan de a uno.
Las unidades esclavas que no existen simplemente nunca responden, y no se
publica nada por ellas.

**Tiempos.** Sin ningún comando, el maestro publica su propio status cada
1 min (`APP_STATUS_PERIOD_MS`). Chequea su GPS al arrancar (cada 5 s hasta
el primer fix) y después cada 5 min (`APP_GPS_CHECK_PERIOD_MS`). También hace un pase de lista 15 s después
de arrancar, luego cada 1 min (`LORA_ROLLCALL_MS`), y en cada conexión MQTT.

**`NET0`.** Después de `NET0` al maestro solo se llega por SMS: `NET1` tiene
que llegar por SMS (§6). La caída del enlace de datos es intencional, así que
no se reporta como corte.

## 5. Qué publica el firmware

Suscribirse a todo lo de una instalación:

```sh
mosquitto_sub -h broker.hivemq.com -t 'columna/1/#' -v
```

Al conectarse llegan de inmediato la `scene` retenida, más `status`, `hello`
y `online` de cada unidad que haya reportado.

### 5.1 `<p>/<inst>/scene`

```json
{"v":29,"at":1793802728111,"scene":"af72f9a6…000100"}
```

- `v`: la versión actual de la instalación. **La próxima orden usa `v + 1`.**
- `at`: ms UTC en que entró en vigor esta escena.
- `scene`: el `lora_scene_t` empaquetado de 113 bytes
  (`components/lora_link/include/lora_link.h`) en hex, little-endian. Los
  maestros lo usan para ponerse al día después de un corte. El backend solo
  necesita `v`.

Estructura de `scene`:

| Bytes | Campo |
|---|---|
| 0–7 | `at_ms` (int64) |
| 8–11 | `version` (uint32) |
| 12–60 | `cur`: escena actual (49 bytes, ver abajo) |
| 61–109 | `prev`: copia para deshacer con `CLR` (49 bytes) |
| 110 | `prev_valid` (1 = `CLR` funcionaría) |
| 111 | `out` |
| 112 | `ovr` |

Cada escena de 49 bytes: `t0_ms` int64, `frame_num` u16, `brightness` u8,
`blink_ms` u32, `rotate_ms` u32, `rotate_dir` i8 (+1/−1), `flags` u8
(`0x01` loop, `0x02` ping-pong, `0x04` colores rotativos, `0x08` relleno),
`rotate_offset0` u16, `pingpong_pos0` u16, `pingpong_dir0` i8, `fill_pos0`
u16, `stripcolor_offset0` u8, `ball_color` u32, `bg_color` u32,
`stripcolor[3]` u32. Los colores se guardan como `0x00RRGGBB`.

Decodificador:

```sh
python3 - <<'EOF'
import struct, sys, datetime as dt
h = sys.stdin.readline().strip() if not sys.stdin.isatty() else input("scene hex: ")
b = bytes.fromhex(h)
at, v = struct.unpack_from("<qI", b, 0)
names = "t0 frame bri blink_ms rotate_ms dir flags rot_off pp_pos pp_dir fill_pos sc_off ball bg sc0 sc1 sc2".split()
def scene(o): return dict(zip(names, struct.unpack_from("<qHBIIbBHHbHBII3I", b, o)))
print("v", v, "at", dt.datetime.fromtimestamp(at / 1000, dt.timezone.utc))
for label, off in (("cur", 12), ("prev", 61)):
    s = scene(off)
    for k in ("ball", "bg", "sc0", "sc1", "sc2"): s[k] = f"{s[k]:06X}"
    s["flags"] = f"0x{s['flags']:02x}"
    print(label, s)
print("prev_valid", b[110], "out", b[111], "ovr", b[112])
EOF
```

El `frame` de la escena es el frame que se mostraba en `t0`. Mientras corre
el loop, el frame que se ve en este momento es otro.

### 5.2 `<p>/<inst>/<group>/<unit>/status`

```json
{"inst":1,"group":1,"unit":0,"role":"master","online":true,
 "hwid":"20500D19A324","fw":"2.0.1","v":29,
 "frames":{"version":1,"crc":"e1ed0b07","pending":0},
 "power_mv":1684,"power_ma":1260,"temp_c":0.0,"aht_temp_c":24.0,"aht_hum":65.9,
 "out":1,"gate":1,"ovr":0,"synced":1,
 "rssi_from_master":0,"snr_from_master":0,"rssi_at_master":0,"snr_at_master":0,
 "uptime_s":30089,"clock_corr_ms":0,"last_error":"",
 "gps":"fix","gps_sats":7,"lat":-34.603700,"lon":-58.381600}
```

| Campo | Significado / qué revisar |
|---|---|
| `role` | `master` (unidad 0) o `slave` |
| `online` | `false` cuando un esclavo que antes respondía falla 2 consultas seguidas. Ese mensaje solo trae `inst`, `group`, `unit`, `role`, `online` |
| `hwid` | Dirección MAC del ESP32, identifica la placa |
| `fw` | Versión de firmware |
| `v` | Última orden aplicada. Si es menor que el `v` de la escena, la unidad está atrasada |
| `frames.version` / `.crc` | Imagen de frames activa. **El CRC tiene que ser idéntico en todas las unidades**, si no `FRM` muestra imágenes distintas |
| `frames.pending` | Versión de una imagen válida esperando en el slot inactivo (`0` = ninguna) |
| `power_mv`, `power_ma` | Lectura del sensado de alimentación y la corriente calculada a partir de ella |
| `temp_c` | Temperatura del LM35. Un `0.0` exacto suele indicar que el sensor no está montado o conectado |
| `aht_temp_c`, `aht_hum` | Temperatura y humedad del AHT10. **Solo los maestros tienen AHT10**: siempre `0.0` en los esclavos, y `0.0` en un maestro cuyo sensor no responde (lo reintenta cada 5 min) |
| `out` | Estado de la salida del LED de estado |
| `gate` | `1` si las tiras y el LED pueden encenderse (entrada activa, u `OVR1`) |
| `ovr` | Flag de anulación |
| `synced` | Reloj del esclavo alineado con su maestro (debería ser `1`). En un maestro siempre es `1` |
| `rssi_from_master`, `snr_from_master` | Esclavo: cómo escucha al maestro. `0` en el maestro |
| `rssi_at_master`, `snr_at_master` | Esclavo: cómo escuchó el maestro esta respuesta. `0` en el maestro |
| `uptime_s` | Segundos desde el arranque |
| `clock_corr_ms` | Esclavo: última corrección de reloj aplicada. Valores chicos son normales |
| `last_error` | Último comando rechazado o falla (hasta 47 caracteres). Vacío = ninguno |
| `gps` | **Solo maestro.** Resultado del último chequeo de GPS: `fix`, `no_fix` (el NEO-6M responde pero todavía no tiene posición) o `absent` (no responde ningún NEO-6M) |
| `gps_sats` | **Solo maestro.** Satélites que usa el NEO-6M |
| `lat`, `lon` | **Solo maestro.** Última posición chequeada. Se mantiene si un chequeo posterior no tiene fix; `null` hasta el primer fix desde que arrancó |

Considerar un RSSI por debajo de unos −110 dBm como enlace débil. Estos
mensajes son retenidos, así que el broker conserva el último status incluso
de una unidad que ya desapareció. Revisar `uptime_s` y el flag `online`.

### 5.3 `<p>/<inst>/<group>/0/hello`

```json
{"inst":1,"group":1,"hwid":"20500D19A324","imei":"866557085137216","fw":"2.0.1",
 "leds":100,"frames_version":1,"frames_crc":"e1ed0b07","lat":null,"lon":null,
 "lora_freq_hz":915200000}
```

Se publica, retenido, en cada conexión MQTT de un maestro, y otra vez cuando
un chequeo de GPS encuentra una posición nueva (el primer fix, o un
movimiento de más de unos 50 m). `lat` y `lon` vienen del NEO-6M del maestro
y son `null` hasta que consigue un fix después de arrancar (o siempre, en un
maestro sin NEO-6M). `lora_freq_hz` es el canal
LoRa del grupo.

### 5.4 `<p>/<inst>/log`

Líneas de texto plano de todos los maestros de la instalación:

```
1/G01/U00 04/11/2026 13:06:03 Order v30 accepted (2 cmds), effective at 1793808400000
```

El prefijo es la etiqueta de la unidad más la hora local (Argentina, UTC−3).
Antes de sincronizar por SNTP, la hora se reemplaza por
`[no time sync, t=<ms since boot>ms]`.

Líneas que conviene reconocer:

| Línea | Significado |
|---|---|
| `Connected and ready for orders` | El maestro se (re)conectó |
| `SNTP time synced` | El reloj ya está en UTC: se va a respetar `at` |
| `Order vN accepted (n cmds), effective at T` | Orden recibida |
| `Order gap: got vN while at vM; applying anyway` | Se saltearon versiones |
| `Order vN: 'at' not usable (…)` | Se aplicó con temporización local |
| `Rejected order: not valid JSON` / `needs numeric v >= 1, …` | Orden mal formada: no se aplica, la versión no avanza |
| `Rejected 'XXX' with payload '…': unknown command or invalid payload` | Se salteó un comando |
| `Rejected 'OUTx' in order N (must be 0 or 1)` | Valor inválido de `OUT`/`OVR` |
| `Rejected CLR: no previous scenario to restore` | No hay nada para deshacer |
| `Unit N stopped answering` | El esclavo falló 2 consultas |
| `Rejected maintenance command …` / `Rejected NET payload …` | Contenido inválido en el tema `cmd` de una unidad |

## 6. SMS (canal de respaldo)

Un maestro lee SMS solo mientras su conexión de datos está caída: entre
intentos de reconexión, o después de `NET0`. Solo se aceptan los dos números
configurados (`CELLULAR_NOTIFY_NUMBER_1/2`). El cuerpo del mensaje es un
único comando, sin distinguir mayúsculas, por ejemplo `frm5`.

| SMS | Efecto | Respuesta |
|---|---|---|
| `STA` | Reporte de estado completo en texto | Reporte |
| `NET1` / `NET0` | Activa o desactiva la conexión de datos | `OK NET 1` |
| Cualquier comando de pantalla, `OUT`, `OVR` | Se trata como una orden (ver abajo) | `OK FRM 5` / `ERR …` |

Cuando el maestro tiene MQTT, una orden por SMS se reenvía al backend en
`<p>/<inst>/cmd/in` para que la numere:

```json
{"cmds":["FRM5"],"src":"sms","from":"1/G01/U00"}
```

Sin MQTT, el maestro la numera él mismo (su versión + 1), la aplica después
de 1,5 s y se la pasa a sus esclavos. El backend tiene que continuar desde el
`v` más alto que vea en el próximo status o escena (`BACKEND_CHANGES.md` §3).

## 7. Lista rápida de prueba

1. `mosquitto_sub -h broker.hivemq.com -t 'columna/<inst>/#' -v`. Verificar
   que `…/0/online` sea `1` y anotar el `v` de `scene`.
2. Esperar `SNTP time synced` en el log, o un `status` reciente.
3. Publicar una orden con `v` = `v` de la escena + 1 y `at` = ahora + 3 s.
4. Debería aparecer `Order v… accepted` en `log`, y después una nueva `scene`
   con el nuevo `v`.
5. Enviar `ROL` a `…/<group>/0/cmd`. El `status` de cada unidad debería
   mostrar el nuevo `v` y el mismo `frames.crc`.
