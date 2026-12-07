# MQTT guide — LoRa Smart LED Strips

How to drive and monitor an installation over MQTT: every topic the firmware
uses, every command it accepts, and how to read what it publishes. Current
as of firmware **2.3.0**. The 1.x topics (`columna/led`, `columna/log`) are
no longer used.

Everything here comes from the firmware source (`firmware/main/main.c`,
`firmware/components/frame_mngr`, `firmware/components/cellular`,
`firmware/components/lora_link`). If the firmware changes, check those files.
The [LoRa Smart LED Strips App](../app/) is the backend that implements this
contract (§3.4).

## 1. Basics

| Setting | Value | Kconfig |
|---|---|---|
| Broker | `mqtt://broker.hivemq.com` (public, port 1883, no login) | `CELLULAR_MQTT_URI`, `_USERNAME`, `_PASSWORD` |
| Topic prefix `<p>` | `columna` | `APP_TOPIC_PREFIX` |
| Master client ID | `columna-<inst>-<group>-0` | — |
| Session | Persistent (`clean_session = false`), keepalive 15 s | `CELLULAR_MQTT_KEEPALIVE_S` |

**Who talks MQTT.** Only masters (unit 0 of each group) have a modem and talk
MQTT. Slaves (units 1–24) are reached through their master over LoRa. Every
topic about a slave is published or handled by its master.

**Addressing.** `<inst>`, `<group>`, `<unit>` are the plain numbers printed
on the unit's sticker (`INST 1 · G01 · U00` → inst `1`, group `1`, unit `0`).
Topics use the plain numbers, without zero padding: `columna/1/1/0/status`,
not `columna/1/01/00/status`. Log lines use the label form `1/G01/U00`.

> On the public broker anyone can read and publish under `columna/`. For
> real installations use a hard-to-guess prefix or a private broker
> (`ARCHITECTURE.md` §12.4.2).

## 2. Topic map

| Topic | Direction | QoS / retained | Payload |
|---|---|---|---|
| `<p>/<inst>/cmd` | you/backend → masters | 1 / **never** | Numbered order, JSON (§3) |
| `<p>/<inst>/scene` | masters → everyone | 1 / yes | Current display state, JSON + hex (§5.1) |
| `<p>/<inst>/<group>/<unit>/cmd` | you/backend → master | any / no | Maintenance command, plain text (§4) |
| `<p>/<inst>/<group>/<unit>/status` | master → backend | 1 / yes | Unit status, JSON (§5.2) |
| `<p>/<inst>/<group>/0/hello` | master → backend | 1 / yes | Master identity on every connect (§5.3) |
| `<p>/<inst>/<group>/0/online` | master → backend | 1 / yes | `1` while connected, `0` (Last Will) when it drops |
| `<p>/<inst>/log` | masters → backend | 0 / no | Human-readable log lines (§5.4) |
| `<p>/<inst>/cmd/in` | master → backend | 1 / no | SMS order to be numbered (§6) |

A master subscribes to `<p>/<inst>/cmd`, `<p>/<inst>/scene` and
`<p>/<inst>/<group>/+/cmd`. It ignores **retained** messages on every topic
except `scene`, so a stale retained command can never fire on reconnect.

## 3. Display orders: `<p>/<inst>/cmd`

Everything that changes what the LEDs show goes here, as one JSON object.
All groups of the installation receive it, and all units switch at the same
instant.

```json
{"v": 30, "at": 1793808400000, "cmds": ["FRM5", "BRI70"]}
```

| Field | Rule |
|---|---|
| `v` | Order version: a number ≥ 1, one more than the installation's current version |
| `at` | When the order takes effect: UTC milliseconds, normally now + 3000 |
| `cmds` | Array of command strings (§3.2). Up to 8: extra entries and non-string entries are dropped |

Publish with **QoS 1 and no retain**.

### 3.1 How `v` and `at` are handled

`v` is compared with the master's current version (the `v` in the retained
scene or in any status):

| `v` received | Result |
|---|---|
| `v ≤ current` | Ignored silently (already applied) |
| `v = current + 1` | Applied. Log: `Order v30 accepted (2 cmds), effective at …` |
| `v > current + 1` | Applied anyway. Log: `Order gap: got v35 while at v29; applying anyway` |

Keep `v` small and sequential. It is stored as a 32-bit unsigned integer, so
don't use a timestamp as the version.

