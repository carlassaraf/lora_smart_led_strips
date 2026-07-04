# `cellular` component — architecture reference

This document is the reference for the connection supervisor: the tasks
involved, who owns which shared data, every event the component consumes or
emits, the supervisor's finite state machine (FSM), and the MQTT topics in
play. Read it alongside the Doxygen comments in [`cellular.c`](../cellular.c)
and [`include/cellular.h`](../include/cellular.h).

## 1. Overview

`cellular_init()` starts one background task (`supervisor_task`) that brings
up a cellular modem as a PPP network interface (via `esp_modem`), runs a
standard MQTT client over that interface (via `esp-mqtt`), and republishes
connectivity/data events to the app as `CELLULAR_EVENT`. The supervisor is a
4-state FSM — `CREATE_DCE → CONNECT → MQTT → TEARDOWN` — that retries on
failure and, after enough consecutive failures, resets the modem itself.

The subtlety that drives most of this document: the FSM, the code that reacts
to PPP link events, and the code that reacts to MQTT events all run on
**different FreeRTOS tasks**, even though they live in one `.c` file.

## 2. Tasks & responsibilities

| Task | Created by | Runs | Responsibility |
|---|---|---|---|
| **`supervisor_task`** | `cellular_init()` via `xTaskCreate()` | The FSM: `SV_CREATE_DCE` / `SV_CONNECT` / `SV_MQTT` / `SV_TEARDOWN` (§5) | Owns the whole connection lifecycle: builds/destroys the netif and DCE, drives the modem into/out of data mode, starts/stops the MQTT client, counts failures, resets the modem. The only writer of `s_netif`, `s_dce`, `s_failures`, `s_reset_cycles`. |
| **Default event-loop task** | ESP-IDF, first call to `esp_event_loop_create_default()` (`cellular_init()` calls it defensively) | `ip_event_handler()`, `ppp_status_event_handler()`, **and every handler your app registers on `CELLULAR_EVENT`** | Bridges lwIP's PPP link state into the event group that wakes `supervisor_task`, and is the single task that dispatches `CELLULAR_EVENT` out to the app. |
| **esp-mqtt's internal task** | esp-mqtt itself, inside `esp_mqtt_client_start()` (called from `start_mqtt()`) | `mqtt_event_handler()` | Owns the MQTT protocol handshake: subscribes on connect, marks the connection healthy on subscribe-ack, forwards inbound `MQTT_EVENT_DATA` to the app, and signals `supervisor_task` when the broker connection drops. |
| **Caller of `cellular_mqtt_publish()`** (not a dedicated task — whichever task calls it) | N/A | The publish call itself | A **fourth caller context**, distinct from the three tasks above. Typically the event-loop task (called from inside a `CELLULAR_EVENT` handler) or an app-owned "LED task" (§10), but the API is safe from any task. |

`supervisor_task` spends almost all of its time **blocked** in
`xEventGroupWaitBits()`, waiting to be woken up by one of the other tasks —
none of the three event handlers above run *inside* `supervisor_task` itself.

## 3. Shared resources

All of these are file-scope statics in `cellular.c`. The table lists who is
allowed to touch each one and what protects it.

| Resource | Type | Written by | Read by | Protection |
|---|---|---|---|---|
| `s_config` | `cellular_config_t` | `cellular_init()`, once, before `supervisor_task` starts | `supervisor_task`, `mqtt_event_handler` | None needed — write happens-before the task/handlers that read it exist. |
| `s_events` | `EventGroupHandle_t` | n/a (handle is fixed after creation) | `ip_event_handler`, `mqtt_event_handler` (set bits); `supervisor_task` (wait/clear bits) | Event groups are inherently thread-safe (§4). |
| `s_netif` | `esp_netif_t *` | `supervisor_task` only (`SV_CREATE_DCE`, `SV_TEARDOWN`) | `supervisor_task` only | Single-writer/single-reader task — no lock needed. |
| `s_dce` | `esp_modem_dce_t *` | `supervisor_task` only | `supervisor_task` only | Same as `s_netif`. |
| `s_mqtt` | `esp_mqtt_client_handle_t` | `start_mqtt()` / `stop_mqtt()`, both called only from `supervisor_task` | `cellular_mqtt_publish()`, called from **any** task | `s_mqtt_lock` (§11) — the one resource genuinely shared across arbitrary caller tasks. |
| `s_mqtt_lock` | `SemaphoreHandle_t` (mutex) | n/a (handle fixed after creation) | `start_mqtt`, `stop_mqtt`, `cellular_mqtt_publish` | Guards all reads/writes of `s_mqtt` itself. |
| `s_failures` | `uint8_t` | `supervisor_task` only (incremented in `SV_TEARDOWN`, reset in `mark_connected()`) | `supervisor_task` only | Single-task owner. `mark_connected()` runs on the mqtt task but only touches this — see caveat below. |
| `s_reset_cycles` | `uint8_t` | `supervisor_task` only, plus `mark_connected()` (mqtt task) resetting it to 0 | `supervisor_task` only | Same caveat as `s_failures`. |

