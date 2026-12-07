# Graph Report - lora_smart_led_strips  (2026-12-07)

## Corpus Check
- 93 files · ~88,980 words
- Verdict: corpus is large enough that graph structure adds value.
- Unclassified: 46 file(s) not represented in the graph (top: (none) 23, .tex 7, .service 4)
- WARNING: 46 of 139 files seen (33%) have no supported extractor and are missing from this graph entirely. It may look complete while representing only part of the codebase.

## Summary
- 1063 nodes · 2225 edges · 75 communities (46 shown, 29 thin omitted)
- Extraction: 90% EXTRACTED · 10% INFERRED · 0% AMBIGUOUS · INFERRED: 220 edges (avg confidence: 0.87)
- Token cost: 0 input · 0 output

## Community Hubs (Navigation)
- LoRa link and unit wiring
- Kiosk UI frontend
- Frame engine and frame storage
- Numbered orders and scenes
- Installations and units API
- Identity, shell and clock
- Project and app documentation
- Cellular modem and PPP
- MQTT routing and unit health
- App entry point and routes
- Legacy 1.x NQN column
- Sensors and status reports
- Scheduler and schedules
- RGB strip RMT encoder
- GPS and modem identity
- Component headers
- App configuration
- SQLite storage
- Installation display state
- Kiosk system controls and screen button
- Flashing station (flash_unit)
- Installation manager
- Radio bring-up risks (GPIO12, ENACOM)
- Frames image and release packaging
- Cellular events and indicator overlay
- Message log files
- Log history and live tail
- Installation model (groups, hello)
- PDF tool (md2pdf)
- SMS channel and notifications
- Status LED driver
- AHT10 driver
- Frame generator
- Changes since 2.0.0
- Display modes and determinism
- LoRa protocol: beacons and roll call
- cellular public API
- Backend rollout plan (OTA, VPS)
- LED variants and render timing
- Status LED and enable gate
- Command grammar and loop
- Data-connection control and broker risk
- Unit identity and id check
- Partition table and frames OTA
- Kiosk deployment and known gaps
- LTE failover: UART/pppd
- LTE failover: USB/QMI
- Power and temperature sensing
- Scene replication
- Packet security and secrets
- Board and pin map
- Desktop launcher
- Kiosk browser launcher
- MQTT topic map
- Strip-color mode exclusivity
- Verbose status mode label
- UI tabs
- Command profile
- Wake-on-touch gap
- LaTeX build
- Component impact
- Kconfig reference
- Broker basics
- Boot default scene
- Installation log
- 5-unit test installation
- Versioning convention

## God Nodes (most connected - your core abstractions)
1. `app_main()` - 22 edges
2. `unit_status_build()` - 17 edges
3. `_route()` - 15 edges
4. `render_tick()` - 15 edges
5. `get_conn()` - 14 edges
6. `build_status_report_verbose()` - 14 edges
7. `main()` - 14 edges
8. `build_status_report()` - 13 edges
9. `on_cellular_event()` - 13 edges
10. `start()` - 11 edges

## Surprising Connections (you probably didn't know these)
- `Unit status JSON` --references--> `unit_status_to_json()`  [INFERRED]
  docs/MQTT_GUIDE.md → firmware/main/unit_status.c
- `Device protocol and command profile` --semantically_similar_to--> `Display commands (FRM, BRI, BLK, ROT, INV, AUT, CLR, PPG, PPC, PPK, SCR, SCL, FIL, OUT, OVR)`  [INFERRED] [semantically similar]
  app/docs/DEVICE_PROTOCOL.md → docs/MQTT_GUIDE.md
- `Serial shell commands (id show/set/check/erase)` --semantically_similar_to--> `id set/show/check/erase serial shell (first 60 s only)`  [INFERRED] [semantically similar]
  firmware/tools/README.md → docs/ARCHITECTURE.md
- `Release flash layout and offsets` --references--> `Partition table (identity, OTA A/B, frames A/B, coredump)`  [INFERRED]
  firmware/tools/README.md → docs/ARCHITECTURE.md
- `manager.py: the only order numbering source` --implements--> `Numbering rules for a backend`  [INFERRED]
  app/docs/CONTEXT.md → docs/MQTT_GUIDE.md