`at` is honoured only if the master's clock is SNTP-synced and `at` is
within ±60 s of it. Otherwise the master applies the order at its own
now + 1.5 s (`APP_LOCAL_ORDER_LEAD_MS`) and logs
`Order v30: 'at' not usable (clock differs >60 s), applying at local now+1500ms`
(or `clock not synced yet`, before the first SNTP sync).
For quick manual tests `"at": 0` is fine. You only lose the exact
synchronization across groups.

An order is never scheduled before the order it builds on. Each master holds
up to **4** orders waiting for their `at`. A fifth order pushes the oldest
waiting one into effect immediately. With `at = now + 3000`, more than four
orders within 3 s will make one switch early, so space manual tests out.

Every accepted order advances the version, even if all of its commands were
rejected (this keeps numbering gap-free). A rejected command is skipped
identically on every unit, logged on `<p>/<inst>/log`, and stored in that
unit's `last_error`. The other commands in the same order still apply.

The rules a backend must follow when numbering orders are in §3.4.

### 3.2 Display commands

Each command is three uppercase letters followed directly by its payload,
with no space: `BRI70`, `PPCFF0000`, `INV`. Over MQTT the letters must be
uppercase (SMS accepts any case).

| Cmd | Effect | Payload | Pauses loop |
|---|---|---|---|
| `FRM` | Show a stored frame | `1` … provisioned frame count | yes |
| `BRI` | Brightness, in % | `0` … `100` | yes |
| `BLK` | Blink: on/off period in ms (`0` = off) | `0` … `3600000` | yes |
| `ROT` | Step interval in ms for rotation, and for ping-pong, fill and strip-color speed (`0` = no rotation) | `0` … `3600000` | yes |
| `INV` | Flip rotation direction, and which end fill starts from | none | yes |
| `AUT` | Start or resume the automatic loop. Also exits ping-pong, strip-color and fill | none | — |
| `CLR` | Undo: restore the scene from before the last `FRM`, `PPG` or `FIL` (one level) | none | — |
| `PPG` | Ping-pong mode: a 1-pixel ball bouncing end to end | `0` / `1` | yes (`1`) |
| `PPC` | Ball color (also the fill color) | `RRGGBB` hex | no |
| `PPK` | Ping-pong background color | `RRGGBB` hex | no |
| `SCR` | Strip-color mode: each of the 3 strips solid, colors rotate between strips | `0` / `1` | yes (`1`) |
| `SCL` | The 3 strip colors, back to back | 18 hex digits `RRGGBBRRGGBBRRGGBB` | no |
| `FIL` | Fill mode: LEDs light one by one in the ball color, then restart | `0` / `1` | yes (`1`) |
| `OUT` | Status LED / luminaria output on or off | `0` / `1` | no |
| `OVR` | Override the luminaria enable input: `1` = always enabled, `0` = follow the input | `0` / `1` | no |

Notes:

- **Modes.** `PPG1`, `SCR1` and `FIL1` each replace whatever mode was active
  (only one runs at a time) and restart from the beginning. `PPG0`, `SCR0`
  and `FIL0` turn their mode off and go back to the static or rotating frame.
  They don't restart the loop; use `AUT` for that.
- **Default speeds.** When `ROT` is `0`, ping-pong steps every 100 ms, fill
  every 200 ms and strip-color every 1000 ms.
- **At boot** (version 0, before any order) every unit shows frame 3 with
  brightness 70 and `ROT` 100, and the loop **off**, as if `FRM3` had been
  sent (since firmware 2.1.0; before that the loop ran from boot). Send
  `AUT` to start the loop.
- **The loop** switches every 120 s to a pseudo-random frame. Frame 21 is
  never picked, and every unit of the installation picks the same frame.
  `AUT` starts it from the frame showing now and keeps the current
  brightness, blink and `ROT`.
- **`CLR`** fails (`Rejected CLR: no previous scenario to restore`) if
  nothing was saved, or if the saved scene was already restored. `SCR`
  doesn't save a scene for undo.
- **`BRI0`** blanks the strips but keeps every animation running.
- **The physical enable input.** While the luminaria input is inactive and
  `OVR` is `0`, the strips and the status LED stay off whatever the scene
  says. The scene keeps running underneath.
- **`OUT` and `OVR`** travel with the scene and switch at the order's `at`,
  like the display commands.
