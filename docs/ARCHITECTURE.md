# Columna RGB — Firmware Architecture

ESP-IDF (v6.0-dev) firmware for an ESP32 driving 3 addressable RGB LED strips,
connected via an A76XX-family (SIM7600-personality) cellular modem, controlled
over MQTT with an SMS backup channel. This document is the single reference
for how the system is built, why it's built that way, and what its known
sharp edges are. Read it alongside the Doxygen comments in each component's
headers/`.c` files, which go into more line-level detail than reproduced here.
§1–§11 describe the firmware as built; §12 is the plan for LoRa
master/slave installations, which is not implemented yet.

This project has exactly two maintained documents: this one, and
[`GUIA_PRUEBAS_CLIENTE.md`](GUIA_PRUEBAS_CLIENTE.md) (a Spanish client-facing
test guide). Everything else under `docs/` is vendor reference material
(datasheets), not authored documentation.

## 1. Components

| Component | Responsibility |
|---|---|
| `cellular` | Owns the modem: PPP bring-up via `esp_modem`, MQTT over it via `esp-mqtt`, the SMS backup channel, connection-state notifications, and time sync. Exposes connectivity as `CELLULAR_EVENT`. |
| `frame_mngr` | Owns what the LEDs show: the current frame/brightness/blink/rotation, the background "loop" (auto-cycling random frames), the disconnected-indicator overlay, and command validation/dispatch. |
| `rgb_strip` | Thin RMT driver: pushes one pixel buffer to 3 GPIOs in lock-step. |
| `frame_partition` | Flash-backed frame storage: read/write fixed-size frames from a dedicated partition, with the provisioned frame count persisted in NVS. |
| `power_sense` | Reads a 12V-rail current sensor over ADC, reports present/absent. |
| `temp_sense` | Reads an LM35 board-temperature sensor over ADC, reports degrees C. |
| `luminaria_input` | Active-low enable input (default GPIO4, internal pull-up) gating whether the RGB strips and the status LED/"luminaria" are actually allowed to light up; overridable via `OVR` (§3.11). |
| `led_indicator` | Single-GPIO status LED: turns on `CONFIG_LED_INDICATOR_ON_DELAY_MS` after the luminaria input activates, toggleable via `OUT` (§3.9), gated by `luminaria_input` (§3.11). |
| `main` | Wires everything together: builds `cellular_config_t` from Kconfig, registers the `CELLULAR_EVENT` handler, translates MQTT commands into `frame_mngr`/`cellular`/`led_indicator`/`luminaria_input` calls, forwards `frame_mngr` error reports back over MQTT. |

## 2. Boot sequence (`main/main.c`)

```c
cellular_init(&config);                        // starts supervisor_task, SNTP
luminaria_input_init();                        // before frame_mngr/led_indicator -- both gate output on it, see §3.11
frame_mngr_init();                             // starts frame_mngr_task
frame_mngr_set_error_callback(on_frame_mngr_error);
power_sense_init();
temp_sense_init(power_sense_get_adc_handle());  // shares power_sense's ADC1 unit -- see §8
aht10_sense_init();
esp_event_handler_register(CELLULAR_EVENT, ESP_EVENT_ANY_ID, on_cellular_event, NULL);
led_indicator_init();
```

`frame_mngr_task` starts already showing something sensible: the
disconnected-indicator overlay is raised and the background loop is primed,
both before any connectivity exists — see §4.2.

`cellular`'s supervisor task starts independently and drives the modem
through its own state machine (§3.3); the app only ever finds out about
connectivity changes via `CELLULAR_EVENT`, dispatched on the default
esp_event loop task.

## 3. Component: `cellular`

### 3.1 Tasks & concurrency

Four distinct execution contexts touch this component's state — this is the
single most important thing to understand about it:

| Context | Created by | Runs | Touches |
|---|---|---|---|
| `supervisor_task` | `cellular_init()` | The FSM (§3.3) | `s_netif`, `s_dce`, `s_failures`, `s_reset_cycles`, and most of the notification-related flags below |
| Default event-loop task | ESP-IDF (`esp_event_loop_create_default()`) | `ip_event_handler()`, `ppp_status_event_handler()`, **and every handler the app registers on `CELLULAR_EVENT`** | The event group bits (via `xEventGroupSetBits`); nothing else directly |
| esp-mqtt's own task | esp-mqtt, inside `esp_mqtt_client_start()` | `mqtt_event_handler()` | `s_mqtt` lifecycle signaling, `mark_connected()`, the event group |
| Whoever calls `cellular_mqtt_publish()` | N/A — any task | The publish call itself | `s_mqtt` (read-only, under `s_mqtt_lock`) |

`supervisor_task` spends nearly all its time blocked in
`xEventGroupWaitBits()`. An `EventGroupHandle_t` (not a queue) is used
specifically because the supervisor routinely needs "wake me on *any* of
several unrelated signals" (e.g. PPP got IP *or* PPP lost IP *or* a timeout),
which is exactly what a bitmask wait gives for free across multiple producer
tasks, without one queue per signal source.

`s_mqtt` (the `esp_mqtt_client_handle_t`) is the one piece of state genuinely
shared across arbitrary caller tasks (via `cellular_mqtt_publish()`), so it's
the one thing actually guarded by a mutex (`s_mqtt_lock`) rather than being
single-task-owned — without it, a publish call reading `s_mqtt` could race a
concurrent `stop_mqtt()` destroying that exact client object (use-after-free).

### 3.2 Outbound: `CELLULAR_EVENT`

| Event | `event_data` | Posted when | Meaning |
|---|---|---|---|
| `CELLULAR_EVENT_READY` | `NULL` | `MQTT_EVENT_SUBSCRIBED` | PPP up, MQTT connected *and* subscribed — fully functional. |
| `CELLULAR_EVENT_LOST` | `NULL` | Leaving `SV_MQTT` for `SV_TEARDOWN`, only if `s_ever_connected` and past `CELLULAR_LOST_EVENT_THRESHOLD` consecutive failures | A real, working connection stopped working. Debounced against transient blips, and never fires for the initial post-boot connection attempts (see §3.6). |
| `CELLULAR_EVENT_MQTT_DATA` | `cellular_mqtt_data_t*` | `MQTT_EVENT_DATA`, non-retained messages only | Topic/payload, NUL-terminated, truncated to 31 chars. |
| `CELLULAR_EVENT_ERROR` | `NULL` | `CELLULAR_MAX_RESET_CYCLES` consecutive modem-reset cycles never reached `SV_MQTT` | Non-fatal; the supervisor keeps retrying with a 60s backoff. Also triggers an SMS notification (§3.6). |

Always dispatched on the default event-loop task via `esp_event_post()`,
regardless of which internal task triggered it.

### 3.3 Supervisor FSM

4 states: `SV_CREATE_DCE → SV_CONNECT → SV_MQTT → SV_TEARDOWN`, looping.

| State | Does | Advances to `CONNECT`/`MQTT` when | Falls back to `TEARDOWN`/`CREATE_DCE` when |
|---|---|---|---|
| `SV_CREATE_DCE` | Builds the PPP netif + DTE/DCE (`esp_modem_new_dev`, SIM7600 personality); disables modem command echo | DCE created → `SV_CONNECT` | Either call fails → log, delay 5s, retry |
| `SV_CONNECT` | Logs signal/registration state; runs `check_sms()` (free — no live session to disturb yet); runs the boot sequence (GPS fix, then a best-effort "Device booted up" SMS send, §3.6.2) and sends any pending giving-up SMS notification; parks here (holding off dialing data) only until the GPS side resolves — the SMS send itself is never a reason to keep waiting; then if data is disabled (compile-time or runtime), parks here indefinitely re-checking SMS every 5s; otherwise dials `ESP_MODEM_MODE_DATA` and waits for an IP lease | `BIT_PPP_GOT_IP` → `SV_MQTT` | Timeout, `BIT_PPP_LOST_IP`, or `set_mode(DATA)` failing → `SV_TEARDOWN` |
| `SV_MQTT` | Starts esp-mqtt; waits (bounded) for the subscribe ack; sends a pending "connection restored" notification if one is armed; blocks **indefinitely** until the connection is actually lost | (stays here — `READY`/`MQTT_DATA` are posted from `mqtt_event_handler` without a state change) | `start_mqtt()` failing, no subscribe ack in time, `BIT_MQTT_LOST`, or `BIT_PPP_LOST_IP` → `SV_TEARDOWN` |
| `SV_TEARDOWN` | Stops MQTT, back to `COMMAND` mode. If this teardown was self-inflicted (§3.7), retries immediately without counting it as a failure. Otherwise increments the failure counter, decides retry-vs-reset (§3.4) | n/a | `s_failures < CELLULAR_RECONNECT_MAX_ATTEMPTS` → retry `SV_CONNECT` (3s delay). Otherwise reset the modem and → `SV_CREATE_DCE` |

### 3.4 Failure handling & modem reset escalation

- `CELLULAR_RECONNECT_MAX_ATTEMPTS` consecutive teardowns (default 3) before
  the modem itself gets reset (`AT+CRESET`, + an optional GPIO pulse if
  `CELLULAR_HAS_RESET_GPIO` — disabled on current hardware, see §10).
- `CELLULAR_MAX_RESET_CYCLES` consecutive reset cycles (default 5) that never
  reach `SV_MQTT` before giving up: posts `CELLULAR_EVENT_ERROR`, backs off
  60s, and arms a "still offline" SMS notification (`s_notify_giving_up`) —
  sent from the *next* `SV_CONNECT` pass rather than immediately, since right
  after a modem reset it's essentially never responsive enough yet to
  actually send anything.
- `CELLULAR_LOST_EVENT_THRESHOLD` (default 1) consecutive failures before
  `CELLULAR_EVENT_LOST` fires at all — a debounce against reposting on every
  single retry while stuck reconnecting.

### 3.5 MQTT command grammar & security

Commands arrive on `CONFIG_CELLULAR_MQTT_SUB_TOPIC` (default `columna/led`).
Grammar: **first 3 characters are the command, the rest is the payload**, no
separator (`FRM5`, `BRI70`, `BLK200`, `NET0`, ...).