## Import Cycles
- None detected.

## Hyperedges (group relationships)
- **frame_mngr display modes** — docs_architecture_background_loop, docs_architecture_pingpong_mode, docs_architecture_fill_mode, docs_architecture_strip_color_mode, docs_architecture_disconnected_overlay [INFERRED 0.85]
- **Installation-wide sync without drift** — docs_architecture_shared_installation_clock, docs_architecture_state_as_function_of_time, docs_architecture_clock_aligned_render_ticks, docs_architecture_deterministic_frame_mngr, docs_architecture_scene_replication [INFERRED 0.85]

## Communities (75 total, 29 thin omitted)

### Community 0 - "LoRa link and unit wiring"
Cohesion: 0.06
Nodes (66): lora_role_t, lora_scene_provider_t, lora_status_builder_t, accept_replay(), build(), cmd_lora(), enqueue(), link_task() (+58 more)

### Community 1 - "Kiosk UI frontend"
Cohesion: 0.05
Nodes (64): appendField(), appendLogLine(), closeKeypad(), closeSheet(), COLOR_PRESETS, connectLogSocket(), createDateTimePicker(), isBeforeCurrentMonth() (+56 more)

### Community 2 - "Frame engine and frame storage"
Cohesion: 0.07
Nodes (53): add_error(), apply_cmd(), default_clock(), default_state(), eval(), fill_pingpong(), fill_progressive(), fill_solid() (+45 more)

### Community 3 - "Numbered orders and scenes"
Cohesion: 0.08
Nodes (48): Master order rules (v == mine+1 execute, <= ignore, gap), Role-aware boot sequence, How v and at are handled (gap, ±60 s clock window, 4 pending orders), cellular_mqtt_publish_raw(), cellular_mqtt_ready(), cellular_time_synced(), frame_mngr_get_latest(), frame_mngr_set_link_up() (+40 more)

### Community 4 - "Installations and units API"
Cohesion: 0.07
Nodes (27): get_all(), get_groups(), get_units(), get_devices(), latest_version(), OrderCommand, ScheduleRequest, SelectTargetRequest (+19 more)

### Community 5 - "Identity, shell and clock"
Cohesion: 0.06
Nodes (35): frame_mngr_set_clock(), frame_mngr_set_error_callback(), frame_mngr_set_seed(), frame_mngr_set_state_callback(), frame_mngr_clock_fn_t, frame_mngr_error_cb_t, frame_mngr_state_cb_t, cmd_check() (+27 more)

### Community 6 - "Project and app documentation"
Cohesion: 0.06
Nodes (31): LoRa Smart LED Strips App: project context, Device protocol and command profile, LoRa Smart LED Strips App (README), Anteproyecto (LaTeX, Spanish), LoRa Smart LED Strips firmware architecture, Installation backbone (master to master) — not implemented, Backbone windows and beacon slots, Clock root: lowest reachable group number (+23 more)

### Community 7 - "Cellular modem and PPP"
Cohesion: 0.08
Nodes (29): body_matches_trigger(), cellular_handle_net_cmd(), cellular_mqtt_publish(), cellular_publish_status(), cellular_set_data_enabled(), check_sms(), delete_sms(), handle_cmgl_response() (+21 more)

### Community 8 - "MQTT routing and unit health"
Cohesion: 0.10
Nodes (21): apply_hello(), apply_master_online(), mark_subscribed(), _broadcast(), broadcast_event(), _broadcast_installation_state(), _handle_raw_order(), _on_connect() (+13 more)

### Community 9 - "App entry point and routes"
Cohesion: 0.08
Nodes (11): get_all(), index(), shutdown(), startup(), status(), stop(), get_active_interface(), get_legacy_states() (+3 more)

### Community 10 - "Legacy 1.x NQN column"
Cohesion: 0.09
Nodes (16): _apply_status_report(), _broadcast_state(), _device_for(), handle_log(), is_automatic(), is_known(), _publish_one(), _record_sent() (+8 more)