- `CON` and `DIS` are internal and rejected if sent.

### 3.3 Examples

```sh
B=broker.hivemq.com
AT=$(( $(date +%s) * 1000 + 3000 ))   # now + 3 s, UTC ms

# Frame 5 at full brightness
mosquitto_pub -h $B -q 1 -t columna/1/cmd -m "{\"v\":30,\"at\":$AT,\"cmds\":[\"FRM5\",\"BRI100\"]}"

# Red ball on a black background, 50 ms per step
mosquitto_pub -h $B -q 1 -t columna/1/cmd -m "{\"v\":31,\"at\":$AT,\"cmds\":[\"PPCFF0000\",\"PPK000000\",\"ROT50\",\"PPG1\"]}"

# Strips red/green/blue, rotating every second
mosquitto_pub -h $B -q 1 -t columna/1/cmd -m "{\"v\":32,\"at\":$AT,\"cmds\":[\"SCLFF000000FF000000FF\",\"ROT1000\",\"SCR1\"]}"

# Blink every 500 ms
mosquitto_pub -h $B -q 1 -t columna/1/cmd -m "{\"v\":33,\"at\":$AT,\"cmds\":[\"BLK500\"]}"

# Back to the automatic loop, status LED off
mosquitto_pub -h $B -q 1 -t columna/1/cmd -m "{\"v\":34,\"at\":$AT,\"cmds\":[\"AUT\",\"OUT0\"]}"
```

Recompute `AT` before each publish. A value more than 60 s old falls back to
local timing (§3.1).

Commands in one order are applied left to right. Set colors and speed
before turning the mode on, as in the examples, so they apply from its first
step.

### 3.4 Numbering rules for a backend

1. **One numbering source per installation.** Only one process publishes to
   `<p>/<inst>/cmd`. Two independent sources would hand out the same `v`
   twice. In this project that is the app's installation manager
   (`app/app/manager.py`); don't run `firmware/tools/test_installation.py`
   against the same installation at the same time.
2. **Persist the counter.** On startup, and whenever it sees a higher one,
   continue from `max(stored, v in the retained scene, highest v in any
   unit status)`. Masters that numbered SMS orders locally (§6) may have
   moved ahead.
3. **Never retain** an order. Masters ignore retained commands, but the
   broker would replay it to every client that connects.
4. **Validate before numbering**, with the ranges in §3.2. An invalid
   command is skipped identically by every unit and the version still
   advances, but it's better not to send it.
5. **SMS orders arriving on `cmd/in`** (§6) take the same path: validate,
   number, publish on `cmd`.
6. Keep the backend's clock NTP-synced: `at` is UTC.

## 4. Maintenance commands: `<p>/<inst>/<group>/<unit>/cmd`

These are plain-text payloads (not JSON) for one unit. They are not numbered
and don't change the display. Display commands sent here are rejected with
`Rejected maintenance command '…' for unit N (display orders go to …/cmd)`.

| Payload | Send to | Effect |
|---|---|---|
| `STA` | `…/<group>/0/cmd` | Master republishes its own status now |
| `STA` | `…/<group>/<n>/cmd` (n = 1–24) | Master polls slave *n* over LoRa and publishes its status |
| `ROL` | any unit of the group | Roll call: master publishes its own status, then polls every slave (1–24) in turn |
| `NET0` | `…/<group>/0/cmd` only | Master drops its data connection and stays offline |
| `NET1` | `…/<group>/0/cmd` only | Re-enable the data connection (no effect while online) |

```sh
mosquitto_pub -h broker.hivemq.com -t columna/1/1/0/cmd -m ROL
mosquitto_pub -h broker.hivemq.com -t columna/1/1/3/cmd -m STA
```

**Polling.** The master waits 1.2 s for each slave's reply, so a full roll
call takes up to about 30 s. Statuses arrive one by one. Slave units that
don't exist simply never answer, and nothing is published for them.

**Timing.** Without any command, the master publishes its own status every
minute (`APP_STATUS_PERIOD_MS`). It checks its GPS at boot (every 5 s until
the first fix) and then every 5 min (`APP_GPS_CHECK_PERIOD_MS`). It also starts a roll call 15 s after boot,
every minute after that (`LORA_ROLLCALL_MS`), and on every MQTT connect.