> **Note on `mark_connected()`**: it is called from `mqtt_event_handler()` —
> i.e. from the esp-mqtt task, not `supervisor_task` — on `MQTT_EVENT_SUBSCRIBED`.
> It only ever *clears* `s_failures`/`s_reset_cycles` to 0, and does so after
> `supervisor_task` has already moved into `SV_MQTT` and is blocked waiting;
> there's no concurrent read/modify/write race, just a benign cross-task
> write to a counter the other task isn't touching at that moment.

## 4. Events

The component deals with two directions of events: **inbound** (things the
modem/MQTT stack tell the component) and **outbound** (`CELLULAR_EVENT`,
what the component tells the app).

### 4.1 Event group bits (inbound, task-internal wakeups)

Set by `ip_event_handler()` / `mqtt_event_handler()` (other tasks), waited on
by `supervisor_task()`:

| Bit | Set by | On | Consumed in state |
|---|---|---|---|
| `BIT_PPP_GOT_IP` | `ip_event_handler()` | `IP_EVENT_PPP_GOT_IP` | `SV_CONNECT` |
| `BIT_PPP_LOST_IP` | `ip_event_handler()` | `IP_EVENT_PPP_LOST_IP` | `SV_CONNECT`, `SV_MQTT` |
| `BIT_MQTT_LOST` | `mqtt_event_handler()` | `MQTT_EVENT_DISCONNECTED` | `SV_MQTT` |

See §8 for why an event group is used instead of a queue.

### 4.2 Inbound system events consumed

| Event base | ID(s) of interest | Handler | Runs on | Effect |
|---|---|---|---|---|
| `IP_EVENT` | `IP_EVENT_PPP_GOT_IP` | `ip_event_handler()` | event-loop task | Clears `BIT_PPP_LOST_IP`, sets `BIT_PPP_GOT_IP`. |
| `IP_EVENT` | `IP_EVENT_PPP_LOST_IP` | `ip_event_handler()` | event-loop task | Sets `BIT_PPP_LOST_IP`. |
| `NETIF_PPP_STATUS` | any | `ppp_status_event_handler()` | event-loop task | Logged at `ESP_LOGD` only (PPP negotiation sub-states, auth failures) — not acted on. |
| MQTT client events | `MQTT_EVENT_CONNECTED` | `mqtt_event_handler()` | esp-mqtt task | Subscribes to `s_config.sub_topic`. |
| MQTT client events | `MQTT_EVENT_SUBSCRIBED` | `mqtt_event_handler()` | esp-mqtt task | `mark_connected()` (resets failure/reset counters); posts `CELLULAR_EVENT_READY`. |
| MQTT client events | `MQTT_EVENT_DISCONNECTED` | `mqtt_event_handler()` | esp-mqtt task | Sets `BIT_MQTT_LOST`. |
| MQTT client events | `MQTT_EVENT_DATA` | `mqtt_event_handler()` | esp-mqtt task | Copies topic/payload (truncated to 31 chars) into a `cellular_mqtt_data_t`; posts `CELLULAR_EVENT_MQTT_DATA`. |

### 4.3 Outbound: `CELLULAR_EVENT` (component → app)

Posted via `esp_event_post()` to the **default** event loop — always
dispatched on the event-loop task, regardless of which internal task
triggered the post.