### Community 11 - "Sensors and status reports"
Cohesion: 0.14
Nodes (20): aht10_sense_read(), build_status_report(), build_status_report_verbose(), firmware_version(), frame_partition_capacity(), led_indicator_get_state(), lora_link_clock_synced(), lora_link_last_clock_correction_ms() (+12 more)

### Community 12 - "Scheduler and schedules"
Cohesion: 0.13
Nodes (13): list_schedules(), mark_schedule(), get_active_target(), is_connected(), target_label(), cancel_schedule(), create_schedule(), get_schedules() (+5 more)

### Community 13 - "RGB strip RMT encoder"
Cohesion: 0.13
Nodes (11): led_strip_encoder_config_t, rmt_del_led_strip_encoder(), rmt_encode_led_strip(), rmt_led_strip_encoder_reset(), rmt_new_led_strip_encoder(), rgb_strip_init(), rgb_strip_set_physical_led_count(), rgb_strip_show() (+3 more)

### Community 14 - "GPS and modem identity"
Cohesion: 0.12
Nodes (13): cellular_imei(), cellular_modem_seen(), gps_get_status(), gps_started(), gps_task(), handle_line(), gps_status_t, coord() (+5 more)

### Community 15 - "Component headers"
Cohesion: 0.21
Nodes (5): lora_event_id_t, lora_status_event_t, lora_unit_status_t, json_safe(), unit_status_to_json()

### Community 16 - "App configuration"
Cohesion: 0.12
Nodes (9): load_config(), _load_installations(), _load_legacy_devices(), build_payload(), send_order(), validate_order(), get_command_profile(), send_command() (+1 more)

### Community 17 - "SQLite storage"
Cohesion: 0.14
Nodes (13): _add_schedule_target_column(), delete_schedule(), ensure_installation(), get_conn(), get_next_versions(), init_db(), insert_log(), insert_order() (+5 more)

### Community 18 - "Installation display state"
Cohesion: 0.12
Nodes (10): _apply(), apply_unit_status(), forget_unit(), load(), normalize_value(), record_order(), record_sent(), side_effects() (+2 more)

### Community 19 - "Kiosk system controls and screen button"
Cohesion: 0.13
Nodes (8): minimize_browser(), quit_browser(), update_app(), _compute_version(), _git(), _screen_is_on(), toggle_screen(), flash()

### Community 20 - "Flashing station (flash_unit)"
Cohesion: 0.19
Nodes (11): Flashing a unit with flash_unit.py and labelling it, append_log(), banner(), done_units(), explain(), main(), make_identity_image(), pick_port() (+3 more)

### Community 21 - "Installation manager"
Cohesion: 0.13
Nodes (7): _frame_count(), observe_version(), set_publisher(), submit(), validate_command(), validate_order(), Not yet built: manager off the kiosk, auth, A7600 AT integration

### Community 22 - "Radio bring-up risks (GPIO12, ENACOM)"
Cohesion: 0.22
Nodes (9): 915 MHz band (AU915, ENACOM limits), Open questions (ENACOM, hosting, bench checks, GPIO12 eFuse), Radio parameters (SF7, BW125, sync word 0x12, channels), Boot test: automatic and manual power cycles, answers_console(), main(), pick_port(), reset_by_usb() (+1 more)

### Community 23 - "Frames image and release packaging"
Cohesion: 0.25
Nodes (5): Build and package with make_release.py, build_image(), main(), main(), partition_offsets()

### Community 24 - "Cellular events and indicator overlay"
Cohesion: 0.18
Nodes (6): CELLULAR_EVENT (READY/LOST/MQTT_DATA/ERROR), cellular component (modem, PPP, MQTT, SMS), CONFIG_DEVICE_ID retired for (inst, group, unit) labels, Disconnected-indicator overlay (yellow blink), MQTT log topic, device ID and timestamp prefix, MQTT plumbing for installations (512-byte payloads, multiple subscriptions, persistent session)

### Community 25 - "Message log files"
Cohesion: 0.18
Nodes (3): log_message(), _resolve_log_dir(), update_app.sh script

### Community 26 - "Log history and live tail"
Cohesion: 0.29
Nodes (5): get_recent_logs(), register_ws_queue(), unregister_ws_queue(), get_logs(), logs_ws()

