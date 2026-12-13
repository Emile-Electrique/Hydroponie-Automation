# LocalT continuity report 1.2: after the hydroponics node, revision 2.1

**Prepared:** 2026-09-14
**Read with:** `Reference/LocalT_ESP32_Node_Architecture.md` (report 1.0, 2026-09-12). Report 1.0
remains the architecture and interoperability baseline. Report 1.1 (2026-09-13) described the first
implementation of the hydroponics node, which had a durable telemetry journal with application ACKs.
This report replaces it: revision 2.1 removed that archival machinery at the operator's request,
made PC logging live-only, and added a latched manual mode and a persistent bottle inventory. It
records what the node established in code, what changed and why, and what is still open. No
credentials are included.

## 1. Evidence boundary

| Implemented | Verified | Not verified |
| --- | --- | --- |
| Firmware for the standard-ESP32 hydroponics board and a simulation build; offline French web UI with browser-session graphs; eight-output arbiter with manual ownership; persistent bottle inventory; live-only MQTT with a collector readiness heartbeat; schemas, registry and serializer-generated fixtures; PC handoff (parser, SQL guidance, live harness) | Builds of both environments without warnings; 123 host test cases (controller, outputs, inventory, records, live profile, services); 48 Python tests (parser, schemas, storage logic with SQLite); 9 browser-module tests; a browser walkthrough against a local mock of the node API; object sizes measured in the target ELF | Anything on hardware beyond a first boot check (GPIO polarity and reset, ADC and calibration, pump delivery, output-off latency, OTA and rollback, heap and stacks under load, NVS wear); any PC collector, broker or database run; long-duration behaviour |

The firmware was installed on the real hydroponics board on 2026-09-14 (operator's request, pump power
disconnected, full flash backup first); only read-only checks followed, including a first runtime heap
and stack reading (`docs/validation.md` §15). Measured numbers are in `docs/validation.md`; the wire
contract is in `docs/localt_hydroponics_profile.md`; how earlier review findings were handled is in
`docs/review_resolution.md`.

## 2. Platform facts for a standard ESP32 (4 MB flash, no PSRAM)

| Item | Finding |
| --- | --- |
| Toolchain that worked | PlatformIO espressif32 6.11.0, Arduino-ESP32 2.0.17 (ESP-IDF 4.4.7), xtensa GCC 8.4.0, firmware in gnu++17 |
| Libraries | 256dpi/MQTT 2.5.3 (QoS 0 publish, will, advanced callback), AsyncTCP 3.5.0 + ESPAsyncWebServer 3.12.0 (esp32async forks), ArduinoJson 7.4.3, uPlot 1.6.32 bundled |
| Host tests | platformio/windows_x86 1.2.0 (MinGW GCC 5.1): the portable core must stay C++11 |
| Partitions (`hydro_4mb_v1`, unchanged) | two 1.5 MiB app slots; `cfg` NVS 32 KiB (configuration, secrets); `ctrl` NVS 64 KiB (dose ledger, batch, output-mode state, bottles); `journal` 864 KiB **reserved, unused**; `nvs` and `otadata` at the Arduino default offsets |
| Application image | 1,193,648 B with web assets compressed into it: 24.1 % of a slot free (20.6 % before revision 2.1) |
| Static RAM | 78,808 B of 327,680 B (87,576 B before revision 2.1) |
| Heap | Boot-time application allocations computed from measured object sizes: ≈66 KiB with PC logging off, ≈94 KiB with it on (≈151 KiB before), before Wi-Fi, lwIP and web connections. First reading on the board: ≈84 KiB free with PC logging off, but a minimum of 25.6 KiB after a few HTTP requests, still to investigate. |
| Flash writes | No telemetry is written to flash. The `ctrl` NVS partition is written on control transitions only: dose intent and outcome, batch transitions, inventory edits, manual-run start and stop, and at most once per 60 s per pump latched ON |

## 3. Reusable building blocks

