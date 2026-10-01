# Columna RGB — Firmware Architecture

ESP-IDF (v6.0-dev) firmware for an ESP32 driving 3 addressable RGB LED strips,
connected via an A76XX-family (SIM7600-personality) cellular modem, controlled
over MQTT with an SMS backup channel. This document is the single reference
for how the system is built, why it's built that way, and what its known
sharp edges are. Read it alongside the Doxygen comments in each component's
headers/`.c` files, which go into more line-level detail than reproduced here.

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

- **Background loop** (`s_loop_enabled`, default **on**): picks a new random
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