### Community 27 - "Installation model (groups, hello)"
Cohesion: 0.20
Nodes (10): Boot registration: retained hello and Last Will online, Group: one master with modem and up to 24 slaves, hwid (eFuse MAC) for replacement and duplicate detection, Installation: units that all show the same thing, Lost slaves listen on the backbone channel, Master location checks from the NEO-6M, Master unit (A7670 + RFM95), Slave boot and finding its master (+2 more)

### Community 28 - "PDF tool (md2pdf)"
Cohesion: 0.31
Nodes (4): Regenerating a PDF with md2pdf.py, find_chrome(), main(), render()

### Community 29 - "SMS channel and notifications"
Cohesion: 0.22
Nodes (5): manager.py: the only order numbering source, Boot SMS (run_boot_sequence), SMS connection notifications (boot, connected, lost, giving up), SMS orders: forwarded to cmd/in, or numbered locally, SMS backup channel and cmd/in forwarding

### Community 30 - "Status LED driver"
Cohesion: 0.36
Nodes (6): apply_output(), led_indicator_handle_cmd(), led_indicator_init(), on_gate_timer(), set_state(), update_gate_delay()

### Community 33 - "Changes since 2.0.0"
Cohesion: 0.25
Nodes (6): Changes since 2.0.0 (boot scene, radio and modem fixes, NEO-6M, AHT10 on masters, +20 dBm), aht10_sense (masters only), gps component (NEO-6M NMEA), sx127x SX1276 register driver, PA_BOOST output and +20 dBm mode (PaDac 0x87, OCP 240 mA), Frequent problems

### Community 34 - "Display modes and determinism"
Cohesion: 0.32
Nodes (4): CLR single-level undo, Fill mode (FIL), Ping-pong mode (PPG/PPC/PPK), Unplug and replug a slave: must come back in phase

### Community 35 - "LoRa protocol: beacons and roll call"
Cohesion: 0.25
Nodes (8): lora_link protocol (beacons, scenes, roll call, status relay), Group beacon (clock, epoch, scene), Per-unit JSON status, retained (replaces regex-parsed STA text), Master to slaves LoRa OTA: broadcast then repair, Status roll call, Maintenance commands (STA, ROL, NET0/NET1), Quick test checklist, Unit status JSON

### Community 36 - "cellular public API"
Cohesion: 0.25
Nodes (6): cellular_init(), cellular_set_sms_cmd_handler(), cellular_config_t, cellular_event_id_t, cellular_mqtt_data_t, cellular_sms_cmd_handler_t

### Community 37 - "Backend rollout plan (OTA, VPS)"
Cohesion: 0.33
Nodes (4): Canary group rollout, daytime-only reboots, Installation manager (numbers and publishes orders), Numbered orders {v, at, cmds}, Display orders on <p>/<inst>/cmd

### Community 38 - "LED variants and render timing"
Cohesion: 0.29
Nodes (6): Render ticks aligned to the clock (esp_timer), frame_partition flash frame storage, rgb_strip RMT driver, Fixed-size 300-byte BRG frames in a flash partition, LED variants: 3x100 or 3x300 LEDs, Render tick (100 ms)

### Community 39 - "Status LED and enable gate"
Cohesion: 0.38
Nodes (5): led_indicator status LED, luminaria_input enable gate, Full command reference (MQTT and SMS), OUT status LED toggle, OVR override and luminaria enable gate

### Community 40 - "Command grammar and loop"
Cohesion: 0.33
Nodes (4): Background loop (AUT), frame_mngr command table, frame_mngr component (what the LEDs show), Display commands (FRM, BRI, BLK, ROT, INV, AUT, CLR, PPG, PPC, PPK, SCR, SCL, FIL, OUT, OVR)

### Community 42 - "Unit identity and id check"
Cohesion: 0.40
Nodes (6): identity component and serial shell, DIO0 interrupt on GPIO32 with CAD boot test and polling fallback, id set/show/check/erase serial shell (first 60 s only), Unit identity (inst, group, unit, role, leds) and case sticker, id check result lines (identity, radio, dio0, frames, modem, gps), Serial shell commands (id show/set/check/erase)