**MQTT commands are case-sensitive** — `main.c` takes the first 3 bytes of
the payload as-is (no `toupper()`), and every comparison against them
(`strcmp()` in `main.c` and `frame_mngr`'s dispatch table) is exact. `frm5`
or `sta` will not match anything and fall through to rejection. Contrast
with SMS (§3.6), which explicitly uppercases before dispatch, since that
input is typically hand-typed.

`main.c`'s `on_cellular_event()` special-cases `STA` (status report), `NET`
(data-connection toggle, §3.8), `OUT` (LED indicator toggle, §3.9), and `OVR`
(enable-input override, §3.11) itself; everything else is forwarded to
`frame_mngr_cmd_dispatch()`. That function is the actual security boundary:

- **`CON`/`DIS` are internal-only** — these are how `cellular` itself tells
  `frame_mngr` about link state (`frame_mngr_set_link_up/down()`); if either
  arrives as an external command it's rejected outright, never reaching the
  handler that would otherwise flip the indicator overlay.
- **Every numeric payload is strictly validated** (`parse_int_payload()`):
  the whole payload must be a fully-consumed base-10 integer within an
  explicit range (`FRM`: 1..provisioned frame count; `BRI`: 0..100; `BLK`/
  `ROT`: 0..3,600,000ms). Unlike `atoi()`, garbage/partial/empty payloads are
  rejected rather than silently coerced to 0.
- **Unknown commands are rejected too** (not silently ignored) — this closed
  a real gap found in testing: a stray *retained* MQTT message (`21`, left
  over from manual testing) used to be silently dropped by the dispatch
  loop; now it's an explicit, reported rejection. Retained messages
  themselves are now filtered even earlier, in `mqtt_event_handler()`
  (`event->retain`), so a broker-side stale retained publish can never be
  redelivered as a live command on every reconnect again.
- Every rejection is reported via `frame_mngr`'s error callback, which
  `main.c` wires to publish back to the MQTT log topic (§3.10) — so a bad
  command is visible remotely, not just in the serial log.

`frame_mngr_cmd_dispatch()` returns `bool` (accepted/queued vs. rejected),
used both for this MQTT-side reporting and for the SMS OK/ERR ack (§3.6).

### 3.6 SMS backup channel

Exists because MQTT (and the whole data connection) can be down for
extended periods while the modem is still registered and can send/receive
SMS — this is the intended failure mode it covers, not a redundant nicety.

- **Trigger**: texting `CELLULAR_SMS_TRIGGER` (default `STA`, same command
  as MQTT's, case-insensitive, exact match after trimming) gets the full
  compact status
  report (`build_status_report()` — frame/brightness/blink/rotation/mode
  (`LOOP`/`PPG`/`SCR`/`FIL`/`MANUAL` -- see `mode_label()`), link status, signal,
  12V-rail power sense, LED indicator state, RGB/luminaria enable-gate and
  override state (§3.11), data-connection (`NET`) state, frame counts; kept
  under 160 chars, a single SMS segment, which is
  deliberately why it does *not* include the ping-pong/strip-color-rotate
  colors themselves -- just which of those modes is active. Those colors are
  only in the full-sentence MQTT report (`build_status_report_verbose()`,
  via `STA` over MQTT or `cellular_publish_status()`), which has no such
  length constraint.
- **Commands**: anything else is parsed with the *same* 3-char grammar as
  MQTT (case-insensitive, since SMS is typically hand-typed) and routed
  through `frame_mngr_cmd_dispatch()` / the `NET` handler / the `OUT`
  handler (§3.9) / the `OVR` handler (§3.11) — identical validation and
  internal-only rejection either way, so SMS can't do anything MQTT
  couldn't. Replies are a terse
  `OK <CMD> <value>` or
  `ERR <CMD> <value>`, not a full report, to stay cheap to send when signal
  is marginal.
- **Replies vs. broadcasts**: command acks and the `STA` report
  (`send_sms_ts(sender, ...)`) go to whichever number sent the message —
  never broadcast to the other trusted number. The automatic connection
  notifications (§3.6 table) are the opposite: always `notify_numbers(...)`,
  sent to *both* configured numbers regardless of which one (if either)
  triggered the underlying event.
- **Trusted senders**: `CELLULAR_NOTIFY_NUMBER_1`/`_2` are the *only* two
  numbers whose SMS commands/status requests are honored (matched as a
  substring of the last 10 digits, to tolerate carriers inconsistently
  including the country code or Argentina's mobile "9" digit in the
  caller-ID field). Leaving both blank disables the restriction entirely
  (reply to anyone) — not recommended beyond initial bring-up.
- **When SMS is actually checked**: only from `SV_CONNECT`'s free
  command-mode window (every retry attempt, i.e. exactly when disconnected
  and the backup channel matters) — genuinely free, no live session
  disturbed. There is *no* periodic check while stably connected anymore
  (an hourly forced check existed for a while and was removed — see §10);
  if SMS access is needed while otherwise connected, use `NET0` (§3.8) to
  deliberately drop the connection first.
- **Mailbox hygiene**: every check unconditionally deletes all stored SMS
  (`AT+CMGD=1,4`), not just the ones just handled — otherwise old messages
  accumulate until the network starts rejecting new ones (`+SMS FULL`)
  before they're ever seen.

**Connection notifications** — sent to both trusted numbers automatically:

| Event | Text | Sent from | Notes |
|---|---|---|---|
| Boot | `Device booted up. FW v<version>. Location: https://maps.google.com/?q=<lat>,<lon>` (or `...GPS: unavailable` / `...GPS: timed out`, or just `Device booted up. FW v<version>.` with `CELLULAR_GPS_BOOT_ENABLE` off) | First `SV_CONNECT` pass(es), tried *before* `check_sms()` | See §3.6.2 — `SV_CONNECT` holds off dialing data until the GPS side resolves (fix, power-on failure, or timeout) only; the send itself is best-effort and retried later via `notify_connected_if_pending()` if it doesn't go out here. |
| Connected | `MQTT connected` | `SV_MQTT`, right after the subscribe ack | Fires on **every** genuine connect — the first one after boot and every recovery look identical from here, both get it (`s_connected_notified`, reset to false only when `CELLULAR_EVENT_LOST` actually fires). "As close as possible" to actually connecting, at the cost of one extra deliberate PPP blip immediately after (§3.7) — sending it requires briefly leaving DATA mode. |
| Lost | `Connection lost` | `SV_TEARDOWN`, when `CELLULAR_EVENT_LOST` fires | Gated on `s_ever_connected` (§3.6.1) so it never fires for the initial post-boot connection attempts. |
| Giving up | `Still offline after repeated reconnect/reset attempts, retrying` | Next `SV_CONNECT` pass after `CELLULAR_EVENT_ERROR` | Same retry-until-success pattern as the boot notification. |

Separately, `main.c` publishes `Connected and ready for commands` to the MQTT
log topic on every `CELLULAR_EVENT_READY` (including the extra one caused by
the "MQTT connected" SMS's self-inflicted reconnect) — cheap and always
accurate, so it isn't gated by anything; this is the signal that it's safe to
start sending MQTT commands.

**"MQTT connected" is not the authoritative "still connected right now"
signal — `Connected and ready for commands` (MQTT) is.** Sending the SMS
requires leaving DATA mode, which (§3.7/§10) always kills the session that
was *just* established, whether the send itself succeeds or not — so the
SMS really means "the broker acked our subscribe a moment ago," not "we're
connected as you read this." The MQTT log line has none of this cost (no
mode switch, just a publish on an already-live connection), which is why
it's the one to trust for "is it actually up right now."

**`notify_connected_if_pending()` handles "Device booted up" and "MQTT
connected" as a pair, not independently**, because both share the exact
same cost: a forced reconnect, paid once per call regardless of which of
the two (or both) actually gets sent that time. It's called once right
after every successful subscribe, and keeps getting called again every 5s
(from `SV_MQTT`) as long as **either** is still outstanding, up to
`CONNECTED_NOTIFY_MAX_ATTEMPTS` (3) total forced reconnects — each attempt
tries whichever of the two hasn't gone out yet. This went through two
buggy intermediate designs worth knowing about, since the failure modes
were subtle:

1. Originally, "MQTT connected" unconditionally *waited* for
   `s_boot_notified` to be true before attempting anything. Since this
   function only ever fires once per connect, if the connection then just
   stayed up (the common case), there was no "next connect" to retry
   on — a boot notification that lost its race in `SV_CONNECT` (SMS-sending
   readiness has been observed to lag behind data/PPP registration on a
   slow cold start) could silently block "MQTT connected" for the rest of
   the entire online session.
2. The first fix removed that wait but only stopped retrying once
   `s_connected_notified` went true — so if "MQTT connected" happened to
   succeed on the very first attempt while "Device booted up" still hadn't,
   the retry loop exited immediately and boot lost its one piggyback
   chance at this shared budget, going quiet for the session too (a
   regression observed on real hardware: neither SMS arriving at all).

The current version's top-of-function/loop guards both check
`s_boot_notified && s_connected_notified` (not just one), so the shared
retry budget keeps being spent on whichever one is still missing. `Connected
and ready for commands` (MQTT) is unaffected by any of this — it doesn't
depend on either SMS.

#### 3.6.1 Why "Connection lost" doesn't fire on every boot

`s_ever_connected` is only set true the first time `mark_connected()` runs
(a genuine `MQTT_EVENT_SUBSCRIBED`). `SV_TEARDOWN` only posts
`CELLULAR_EVENT_LOST`/sends the "lost" SMS if `s_ever_connected` is already
true — a device still trying to get online for the first time after a power
cycle isn't *losing* anything, and used to send a confusing "Connection
lost" text before it had ever connected once.

#### 3.6.2 Boot-time GPS fix (`run_boot_sequence()`)

When `CONFIG_CELLULAR_GPS_BOOT_ENABLE` is on (the default), the one-time
"Device booted up" SMS carries a Google-Maps link for wherever the device
was powered on. Getting a GNSS fix is slow (real cold starts run tens of
seconds to a couple of minutes) and requires `COMMAND` mode the whole
time, which conflicts with a live `DATA`/MQTT session — so this only ever
runs *before* the first data dial, entirely inside `SV_CONNECT`'s existing
free `COMMAND`-mode window, never once connected:

- `acquire_boot_gps()` advances one step per `SV_CONNECT` pass: first call
  sends `AT+CGNSSPWR=1` (powers the GNSS engine on); every call after that
  polls `AT+CGPSINFO`, until either a fix lands or
  `CELLULAR_GPS_FIX_TIMEOUT_MS` (default 45s, timed from the power-on, not a
  poll count — so it means what it says regardless of how long each pass
  actually takes) elapses. Either way it powers the GNSS engine back off
  (`AT+CGNSSPWR=0`) the moment it's done — it's only ever needed for this
  one boot-time attempt. The default is kept comfortably under
  `frame_mngr`'s own `DISCONNECTED_FALLBACK_MS` (60s) — see the note below.
  If `AT+CGNSSPWR=1` itself fails, `s_boot_gps_pwr_failed` is set so
  `send_boot_notification_now()` can tell that apart from a plain timeout in
  the boot SMS ("GPS: unavailable" vs "GPS: timed out") — both leave
  `s_boot_gps_location` empty, but only one means GNSS was never actually
  polled, which is worth knowing without serial log access.
- `run_boot_sequence()` wraps that: once `acquire_boot_gps()` is done (fix or
  timeout), it makes one best-effort attempt at the SMS via
  `send_boot_notification_now()` and returns immediately either way. Unlike
  the GPS fix itself, the *send* succeeding is not required before
  `SV_CONNECT` proceeds — a SIM with no SMS service, or a modem not yet
  registered, has nothing to do with whether the data connection should
  dial. If the send fails here, `s_boot_notified` stays `false` and
  `attempt_boot_notification()` (called from `notify_connected_if_pending()`,
  §3.6) picks it back up every ~5s once MQTT is up, same fallback as before
  this feature existed.
- `SV_CONNECT` holds off dialing data (`vTaskDelay(3s)`, loop back) only for
  as long as `run_boot_sequence()` returns `false` — i.e. only while the GPS
  fix is still being polled. So first connect, and therefore MQTT coming up,
  is delayed by roughly however long the GPS fix (or its timeout) takes, but
  never by SMS delivery flakiness on top of that. This is deliberate: doing
  it any other way would mean either blocking the whole task for the GPS
  wait in one go (bad — `check_sms` would go unserviced that whole time), or
  trying to piggyback the fix onto `notify_connected_if_pending()` (§3.6) the
  way the plain boot notification used to, which only gets
  `CONNECTED_NOTIFY_MAX_ATTEMPTS` (3) forced reconnects once data is already
  up — nowhere near enough for a real fix, and each attempt costs a
  disruptive live-session teardown to boot.
- **RGB strip interaction**: `frame_mngr` shows a "still connecting"
  indicator overlay on the strips from boot until `frame_mngr_set_link_up()`
  fires (on `CELLULAR_EVENT_READY`, i.e. once MQTT is actually up), falling
  back to normal looping after `DISCONNECTED_FALLBACK_MS` (60s) regardless.
  Because the GPS wait sits *before* the data dial, it directly delays that
  link-up signal — this is why `CELLULAR_GPS_FIX_TIMEOUT_MS` defaults well
  under 60s: even a full GPS timeout leaves headroom for the PPP dial + MQTT
  connect to still land before the strips would have given up and resumed
  on their own anyway. A board with no GNSS antenna wired up
  (`CELLULAR_GPS_BOOT_ENABLE=n` skips GNSS entirely and sends plain
  `Device booted up` as soon as the modem is registered) never pays this
  wait at all.

### 3.7 Self-inflicted disconnects (`s_deliberate_suspend`)

Two things need to briefly suspend a *live* DATA session to run an AT
command: sending the "MQTT connected" notification, and `NET0` disabling the
connection. Both always kill the underlying MQTT session — a PPP LCP/IPCP
renegotiation doesn't leave esp-mqtt's TCP socket alive underneath, even if
it gets the same IP straight back. `s_deliberate_suspend` is how
`SV_TEARDOWN` tells this apart from a real failure: it skips the failure
counter and doesn't post `CELLULAR_EVENT_LOST`, just redialing immediately
instead. Without this guard, sending the "connected" notification would
itself trigger a "lost" event and reset `s_connected_notified`, causing the
very next (re)connect to try sending it again, forever — this was a real bug
hit and fixed during development.

### 3.8 Runtime data-connection toggle (`NET`)

`NET0`/`NET1`, via MQTT or SMS, backed by `cellular_set_data_enabled()`:

- `NET0` disables the data connection at runtime and drops whatever's
  currently up (or mid-connect) immediately, flagged as self-inflicted
  (§3.7) so it doesn't look like a failure. Intended use: an on-demand
  security lockdown — while disabled, the only way to reach the device is
  the two trusted SMS numbers. Broadcasts `MQTT disabled via NET0. Device
  now running SMS-only. Text NET1 to reconnect.` to both trusted numbers
  (`s_notify_disabled`, consumed from `SV_TEARDOWN`'s self-inflicted-teardown
  branch, right after the modem's back in COMMAND mode — no need to
  defer/retry the way boot/giving-up are, since the modem was fully
  functional moments earlier).
- `NET1` re-enables it; picked up within ~5s via `SV_CONNECT`'s holding-loop
  cadence.
- Not persisted — always defaults back to enabled on every boot/power cycle.
- Both directions are technically wired on both channels, but only two
  combinations are actually real-time: `NET0` via MQTT (you're connected
  when you send it) and `NET1` via SMS (the only way back in once
  disabled). `NET0` via SMS while still connected could take a long time to
  be noticed (SMS isn't actively checked while stably connected, §3.6), and
  `NET1` via MQTT is moot by construction (no MQTT to receive it on once
  disabled).

### 3.9 LED status indicator toggle (`OUT`)

`OUT0`/`OUT1`, via MQTT or SMS, backed by `led_indicator_handle_cmd()` (a new
`led_indicator` component, structured like `power_sense`: its own
`led_indicator_init()`/`Kconfig`/`CONFIG_LED_INDICATOR_GPIO`). A single GPIO
driving a status LED, unrelated to the `frame_mngr`-owned RGB strips:

- Commanded on by default; it actually lights up
  `CONFIG_LED_INDICATOR_ON_DELAY_MS` (default 5s) after the `luminaria_input`
  gate opens (see below), independent of connectivity.
- `OUT0`/`OUT1` toggle it manually at any time. Validated the same way `NET`
  is (exact `"0"`/`"1"` payload, rejection reported over the MQTT log topic
  or via the SMS `ERR` ack) — not routed through `frame_mngr_cmd_dispatch()`
  since it isn't a `frame_mngr` concern, the same reasoning that keeps `NET`
  out of that table too.
- Not persisted — the commanded state goes back to on after every
  reset/power cycle.
- Current (commanded) state is included in both `STA` reports (§3.6, §3.10)
  as `Luminaria=ON`/`OFF` (compact) or "Luminaria: on/off" (verbose).
- **Also gated by `luminaria_input` (§3.11)**: what actually reaches the
  GPIO is `s_state && luminaria_input_enabled()`, re-applied on a 100ms timer
  of its own (`apply_output()`/`on_gate_timer()`) so a physical input change
  or an `OVR` command takes effect without needing a fresh `OUT`.
  Unlike the RGB strips, which follow the gate immediately, the indicator
  only turns on `CONFIG_LED_INDICATOR_ON_DELAY_MS` after the gate opens
  (`update_gate_delay()`). It turns off as soon as the gate closes, and the
  delay restarts the next time it opens.
  `led_indicator_get_state()` (and therefore the `Luminaria=`/`Luminaria:`
  `STA` field above) keeps reporting the *commanded* state regardless of the
  gate — the gate's own state is reported separately, see §3.11.
- **Forced low before `led_indicator_init()` even runs**: a 2nd-stage
  bootloader hook (`bootloader_components/led_gpio_hook/hooks.c`,
  `bootloader_before_init()`) drives the GPIO low at the earliest point
  ESP-IDF exposes for custom boot code, using register-level `gpio_ll_*`
  calls (no FreeRTOS/interrupt-allocator running yet, so `driver/gpio.h`'s
  `gpio_config()` isn't available there) — closing the gap between power-on
  and this component's own init, during which the pin would otherwise be
  left floating. The bootloader-stage build doesn't see Kconfig, so the pin
  number is hardcoded in the hook rather than read from
  `CONFIG_LED_INDICATOR_GPIO`; `LED_INDICATOR_GPIO_BOOT_HOOK_NUM`
  (`led_indicator.h`) is the single source of truth both sides reference,
  with a `_Static_assert` in `led_indicator.c` catching drift between them.
  `led_indicator_init()` takes over normally afterwards — full
  `gpio_config()`, gate-recheck timer, `OUT` command, etc. — this hook only
  owns the pin for that initial sliver of boot time.

### 3.10 MQTT log topic, device ID & timestamps

`CONFIG_CELLULAR_MQTT_PUB_TOPIC` (default `columna/log`) receives
human-readable log lines: command-received acks, rejected-command reports,
and `STA`'s full status report — all via `cellular_mqtt_publish()`.

Every publish and every SMS reply/notification is prefixed with the
device's `CONFIG_DEVICE_ID` and a timestamp (`message_prefix()`) — the
device ID matters because multiple devices are expected to share the same
MQTT topics (and possibly the same trusted SMS numbers), so without it
there'd be no way to tell which physical device a given log line, status
report, or notification came from. `CONFIG_DEVICE_ID` doubles as the MQTT
client ID (`cellular_config_t.client_id`, built from it in `main.c`) for
the same reason in reverse: two devices connecting with the same client ID
would have the broker repeatedly disconnect whichever one connected first,
per the MQTT spec.

The timestamp portion is:

- If a sync has ever completed (`s_time_synced`): local time,
  `dd/mm/yyyy HH:MM:SS`, fixed UTC-3 (`TZ=ART3` set once in
  `cellular_init()` — Argentina hasn't observed DST since 2009, so no DST
  rules are needed).
- Otherwise: `[no time sync, t=<ms since boot>]`, using the same
  milliseconds-since-boot convention as `ESP_LOG`'s own `(123456)` prefix,
  so it can still be cross-referenced against the serial log.

**`s_time_synced` is deliberately a separate, persistent flag, *not* a live
check of `sntp_get_sync_status()`.** That API is not the "are we synced"
flag its name suggests: per its own doc comment, it reports
`SNTP_SYNC_STATUS_COMPLETED` only momentarily right after a sync, then resets
to `SNTP_SYNC_STATUS_RESET` while waiting for the *next* periodic resync
(`CONFIG_LWIP_SNTP_UPDATE_DELAY`, 1h default) — even though the system clock
it already set stays perfectly valid the whole time in between. An earlier
version of this code checked that status directly, which made timestamps
incorrectly flip back to "no time sync" about once an hour even though the
clock was fine the entire time. `s_time_synced` is set once, in
`on_sntp_synced()`, and never cleared.

SNTP (`CELLULAR_SNTP_SERVER`, default `pool.ntp.org`) is started once at
boot and syncs opportunistically whenever the PPP link happens to be up,
independent of the supervisor's state — no explicit hook needed. Every sync
(the first one and every periodic resync after) logs `SNTP time synced:
<epoch>` locally and publishes `SNTP time synced` to the MQTT log topic
(best-effort — silently a no-op if MQTT isn't connected at that exact
moment), so it's possible to tell whether it's working at all (relevant if
an APN filters outbound UDP/123 while still allowing MQTT's TCP traffic
through — see §10).

**`on_sntp_synced()` runs on lwIP's own TCP/IP task, not `supervisor_task`**
(`sntp_sync_time()` is invoked via `tcpip_callback()`) — that task's stack is
sized for lwIP's own needs. An earlier version of this callback called
`cellular_mqtt_publish()` directly from there and reliably crashed the whole
device shortly after, with an assert deep inside an unrelated FreeRTOS queue
— the classic signature of a stack overflow corrupting nearby heap memory,
surfacing later when a completely different task touched its own corrupted
structure. Fixed by keeping the callback itself minimal (just sets
`s_time_synced` and `BIT_SNTP_SYNCED`) and doing the actual publish from
`SV_MQTT`'s wait loop instead, which runs on `supervisor_task`'s comfortably
sized 4096-byte stack. Any future SNTP callback work should stay equally
minimal for the same reason.

The timestamp always reflects *when the message was built*, not whenever
it's actually delivered/read — both `cellular_mqtt_publish()` and the SMS
send wrapper (`send_sms_ts()`) compute it synchronously at the point of
sending.

### 3.11 RGB/luminaria enable-input gate & override (`OVR`)

A new component, `luminaria_input`, structured the same read-on-demand way
as `power_sense`/`temp_sense` (its own `luminaria_input_init()`/`Kconfig`/
`CONFIG_LUMINARIA_INPUT_GPIO`, default GPIO4): an active-low input with an
internal pull-up that gates whether the RGB strips (`frame_mngr`, §4) and
the status LED/"luminaria" (`led_indicator`, §3.9) are actually allowed to
light up, layered *underneath* everything else that already controls
them — frame/brightness/blink/rotation state, ping-pong/fill/strip-color-rotate
mode, `OUT`'s commanded on/off.

- `luminaria_input_active()` reads the pin directly: `0` ("active", the wire
  pulled low) means the gate is open and both outputs run exactly as
  otherwise commanded; left open (pulled high, the default with nothing
  wired) means the gate is closed and both are forced off regardless of
  whatever is otherwise commanded, until either the pin goes low again or
  `OVR` forces it.
- `OVR0`/`OVR1`, via MQTT or SMS, backed by `luminaria_input_handle_cmd()`:
  `OVR1` forces the gate open regardless of the physical input; `OVR0`
  returns to following it. Validated the same way `NET`/`OUT` are (exact
  `"0"`/`"1"` payload, rejection reported over the MQTT log topic or via the
  SMS `ERR` ack) — not routed through `frame_mngr_cmd_dispatch()` since it
  isn't a `frame_mngr` concern, same reasoning that keeps `NET`/`OUT` out of
  that table too. Not persisted — always restarts following the physical
  input (no override) on every reset/power cycle.
  `luminaria_input_enabled()` (`luminaria_input_active()` OR the override
  flag) is the one function anything gating actual output should call.
- **Where the gate is actually applied — two different mechanisms, since
  the two outputs have no shared render loop to piggyback on**:
  - `frame_mngr`'s `render_tick()` (§4.3): everything *above* the final
    pixel push — loop/blink/rotation/ping-pong/fill/indicator-phase
    advancement, frame selection — keeps running regardless of the gate;
    only the pixel buffer actually handed to `rgb_strip_show()`/
    `rgb_strip_show_channels()` is zeroed when the gate is closed. Same
    "render-time substitution, nothing underneath is disturbed" pattern as
    the disconnected-indicator overlay (§4.1) and ping-pong (§4.1.1) — lifting
    the gate again reveals whatever would already be showing.
  - `led_indicator` (§3.9): has no existing per-tick loop of its own to
    piggyback a gate re-check on, so it gained one purely for this — a
    100ms timer (`on_gate_timer()`) that re-applies `s_state &&
    luminaria_input_enabled()` to the GPIO. Without it, a physical input
    change or an `OVR` command (neither of which touches `s_state`) would
    sit un-applied until the next unrelated `OUT` command happened to come
    in.
- **Reported in both `STA` reports** (§3.6, §3.10) as `EN=ON`/`OFF` +
  `OVR=ON`/`OFF` (compact, next to the existing `Luminaria=` field) or
  "Tiras/Luminaria habilitadas: on/off (anulacion: on/off)" (verbose, next
  to "Luminaria:") —
  `EN` is the actual gate state (`luminaria_input_enabled()`: physical input
  OR override), not either individual output's own commanded on/off, which
  is what the pre-existing `Luminaria=`/`Luminaria:` field already covers
  (§3.9).
- **GPIO4 default is deliberately not a boot-strapping pin** (unlike
  `LED_INDICATOR_GPIO`'s GPIO0 default, §10) — still confirm against the
  actual hardware revision before relying on it, same caution as any GPIO
  choice on this chip (the `Kconfig` help text lists which pins to avoid).

## 4. Component: `frame_mngr`

### 4.1 Data model

A single `frame_t` (`s_current_frame`) plus independent overlay/loop state,
all owned exclusively by `frame_mngr_task` (no locking needed):

- **Background loop** (`s_loop_enabled`, default **on** in 1.x; since 2.1.0
  units boot showing frame 3 with the loop **off**, as if `FRM3` had been
  sent, and `AUT` starts it): picks a new random
  frame (excluding a hardcoded frame) every 120s (`LOOP_SWITCH_MS`). Runs
  regardless of link connectivity. Paused by any of `FRM`/`BRI`/`BLK`/`ROT`/`INV`; resumed by
  `AUT` — which continues from whatever frame/brightness/blink/rotation a
  preceding manual command left in place, *not* a fresh random frame with
  loop defaults (that reset behavior — 100ms rotation, no blink, 70%
  brightness, new random frame — is what only the very first-ever connect
  uses, via `resume_from_disconnect()`, see below).
- **Disconnected-indicator overlay** (`s_link_lost_indicator`, default
  **raised** at boot): a pure render-time substitution (solid yellow,
  200ms blink) that replaces whatever the loop/pause state would otherwise
  show, without touching any of it — lifting it reveals exactly what was
  running underneath. Raised by `DIS`, lowered by `CON` (both internal-only,
  driven by `cellular`'s `CELLULAR_EVENT_LOST`/`READY`).
  **Only ever raised once, for the very first link-down since boot**
  (`s_ever_linked_up`) — later disconnects are deliberately *not* shown
  visually at all (they're reported via SMS/MQTT text instead, see
  `cellular.c`'s notifications), so a run of several disconnect/reconnect
  blips within a short span isn't visually disruptive with a repeated
  yellow blink. If the overlay stays raised more than 60s without a `CON`
  (`DISCONNECTED_FALLBACK_MS`, only reachable during that first, pre-connect
  wait), the render loop gives up waiting and starts looping from a fixed
  frame anyway, on the theory that showing *something* beats an indefinite
  yellow blink.
- **`CON` after the first connect**: since the indicator is never raised
  again, `handle_link_up_cmd()` has nothing to lower — and nothing else to
  do either. A disconnect/reconnect blip leaves whatever state was in place
  completely untouched: loop running stays running, a manual pause (`FRM`/
  `BRI`/`BLK`/`ROT`/`INV`) stays paused on exactly that frame, ping-pong
  (§4.1.1) stays engaged — and never forces a jump back to
  `CONNECT_FIRST_FRAME` — only the very first connect after boot gets that
  fresh-start treatment. **Reconnecting is deliberately not treated as an
  implicit `AUT`**: if a client was mid-way through setting up a specific
  frame when the link dropped, the expectation is that it stays exactly as
  they left it until they explicitly send `AUT` themselves — an earlier
  version of this function auto-resumed a paused loop on every reconnect,
  which silently discarded that intent.

#### 4.1.1 Ping-pong mode

A few pixels bouncing back and forth, enabled by `PPG1` / disabled by `PPG0`
(`s_pingpong_enabled`). Built as a **render-time substitution**, the same
pattern as the disconnected-indicator overlay — it never touches
`s_current_frame.frame_data`, so `PPG0` needs no save/restore logic, it just
reveals whatever was already there.

- **Position** (`s_pingpong_pos`/`s_pingpong_dir`) bounces at either end of
  the strip instead of wrapping — the one genuinely new piece of render
  logic, since every other mode in this file only ever wraps (see the
  marquee rotation in §4.3).
- **Speed, brightness, blink are not separate ping-pong settings** —
  `ROT`/`BRI`/`BLK` are reused as-is, applying to `s_current_frame`'s
  existing fields exactly as they do to a stored frame (`ROT`'s value is
  literally the ping-pong step interval, falling back to
  `PINGPONG_DEFAULT_STEP_MS` if it's currently 0, which would otherwise
  freeze the ball). Colors are the only new state: `PPC`/`PPK` set
  `s_pingpong_ball_color`/`s_pingpong_bg_color`, both packed 24-bit
  `0xRRGGBB` values. Parsed as **hex, not decimal** — the one payload format
  that isn't base 10 — via `parse_int_payload_base()` (a thin generalization
  of the same `parse_int_payload()` every other command uses, adding a
  `base` argument; existing callers are unaffected, still base 10). A bare
  `FF0000` and an explicit `0xFF0000` both work (`strtol()`'s own tolerance
  for an optional prefix in base 16).
- **Mutually exclusive with the loop**, same as any manual command
  (`PPG1` sets `s_loop_enabled = false`). `PPG0` does *not* auto-resume the
  loop (matches how turning off a static frame doesn't either) — `AUT` is
  the only thing that both resumes the loop from its current state *and*
  clears ping-pong, treating it as another manual override `AUT` supersedes.
- Ball size is fixed (`PINGPONG_BALL_SIZE`, 3 pixels) — not currently its own
  command; the customization surface deliberately stayed to speed + two
  colors, reusing existing validated commands wherever possible instead of
  inventing new ones.

#### 4.1.2 Restoring the previous scenario (`CLR`)

A single-level "undo" for scene changes, layered on top of the state
described above. `save_scenario_snapshot()` captures `s_current_frame` plus
the loop/rotation-direction/ping-pong/fill state into `s_prev_scenario`
immediately before a validated `FRM`, `PPG`, or `FIL` (§4.1.3) is applied
(`handle_frame_cmd()`/`handle_pingpong_enable_cmd()`/
`handle_fill_enable_cmd()`) — those are the only three commands that change
*which* scenario is showing; `BRI`/`BLK`/`ROT`/`INV`/`AUT` tweak the current
one in place and don't touch the snapshot.

`CLR` (`handle_clear_cmd()`) copies that snapshot back over the live state
and clears `s_prev_scenario_saved`. That flag is what makes this one level
deep rather than a stack: a second `CLR` in a row finds nothing saved and is
rejected (reported the same way an invalid payload is) — only another
`FRM`/`PPG`/`FIL` arms it again (§4.1.3). Not persisted — `s_prev_scenario`
is a plain static, lost like everything else in this file on reboot/power
loss.

#### 4.1.3 Fill mode

Pixels light up one by one, `FIL1`-enabled / `FIL0`-disabled
(`s_fill_enabled`), until the whole strip is lit — held for one interval,
then it snaps back to all-off and starts over. Same **render-time
substitution** pattern as ping-pong/strip-color-rotate — never touches
`s_current_frame.frame_data`, so `FIL0` just reveals whatever was already
there, same as `PPG0`.

Reuses more of the existing command surface than ping-pong does, rather than
adding new settings:

- **`ROT`** is the step interval (falling back to `FILL_DEFAULT_STEP_MS`,
  200ms, if currently 0), same fallback-if-zero pattern as ping-pong/
  strip-color-rotate.
- **`BRI`/`BLK`** apply exactly as they do to a stored frame or either other
  mode — no change needed to support this, they already gate/scale
  uniformly in `render_tick()`'s compose step regardless of which mode is
  active.
- **`PPC`** sets the lit-pixel color — deliberately the *same* setting as
  ping-pong's ball color (`s_pingpong_ball_color`), not a separate `FLC`;
  there's no reason for the two to disagree; and `s_fill_pos` (a lit-pixel
  *count*, not a position) is fine sharing that variable safely with
  ping-pong's own position/direction state since the two modes are mutually
  exclusive.
- **`INV`** (`s_rotate_dir`) picks which end fills from — `+1` (the
  default) from pixel 0 upward, `-1` from the far end backward. Ping-pong
  and strip-color-rotate both ignore `INV` (their own direction/order is
  independent), fill mode is the second consumer of it besides the marquee
  rotation (§4.3). Flipping it mid-fill takes effect immediately, same
  "from the current state onward, not seamlessly" behavior `INV` already
  has for the marquee — the lit *count* doesn't change, only which end it's
  counted from, so the lit segment visibly jumps to the other end rather
  than continuing smoothly.

**Mutually exclusive with ping-pong, strip-color-rotate, and the loop.**
Enabling any one of the three (`PPG1`/`SCR1`/`FIL1`) now explicitly clears
the other two's enabled flags, in addition to pausing the loop — without
that, enabling a second one without disabling the first left both flags
set, and since `render_tick()`'s timer-advance and compose steps don't
check them in the same order, the composed output and the mode actually
being *ticked* forward could silently diverge (e.g. strip-color-rotate
shown on screen while ping-pong's own position kept advancing invisibly
underneath). `FIL0` does *not* auto-resume the loop, same as `PPG0`/`SCR0`
— `AUT` is the only thing that both resumes the loop and clears whichever
of the three was active.

### 4.2 Command table

| Command | Effect | Payload |
|---|---|---|
| `FRM` | Load a specific frame, pause the loop | integer, 1..provisioned frame count |
| `BRI` | Set brightness | integer, 0..100 |
| `BLK` | Set blink interval (0 = off) | integer, 0..3,600,000 ms |
| `ROT` | Set rotation/marquee speed (0 = off) | integer, 0..3,600,000 ms |
| `INV` | Flip rotation direction, from the current state onward; also which end fill mode fills from (§4.1.3) | none |
| `AUT` | Resume the loop from the current state (§4.1); also exits ping-pong/strip-color-rotate/fill mode | none |
| `CLR` | Restore the scenario running before the last `FRM`/`PPG`/`FIL` (§4.1.2) | none |
| `PPG` | Enable/disable ping-pong mode (§4.1.1) | `0` or `1` |
| `PPC` | Set ping-pong ball color; also the lit-pixel color for fill mode (§4.1.3) | hex, `000000`..`FFFFFF` (`RRGGBB`) |
| `PPK` | Set ping-pong background color | hex, `000000`..`FFFFFF` (`RRGGBB`) |
| `SCR` | Enable/disable strip-color-rotate mode (§4.1.2) | `0` or `1` |
| `SCL` | Set the three strip colors | hex, 3x `RRGGBB` back-to-back (18 digits) |
| `FIL` | Enable/disable fill mode (§4.1.3) | `0` or `1` |
| `CON` | Internal only — lower the disconnected overlay | none |
| `DIS` | Internal only — raise the disconnected overlay | none |

All validation (`cmd_payload_is_valid()`) happens synchronously in
`frame_mngr_cmd_dispatch()`, before the command is even queued to
`frame_mngr_task` — this is what lets both MQTT and SMS callers get an
immediate accept/reject answer rather than waiting on the task to actually
process it.

### 4.3 Render tick

Runs every 100ms (`RENDER_TICK_MS`) from `frame_mngr_task`: advances the
loop/blink/rotation/indicator timers, composes the final pixel buffer
(indicator overlay wins outright when raised; otherwise the current frame
with brightness scaling and rotation offset applied), and pushes it via
`rgb_strip_show()` — except strip-color-rotate mode (§4.1.2), the one case
that composes `RGB_STRIP_COUNT` separate buffers and pushes them with
`rgb_strip_show_channels()` instead, returning early once it has (the two
push paths share `report_strip_result()` for the failure-reporting logic
below, so this doesn't fork the actual reporting behavior). A strip-write
failure is reported (§3.5's error callback) once at onset of a run of
failures, not on every single 100ms tick, to avoid flooding the MQTT log
topic during a persistent fault.

`luminaria_input_enabled()` (§3.11) is read once per tick and applied last:
if the gate is closed, whichever buffer(s) were just composed are zeroed
right before the push, regardless of which branch above produced them —
every timer/phase advance above still ran normally, only the actual light
output is suppressed.

## 5. Component: `rgb_strip`

Thin driver: one RMT TX channel + WS2812-style byte encoder per configured
GPIO (default GPIO 25/26/27, `RGB_STRIP_GPIO_0/1/2`). No external managed
component — reuses the same waveform approach as ESP-IDF's own `led_strip`
example. On a per-channel transmit failure, it resets that one RMT channel
(`rmt_disable`/`rmt_enable`) rather than giving up, since a wedged channel
has been observed in practice (§10). Two ways to push a frame, both sharing
the same per-channel transmit/error-recovery logic (`show_one_channel()`):
`rgb_strip_show()` mirrors one buffer to all three strips in lock-step (the
common case — every `frame_mngr` mode except one); `rgb_strip_show_channels()`
pushes a different buffer to each strip, for strip-color-rotate mode
(§4.1.2), the one case where the three outputs genuinely need to show
different things.

## 6. Component: `frame_partition`

Read/write access to fixed-size (300-byte, 100 LEDs × 3 bytes BRG) frames
packed back-to-back in a dedicated flash partition. The *provisioned* frame
count (as opposed to the partition's raw capacity) is persisted in NVS,
seeded from `FRAME_PARTITION_INITIAL_FRAME_COUNT` (default 22) only the
first time the device boots with nothing stored yet — every frame-picking
consumer (the loop's random pick, `FRM`'s upper bound) uses this count, not
raw capacity, so frames beyond what's actually been provisioned are never
selected. `frame_partition_write()` bumps the count automatically when
writing past it; writes take an internal lock since NOR flash erases a whole
4096-byte sector at a time and a 300-byte frame doesn't divide it evenly, so
a write has to read-patch-erase-write whole sectors without disturbing
neighbouring frames sharing one.

## 7. Component: `power_sense`

Single ADC1 oneshot reading (`POWER_SENSE_ADC_CHANNEL`, default channel 0 =
GPIO36) of an ACS712 current sensor on the 12V rail, reported as both the
raw voltage (`power_sense_read_mv()`) and a calculated current
(`power_sense_read_ma()` / `power_sense_calc_ma()`), used in the status
report. The calculation is a straight-line fit from two empirically
measured constants — `POWER_SENSE_ZERO_MV` (output at zero current, default
1600mV) and `POWER_SENSE_SENSITIVITY_MV`/`_MA` (output increases by the
former per the latter of current, default 100mV per 1500mA) — since this
ACS712 is powered at 3.3V rather than its datasheet-nominal 5V, which is
why its zero point is ~1.6V rather than ~2.5V; re-measure both if the
sensor, its supply, or the wiring changes. No resistor divider is fitted
between the sensor and the ADC pin on this hardware — comfortably safe at
the calibrated zero point, but a large current draw pushes the output
higher (see the calibration constants), so confirm the expected maximum
current stays within a voltage the ADC pin can safely see.

## 8. Component: `temp_sense`

Single ADC1 reading (`TEMP_SENSE_ADC_CHANNEL`, default channel 3 = GPIO39,
averaged/de-spiked — see below) of an LM35 board-temperature sensor,
reported in the status report alongside `power_sense`'s figures. The LM35
itself is a fixed 10mV per degree C from 0V at 0C (`TEMP_SENSE_MV_PER_C`) —
so `temp_sense_calc_deci_c()` is a straight unit conversion, not a measured
fit — but see `TEMP_SENSE_OFFSET_MV` below: the *ADC path* as a whole still
needed one. Values are carried as deci-C (tenths of a degree, e.g. `253` for
25.3C) to keep one decimal place of resolution without floating point, the
same integer-only approach `power_sense` uses for mV/mA.

**Attenuation and noise filtering, unlike `power_sense`**: the LM35's whole
everyday-temperature output is a few hundred mV (400mV at 40C, topping out
at 1500mV even at 150C) — much smaller than the ACS712's ~1.6V typical
signal — so `temp_sense` uses `ADC_ATTEN_DB_6` (~150-1750mV characterized)
rather than `power_sense`'s `ADC_ATTEN_DB_12` (~150-2450mV): the narrower
range still comfortably covers the LM35's full span while giving the 12-bit
ADC better resolution and characterization accuracy where readings actually
fall. Separately, noise is fought in two layers: `read_one_mv()` averages
`CONFIG_TEMP_SENSE_OVERSAMPLE_COUNT` (default 64) raw `adc_oneshot_read()`
samples into one reading — a single one-shot ESP32 ADC1 sample is noisy
enough on its own (worse near an actively-transmitting cellular modem) that
a signal this small can swing by tens of degrees read to read without it —
and `temp_sense_read_mv()` then takes `CONFIG_TEMP_SENSE_SPIKE_SAMPLE_COUNT`
(default 32) of those readings, sorts them, and averages all but the
`CONFIG_TEMP_SENSE_SPIKE_TRIM_COUNT` (default 4, the config's max) lowest and
highest — a trimmed mean, catching rarer/larger excursions (e.g. a modem TX
burst landing mid-conversion) that could still bias a single oversampled
reading if unlucky. Attenuation, oversampling, and the trimmed mean each fix
a different thing: attenuation is about the ADC's characterization curve,
oversampling about steady sample-to-sample noise, the trimmed mean about
rare outlier readings that oversampling alone doesn't reliably catch;
`power_sense`'s much larger signal has historically made all three less
visible there, though the same one-shot-read pattern is still in place.

**`TEMP_SENSE_OFFSET_MV`** (default 107): subtracted from the trimmed-mean
result at the very end of `temp_sense_read_mv()`, so both `temp_sense_read_mv()`
itself and everything built on it (`temp_sense_calc_deci_c()`,
`temp_sense_read_deci_c()`) already reflect it. Despite the LM35 itself
needing no zero-point calibration, the ADC measured a non-zero voltage with
the input tied to GND — this cancels that measured floor out, the same role
`power_sense`'s `POWER_SENSE_ZERO_MV` plays for the ACS712, just empirically
sourced from the ADC path here rather than the sensor's own datasheet
characteristic. Re-measure (input to GND, read the reported mV) if the board
or wiring changes.

**The compact SMS report and the verbose MQTT/`STA` report disagree on what
to show**: `build_status_report()` (the compact SMS one) still computes and
shows a temperature (`TEMP=<deci-C>` via `temp_sense_read_deci_c()`), but
`build_status_report_verbose()` (the full-sentence MQTT/`STA` report) shows
the raw `temp_sense_read_mv()` value directly, labeled `AD-AUX`, rather than
a computed temperature — useful while the sensor's calibration (e.g.
`TEMP_SENSE_OFFSET_MV` above) is still being dialed in against a known
reference, without a degree-conversion step obscuring the underlying number.

**Shares `power_sense`'s ADC1 unit handle** rather than creating its own:
ESP-IDF's `adc_oneshot` driver exclusively claims a physical ADC unit on
`adc_oneshot_new_unit()` and only releases it on `adc_oneshot_del_unit()`, so
a second `new_unit()` call for `ADC_UNIT_1` fails outright. `main.c` calls
`power_sense_init()` first, then `temp_sense_init(power_sense_get_adc_handle())`
— `temp_sense` just registers its own channel (`adc_oneshot_config_channel()`)
on that shared handle. Any future ADC1 consumer must do the same rather than
calling `adc_oneshot_new_unit()` again.

## 9. Full command reference

| Cmd | Payload | MQTT | SMS | Handler |
|---|---|---|---|---|
| `FRM` | 1..N | ✓ | ✓ | `frame_mngr` |
| `BRI` | 0..100 | ✓ | ✓ | `frame_mngr` |
| `BLK` | 0..3,600,000 | ✓ | ✓ | `frame_mngr` |
| `ROT` | 0..3,600,000 | ✓ | ✓ | `frame_mngr` |
| `INV` | none | ✓ | ✓ | `frame_mngr` |
| `AUT` | none | ✓ | ✓ | `frame_mngr` |
| `CLR` | none | ✓ | ✓ | `frame_mngr` (§4.1.2) |
| `PPG` | `0`/`1` | ✓ | ✓ | `frame_mngr` (§4.1.1) |
| `PPC` | hex `000000`..`FFFFFF` | ✓ | ✓ | `frame_mngr` (§4.1.1) |
| `PPK` | hex `000000`..`FFFFFF` | ✓ | ✓ | `frame_mngr` (§4.1.1) |
| `SCR` | `0`/`1` | ✓ | ✓ | `frame_mngr` (§4.1.2) |
| `SCL` | hex, 3x `RRGGBB` (18 digits) | ✓ | ✓ | `frame_mngr` (§4.1.2) |
| `FIL` | `0`/`1` | ✓ | ✓ | `frame_mngr` (§4.1.3) |
| `STA` | none | ✓ | ✓ (exact word) | `cellular` (status report) |
| `NET` | `0`/`1` | ✓ (real-time for `0`) | ✓ (real-time for `1`) | `cellular` (§3.8) |
| `OUT` | `0`/`1` | ✓ | ✓ | `led_indicator` (§3.9) |
| `OVR` | `0`/`1` | ✓ | ✓ | `luminaria_input` (§3.11) |
| `CON`/`DIS` | none | rejected | rejected | internal only, `cellular` → `frame_mngr` |

Command letters are **case-sensitive over MQTT** (must be exact uppercase,
e.g. `FRM5` not `frm5`) and **case-insensitive over SMS** (uppercased before
dispatch, since it's normally hand-typed) — see §3.5/§3.6.

## 10. Known issues, caveats & deliberately-not-done

- **Default event-loop task stack overflow (root-caused, fixed)**: the
  device reliably crash-rebooted a few hundred ms after any MQTT command was
  received or `CELLULAR_EVENT_READY` fired, with an assert deep inside an
  unrelated FreeRTOS queue (`xQueueGenericSend`, from
  `esp_event_loop_run()`'s own recursive mutex give-back) — the classic
  signature of stack overflow corrupting nearby heap memory, surfacing later
  when some unrelated code touched the corrupted structure. Root cause:
  `CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE` (the default event-loop task —
  the one every `CELLULAR_EVENT` handler, i.e. `main.c`'s
  `on_cellular_event()`, runs on) defaults to a mere 2304 bytes, and that
  handler now calls `cellular_mqtt_publish()` (~340 bytes of local buffers)
  which calls into `esp_mqtt_client_publish()` — all nested on top of
  `esp_event_loop_run()`'s own frame, plus several `ESP_LOG`/`snprintf` calls
  each claiming their own stack. Fixed by raising it to 6144 in both
  `sdkconfig` and `sdkconfig.defaults` (the latter specifically so a config
  regeneration can't silently revert to the crash-prone default). A related,
  separately-real bug was also found and fixed along the way:
  `on_sntp_synced()` (see §3.9) was making the same kind of
  `cellular_mqtt_publish()` call from lwIP's own TCP/IP task, which has an
  even smaller, differently-purposed stack budget — fixed by deferring that
  publish to `supervisor_task` instead. Both were real, independently
  reproducible stack-overflow risks from the same underlying pattern:
  calling into `esp_mqtt_client_publish()` from a task whose stack wasn't
  sized with that in mind.
- **Rx Break / silent UART corruption**: the modem UART occasionally reports
  a "Rx Break" (RXD held low for a full frame) with no clear root cause
  identified — possibly a power-rail sag on the modem's supply during a TX
  burst or LED current transient, possibly something else. Outside CMUX mode
  (which this project doesn't use), `esp_modem`'s own error handling no-ops
  on this, so nothing reacts to it directly. A fix that hooked
  `esp_modem_set_error_cb()` to force an immediate reconnect on this
  condition was built and tested, but reverted — it forced reconnects far
  more often than warranted (some Rx Breaks are apparently benign/transient)
  and lives on a separate branch if revisited. The lighter mitigation kept
  in this branch instead: a shorter MQTT keepalive
  (`CELLULAR_MQTT_KEEPALIVE_S`, default 15s vs. esp-mqtt's 120s default) so
  a genuinely dead connection is still caught reasonably quickly via the
  normal PING/PONG path, without reacting to Rx Break specifically.
- **`power_sense` wired without a resistor divider**: see §7 — comfortably
  safe at the calibrated ~1.6V zero point, but there's no software limit on
  how high a large current draw can push the sensor's output, and nothing
  currently protects the ADC pin if that approaches its absolute maximum
  rating. Works today but is a hardware risk the firmware can't correct in
  software.
- **`LED_INDICATOR_GPIO` defaults to GPIO0**, an ESP32 boot-mode strapping
  pin (§3.9). Kept as-is to match current hardware wiring rather than
  silently reassigned, but it means the indicator (on by default ~5s after
  the luminaria input activates) is now actively driving a pin that must stay high/floating for
  a normal boot — confirm this is the intended pin before relying on it, or
  move the LED to a non-strapping GPIO if the wiring allows.
- **Public, unauthenticated MQTT broker** (`broker.hivemq.com` by default,
  no username/password configured): anyone who knows the topic name can
  publish to it. Payload validation and the `CON`/`DIS` lockout blunt most
  of the practical risk, and `NET0` provides an escape hatch to drop MQTT
  entirely if this becomes a real concern, but a private broker or
  credentials would close the gap more fully.
- **`NET` state isn't persisted**: a power cycle always re-enables the data
  connection, even if it was deliberately disabled. Deliberate simplicity —
  treat `NET0` as a live/session toggle, not a permanent configuration.
- **SMS is not checked while stably connected** (by design, see §3.6) — the
  previous hourly forced check was removed because it cost a real, visible
  reconnect every time just to peek for messages that usually weren't
  there. `NET0` is the deliberate replacement for "I need SMS access right
  now."
- **Argentine mobile number ambiguity**: carriers/networks have been
  observed to report an incoming SMS sender's caller ID both with and
  without the "9" mobile-access-code digit for the same physical number.
  `number_matches()` works around this by matching only the last 10 digits
  rather than the full E.164 string.
- **`esp_modem_set_command_mode()`/`esp_modem_resume_data_mode()`** (the
  lightweight "+++"/"ATO" escape that would pause AT access without
  disturbing a live PPP session) are not actually linkable in this vendored
  `esp_modem` version — the C++ methods exist but their C wrappers are
  missing from `esp_modem_c_api.cpp` in every build configuration. Every
  "briefly go to COMMAND mode" operation in this codebase (SMS checks, the
  reconnect notification, `NET0`) therefore uses a real
  `esp_modem_set_mode(COMMAND/DATA)` round trip instead — a genuine PPP
  teardown + redial, not a quiet pause, which is *why* those operations
  always kill the live MQTT session underneath (§3.7).
- **GPIO27** (one of the 3 strip outputs) was suspected dead during
  development after an isolated hardware test showed 0V with no toggling —
  temporarily moved to GPIO14, then reverted back to GPIO27 after further
  investigation (root cause not conclusively documented). Current
  configuration uses GPIO25/26/27 as originally intended.
- **Modem hardware reset GPIO** (`CELLULAR_HAS_RESET_GPIO`) exists in code
  but is disabled by default — an earlier attempt to wire a physical
  reset/PWRKEY pin didn't work reliably on this hardware and was backed out.
  Software `AT+CRESET` is the only reset mechanism actually in use.

## 11. Configuration reference

All Kconfig options live under `main/Kconfig` (MQTT broker/topic identity)
and each component's own `Kconfig`. Notable ones not already covered above:
`CELLULAR_UART_TX_PIN`/`RX_PIN` (default 18/19), `CELLULAR_UART_BAUD`
(115200), `CELLULAR_CONNECT_TIMEOUT_MS` (60000),
`CELLULAR_SUBSCRIBE_TIMEOUT_MS` (15000), `CELLULAR_DISABLE_DATA_CONNECTION`
(compile-time SMS-only test mode, distinct from the runtime `NET` toggle),
`LUMINARIA_INPUT_GPIO` (default GPIO4, §3.11).
See each `Kconfig` file directly for the full, current list with defaults —
this document intentionally doesn't duplicate every field, only the ones
load-bearing for understanding the design.


## 12. Planned: LoRa installations (master/slave)

> **Status: design plan, not implemented.** §1–§11 describe the firmware as
> it runs today. This section describes where it's going, what has to change
> in the existing components to get there, and what's still open (§12.15).
> Move each part into the main sections as it lands. It reflects the
> review rounds up to 2026-11-02; what's still open is in §12.15.

### 12.1 Requirements

- **Installation**: what the backend controls as **one** thing (a street, a
  plaza). It may hold hundreds of units across many groups, and **every
  unit in it shows the same thing at the same time**. Reports (status,
  errors) stay per unit.
- **Group**: one **master** (A7670 LTE modem + RFM95) and up to 24
  **slaves** (RFM95, no modem). There's a modem every 25 units, however
  many groups an installation has.
- Different installations may show different things, but they're
  kilometres apart (e.g. a street and a plaza), so they never share radio
  range.
- Layout inside an installation: units ~20 m apart, mounted at lamp-post
  height, with each master in the middle of its group (the farthest slave
  ~240 m away). Groups sit back to back. The largest planned installation
  is a **long street of ~500 devices (~20 groups, ~10 km)**; plazas are
  smaller.
- Antennas (RFM95 and A7670) are mounted outside the column. The serial
  port is only reachable by taking a unit apart, so **everything after
  installation has to work remotely**: status, firmware, frames.
- There are no deployed units yet; the design starts fresh.
- One firmware binary for every device. **Installation, group, unit number,
  role and LED variant are written when the board is flashed**, at a
  flashing station that isn't the backend, and **printed on a sticker on
  the case**. Units ship as labelled kits, and a dead unit's sticker says
  exactly what to flash onto its replacement (§12.3). A serial shell can
  set or fix them later, and stays enabled in production.
- **No leader**: every master receives the backend's orders for its
  installation directly, on one shared topic (§12.8).
- The master gets a GPS fix at boot and reports it (the fitted A7670 has
  GNSS; tested).
- LED variants: **3 strips × 100 LEDs** or **3 strips × 300 LEDs**, rendered
  from the same `frames` partition contents.
- `frame_mngr` keeps its commands and visual behaviour (its timekeeping
  changes, §12.10).
- Each unit has its own physical luminaria input.
- Board: ESP32 dev kit with an **ESP32-WROOM-32D**, on a carrier PCB.
- Radio: **RFM95** (SX1276 inside, 915 MHz) on SPI — `MISO GPIO12`,
  `MOSI GPIO13`, `SCK GPIO14`, `CS GPIO15`, `RESET GPIO2`, `DIO0 GPIO32`;
  DIO1 not connected. A7670 UART on GPIO18/19. **These pins are fixed for this
  iteration** (§12.7).
- OTA for firmware and frames: to masters over LTE, then from each master
  to its slaves over LoRa (§12.12).

### 12.2 Architecture overview

```
                       MQTT (TLS)
 backend (VM) ──────────────┬────────────────┬────────────────┐
  broker +                  │                │                │
  installation         master G01  ◀─LoRa─▶ master G02 ◀─LoRa─▶ master G03 ...
  manager                  │   backbone       │   (clock,       │
      │                    │                  │    scene backup)│
 kiosk (Pi)          24 slaves (star)   24 slaves (star)  24 slaves (star)
```

Two LoRa layers, one radio per unit:

- **Group (star)**: a master and its slaves, on the group's own channel. The
  master drives all traffic; slaves never transmit unless asked (an ack or
  a status poll). This is the part that carries scenes, roll calls and,
  later, OTA to slaves.
- **Backbone**: the masters of an installation, on a shared backbone
  channel, in short time windows. It carries the installation's **clock**,
  a backup copy of the **scene**, and each master's group channel. Lost
  slaves can also use it to find their way back (§12.5).

**One command stream per installation, no leader**: the backend publishes
every order to the installation's topic, numbered and with the time it
should take effect. Every master executes the same orders in the same
order, deterministically. The result is the same **scene** on every master
(frame, brightness, mode, colours, timing anchors), which each master
passes to its slaves. A master that missed something takes the newer scene
from a neighbour. Every unit renders the scene from the shared clock, so
the whole installation stays in step (§12.8, §12.10). No pixel data goes
over the radio.

New components:

| Component | Responsibility |
|---|---|
| `identity` | Reads role / IDs / installation / LED variant / keys / credentials from the `identity` partition written at flash time (§12.3). Also the serial shell (`id show`, `id set`, `id check`, `id erase`). Read-only getters for everyone else. |
| `sx127x` | Thin SX1276 register driver (LoRa mode only): SPI, reset, TX/RX, RSSI/SNR, IRQ flags via DIO0 *or* polling (§12.7). No protocol knowledge — the same split as `rgb_strip` vs `frame_mngr`. |
| `lora_link` | The protocol on top of `sx127x`: framing, integrity check, dedup, acks/retries, group beacons, backbone windows and clock tree, scene replication, status relay, later OTA relay. Owns the radio from a single task and posts `LORA_EVENT` on the default event loop, mirroring `CELLULAR_EVENT`. |
| `status` | Builds status reports (text and JSON). Moved out of `cellular` (§3.6/§3.10) so a slave, which has no `cellular`, can build its own report for its master to relay. |

### 12.3 Identity: written at flash time, printed on the case

#### 12.3.1 What identifies a unit

Five fields, the same ones that go on the case sticker:

| Field | NVS key | Type | Example | Notes |
|---|---|---|---|---|
| Installation | `inst` | u16 | `7` | Picked by people, one number per site. Must not be reused between sites. |
| Group | `group` | u16 | `3` | 1, 2, 3, … within the installation. One kit = one group. |
| Unit | `unit` | u8 | `12` | 0 = the master, 1–24 = slaves |
| Role | `role` | u8 | `slave` | Always `master` for unit 0 and `slave` otherwise. Stored anyway, so a typo in either field is caught (`id check` and boot both reject a mismatch). |
| LED variant | `leds` | u16 | `300` | 100 or 300 LEDs per strip. It's hardware, so it's fixed per unit like the rest. |

Sticker: **`INST 7 · G03 · U12 · SLAVE · 300`**, and for the master
**`INST 7 · G03 · U00 · MASTER · 300`** in large letters. A QR code with
the same text is optional. To replace a dead unit, flash a spare with
exactly what its sticker says, stick a copy on the spare, and swap them.

Everywhere else, a unit is named by `(inst, group, unit)`: in LoRa packets
(§12.7), in MQTT topics (`columna/7/3/12/status`), and in log prefixes
(`7/G03/U12`). This replaces the earlier "block of 25 consecutive
addresses": numbers that mean something on a sticker are easier to work
with in the field than `1212`. Numbers only have to be unique **within
an installation**, so no central allocator is needed. The flashing station
just has to know which group numbers an installation already uses.

`hwid` (the ESP32's eFuse MAC) isn't stored; it's read from the chip and
reported in status (§12.9). That's how the backend notices a replaced
unit (same identity, new `hwid`: logged as a replacement). It also catches
a mistake: **two units flashed with the same identity** in one
installation. The master sees two `hwid`s answering for one unit number
and reports a duplicate.

Where it lives: a dedicated NVS partition, `identity` (§12.11), separate
from the regular `nvs`. Only the `identity` component writes to it, so
nothing else (runtime settings, frame count, an erase of `nvs`) can
disturb it, and OTA never touches it. Two values that change at runtime
stay in the regular `nvs`: `boot_ctr` (replay protection, §12.7) and the
group channel a master picks (§12.5).

There's no AT probe to decide the role, no provisioning protocol over MQTT
or LoRa, no join step and no allowlists. Group membership is fixed before
the units leave the building. That's the only reliable way to do it with
groups back to back: signal strength can't tell where one group ends and
the next begins.

#### 12.3.2 Flash time or shell time?

**Both write the same `identity` partition; flash time is the normal
path.** The flashing station is a separate machine from the backend and
doesn't need to be connected to it.

- **At flash time (recommended for production)**: the station keeps a
  simple CSV with one row per unit (`inst,group,unit,role,leds`). For each
  board, a script:
  1. generates that unit's `identity` image from its row with ESP-IDF's NVS
     partition generator (`nvs_partition_gen.py`, from the
     `esp-idf-nvs-partition-gen` pip package);
  2. writes it in the **same `esptool` call** as the bootloader, partition
     table, app and frames. The firmware stays identical for all units;
     only the small `identity` image differs;
  3. boots the board and runs `id check` over the same serial port. It
     reads back the identity and reports whether a modem answers AT,
     whether the radio answers on SPI, and the frames CRC. **A board flashed
     as master without a working modem, or as slave with one, fails here**,
     before shipping;
  4. prints the sticker text and appends `hwid, inst, group, unit, role,
     leds, fw, date` to a log file. That log can be imported into the
     backend later to cross-check; it isn't required.
- **At shell time (bench and field)**: flash the generic images, boot, and
  type `id set inst=7 group=3 unit=12 role=slave leds=300` on the serial
  console. Same result, one manual step per board. Also: `id show` (what
  is this unit?), `id check`, `id erase`. The shell stays enabled in
  production (decided). Writes are only accepted in the first 60 s after
  power-up, so changing a unit's identity takes a deliberate
  power-cycle.

Because the serial port is only reachable by taking a unit apart, the
shell is a **bench tool**: preparing spares, checking a unit brought back
from the field, fixing a flashing mistake. Nothing in normal operation
depends on it.

**Unprovisioned board** (empty `identity`): runs standalone like today's
firmware (frame 3, no LoRa, no cellular), logs that it's unprovisioned, and
waits for `id set`.

#### 12.3.3 Secrets

Two things can't be printed on a sticker: the **LoRa key** (§12.7) and the
master's **broker login** (§12.4.2). Two options, depending on how much
process the flashing station can take:

| | A. Fleet-wide (start here) | B. Per installation (upgrade) |
|---|---|---|
| What | One LoRa key and one device broker login, set in `sdkconfig` at build time and kept out of git | The backend exports a small secrets file per installation (LoRa key + one broker login per master); the flashing script adds it to each unit's `identity` image |
| Flashing station needs | Nothing extra | That file, copied over once per installation; still no live connection to the backend |
| If one board's flash is copied | The whole fleet is exposed (until the next firmware with new secrets) | Only that installation is exposed |

**Decided: A.** It adds no step to flashing. B stays possible later
without changing the flashing flow's shape: the firmware reads secrets
from `identity` if present and falls back to the built-in ones otherwise,
so both can coexist during a switch. The built-in secrets must stay out of
git (a local `sdkconfig` fragment on the build machine).

### 12.4 Backend & broker

#### 12.4.1 Where things run

Today's backend ([`mqtt-app`](https://github.com/carlassaraf/mqtt-app)) is a
FastAPI + paho kiosk app on a Raspberry Pi at the client site, with a
hand-edited device list in `config.json`. For installations it needs:

- **One always-on backend on a small cloud VM** (any ~USD 5/month
  instance): the broker plus an **installation manager**. The installation
  manager publishes the numbered orders for each installation (§12.8). It
  keeps an inventory (`installations`, `units` keyed by `(inst, group,
  unit)` with `hwid`, GPS, fw, last-seen), learned from what the units
  report, plus optionally the flashing station's logs (§12.3.2). It also
  serves the device list. It can live in the same `mqtt-app` repo, reusing
  its stack (FastAPI + paho + sqlite), but runs as its own process on the
  VM.
- **The kiosk stays a client**: it controls **installations**, not devices,
  and builds its unit list from the per-unit status topics (§12.9).

#### 12.4.2 Hosting & making the broker private

> **Deferred.** Development and testing keep using the current public
> broker (`broker.hivemq.com`); this section is the plan for later. While
> on the public broker: use a hard-to-guess topic prefix instead of
> `columna/` (anyone can read and publish there, and the prefix keeps
> other users' traffic out by accident, though not on purpose). Also
> remember that "only the manager may publish numbered orders" can't be
> enforced there.

**Recommendation: one small rented server (a VPS) running everything the
backend needs, set up with Docker Compose.** Whatever runs the broker also
has to run the installation manager (it numbers every order, §12.8) and
serve OTA images (§12.12), so one server for all three is the simplest
thing to operate.

| Piece | What | Notes |
|---|---|---|
| Server | Any mainstream VPS provider, 1–2 vCPU / 2 GB RAM, ~USD 5–10/month | A South American region (e.g. São Paulo) is nice to have, not required: orders already carry a 3 s lead. |
| Domain | A domain name (~USD 10–15/year), e.g. `mqtt.<domain>` and `api.<domain>` pointing at the server | Needed for TLS certificates. |
| Broker | **Mosquitto** in a container, TLS on port 8883, no anonymous access | Lightweight and well documented; a few dozen connections is nothing for it. |
| Certificates | Let's Encrypt, renewed automatically (certbot, or a reverse proxy such as Caddy that does it by itself) | Free. On the device: `mqtts://` and `crt_bundle_attach = esp_crt_bundle_attach` in the esp-mqtt config, so no certificate is compiled into the firmware. |
| Installation manager | The FastAPI service (§12.4.1) in its own container, behind HTTPS | Also serves OTA images and frames images. Those are signed (§12.12.1), so the web server doesn't have to be trusted with their integrity. |
| Backups | Nightly copy of the manager's sqlite database and the broker config to the provider's object storage | The database holds the order numbering. Losing it is recoverable (masters report their versions) but annoying. |
| Monitoring | A free external uptime check on port 8883 and the manager's HTTPS endpoint, alerting by email | Tells you the backend is down before the client does. |
| Updates | Automatic OS security updates; container images updated by hand when needed | — |

**Broker access rules:**

- **No anonymous access.** Devices log in with the fleet-wide device
  account built into the firmware (§12.3.3), with an ACL limited to
  `columna/#`.
- Separate `kiosk` and `manager` accounts. Only `manager` may publish to
  `columna/+/cmd` and `columna/+/logic` (§12.8, §12.12.2), so even a leaked
  device login can't issue numbered orders. It can only submit raw orders
  to `cmd/in`, which the manager validates.
- TLS handshakes need ~40 KB of heap while they run (fine on this ESP32)
  and a few KB of cellular data per connect. Every deliberate reconnect
  (§3.7) pays that again.

**Alternative**: a managed broker (HiveMQ Cloud or EMQX Cloud, both with
free tiers that cover this fleet size). It saves running Mosquitto, but
the manager and the image hosting still need a server, so it removes
little work. Worth it only if nobody wants to own a server at all, and
then the manager needs a managed host too.

#### 12.4.3 Boot registration

Each master, once MQTT is up, publishes a retained `hello` on
`columna/<inst>/<group>/0/hello`: `hwid`, IMEI, fw version, frames CRC,
GPS fix (or `null`), LED variant. That's how the backend learns about a
new group: there's no need to register it beforehand. The backend flags
anything odd: a new `hwid` for a known identity (a replacement, or a
mistake), or a master far from the rest of its installation (a kit
shipped to the wrong site). GPS is a check, not an input, so a failed fix
just shows "no location" and the master continues normally.

MQTT plumbing this needs in `cellular`:

- **Payload size**: `CELLULAR_EVENT_MQTT_DATA` truncates to 31 chars today
  (§3.2). Raise it to 512 bytes, sized by one constant (scenes, OTA URLs).
- **Multiple subscriptions**: `cellular_config_t.sub_topic` becomes a list.
- **Last Will**: `columna/<inst>/<group>/0/online` = `0` (retained), set by
  the master to `1` on connect, so the backend sees immediately which
  masters are offline.
- **Persistent session** (`clean_session = false`, QoS 1 on the order
  topic): the broker keeps the orders a master missed during a short
  disconnect and delivers them on reconnect.

### 12.5 Installation backbone (master ↔ master)

**Why it's needed when every master has LTE**: to keep an installation in
sync across groups. Two columns 20 m apart at a group boundary belong to
different masters. If each master set its own clock from SNTP over LTE,
their clocks would disagree by a few tens of ms, which is visible on fast
blinks. Over LoRa, masters can agree within a few ms (§12.10). Masters are
~480 m apart and mounted at lamp-post height, so each one should hear
several neighbours directly. The Phase 1 range test confirms how many.

**No leader.** Every master takes the backend's orders itself (§12.8). The
backbone's only special role is the **clock root**: the master with the
**lowest group number** it can reach. That's decided automatically from
the beacons, with no backend involvement. If the root goes silent for
`CLOCK_ROOT_TIMEOUT_MS` (default 5 min), the next lowest takes over.
Because it was already synced to the old root, the clock doesn't jump.

**Backbone windows**: one RFM95 can only listen on one channel at a time,
so masters split their time. Every `BACKBONE_PERIOD_MS` (default 10 s),
every master switches to the backbone channel for a
`BACKBONE_WINDOW_MS` (default 1 s) window, aligned on the shared clock.
Group traffic (scenes, roll calls) is scheduled outside the windows.
Slaves don't transmit unless asked, so they aren't affected.

- A window has 6 beacon slots (a 70-byte beacon is ~130 ms at SF7/BW125;
  the ~100-byte scene makes it ~180 ms, still 5 slots). Each master beacons
  in one slot of one window in six, picked from its group number: **30+
  distinct slots per 60 s**. The largest planned installation (~500
  devices, ~20 groups) fits even if every master were in range of every
  other, e.g. in a plaza. Along a street, masters 30 groups apart share a
  slot, but they're kilometres apart. One beacon a minute is plenty for the
  clock: crystal drift over a minute is ~1 ms.
- **Backbone beacon** = `{inst, group, root group, stratum, clock, scene
  version, scene, group channel}`. Carrying the root's group number lets
  every master agree on one root across the whole chain, not just among
  the masters each one hears.

**Clock tree**: the root is stratum 0, and its clock is UTC from SNTP in
smooth mode (§12.10). Every other master picks as its clock parent the
master it hears with the lowest stratum (best RSSI on a tie), corrects for
airtime, and becomes stratum `parent + 1`. Each hop adds ~2 ms of error, so
neighbouring groups agree within a few ms. The two ends of the 10 km
street are ~10 hops apart if each master reaches two neighbours each way,
so they agree within ~20 ms; that's invisible, since they're kilometres
apart. Between neighbours, which is what's visible, the
difference is always one or two hops.

**Scene convergence**: the normal path for orders is MQTT (§12.8), but every
backbone beacon also carries the master's current scene and its
**version** (the number of the last order applied). A master that hears a
newer version than its own adopts that scene and passes it to its slaves.
So:

- a master whose LTE is down, or that just rebooted, catches up from its
  neighbours within about a minute;
- a master that adopts a newer scene **re-announces it in the very next
  window** (a random free slot), instead of waiting for its own slot. A
  change carried only by the backbone therefore travels ~10 s per hop.
  Along a ~10 km street with the clock root at one end, that's a few
  minutes end to end: fine for a fallback, never the normal path;
- an order texted by SMS to any master spreads to the whole installation
  through the backbone, even with no data connection anywhere (§12.8).

A scene adopted after its `apply_at` takes effect immediately, but its
animations are still computed from the original `t0` (§12.10). The late
group therefore lands *in phase* with everyone else; only the moment of
the switch is late.

**Group channels, chosen by masters**: kits are installed in an order that
isn't known in advance, so channels can't be planned at flash time. A
master that has no channel yet (first boot) listens for one backbone
period, picks a group channel that none of the masters it hears is using,
stores it in `nvs`, and announces it in its beacon. Its slaves find it
there (below). If two masters still end up on the same channel (e.g. they
booted at the same moment), the one with the higher group number moves. It announces
the switch in its group beacon so its slaves follow at a set time.

**Lost slaves**: a slave that hears nothing from its master on the group
channel for `SLAVE_LOST_MS` (default 2 min), or doesn't know the channel
yet (first boot), listens on the **backbone channel**:

- Its own master's backbone beacon tells it which group channel to go to.
- Until then, *any* backbone beacon from its installation carries the
  clock and the scene. A lost slave therefore **keeps showing exactly what
  the installation shows**, even if its master is dead or it was mounted
  out of its master's range.
- It announces itself in a backbone slot. The nearest master relays its
  status to the backend (`"via": "G02"`), so the backend knows where it is
  and that it's orphaned.

### 12.6 LED variants (100 / 300 LEDs per strip)

**Render at 100 logical pixels everywhere and upscale only at the output.**

- The `frames` partition and its tooling **already** hold 100-LED frames
  (300 bytes = 100 LEDs × 3 bytes; `gen_frames.py` uses `NUM_LEDS = 100`).
  Nothing in `frame_partition`, `gen_frames.py` or `build_frames_blob.py`
  changes, and every device is flashed with the same `frames_blob.bin`.
- `frame_mngr` keeps rendering into its existing 100-pixel buffer.
  Rotation, ping-pong, fill and strip-color-rotate all keep working in
  logical pixels.
- `rgb_strip` takes the LED count at init (`leds` from `identity`). For the
  300 variant, it repeats each logical pixel 3× while filling its physical
  buffer (900 bytes per strip). `CONFIG_RGB_STRIP_LED_COUNT` becomes a
  maximum (300) used to size buffers, and the `_Static_assert` in
  `frame_mngr.c` compares against the logical size instead.
- Result: a 300-LED unit shows the same artwork as a 100-LED unit,
  stretched ×3, with identical timing. That's what keeps mixed variants
  visually in sync (§12.10). Pushing 300 LEDs takes 300 × 24 bit × 1.25µs
  ≈ 9ms per strip, well inside the render tick.

### 12.7 LoRa link: radio, driver, packet format, security

**Hardware (fixed for this iteration)**: an ESP32 dev kit with an
**ESP32-WROOM-32D** module (3.3V flash, no PSRAM) on the carrier PCB. The
RFM95 sits on `SPI2_HOST`. Its pins are SPI2's native IO_MUX pins, so
there's no GPIO-matrix speed penalty.

| Signal | GPIO | What it means |
|---|---|---|
| RFM95 MISO | 12 | **Strapping pin (MTDI, flash voltage).** Must be low at reset, or the ESP32 powers its flash at 1.8V and doesn't boot. See "GPIO12" below. |
| RFM95 MOSI | 13 | No constraint. |
| RFM95 SCK | 14 | Toggles briefly during boot; harmless while CS is high. |
| RFM95 CS (NSS) | 15 | Strapping pin (MTDO, boot log/SDIO timing). Its boot-time pull-up is exactly what CS needs (inactive), so this one helps rather than hurts. |
| RFM95 RESET | 2 | **Strapping pin**: must be low or floating to enter USB download mode. See "GPIO2" below. |
| RFM95 DIO0 | 32 | TxDone/RxDone interrupt (below). Not a strapping pin. |
| RFM95 DIO1 | not connected | Only needed for RX timeouts/CAD, which aren't used. |
| A7670 UART TX / RX | 18 / 19 | Unchanged. |

GPIO12–15 are also the JTAG pins, so JTAG debugging isn't available. A dev
kit inside a column wouldn't use it anyway.

**GPIO12 — the one to take seriously.** At reset, GPIO12's internal
pull-down holds it low, *as long as nothing drives it high*. The RFM95
only drives MISO while its CS is low, and at reset GPIO15's pull-up keeps
CS high. So in normal conditions it boots fine. The risk is an odd case
(noise, a half-powered radio, a reset while CS happens to be low) leaving
MISO high at the wrong instant. That unit then fails to boot, in a column
whose serial port needs it taken apart. Espressif's standard fix for this
wiring is a one-time eFuse that makes the chip ignore GPIO12 at boot and
always use 3.3V for the flash:

```
espefuse.py --port <port> set_flash_voltage 3.3V
```

It's **irreversible**, but correct for the WROOM-32D, whose flash is 3.3V.
**Decided: not yet.** The flashing script doesn't burn it. A bench test of
many power cycles with the radio fitted (`tools/test_boot_cycles.py`)
comes first, and decides whether it's needed (§12.15).

**GPIO2 — only matters for USB flashing.** A normal boot ignores GPIO2.
Download mode (what `esptool` uses) needs GPIO2 low or floating while
GPIO0 is low. Firmware side: the driver drives GPIO2 low for ≥100 µs to
reset the radio, then **releases it to an input with the ESP32's weak
pull-up**, never driving it high (Semtech's recommendation for NRESET
anyway). Since 2.1.4 the pull-up replaces high-Z: a floating NRESET picked
up noise and reset the radio on the bench. It can't affect download mode,
because a chip reset clears it.

**Radio resets at runtime.** On the bench the RFM95 lost its configuration
during operation (master: during modem activity; one slave: continuously).
A reset radio is back in FSK with default registers and would transmit on
434 MHz through the unwired RFO pin without any error. `sx127x` checks
`RegPaConfig` and the LoRa bit before every TX, before entering RX and on
every RX wake-up; on a mismatch it pulses NRESET, reconfigures, and checks
the settings stuck. `lora` reports `resets` and `restore_failures`. Hardware side: if the
RFM95 pulls its NRESET line high strongly enough, `esptool` fails to
connect with a "wrong boot mode" error. Check it once on the bench with
the radio fitted (§12.15). If it fails, flash with the radio
disconnected, or hold its reset low externally during flashing.

**DIO0 on GPIO32: interrupts.** The radio raises DIO0 on TxDone (mapped
before each TX) and RxDone (mapped in RX). A rising-edge ISR timestamps the
edge and wakes whoever waits: `sx127x_transmit()`, or `lora_link`'s task
blocked in `sx127x_receive()` until a packet, new work (`sx127x_wake()`,
called when an order is queued) or its next scheduled action (beacon,
scene repeat, poll deadline, roll call; at most 1 s). RX timestamps come
from the ISR, so they're exact rather than ±2 ms (§12.10). `RegIrqFlags`
is still read once per wake-up, which also catches a missed edge.

At boot, `sx127x_init()` tests the wire: a CAD (listen-only, nothing is
transmitted) with DIO0 mapped to CadDone must produce an edge within
100 ms. `id check` reports it as `CHECK dio0=…`. If the test fails, or
`CONFIG_SX127X_PIN_DIO0` is `-1`, the driver falls back to polling
`RegIrqFlags` every tick (1 ms), so a unit with a broken DIO0 wire still
works, only less efficiently, and the flashing station flags it.

**Power**: the dev kit's 3.3V regulator can feed the RFM95 (~120 mA peak
while transmitting). The A7670 needs its own supply (~2 A bursts at
~3.8–4.2 V) and must not hang off the dev kit's 3.3V. That's presumably
already the case on the carrier.

**For a future carrier revision** (not this iteration): moving the radio
to SCK 18 / MISO 19 / MOSI 23 / CS 5 / RESET 32 / DIO0 34, and the A7670
UART to GPIO17/16, would take the radio off every strapping pin and make
the eFuse step unnecessary. GPIO16/17 are free on a WROOM-32D.

**RFM95-specific**:

- The RFM95 only wires the **PA_BOOST** output; RFO isn't connected. The
  driver must set `PaSelect = 1` in `RegPaConfig`, or it transmits at
  almost no power. This is a common first-bring-up trap. Up to +17 dBm is
  normal; +20 dBm needs `RegPaDac = 0x87` and isn't needed here.
- **Band: 915 MHz.** Argentina follows the AU915-928 plan (915–928 MHz).
  Confirm ENACOM's limits on power and on airtime per packet. A common
  rule in this band is ≤ 400 ms per transmission, so packets are sized to
  stay under that (below).

**Radio parameters** (Kconfig, but **every device must agree**; changing
them in the field means coordinating every unit, so treat them as fixed
once deployed):

| Param | Value | Why |
|---|---|---|
| Channels | 915.2–927.8 MHz, 200 kHz spacing (the AU915 grid, 64 channels). One fixed **backbone channel** for the fleet (installations are km apart); **group channels** chosen by masters (§12.5). | Neighbouring groups don't share airtime |
| Spreading factor | **SF7** | Shortest airtime. 240 m (or 480 m between masters) is far inside SF7's range at lamp-post height. |
| Bandwidth | 125 kHz (try 500 kHz in the Phase 1 range test) | BW500 is 4× faster, which helps OTA and command latency; it costs ~6 dB of sensitivity, which there's likely room for. |
| Coding rate | 4/5 | — |
| Header / CRC | explicit / on | — |
| Sync word | 0x12 (private) | Keeps LoRaWAN traffic (0x34) out of the receive path. |
| Preamble | 8 symbols | — |
| TX power | ~14 dBm to start; adjust after the range test | Enough margin without reaching further than needed |

Airtime at SF7/BW125: ~60 ms for 25 bytes, ~130 ms for a 70-byte
scene/beacon, ~320 ms for 200 bytes. So 200 bytes is the maximum payload
under a 400 ms cap. At BW500, divide by 4.

**Packet format** (little-endian, packed):

| Field | Bytes | Notes |
|---|---|---|
| `ver` | 1 | Protocol version. Units will run different firmware during an OTA rollout, so every receiver must check this. |
| `type` | 1 | `BEACON` (group), `BB_BEACON` (backbone), `SCENE`, `HELLO` (lost slave), `CMD`, `ACK`, `STATUS_REQ`, `STATUS`, `OTA_*` |
| `flags` | 1 | ack requested, repeat copy, … |
| `inst` | 2 | Installation |
| `src` | 3 | Sender: group (2) + unit (1) |
| `dst` | 3 | Target: group + unit. Unit `0xFF` = the whole group; group `0xFFFF` = everyone listening. |
| `seq` | 2 | Per-sender sequence number |
| payload | ≤ 200 | Type-specific |
| `mic` | 4 | Truncated HMAC-SHA256 over everything above (implemented; AES-CMAC would do equally well) |

**Integrity and replay protection**: anyone with a 915 MHz radio can
transmit, so every packet carries a MIC.

- **Key**: fleet-wide to start, per installation later (§12.3.3). With a
  per-installation key, someone who dumps one board's flash can forge
  packets for that installation only. Flash encryption would close even
  that, at the cost of a more involved manufacturing flow.
- Replay: receivers track `(src, boot_ctr, seq)` and drop anything not
  newer. `boot_ctr` (from `nvs`, sent in beacons) is there because `seq`
  restarts at 0 on every reboot.
- This only matters once the broker is private (§12.4.2). While anyone can
  publish to the command topic, forging LoRa packets is the hard way to
  attack the system.

**Reliability**:

- **Unicast** (`dst` = one unit; status polls, maintenance commands): ack +
  up to 3 retries.
- **Broadcast** (`SCENE`, beacons): no acks. Each `SCENE` is sent 3 times
  with random spacing, and receivers dedup. Because the payload is a
  complete state, not a delta, a slave that missed every copy is fixed by
  the next group beacon, which carries the current scene too. No
  per-command bookkeeping or replay is needed.

**Concurrency**: one `lora_task` owns the radio, the same single-owner model
as `supervisor_task` (§3.1). It also owns the channel schedule (group
channel vs. backbone windows). Other tasks call `lora_link_send()`, which
enqueues. Received scenes and requests are posted as `LORA_EVENT_*` on the
default event loop (whose stack is already 6144 bytes, §10), like
`CELLULAR_EVENT_MQTT_DATA`.

### 12.8 Commands: one order, the whole installation

**No leader: one numbered order stream, executed identically by every
master.**

```
kiosk ──▶ installation manager: validate, number (v), stamp apply time (at)
                     │
          columna/<inst>/cmd   {"v":1234,"at":<UTC ms>,"cmds":["FRM5","BRI70"]}
        ┌────────────┼──────────────┬─────────────────┐
        ▼            ▼              ▼                 ▼
    master G01   master G02     master G03   ...  master Gnn     (each: same
        │            │              │                 │           order, same
   LoRa SCENE ×3  LoRa SCENE ×3  LoRa SCENE ×3   LoRa SCENE ×3    result)
        ▼            ▼              ▼                 ▼
    24 slaves    24 slaves      24 slaves         24 slaves
              everyone switches at `at`; backbone fills any gaps
```

**Why this works without a leader**: earlier versions of this plan needed
one master to execute commands, because masters executing them
independently can drift apart. That happens when they don't all see the
same orders, in the same order, starting from the same state. The
installation manager removes all three causes:

- **One numbering source.** Every order gets the next **version** `v` for
  its installation, persisted in the manager's database. Only the manager
  publishes to `columna/<inst>/cmd`. The kiosk (and its scheduler) sends
  orders to the manager, not to the devices.
- **One apply time.** The manager stamps every order with `at`
  (`SCENE_LEAD_MS`, default 3 s, in the future on its NTP-synced clock).
  Masters don't make up their own apply time, so their arrival times over
  LTE don't matter. Three seconds is enough for MQTT to reach every master
  and for each master to send its three LoRa copies.
- **Several commands, one order.** `cmds` is a list, applied together as one
  version (e.g. a kiosk preset "frame 5 at 70%"). That also removes any
  need for the 0.3 s gap the kiosk's scheduler leaves between commands
  today. (That gap works around a firmware bug with back-to-back commands,
  still to be investigated on its own.)

**Rules on each master:**

1. `v == mine + 1`: execute `cmds` with the unchanged `frame_mngr` handlers,
   evaluated as of time `at`, on a copy of the current scene. The result is
   the new scene with `t0 = at` and version `v`. Hold it until `at`; send it
   to the slaves before then. The master switches at `at` with everyone
   else.
2. `v <= mine`: already applied (e.g. redelivered after a reconnect).
   Ignore.
3. `v > mine + 1`: a gap. **Don't execute**: this master's starting state is
   behind, so the result could differ. Instead take the scene for version
   `v` (or newer) from a neighbour's backbone beacon, or from the retained
   `columna/<inst>/scene` topic. Then continue with rule 1.
4. Any scene with a higher version, from MQTT or the backbone, is adopted
   as is.

**What "identically" requires of `frame_mngr`** (part of the §12.10 rework):

- **No randomness**: `pick_random_frame()` (used by the loop and `AUT`)
  uses `esp_random()` today. It becomes a hash of `(inst, version, slot)`,
  so every master picks the same "random" frame.
- **No dependence on arrival time**: a handler that depends on the current
  state, like `AUT` continuing from the frame currently showing, evaluates
  that state *at `at`*, from the scene and the clock (§12.10), never at
  whatever moment the order happened to arrive.
- **`CLR` history travels with the scene**: the one-level undo snapshot
  (§4.1.2) is part of the scene. A master that adopted a scene from a
  neighbour must still undo exactly like everyone else. That roughly
  doubles the scene to ~100 bytes, still well under the 200-byte payload.
- **Invalid orders**: the manager validates first, with the same rules
  (§3.5), so this should be rare. If one still reaches the masters, every
  master rejects it identically, the version still advances (keeping the
  numbering gap-free), and the rejection goes to the log topic.

Why replicate the scene to slaves instead of relaying command strings: the
same reasons apply one level down. Slaves don't parse commands at all.
Relative commands (`INV`, `CLR`) can't leave a slave out of step, because
a scene says *which* direction, not "flip". A missed packet is fixed by
the next beacon.

**The scene** (~100 bytes) is essentially today's `frame_mngr_get_status()`
snapshot plus timing anchors:

| Field | Notes |
|---|---|
| `version` | The last order applied. The newest scene always wins. |
| `t0` | Installation time this scene took effect; anchor for every animation (§12.10) |
| frame, brightness, blink ms, rotate ms, direction | As in `frame_mngr_status_t` |
| mode | loop / manual / ping-pong / strip-color-rotate / fill |
| start positions at `t0` | rotate offset, ping-pong position + direction, fill count, strip-color offset |
| colors | ping-pong ball/background, 3 strip colors |
| `OUT`, `OVR` | Replicated: the same order for every unit |
| `CLR` snapshot | The previous scene's fields above, for undo |

Not replicated: the physical `luminaria_input` (each unit has its own
input and reads its own pin) and the 5s `led_indicator` delay after the
gate opens (local, since it follows the local pin). The boot "connecting"
overlay (§4.1) is also local: each unit shows it until it has a scene and
a clock.

**Topics**:

| Topic | Use |
|---|---|
| `columna/<inst>/cmd` | **Numbered orders**, published only by the manager; every master subscribes (QoS 1, persistent session). Display commands only: `FRM` … `FIL`, `OUT`, `OVR`. |
| `columna/<inst>/cmd/in` | Raw orders *to be* numbered: from the kiosk, or forwarded by a master that received an SMS. Only the manager subscribes. |
| `columna/<inst>/scene` | Current scene, retained. Every master publishes it after applying a version (they're all identical); a master coming back from a long outage starts from it. |
| `columna/<inst>/<group>/<unit>/cmd` | **Maintenance only**, for one unit: `STA`, later OTA. The unit's master subscribes for its whole group (`columna/<inst>/<group>/+/cmd`). Display commands here are rejected, since orders are always installation-wide. |
| `columna/<inst>/<group>/<unit>/status` | **Per-unit status, JSON, retained** (§12.9) |
| `columna/<inst>/<group>/0/hello`, `…/online` | Boot registration and Last Will (§12.4.3) |
| `columna/<inst>/log` | Human-readable log lines (as today's `columna/log`), prefixed `7/G03/U12` |

**SMS**: an order texted to any master is forwarded to
`columna/<inst>/cmd/in` if that master has a data connection, so it gets
numbered like any other order. If it has no data connection (the case SMS
exists for), the master numbers it itself as `mine + 1`, tagged with its
group as origin, executes it, and spreads the scene through the backbone
(§12.5). When two orders share a number (an SMS-numbered one and a
backend one, or two SMS at different masters), a fixed tie-break picks
the same winner everywhere: the backend first, then the lowest group. The
manager continues numbering from the highest version masters report when
it's back in contact. `NET` stays per master (it's about that master's own
data connection). `CON`/`DIS` stay internal. `columna/led` (today's topic)
goes away with the private broker.

### 12.9 Slave behaviour & per-unit reports

- **Boot**: `identity` → `rgb_strip` (LED count) → `luminaria_input` →
  `frame_mngr` → sensors → `led_indicator` → `lora_link`. No `cellular`,
  SMS, SNTP or GPS.
- **Finding its master**: unit 0 of its own group, on that group's channel.
  The slave learns the channel from the backbone the first time, and
  whenever the master changes it (§12.5).
- **Before the first scene and clock**: the slave shows the boot overlay
  with the existing 60s fallback (§4.1), exactly like a master waiting for
  MQTT. After that it mirrors the installation's scene.
- **Group beacon**: the master sends one on the group channel every
  `GROUP_BEACON_MS` (default 30 s, ~0.4% airtime) with the clock, its
  wall-clock epoch (so slave reports carry real timestamps) and the current
  scene.
- **Status roll call**: the master sends `STATUS_REQ` to units 1–24 of its
  group in turn (24 × ~0.2 s ≈ 5 s at SF7/BW125), every `LORA_ROLLCALL_MS`
  (default 10 min) and on demand (`STA` to
  `columna/<inst>/<group>/<unit>/cmd`).
  `STATUS` is a compact binary struct: power, temperature, humidity,
  gate/override state, RSSI/SNR of the last beacon, fw version, frames CRC,
  `scene_seq` being shown, `hwid`, recent errors. The master converts it to
  JSON and publishes it **retained** on
  `columna/<inst>/<group>/<unit>/status`. It publishes its own status there
  too, as unit 0. A unit number answered by two different `hwid`s is
  reported as a duplicate (§12.3.1).
- **Errors** (`frame_mngr`'s error callback, strip write failures): queued on
  the slave (the last few, deduplicated) and attached to the next `STATUS`.
  Slaves never transmit on their own, except a lost slave announcing itself
  on the backbone.
- **Missing units**: a slave that doesn't answer N roll calls in a row is
  published as `{"online":false}` on its status topic, so the backend sees
  a dead unit without parsing logs.

**For the backend**: the kiosk currently regex-parses two text dialects of
the `STA` report (`device_state.py`). Retained JSON per unit replaces all of
that: subscribe to `columna/<inst>/+/+/status` and every unit's latest
state arrives on connect. Keep the text report for SMS and for humans reading
logs.

### 12.10 Keeping everything in sync (no drift)

**Where drift comes from today** — each of these alone is enough to make
units visibly diverge within minutes:

1. **Different start times**: each unit starts its timers when *it* gets
   the command. Delivery differs by tens to hundreds of ms per unit.
2. **Timer slip**: `render_tick()` resets each effect's timer to "now" when
   it fires (`s_rotate_tick_us = t`, not `+= interval`), and the task sleeps
   with `vTaskDelay(100ms)` on top of however long the render took. Each step
   lands up to one tick late, and the error accumulates differently on each
   unit. It's worse on a 300-LED unit, whose push takes ~27 ms instead of
   ~9 ms.
3. **Random choices**: the loop picks a random frame on each unit
   independently.
4. **Crystal tolerance** (±10–20 ppm): ~1 ms per minute. Tiny, but it
   adds up over hours if never corrected.

**The fix: one shared clock, and animations computed from it instead of
accumulated.**

- **Installation clock = the clock root's UTC** (the master with the
  lowest group number, §12.5). The root runs SNTP in **smooth mode** (`SNTP_SYNC_MODE_SMOOTH`: corrections are slewed, never
  stepped, so animations never jump). Masters follow it through the
  backbone clock tree (§12.5), slaves follow their master through group
  beacons. At each hop the receiver takes its local time at RxDone,
  subtracts the packet's airtime (exactly predictable from SF/BW/length),
  and gets its offset to within ~2 ms. Between beacons, crystal drift adds
  well under 1 ms. Units next to each other — same group, or neighbouring
  groups — therefore agree within a few ms. All masters still run SNTP for
  wall-clock timestamps in reports, and as the fallback root clock if a
  master ever finds itself alone; only the root's SNTP drives rendering.
- **State as a pure function of time**: every animation is derived from
  `(scene, t0, now)` instead of being stepped forward tick by tick, with
  `n = floor((now − t0) / interval)`:
  - rotation offset = `start + dir × n (mod 100)`
  - blink on/off = `n` even/odd
  - ping-pong position = a triangle wave of `n`
  - fill count = `n mod 101`
  - strip-color offset = `n mod 3`
  - loop frame = `hash(inst, version, floor((now − t0) / 120 s))`, the same
    pseudo-random pick on every unit of the installation, still excluding
    `LOOP_EXCLUDE_FRAME`

  Two units with the same scene and the same `now` render the same pixels.
  There's nothing to drift. A unit that reboots, or misses packets, comes
  back *in phase* as soon as it has the scene and the clock.
- **Render ticks aligned to the clock**: each unit renders at multiples of
  `RENDER_TICK_MS` on the installation clock, using an `esp_timer` rather
  than `vTaskDelay`. `CONFIG_FREERTOS_HZ` is 100, so `vTaskDelay` only has
  10 ms granularity. All units then sample the same instants.
- **Side effect**: speeds become exact. `ROT150` steps on average every 150
  ms, where today it effectively runs at ~200 ms because each step waits
  for the next whole tick.

**What this means for `frame_mngr`**: the command handlers, command set,
validation and visual behaviour stay the same. **What changes is how it
keeps time**: the per-effect `*_tick_us` timers in `render_tick()` (about
80 lines) are replaced by the derived computation above, and the module
gains a small scene API (`frame_mngr_get_scene()`,
`frame_mngr_apply_scene(scene, apply_at)`, a clock-source hook, and a "scene
changed" callback masters use to pass scenes on). The handlers must also be
**deterministic** (§12.8): the same starting scene plus the same order must
give the same result on every master. There's no way to remove
drift while each unit keeps stepping its own timers forward. Periodic
resync messages would only hide it, with a visible jump at every
correction.

### 12.11 Partition table

There are no deployed units yet, so the layout can be chosen freely. It
has to be right before the first deployment, though: a partition table
can't be safely changed over the air. The app is ~706 KB, so 1.5 MB slots
leave ~2× headroom. 100-LED frames are 300 bytes, so each 64 KB `frames`
slot holds ~218 of them (23 are used today). There are **two** frames slots
so frames can be updated over the air (§12.12):

```
# Name,   Type, SubType,  Offset,   Size
nvs,      data, nvs,      0x9000,   0x6000
otadata,  data, ota,      0xF000,   0x2000
phy_init, data, phy,      0x11000,  0x1000
identity, data, nvs,      0x12000,  0x6000     # written at flash time (§12.3)
ota_0,    app,  ota_0,    0x20000,  0x180000
ota_1,    app,  ota_1,    0x1A0000, 0x180000
frames_0, data, 0x40,     0x320000, 0x10000
frames_1, data, 0x40,     0x330000, 0x10000
coredump, data, coredump, 0x340000, 0x10000    # post-mortem for field crashes
                                               # 0x350000-0x3FFFFF (704 KB) spare
```

**Frames image format**: a small header in front of the frames, so a slot
describes itself: `{magic, format version, frames version, frame count,
CRC32}`. The frame count moves from NVS (§6) into this header, since it
belongs to the content. `build_frames_blob.py` adds the header. Which
slot is active is stored in `nvs`. At boot, `frame_partition` checks the
active slot's CRC and falls back to the other slot if it's corrupt.

The flashing station writes `frames_0` (and the per-unit `identity` image)
in the same `esptool` call as everything else. The offsets in
[`tools/README.md`](../tools/README.md) change accordingly.

### 12.12 OTA: firmware and frames

**Decided**: signature checks (no Secure Boot); a whole group first, then
the rest; reboots only during the day; frames are updatable over the air
too; masters never run mixed logic while executing orders.

**Must be in the first release** (units can only ever be updated by code
they already have, and the serial port needs the unit taken apart):

- The partition table above, plus `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`.
- The slave's LoRa **receive** side for both firmware and frames, and its
  packet format. The master's sending side and the backend tooling can
  come later.

#### 12.12.1 Signing

ESP-IDF's **signed-app verification without Secure Boot**
(`CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT`): the running app checks a new
image's signature before accepting it, over LTE or LoRa. No eFuses are
burned, and the flashing flow doesn't change.

- The private signing key lives only on the machine that builds releases,
  never in git. The public key is embedded in the app.
- Which signature scheme is available depends on the ESP32's chip
  revision: v3.0 and later get the RSA scheme, older ones only ECDSA. The
  WROOM-32D usually carries a pre-v3 chip (the WROOM-32E is the v3 one),
  so expect **ECDSA**. `esptool.py chip_id` shows the revision; check one
  board from the production batch, since the firmware build has to
  match.
- What this doesn't do: someone with physical access can still flash
  anything over serial. Full Secure Boot would close that, and can be
  revisited later; that would need a new flashing flow, not a new
  partition table.
- Frames images are signed the same way. They're content, but a forged
  one could still put anything on the street.

#### 12.12.2 Mixed firmware without pausing orders

Masters must execute orders identically (§12.8), and two firmware versions
might not. The agreed answer is to pause orders while masters update. But
updating one group first, and letting it run for a day before the rest,
would mean pausing orders for a day. So, a refinement:

- The manager publishes the installation's **active logic version**
  (retained, `columna/<inst>/logic`).
- A master whose firmware doesn't match it is a **follower**: it doesn't
  execute orders. It adopts the scene the others produce instead, from the
  retained `scene` topic or the backbone (§12.5). Its group still shows
  exactly what everyone else shows.
- Once every master reports the new version, the manager switches the
  active version with a numbered order. Every master switches at the same
  `at`, and nobody runs mixed logic while executing.
- Slaves never execute orders (they mirror scenes), so slaves on different
  versions are fine. The only rule: **a firmware release must still
  understand the previous release's packet and scene format**, because
  slaves lag behind their master during a rollout.

This keeps orders flowing during the whole rollout. If follower mode turns
out harder than expected, the fallback is the agreed one: pause orders
for the installation until every master reports the new version.

#### 12.12.3 Rollout sequence (firmware)

1. **Canary group**: the manager tells one group's master to update. It
   downloads the image over LTE (`esp_https_ota`, from the backend's
   HTTPS server), verifies the signature, waits for its own luminaria input
   to be closed (daytime), reboots, and comes back as a follower. It marks
   the image valid once MQTT is up; otherwise the bootloader rolls back.
   Then it updates its own slaves over LoRa (§12.12.5).
2. **Soak**: the canary group runs for **a day** (decided) while the rest of
   the installation carries on normally.
3. **Everyone else**: the remaining masters update in parallel, each in
   daytime, each coming back as a follower. Then each updates its own
   slaves, in parallel across groups.
4. **Activate**: when every master reports the new version, the manager
   sends the "activate logic version" order (§12.12.2).

**Daytime only**: a unit goes dark for a second or two when it reboots, so
masters and slaves reboot into a new image only while their luminaria
input is closed. If the input stays open (e.g. `OVR1` is on) for 48 h, the
unit stops waiting, reports it, and waits for an operator decision.

#### 12.12.4 Frames over the air

Same A/B idea as firmware, with the same "switch together" rule:

1. The manager tells every master to fetch a new frames image (HTTPS). It
   writes the image into its **inactive** frames slot and verifies
   signature and CRC.
2. Each master sends it to its slaves over LoRa into *their* inactive slot.
   It's small: 23 frames ≈ 7 KB ≈ 35 packets, a few seconds per group even
   with repairs.
3. Every unit reports the new frames version in its status. When all have
   it, the manager sends an order that switches the active frames slot at
   `at`, as part of the scene (`frames version` field). Every unit switches
   at the same instant, so `FRM5` never means two different images at
   once.

No reboot is needed, so frames updates don't have to wait for daytime.

#### 12.12.5 Master → slaves over LoRa (firmware)

On each group's own channel, so groups update in parallel:

- **Same binary, so no extra storage on the master.** After the master
  updates itself and marks the image valid, its *running* app partition is
  exactly the image the slaves need. It streams from there with
  `esp_partition_read()`.
- **Broadcast, then repair**: `OTA_BEGIN {kind, size, sha256, version,
  signature}` → 200-byte chunks broadcast once to the group →
  `OTA_STATUS_REQ` to each slave, which answers with a bitmap of missing
  chunks → rebroadcast the union → repeat until complete → each slave
  verifies hash and signature, then (for firmware) sets its boot partition
  and reboots in daytime, rolling back if it never hears its master
  again. Slaves write out of order with `esp_ota_write_with_offset()`.
- **Duration** (firmware): 706 KB ≈ 3,500 chunks. At SF7/BW125 (~0.32 s
  per packet) that's **~20 min** for one clean pass; at BW500, ~6 min.
  Repair rounds come on top. Compressing the image (~30–40% smaller) or
  using delta OTA for small changes shortens it further. Groups run in
  parallel, so that's also roughly the time for a whole installation.
- During a LoRa OTA, scenes, beacons and backbone windows are interleaved,
  so the group keeps showing the current order.

### 12.13 Impact on existing components

| Component | Change |
|---|---|
| `main` | Role-aware boot (§12.14). Masters: numbered orders from MQTT → `frame_mngr` (rules in §12.8) → scene → `lora_link` + retained `scene` topic; newer scenes from the backbone adopted directly. Slaves: scenes from `lora_link` → `frame_mngr`. SMS orders forwarded to the manager, or numbered locally without data. Maintenance handlers (per-unit `STA`). MQTT config from `identity` instead of `CONFIG_DEVICE_ID`. |
| `cellular` | `mqtts://` + cert bundle; multiple subscriptions; 512-byte payloads; Last Will; getters for the boot GPS fix and IMEI; client ID and credentials at runtime; `build_status_report*()` move to `status`. Never initialized on slaves. |
| `frame_mngr` | Same commands and behaviour. **Timekeeping reworked** to derive animations from a clock (§12.10). **Deterministic**: no `esp_random()`, handlers evaluated at the order's `at`, `CLR` snapshot carried in the scene (§12.8). New scene API + scene-changed callback. Static-assert change (§12.6). |
| `rgb_strip` | LED count at init; buffers sized for 300; ×3 pixel upscaling. |
| `frame_partition` | Two frames slots (A/B) with a self-describing header (count, version, CRC32) instead of the NVS frame count; active slot in `nvs`, CRC check with fallback at boot; write into the inactive slot for OTA (§12.11, §12.12.4). |
| `led_indicator`, `luminaria_input`, sensors | No change. |
| `partitions.csv`, `sdkconfig.defaults`, `tools/` | New layout (§12.11), rollback, signed-app verification; `build_frames_blob.py` adds the frames header; a flashing-station script (CSV → `identity` image → flash → `id check` → sticker text + log), §12.3.2 |
| New | `identity` (+ serial shell), `sx127x`, `lora_link`, `status` (§12.2) |
| Backend (`mqtt-app`) | VPS with Docker Compose: Mosquitto + installation manager (§12.4.2). The manager numbers and stamps every order (§12.8), publishes the active logic version and drives rollouts (§12.12), serves signed firmware and frames images, and keeps an inventory learned from `hello`/status. The kiosk controls installations through the manager and reads status from JSON topics (§12.9). |
| `CONFIG_DEVICE_ID` | Retired: one binary can't carry a per-device ID. The MQTT client ID becomes `columna-<inst>-<group>-<unit>`, and `message_prefix()` uses `7/G03/U12`. |

### 12.14 Boot sequence (target) & pin map

```c
identity_init();                       // reads the identity partition; starts the serial shell
rgb_strip_init(identity_led_count());  // 100 if unprovisioned
luminaria_input_init();
frame_mngr_init();                     // local clock until the installation clock is known
frame_mngr_set_error_callback(on_frame_mngr_error);
power_sense_init();
temp_sense_init(power_sense_get_adc_handle());
aht10_sense_init();
led_indicator_init();
if (identity_provisioned()) {
  lora_link_init(identity_role());     // master: group + backbone; slave: group (or backbone if lost)
  esp_event_handler_register(LORA_EVENT, ESP_EVENT_ANY_ID, on_lora_event, NULL);
}
if (identity_role() == ROLE_MASTER) {
  cellular_init(&config);              // config built from identity, not Kconfig
  esp_event_handler_register(CELLULAR_EVENT, ESP_EVENT_ANY_ID, on_cellular_event, NULL);
}
```

No first-boot special case and no extra reboot: the role is known from
the first instruction.

Pin map (this iteration, ESP32-WROOM-32D dev kit):

| GPIO | Use |
|---|---|
| 2 | RFM95 RESET (strapping pin, §12.7) |
| 4 | `luminaria_input` |
| 12 / 13 / 14 / 15 | RFM95 MISO / MOSI / SCK / CS (12 and 15 are strapping pins, §12.7) |
| 18 / 19 | A7670 UART TX / RX |
| 21 / 22 | AHT10 SDA / SCL |
| 25 / 26 / 27 | RGB strips |
| 33 | `led_indicator` |
| 36 / 39 | `power_sense` / `temp_sense` ADC |
| Free | 5, 16, 17, 23, 32, 34, 35 |

### 12.15 Open questions

1. **ENACOM limits** for 915–928 MHz (deferred): maximum power, any
   per-packet airtime or duty-cycle limit, and whether the RFM95 needs a
   certified module/antenna combination. It sets TX power and possibly the
   bandwidth (§12.7).
2. **Hosting** (deferred): testing stays on the current public broker; the
   VPS plan in §12.4.2 is for later.
3. **Bench checks on the fixed pins** (§12.7), with the RFM95 fitted:
   - many power cycles: does every boot succeed (GPIO12)?
   - does `esptool` connect over USB (GPIO2)?
   - `esptool.py chip_id`: chip revision, which decides the signing scheme
     (§12.12.1).
4. **GPIO12 eFuse**: test first (decided). Burn `set_flash_voltage 3.3V`
   on every board only if the power-cycle test shows failed boots.

Decided:
- An installation is controlled as one, and all its units show the same
  thing (§12.1).
- Every group has its own master with LTE; installations are km apart.
- Each unit has its own luminaria input.
- Identity (installation, group, unit, role, LED variant) is written at
  flash time, at a station separate from the backend, and printed on the
  case (§12.3).
- No leader: masters execute the manager's numbered orders directly
  (§12.8).
- The serial shell stays enabled in production (§12.3.2).
- The fitted A7670 has GNSS (tested).
- Secrets: fleet-wide, built into the firmware (§12.3.3, option A).
- Largest planned installation: a ~10 km street of ~500 devices (~20
  groups); plazas are smaller. Backbone slots and the clock tree are sized
  for it (§12.5).
- OTA: signature checks without Secure Boot; whole group first, then the
  rest; reboots only in daytime; frames updatable over the air too;
  masters never execute orders with mixed logic (follower mode, with
  pausing orders as the fallback) (§12.12).
- Antennas are outside the column; the serial port needs the unit taken
  apart (§12.1).
- No deployed units yet: the partition table can be laid out freely
  (§12.11).
- Canary group soaks for a day before the rest of the installation updates
  (§12.12.3).
- Board: ESP32-WROOM-32D dev kit. Pins are fixed for this iteration;
  DIO0 is on GPIO32, DIO1 isn't wired (§12.7).

### 12.16 Phased plan

| Phase | Scope | Why this order |
|---|---|---|
| 0 | Final partition table (§12.11) + rollback; bench checks on GPIO12/GPIO2 and the eFuse decision (§12.7) | Fixed once the first units are deployed |
| 1 | `identity` + serial shell; flashing-station script (CSV → `identity` image → flash → `id check` → sticker); `sx127x` driver; radio range test at lamp-post height, including master-to-master distance (RSSI/SNR, BW125 vs BW500) | Every later phase needs provisioned boards and a proven radio |
| 2 | One group: clock from master, `frame_mngr` timekeeping rework (deterministic), scene replication, roll call + JSON status, `rgb_strip` LED variants, frames A/B slots; **slave-side LoRa receive for firmware and frames** | A single group works end to end; the receive side must be in the first release (§12.12) |
| 3 | Installation: numbered orders + rules (§12.8), backbone windows, clock tree, scene convergence, group-channel selection, lost slaves; installation manager (numbering, inventory) | Installation-wide sync. Test with two or three groups side by side before a full street. |
| 4 | Signed OTA: master over LTE, follower mode + logic activation, canary-group rollout, daytime reboots (§12.12.1–12.12.3) | Needed before the first firmware fix has to reach the field |
| 5 | Master → slave firmware OTA sending; frames over the air (§12.12.4–12.12.5); manager rollout UI | — |
| Later | Private broker on a VPS (§12.4.2); ENACOM review (§12.15) | Deferred: testing runs on the public broker |

Phases 2 and 3 both have to be done before the first multi-group
installation goes live.

### 12.17 Implementation status (firmware 2.0.0)

Implemented for the first test (one installation, one group of 5 units),
each feature in its own commit:

| Part | Where | Notes |
|---|---|---|
| Partition table (§12.11), rollback | `partitions.csv`, `sdkconfig.defaults` | Rollback is enabled; the app marks itself valid once MQTT is up (master) or its master is heard (slave). |
| A/B frames slots with header (§12.11) | `components/frame_partition`, `tools/build_frames_blob.py` | The frame count now comes from the image header, not NVS (§6 is superseded). Write/validate/activate API exists; nothing calls it yet (frames OTA). |
| LED variants (§12.6) | `components/rgb_strip` | ×3 upscaling at output. |
| Flash-time identity + shell (§12.3) | `components/identity`, `main/self_test.c` | `id show/set/check/erase`, writes only in the first 60 s. `id check`: identity, radio, DIO0, frames, modem vs role. |
| RFM95 driver (§12.7) | `components/sx127x` | DIO0 interrupt on GPIO32 (tested at boot, polling fallback), PA_BOOST, NRESET released to high-Z. |
| Deterministic, clock-based rendering (§12.8, §12.10) | `components/frame_mngr` | Scenes, numbered orders with apply time, adopt/replicate state, loop picks hashed from installation + version. FreeRTOS tick raised to 1 kHz. |
| Group protocol (§12.5 group part, §12.7, §12.9) | `components/lora_link` | Beacon + scene ×3, clock alignment, roll call, offline detection, MIC + replay protection. **Interim:** group G uses channel `(G-1) mod 8` (masters don't pick channels yet). |
| MQTT plumbing (§12.4.3) | `components/cellular` | 512-byte payloads, multiple subscriptions, retained delivery, Last Will, persistent session, GPS/IMEI getters, SMS hook, smooth SNTP. |
| Installation app (§12.8, §12.9) | `main/` | Order rules, scene relay + retained scene, JSON status, hello/online, SMS routing, `NET0/1` on the master's maintenance topic. **Interim:** an order gap is logged and applied anyway (no neighbour to catch up from in a one-group installation). Orders whose `at` isn't usable (master's clock not synced yet) apply at local now + lead. |
| Flashing station and tests | `tools/` | `make_release.py`, `flash_unit.py`, `test_boot_cycles.py`, `test_installation.py` (stand-in for the installation manager). Operator guide: `docs/GUIA_GRABACION_Y_PRUEBAS.md`. |
| Backend changes | `docs/BACKEND_CHANGES.md` | What `mqtt-app` needs: installation manager with numbering, topic routing, JSON status. |

**Not implemented yet:** the backbone between masters (§12.5: clock tree
across groups, scene convergence between masters, group-channel selection,
lost slaves); OTA of any kind (§12.12), including the slave-side receive that
must be in the first *deployed* release (not needed for the bench test);
logic-version follower mode; private broker. A multi-group installation
needs the backbone before it can stay in sync across groups.

**Not yet verified on hardware:** everything above compiles cleanly (ESP-IDF
v6.0-dev), but has not run on a board yet. The 5-unit test is the first time
it does.