| Block | Files | Reuse notes |
| --- | --- | --- |
| Output arbiter | `lib/hydro_core/src/hc_outputs.*`, `src/actuator_service.*`, `src/hardware_profile.*` | Eight channels with an owner (automatic, maintenance), an output generation that invalidates stale commands, finite doses with tokens so an old deadline cannot switch off a newer command, OFF-first pin synchronization, outputs forced OFF in a static constructor. Every pump run is bounded by a deadline the node itself enforces. Host-tested. |
| Persistent container inventory | `hc_inventory.*` inside the ledger codec | Unknown is not zero, refill is not full, revision-checked edits refused while the pump runs, consumption from commanded ON time × calibrated rate applied atomically with the action outcome, run markers that become explicit uncertainty after a reset, readiness policy for automatic actions |
| Live-only MQTT profile | `hc_live.*`, `src/mqtt_service.*` | Lazy start only when logging is enabled; clean session; QoS 0 records; single-slot sample mailbox with a freshness bound; pending state cleared on every connection change; collector heartbeat parser and tracker separating broker connection from collector readiness; retained `/meta` with boot facts and the delivery contract |
| Record identity and time | `src/node_identity.*`, `src/time_service.*`, `hc_records.*` | `lt-<mac>`/`sim-<mac>`, 128-bit boot id, one sequence for samples and events, nullable UTC; fixed-point JSON written with integer arithmetic |
| Configuration and control storage | `src/config_store.*`, `src/ledger_store.*`, `hc_config*`, `hc_ledger*` | Separate NVS partitions for configuration and control state; framed, CRC-checked, versioned encodings that read the previous format once and migrate valid values; explicit initialization instead of silent defaults |
| Snapshot hub and local web service | `src/shared_state.*`, `src/web_service.*`, `src/web_json.*`, `src/auth_service.*`, `hc_requests.*`, `web/` | One shared render buffer for HTTP and WebSocket under a mutex; gzip assets in the image; PBKDF2 password, bounded sessions, CSRF header, login lockout; idempotent `request_id` cache; `target_boot_id` and output generation on commands; unauthenticated stops |
| Browser-session history | `web/session_history.js`, `tools/web_tests/` | Pure module: at most the last hour in bounded typed-array rings, time-based eviction that runs even while disconnected, explicit gaps on reconnection, on a new boot and on an acquisition outage, per-channel freshness, markers from recent events; no browser storage and **no export**; tested with Node |
| Browser interaction harness | `tools/web_tests/browser_checks.js` | Drives the real DOM, real key events and real requests against the mock node: shortcuts, dialogs, drafts and conflicts, freshness gating, flow trials, chart, layout. Lives outside `web/`, so it is never embedded in firmware |
| Maintenance | `src/maintenance_service.*` | Serial console, operator-enabled WPA2 AP, OTA barrier (all outputs OFF, state committed, publication stopped), deferred rollback confirmation, task stack and heap report |
| Contract tooling | `tools/gen_fixtures/`, `tools/gen_schemas.py`, `pc_integration/` | Fixtures written by the real serializers (records, status documents, heartbeats); registry and JSON Schemas parsed from firmware name tables and literals; a registry-driven Python parser with tests |

## 4. Contract decisions to keep

1. Each sensor family gets an explicit `payload_schema` (`localt.hydroponics.v1` here); the envelope
   stays `schema_version: 1`, and AS7341 records are untouched.
2. **Delivery is a per-profile property, declared on the wire** (`delivery_mode: "live_only"` in
   `/availability`, `/meta` and `/health`). A live-only profile publishes at QoS 0, keeps no backlog,
   never replays and needs no ACK; other profiles may keep durable delivery.
3. Collector readiness is a separate, diagnostic heartbeat (`localt/v1/collector/status`, stale after
   15 s). A broker connection is never presented as "data saved", and readiness never gates control.
4. Every record carries `firmware_version`, `build_id`, `simulated` and `config_revision`; samples
   also carry object revisions and calibration ids.
5. Unsigned 64-bit counters and microsecond monotonic times are decimal strings; measurements are
   fixed-point JSON numbers; `null` means unavailable, never zero — including bottle quantities.
6. Events share the record sequence; an event's body object is keyed by its `kind`. Controller
   events carry `batch_id` and a `control` context; system events do not.
7. Present state is not history: a sample after a reconnection carries the current bottle, batch and
   output-ownership state; the facts of the current boot are in the retained `/meta`.
8. Every output is an instance, including an unused one (`spare-mosfet-0`, `connected: false`);
   commanded outputs carry `feedback: null` when no feedback exists; dose events separate requested
   volume, commanded runtime, measured ON time and estimated delivery.
9. Size limits are part of the contract (samples 7,168 bytes, events 3,072, collector heartbeat 512)
   and `/meta` advertises `max_record_bytes`, `node_history: false` and `remote_commands: false`.

## 5. Lessons and pitfalls

* **Match the delivery guarantee to what the operator needs.** A durable journal with exact ACKs was
  correct engineering but not what this installation wanted: it cost flash wear, ≈60 KiB of heap, two
  tasks, and a PC-side contract that blocked archival until the collector acknowledged. Ask whether
  gaps are acceptable before building replay.
* **Static RAM on the ESP32 runs out before flash, and the heap is not fully available during static
  initialization.** Allocating large objects in a global initializer aborted the boot on a test board;
  allocate them in each service's `begin()` and measure object sizes in the target ELF.