### Community 43 - "Partition table and frames OTA"
Cohesion: 0.33
Nodes (6): Frames image header (magic, version, count, CRC32) and A/B slots, Frames over the air, switched together at 'at', Partition table (identity, OTA A/B, frames A/B, coredump), Unprovisioned board runs standalone on frame 3, Flashing a unit: firmware, identity and frames image, Release flash layout and offsets

### Community 44 - "Kiosk deployment and known gaps"
Cohesion: 0.50
Nodes (5): Known gaps: LTE failover, kiosk lockdown, screen button, minimize button, LoRa, Device runs Wayland with labwc, not X11, Deploying the app to the Raspberry Pi, LTE failover with the SIMCOM A7600, Screen on/off button (GPIO17)

### Community 46 - "LTE failover: USB/QMI"
Cohesion: 0.40
Nodes (3): USB/QMI path with NetworkManager and ModemManager route metrics, setup_lte_failover.sh script, switch_a7600_qmi.sh script

### Community 48 - "Scene replication"
Cohesion: 0.40
Nodes (3): Scene (replicated display state), Scene convergence over the backbone, Retained scene topic and 113-byte lora_scene_t layout

### Community 49 - "Packet security and secrets"
Cohesion: 0.40
Nodes (4): Identity written at flash time by the flashing station, identity NVS partition, HMAC MIC and (src, boot_ctr, seq) replay protection, LoRa packet format (ver, type, inst, src, dst, seq, MIC)

### Community 51 - "Board and pin map"
Cohesion: 0.50
Nodes (4): ESP32-WROOM-32D dev kit on the carrier PCB, Pin map (ESP32-WROOM-32D dev kit), RFM95 SPI pinout and fixed board pins, Control board (ESP32 NodeMCU, A7670, RFM95W, NEO-6M, AHT10, AP1117, PC817)

## Knowledge Gaps
- **53 isolated node(s):** `Boot SMS (run_boot_sequence)`, `Strip-color rotate mode (SCR/SCL)`, `Fixed-size 300-byte BRG frames in a flash partition`, `Kconfig configuration reference`, `Broker access rules (no anonymous, manager-only order topic)` (+48 more)
  These have ≤1 connection - possible missing edges or undocumented components. (Counts symbols only; 297 node(s) total have ≤1 connection when file, concept and rationale nodes are included.)
- **29 thin communities (<3 nodes) omitted from report** — run `graphify query` to explore isolated nodes.

## Suggested Questions
_Questions this graph is uniquely positioned to answer:_

- **Why does `RFM95 SPI pinout and fixed board pins` connect `Board and pin map` to `LoRa link and unit wiring`, `Radio bring-up risks (GPIO12, ENACOM)`?**
  _High betweenness centrality (0.026) - this node is a cross-community bridge._
- **Are the 17 inferred relationships involving `app_main()` (e.g. with `frame_mngr_init()` and `frame_mngr_set_clock()`) actually correct?**
  _`app_main()` has 17 INFERRED edges - model-reasoned connections that need verification._
- **What connects `Boot SMS (run_boot_sequence)`, `Strip-color rotate mode (SCR/SCL)`, `Fixed-size 300-byte BRG frames in a flash partition` to the rest of the system?**
  _53 weakly-connected nodes found - possible documentation gaps or missing edges._
- **Should `LoRa link and unit wiring` be split into smaller, more focused modules?**
  _Cohesion score 0.06329113924050633 - nodes in this community are weakly interconnected._
- **Why does `SMS backup channel` connect `SMS channel and notifications` to `Command grammar and loop`, `Data-connection control and broker risk`, `Cellular events and indicator overlay`?**
  _High betweenness centrality (0.024) - this node is a cross-community bridge._
- **Are the 15 inferred relationships involving `unit_status_build()` (e.g. with `publish_own_status()` and `aht10_sense_read()`) actually correct?**
  _`unit_status_build()` has 15 INFERRED edges - model-reasoned connections that need verification._
- **Should `Kiosk UI frontend` be split into smaller, more focused modules?**
  _Cohesion score 0.05370843989769821 - nodes in this community are weakly interconnected._