| Event ID | `event_data` | Posted from | Posted on | Meaning |
|---|---|---|---|---|
| `CELLULAR_EVENT_READY` | `NULL` | `mqtt_event_handler()` | `MQTT_EVENT_SUBSCRIBED` | PPP is up, MQTT is connected *and* subscribed — fully ready. Not a state transition; the FSM is still sitting in `SV_MQTT`. |
| `CELLULAR_EVENT_LOST` | `NULL` | `supervisor_task()` | Leaving `SV_MQTT` for `SV_TEARDOWN` | Connection dropped (MQTT or PPP); a retry is already in progress. |
| `CELLULAR_EVENT_MQTT_DATA` | `cellular_mqtt_data_t *` | `mqtt_event_handler()` | `MQTT_EVENT_DATA` | Message arrived on the subscribed topic. `topic`/`payload` are NUL-terminated, truncated to 31 chars + NUL. |
| `CELLULAR_EVENT_ERROR` | `NULL` | `supervisor_task()` | `CELLULAR_MAX_RESET_CYCLES` consecutive reset cycles never reached `SV_MQTT` | Non-fatal — the supervisor keeps retrying afterwards, with a 60s backoff. |

Contrast this fire-and-forget outbound direction with the inbound event group
bits in §4.1 — see §8 for why each mechanism fits its direction.

## 5. States (supervisor FSM)

| State | Entry action | Leaves to `CONNECT`/`MQTT` when | Leaves to `TEARDOWN`/`CREATE_DCE` when |
|---|---|---|---|
| `SV_CREATE_DCE` | `esp_netif_new()`, then `esp_modem_new_dev()` (SIM7600 personality) using the UART pins/baud from Kconfig | DCE created successfully → `SV_CONNECT` | Either call fails → log, delay 5s, retry `SV_CREATE_DCE` |
| `SV_CONNECT` | `esp_modem_set_mode(dce, DATA)`; wait on `BIT_PPP_GOT_IP \| BIT_PPP_LOST_IP` for up to `CELLULAR_CONNECT_TIMEOUT_MS` | `BIT_PPP_GOT_IP` seen → `SV_MQTT` | Timeout, `BIT_PPP_LOST_IP`, or `set_mode(DATA)` failing → back to `COMMAND` mode, → `SV_TEARDOWN` |
| `SV_MQTT` | `start_mqtt()`: build client config from `s_config`, register `mqtt_event_handler`, `esp_mqtt_client_start()`; then block on `BIT_MQTT_LOST \| BIT_PPP_LOST_IP` forever | (stays here — `CELLULAR_EVENT_READY`/`MQTT_DATA` are posted from `mqtt_event_handler` without a state change, §4.3) | `start_mqtt()` failing, `BIT_MQTT_LOST`, or `BIT_PPP_LOST_IP` → post `CELLULAR_EVENT_LOST`, → `SV_TEARDOWN` |
| `SV_TEARDOWN` | `stop_mqtt()` (stop + destroy the MQTT client under `s_mqtt_lock`); modem back to `COMMAND` mode; `s_failures++` | n/a | `s_failures < CELLULAR_RECONNECT_MAX_ATTEMPTS` → delay 3s, → `SV_CONNECT` (same DCE/netif reused). Otherwise: reset failure count, `s_reset_cycles++`, `reset_modem()` (`AT+CRESET` + optional GPIO pulse), destroy DCE + netif, → `SV_CREATE_DCE`. If `s_reset_cycles >= CELLULAR_MAX_RESET_CYCLES`: post `CELLULAR_EVENT_ERROR`, reset the counter, back off 60s first. |

Current defaults (`sdkconfig.defaults`): `CELLULAR_CONNECT_TIMEOUT_MS=30000`,
`CELLULAR_RECONNECT_MAX_ATTEMPTS=5`, `CELLULAR_MAX_RESET_CYCLES=5`,
`CELLULAR_HAS_RESET_GPIO=n` (software `AT+CRESET` only, no GPIO pulse on this
board).

## 6. FSM graphs

### 6.1 State diagram