**`NET0`.** After `NET0` the master can only be reached by SMS: `NET1` must
come by SMS (§6). The data link drop is deliberate, so it isn't reported as
an outage.

## 5. What the firmware publishes

Subscribe to everything for one installation:

```sh
mosquitto_sub -h broker.hivemq.com -t 'columna/1/#' -v
```

On connect you immediately get the retained `scene`, plus `status`, `hello`
and `online` for every unit that has reported.

### 5.1 `<p>/<inst>/scene`

```json
{"v":29,"at":1793802728111,"scene":"af72f9a6…000100"}
```

- `v`: the installation's current version. **Your next order uses `v + 1`.**
- `at`: UTC ms when this scene took effect.
- `scene`: the 113-byte packed `lora_scene_t` (`firmware/components/lora_link/include/lora_link.h`)
  as hex, little-endian. Masters use it to catch up after an outage. The
  backend only needs `v`.

Layout of `scene`:

| Bytes | Field |
|---|---|
| 0–7 | `at_ms` (int64) |
| 8–11 | `version` (uint32) |
| 12–60 | `cur`: current scene (49 bytes, below) |
| 61–109 | `prev`: undo snapshot for `CLR` (49 bytes) |
| 110 | `prev_valid` (1 = `CLR` would work) |
| 111 | `out` |
| 112 | `ovr` |

Each 49-byte scene: `t0_ms` int64, `frame_num` u16, `brightness` u8,
`blink_ms` u32, `rotate_ms` u32, `rotate_dir` i8 (+1/−1), `flags` u8
(`0x01` loop, `0x02` ping-pong, `0x04` strip-color, `0x08` fill),
`rotate_offset0` u16, `pingpong_pos0` u16, `pingpong_dir0` i8, `fill_pos0`
u16, `stripcolor_offset0` u8, `ball_color` u32, `bg_color` u32,
`stripcolor[3]` u32. Colors are stored as `0x00RRGGBB`.

Decoder:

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

`frame` in the scene is the frame shown at `t0`. While the loop runs, the
frame showing now is different.

### 5.2 `<p>/<inst>/<group>/<unit>/status`

```json
{"inst":1,"group":1,"unit":0,"role":"master","online":true,
 "hwid":"20500D19A324","fw":"2.3.0","v":29,
 "frames":{"version":1,"crc":"e1ed0b07","pending":0},
 "power_mv":1684,"power_ma":1260,"temp_c":0.0,"aht_temp_c":24.0,"aht_hum":65.9,
 "out":1,"gate":1,"ovr":0,"synced":1,
 "rssi_from_master":0,"snr_from_master":0,"rssi_at_master":0,"snr_at_master":0,
 "uptime_s":30089,"clock_corr_ms":0,"last_error":"",
 "gps":"fix","gps_sats":7,"lat":-34.603700,"lon":-58.381600}
```

| Field | Meaning / what to check |
|---|---|
| `role` | `master` (unit 0) or `slave` |
| `online` | `false` when a slave that answered before misses 2 polls in a row. That message only has `inst`, `group`, `unit`, `role`, `online` |
| `hwid` | ESP32 MAC address, identifies the board |
| `fw` | Firmware version |
| `v` | Last order applied. Lower than the scene's `v` means the unit is lagging |
| `frames.version` / `.crc` | Active frames image. **The CRC must be identical on every unit**, or `FRM` shows different images |
| `frames.pending` | Version of a valid image waiting in the inactive slot (`0` = none) |
| `power_mv`, `power_ma` | Power-sense reading and the current calculated from it |
| `temp_c` | LM35 temperature. An exact `0.0` usually means the sensor isn't fitted or connected |
| `aht_temp_c`, `aht_hum` | AHT10 temperature and humidity. **Only masters have an AHT10**: always `0.0` on slaves, and `0.0` on a master whose sensor isn't answering (it retries every 5 min) |
| `out` | Status LED output state |
| `gate` | `1` if strips and LED are allowed to light (input active, or `OVR1`) |
| `ovr` | Override flag |
| `synced` | Slave clock aligned to its master (should be `1`). Always `1` on a master |
| `rssi_from_master`, `snr_from_master` | Slave: how it hears the master. `0` on the master |
| `rssi_at_master`, `snr_at_master` | Slave: how the master heard this reply. `0` on the master |
| `uptime_s` | Seconds since boot |
| `clock_corr_ms` | Slave: last clock correction applied. Small values are normal |
| `last_error` | Most recent rejected command or fault (up to 47 characters). Empty = none |
| `gps` | **Master only.** Last GPS check: `fix`, `no_fix` (NEO-6M answering, no position yet) or `absent` (no NEO-6M answering) |
| `gps_sats` | **Master only.** Satellites the NEO-6M is using |
| `lat`, `lon` | **Master only.** Latest checked position. Kept when a later check has no fix; `null` until the first fix since boot |