* **Ownership beats timeouts for manual control.** Latched outputs with an explicit owner, a generation
  number and absolute-state commands avoided both stale ON commands and surprise automatic timeouts.
* **Account for consumables where the actuation is decided**, atomically with the action outcome, and
  make interruptions visible as uncertainty rather than guessing elapsed time across a power loss.
* **ADC range versus the transmitter.** 20 mA across 150 Ω is 3000 mV, above the recommended range of
  the 11 dB attenuation; readings near the top need a warning or a different shunt.
* **Strapping pins.** GPIO2 and GPIO15 drive pumps on this board; outputs are forced OFF as early as a
  static constructor, but the reset-time level still needs hardware verification.
* **Never format automatically.** Unreadable control storage stops at an explicit, confirmed
  maintenance action; configuration falls back to RAM defaults and dosing stays inhibited.
* **Rollback hook.** Arduino-ESP32 calls a weak C function `verifyRollbackLater()`; overriding it from
  C++ requires `extern "C"`.
* **Keep the portable core C++11 and pure**, so controller, outputs, inventory and records run as host
  tests with injected time and storage failures. Remove tests of retired behaviour instead of keeping
  dead subsystems for their test counts.
* **Generate contract artifacts from the firmware** and delete generated copies that are no longer
  produced.

## 6. Open items

| Item | Needed |
| --- | --- |
| Hardware commissioning (operator-supervised) | Preserve the connected system's stored configuration and inventory; output polarity and reset levels for all eight outputs; ADC readings and calibrations; minimum reliable pump pulse and delivery rates; worst-case output-off latency; runtime heap minimum and task stack margins over 24 h; controlled reboots during a manual run and a dose; OTA success, failure and rollback |
| PC adapter | `localt.hydroponics.v1` in the real collector, database, API, charts and exports, plus the readiness heartbeat (`pc_integration/COLLECTOR_CHECKLIST.md`) |
| Remote commands | Still a proposed extension (report 1.0 §11); nothing subscribes to `/commands` |

## 7. For the next node

1. Fill report 1.0 §16 for the new hardware; mark unknowns as unknown.
2. Decide the delivery profile first (durable or live-only) with the operator, and declare it on the
   wire.
3. Reuse §3 blocks where possible: output arbiter, identity and time, live MQTT client and readiness
   tracker, configuration and control storage, snapshot hub, web authentication and request cache,
   maintenance console and OTA barrier, contract tooling.
4. Replace the hardware profile, acquisition service, controller, record profile serializer and UI
   views; define the new `payload_schema`, its size limits and fixtures before writing the PC adapter.
5. Budget RAM first (static and heap, measured in the target ELF), then flash (two OTA slots, control
   storage), then NVS write rates.
6. Keep verification at separate levels and report them separately: host logic, build and size, mock
   browser, PC, hardware.

## 8. The hydroponics node in the report 1.0 §16 template

| Information | Value |
| --- | --- |
| Board, flash, PSRAM | Standard ESP32 development board (`esp32dev`), 4 MB flash per board manifest (to confirm with `esptool flash_id`), no PSRAM assumed |
| Sensors | pH transmitter 4–20 mA via 150 Ω shunt (GPIO34, 11 dB); optional EC analog interface (GPIO32, 0 dB); no temperature sensor |
| Actuators | 4 MOSFET peristaltic pumps (GPIO4, 2, 15, 16, active high); circulation relay GPIO25; lights GPIO26, GPIO27; unused MOSFET output GPIO17 (no load) |
| Measurements sent | `ph` (pH), `ec_ms_cm` (mS/cm on the selected basis, with the uncompensated value), raw counts, mV, loop current, quality and age per channel; controller, output and bottle state |
| Rates | acquisition ≈1 s; PC publication 5 s (live only); control decisions 30 s; local UI 2 s; health 30 s |
| Control | local autonomous only: monitor, pH+EC automatic, pH-only automatic, pH-only with scheduled nutrients; latched manual mode for all eight outputs |
| Output limits | every pump run: 300 s hardware ceiling, per-pump reliable pulse range, per-action, hourly, daily and per-session budgets, bottle readiness policy. Lights and circulation are operator selections, not timed outputs |
| Network-loss, sensor-fault, OTA behaviour | control continues without network and without PC; invalid or stale required input stops and holds; OTA commands all outputs OFF first and needs review after an interrupted dose |
| Storage | configuration and control state (including bottles) in NVS; no measurement history on the node; browser-session graphs only |
| Project paths | this repository; validated predecessor in `Reference/legacy_validated_firmware/` (redacted source) |
| Schemas and examples | `docs/schemas/`, `pc_integration/` |
| Endpoints commissioned | not recorded here (local configuration only) |