```mermaid
stateDiagram-v2
    [*] --> CREATE_DCE

    CREATE_DCE --> CREATE_DCE: esp_netif_new() or\nesp_modem_new_dev() failed\n(retry after 5s)
    CREATE_DCE --> CONNECT: DCE created

    CONNECT --> MQTT: IP_EVENT_PPP_GOT_IP\n(within CELLULAR_CONNECT_TIMEOUT_MS)
    CONNECT --> TEARDOWN: timeout, or IP_EVENT_PPP_LOST_IP,\nor set_mode(DATA) failed

    MQTT --> TEARDOWN: MQTT_EVENT_DISCONNECTED,\nor IP_EVENT_PPP_LOST_IP,\nor mqtt start failed\n➜ posts CELLULAR_EVENT_LOST

    TEARDOWN --> CONNECT: failures < CELLULAR_RECONNECT_MAX_ATTEMPTS\n(retry after 3s, same DCE/netif reused)
    TEARDOWN --> CREATE_DCE: failures exhausted\n➜ AT+CRESET (+ optional GPIO pulse)\n➜ destroy DCE + netif\n➜ if reset_cycles exhausted:\n   post CELLULAR_EVENT_ERROR, back off 60s

    note right of MQTT
        While parked in this state, MQTT_EVENT_* traffic is handled
        entirely by mqtt_event_handler() on esp-mqtt's own task:
          CONNECTED   -> subscribe(topic)
          SUBSCRIBED  -> post CELLULAR_EVENT_READY
          DATA        -> post CELLULAR_EVENT_MQTT_DATA
        supervisor_task itself is just blocked on xEventGroupWaitBits(),
        it does none of this work directly.
    end note
```

### 6.2 Cross-task sequence: one connect → data → drop cycle

```mermaid
sequenceDiagram
    participant SV as supervisor_task
    participant EVL as default event-loop task
    participant MQ as esp-mqtt task

    SV->>SV: esp_modem_set_mode(DATA)
    Note over EVL: lwIP's PPP link comes up
    EVL->>EVL: ip_event_handler(GOT_IP)
    EVL-->>SV: xEventGroupSetBits(BIT_PPP_GOT_IP)
    SV->>SV: xEventGroupWaitBits() returns -> state = MQTT
    SV->>MQ: esp_mqtt_client_start()
    MQ->>MQ: mqtt_event_handler(CONNECTED) -> subscribe(sub_topic)
    MQ->>MQ: mqtt_event_handler(SUBSCRIBED)
    MQ->>EVL: esp_event_post(CELLULAR_EVENT_READY)
    EVL->>EVL: your app's CELLULAR_EVENT handler runs here

    Note over MQ: broker publishes to the subscribed topic
    MQ->>MQ: mqtt_event_handler(DATA)
    MQ->>EVL: esp_event_post(CELLULAR_EVENT_MQTT_DATA, msg)
    EVL->>EVL: your app's CELLULAR_EVENT handler runs here again
    EVL->>MQ: cellular_mqtt_publish(pub_topic, ...) [optional ack/echo]

    Note over MQ: link drops
    MQ->>MQ: mqtt_event_handler(DISCONNECTED)
    MQ-->>SV: xEventGroupSetBits(BIT_MQTT_LOST)
    SV->>SV: xEventGroupWaitBits() returns -> state = TEARDOWN
    SV->>EVL: esp_event_post(CELLULAR_EVENT_LOST)
```

The important takeaway: **your app's `CELLULAR_EVENT` handler always runs on
the default event-loop task**, regardless of whether the underlying trigger
happened on the mqtt task or the supervisor task — `esp_event_post()` always
hands off to the loop it targets, and that loop has exactly one task pumping
its queue.

## 7. MQTT topics

Topics are configured once, at build time, via `main/Kconfig` and copied into
`cellular_config_t` in `main/main.c`'s `app_main()`. The component itself is
topic-agnostic — `s_config.sub_topic`/`pub_topic` are just strings it was
handed.