Treat RSSI below about −110 dBm as a weak link. These messages are retained,
so the broker keeps the last status even for a unit that has since
disappeared. Check `uptime_s` and the `online` flag.

### 5.3 `<p>/<inst>/<group>/0/hello`

```json
{"inst":1,"group":1,"hwid":"20500D19A324","imei":"866557085137216","fw":"2.3.0",
 "leds":100,"frames_version":1,"frames_crc":"e1ed0b07","lat":null,"lon":null,
 "lora_freq_hz":915200000}
```

Published, retained, on every MQTT connect of a master, and again whenever a
GPS check finds a new position (the first fix, or a move of more than about
50 m). `lat` and `lon` come from the master's NEO-6M and are `null` until it
gets a fix after boot (or always, on a master without a NEO-6M). `lora_freq_hz` is the group's LoRa channel.

### 5.4 `<p>/<inst>/log`

Plain-text lines from every master of the installation:

```
1/G01/U00 04/11/2026 13:06:03 Order v30 accepted (2 cmds), effective at 1793808400000
```

The prefix is the unit label plus local time (Argentina, UTC−3). Before SNTP
sync, the time is replaced with `[no time sync, t=<ms since boot>ms]`.

Lines worth recognizing:

| Line | Meaning |
|---|---|
| `Connected and ready for orders` | Master (re)connected |
| `SNTP time synced` | Clock is now UTC: `at` will be honoured |
| `Order vN accepted (n cmds), effective at T` | Order taken |
| `Order gap: got vN while at vM; applying anyway` | Versions were skipped |
| `Order vN: 'at' not usable (…)` | Applied on local timing instead (clock not synced, or more than 60 s off) |
| `Rejected order: not valid JSON` / `needs numeric v >= 1, …` | Malformed order: not applied, version not advanced |
| `Rejected 'XXX' with payload '…': unknown command or invalid payload` | One command skipped |
| `Rejected 'OUTx' in order N (must be 0 or 1)` | Bad `OUT`/`OVR` payload |
| `Rejected CLR: no previous scenario to restore` | Nothing to undo |
| `Unit N stopped answering` | Slave missed 2 polls |
| `Rejected maintenance command …` / `Rejected NET payload …` | Bad payload on a unit's `cmd` topic |

## 6. SMS (backup channel)

A master reads SMS only while its data connection is down: between
reconnect attempts, or after `NET0`. Only the two configured numbers
(`CELLULAR_NOTIFY_NUMBER_1/2`) are accepted. The message body is a single
command, case-insensitive, for example `frm5`.

| SMS | Effect | Reply |
|---|---|---|
| `STA` | Full text status report | Report |
| `NET1` / `NET0` | Enable or disable the data connection | `OK NET 1` |
| Any display command, `OUT`, `OVR` | Treated as an order (below) | `OK FRM 5` / `ERR …` |

When the master has MQTT, an SMS order is forwarded to the backend on
`<p>/<inst>/cmd/in` to be numbered:

```json
{"cmds":["FRM5"],"src":"sms","from":"1/G01/U00"}
```

Without MQTT, the master numbers it itself (its version + 1), applies it
after 1.5 s and passes it to its slaves. The backend must then continue from
the higher `v` it sees in the next status or scene (§3.4).

## 7. Quick test checklist

1. `mosquitto_sub -h broker.hivemq.com -t 'columna/<inst>/#' -v`. Check that
   `…/0/online` is `1` and note the `v` in `scene`.
2. Wait for `SNTP time synced` in the log, or for a recent `status`.
3. Publish an order with `v` = scene `v` + 1 and `at` = now + 3 s.
4. Expect `Order v… accepted` on `log`, then a new `scene` with the new `v`.
5. Send `ROL` to `…/<group>/0/cmd`. Every unit's `status` should show the new
   `v` and the same `frames.crc`.