| Config key | Default | Direction | Set/used by | Purpose |
|---|---|---|---|---|
| `CONFIG_CELLULAR_MQTT_SUB_TOPIC` | `columna/led` | Subscribe | `mqtt_event_handler()` subscribes on `MQTT_EVENT_CONNECTED`; inbound messages arrive as `CELLULAR_EVENT_MQTT_DATA` | Incoming LED commands from the broker, e.g. `"BLK:200"`, `"ROT:100"`, `"5"` (same grammar as the old firmware's `handle_payload()`). |
| `CONFIG_CELLULAR_MQTT_PUB_TOPIC` | `columna/ack` | Publish | `main.c`'s `on_cellular_event()` calls `cellular_mqtt_publish()` with this topic on every `CELLULAR_EVENT_MQTT_DATA`, echoing `msg->payload` back unchanged | Acknowledges/echoes a received command back to the broker so the sender can confirm it was applied. |

Other MQTT-relevant config: `CONFIG_CELLULAR_MQTT_URI` (broker URI, default
`mqtt://broker.hivemq.com`), `CONFIG_CELLULAR_MQTT_CLIENT_ID` (default
`columna-master`), `CONFIG_CELLULAR_MQTT_USERNAME`/`PASSWORD` (both empty by
default — `start_mqtt()` only sets credentials if `username` is non-empty).

`cellular_mqtt_publish()` is not hardwired to `pub_topic` — it takes an
arbitrary topic argument, so the app *could* publish elsewhere; `pub_topic`
is simply the topic the current `main.c` happens to use for its ack/echo.

## 8. Why an `EventGroupHandle_t` (and not, say, a queue)

Since the handlers in §4.2 run on different tasks than `supervisor_task`, we
need a thread-safe way for them to wake it up. A queue would work for
"deliver this one message" — but here `supervisor_task` typically needs to
wait for **whichever of several unrelated things happens first**:

- in `SV_CONNECT`: "wake me on `IP_EVENT_PPP_GOT_IP` **or**
  `IP_EVENT_PPP_LOST_IP` **or** timeout — I don't care which, just react."
- in `SV_MQTT`: "wake me on MQTT disconnecting **or** the PPP link dropping
  underneath it — either one means the connection is dead."

`xEventGroupWaitBits(bits, ..., timeout)` gives exactly that: block on a
bitmask of independent signals with one shared timeout, from any number of
producer tasks, without needing a dedicated queue (and matching consumer)
per signal source. `ip_event_handler` (event-loop task) and `mqtt_event_handler`
(mqtt task) each just call `xEventGroupSetBits()` — cheap, ISR-safe-adjacent,
no allocation — and `supervisor_task` wakes up already knowing *which* bit(s)
fired.

Contrast this with `esp_event_post(CELLULAR_EVENT, ...)`, used for the
*outbound* direction (component → app, §4.3). That's a fire-and-forget
broadcast to a named event base with no "waiting" involved on the producer's
side, which is the right tool when nothing needs to block on the app having
consumed it — the app registers a handler and gets called back whenever, on
the event-loop task.

## 9. What PPP actually is, and why this component uses it

PPP (Point-to-Point Protocol) is a data-link protocol for turning a raw byte
stream between two directly-connected endpoints into a real network link. It
was originally designed for dial-up modems and is still exactly what cellular
modems use today for their built-in "data mode": once you tell the modem to
dial into the carrier's packet network (`esp_modem` does this for you when
you call `esp_modem_set_mode(dce, ESP_MODEM_MODE_DATA)`), the UART stops
carrying human-readable `AT` commands and starts carrying PPP frames instead.
PPP itself handles:

- **Framing** — turning the raw byte stream back into discrete packets
  (with escaping, since a raw stream has no inherent packet boundaries).
- **Link negotiation (LCP)** — agreeing on MTU and which protocols are in use.
- **IP configuration (IPCP)** — this is the important one for us: the carrier
  network hands us an IP address, gateway, and DNS servers over PPP, the same
  way DHCP would over Ethernet/Wi-Fi.

ESP-IDF's PPP support is built into lwIP (`CONFIG_LWIP_PPP_SUPPORT`,
`CONFIG_PPP_SUPPORT` in `sdkconfig` — both now enabled by this component's
Kconfig dependency chain) and is exposed as a completely normal `esp_netif_t`.
That's the entire reason to prefer this over the old firmware's approach: once
PPP is up, `IP_EVENT_PPP_GOT_IP` fires exactly like `IP_EVENT_STA_GOT_IP` does
for Wi-Fi, and **every IP-based ESP-IDF component — esp-mqtt included — just
works over it, with zero awareness that the transport is a cellular modem at
all.** The old firmware had to hand-parse the A76XX's proprietary
`AT+CMQTTSTART/ACCQ/CONNECT/SUB/RX*` command family itself; here, esp-mqtt
never even knows there's a modem underneath.

## 10. Wiring this to LED strip control

Register one handler for the whole `CELLULAR_EVENT` base, e.g. in `app_main()`
(this is what `main/main.c` currently does):

```c
static void on_cellular_event(void *arg, esp_event_base_t base,
                               int32_t id, void *event_data)
{
    switch (id) {
    case CELLULAR_EVENT_READY:
        /* e.g. status LED green; load the post-connect frame */
        break;
    case CELLULAR_EVENT_LOST:
        /* e.g. status LED red / yellow-blink frame */
        break;
    case CELLULAR_EVENT_MQTT_DATA: {
        cellular_mqtt_data_t *msg = (cellular_mqtt_data_t *)event_data;
        /* msg->payload is "BLK:200" / "ROT:100" / "5" etc. — same grammar
         * as the old firmware's handle_payload(). Forward it on, see below. */
        break;
    }
    case CELLULAR_EVENT_ERROR:
        break;
    }
}

esp_event_handler_register(CELLULAR_EVENT, ESP_EVENT_ANY_ID, on_cellular_event, NULL);
```

**Important constraint**: per §6.2, this handler runs on the shared default
event-loop task. If frame loading (SPI flash reads, `led_sm` shows, etc.)
takes any real time, doing it directly inside this handler blocks that one
shared task — which also carries every future `IP_EVENT`/`CELLULAR_EVENT`, so
a slow LED update could delay noticing the next connection drop. The pattern
the old firmware effectively used (pull commands off a queue in the main
loop, rather than acting inside the ISR-ish receive callback) still applies
here — recommended shape:

```c
case CELLULAR_EVENT_MQTT_DATA: {
    cellular_mqtt_data_t *msg = (cellular_mqtt_data_t *)event_data;
    xQueueSend(led_cmd_queue, msg->payload, 0);   /* fast, non-blocking */
    break;
}
```

...with a separate, app-owned "LED task" that blocks on `led_cmd_queue` and
does the actual `flash_manager`/`led_sm`-equivalent work at its own pace —
keeping the cellular component's event-loop handler itself essentially free.
This queue/task is application-level, not part of `cellular` — the component
stays agnostic of what a "command" means.

Publishing back out (e.g. echoing the received payload to `pub_topic` as a
"command accepted" ack, §7) is just `cellular_mqtt_publish()`, safe to call
directly from this same handler — it doesn't touch the modem/PPP stack, just
hands data to esp-mqtt's own task:

```c
case CELLULAR_EVENT_MQTT_DATA: {
    cellular_mqtt_data_t *msg = (cellular_mqtt_data_t *)event_data;
    xQueueSend(led_cmd_queue, msg->payload, 0);
    cellular_mqtt_publish(CONFIG_CELLULAR_MQTT_PUB_TOPIC, msg->payload, 0, false);
    break;
}
```

## 11. Why `cellular_mqtt_publish()` needs its own mutex, separate from the event group

`cellular_mqtt_publish()` is a **fourth caller context** on top of the three
in §2 — it can be invoked from whatever task your app calls it from (the
event-loop task, if called from a `CELLULAR_EVENT` handler as above; your own
LED task; anywhere). It needs to read `s_mqtt` and pass it to
`esp_mqtt_client_publish()`. Meanwhile, `supervisor_task` calls
`esp_mqtt_client_destroy(s_mqtt)` and sets `s_mqtt = NULL` in `stop_mqtt()`
during `SV_TEARDOWN`, on every disconnect.

Without synchronization, a publish call and a teardown could interleave:
the publish call reads a non-NULL `s_mqtt`, then `stop_mqtt()` destroys that
exact client object, then the publish call dereferences the now-freed
handle — a use-after-free. The event group (§8) can't help here: it's
for *signaling that something happened*, not for protecting a *shared pointer
whose target gets freed*. That's a different problem needing a different
tool — a mutex (`s_mqtt_lock`) that both `start_mqtt()`/`stop_mqtt()` (writers)
and `cellular_mqtt_publish()` (reader) take around every access to `s_mqtt`,
so a publish either fully completes before a concurrent teardown starts, or
cleanly observes `s_mqtt == NULL` and returns `ESP_ERR_INVALID_STATE`
afterwards — never a dangling handle in between.
