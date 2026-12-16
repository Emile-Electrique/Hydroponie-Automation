# Hardware baseline — source-confirmed facts, the GPIO17 clarification and open questions

This document records what the **previously validated firmware** establishes about the hydroponics
hardware, the operator's later clarification of GPIO17, how the new firmware preserves both, and which
physical facts are still unverified. It was written from source inspection and the operator's
statements. The real hydroponics system is attached to the development PC through a CH340 USB-serial
adapter (COM4). On 2026-09-14, at the operator's request and with pump power disconnected, it was
backed up and flashed with revision 2.1; only read-only checks followed, so **no output, sensor or
pump behaviour has been verified on the hardware yet** (`docs/validation.md` §15).

**Revision 7 (2026-10-29)** replaces the analog pH/EC inputs with the PHEC five-in-one instrument on
RS-485 / Modbus RTU (§4). On 2026-10-30 it was installed fresh on the board now on COM4 (MAC
a1:b2:c3:d4:e5:02, which held stock ESP-AT firmware, not revision 2.1) and boots cleanly; only its
console was read. Nothing in §4 has been verified on the real wiring, and no output has been switched.

## 1. Evidence used

| Evidence | Location | Notes |
| --- | --- | --- |
| Validated `main.cpp` (as found on 2026-09-12) | `Reference/legacy_validated_firmware/main_validated_redacted.cpp` | Byte-for-byte copy except the Wi-Fi SSID, Wi-Fi password and OTA password constants, replaced by `REDACTED`. Reference only; not compiled. |
| Binary backup of the image built from it | `Reference/legacy_validated_firmware/firmware_built_2026-06-13.bin` (876 016 bytes), `bootloader.bin`, `partitions.bin` | **The binaries still embed the old credentials. Do not share or publish them.** They exist only for USB recovery of the previous behaviour. |
| Operator clarification, revision 2.1 (2026-09-13) | `Reference/claude_hydroponics_localt_prompt.md`, `Reference/claude_resume_feedback.md` | GPIO17 is an unused MOSFET gate output with no load; the four bottle roles belong to P1–P4; the real system is connected |
| PlatformIO installation on the build PC | `%USERPROFILE%\.platformio` | Versions below were read from installed packages, not assumed. |

The first prompt's wiring table was used only as a cross-check list. Every row below was confirmed
(or refuted) against the validated source or the operator's clarification.

## 2. Toolchain actually used

| Item | Value |
| --- | --- |
| PlatformIO platform | `espressif32@6.11.0` (the validated firmware used an unpinned `espressif32`, which resolved to this version here) |
| Framework | Arduino, arduino-esp32 core **2.0.17** (ESP-IDF **4.4.7**) |
| Compiler | xtensa-esp32-elf GCC 8.4.0; firmware built as `gnu++17` |
| Board | `esp32dev`; 4 MB flash **per the board manifest** — confirm on the real module (`esptool.py flash_id`) |
| PSRAM | not assumed |

## 3. Outputs

| Function | Instance | GPIO | Active level | Source | Notes |
| --- | --- | --- | --- | --- | --- |
| Dosing pump P1 | `pump-1` | 4 | HIGH = ON | `DOSING_PUMP_PINS[0]` | Internal pull-down at reset |
| Dosing pump P2 | `pump-2` | 2 | HIGH = ON | `DOSING_PUMP_PINS[1]` | **Strapping pin** (must not be driven high to enter the serial bootloader); internal pull-down at reset |
| Dosing pump P3 | `pump-3` | 15 | HIGH = ON | `DOSING_PUMP_PINS[2]` | **Strapping pin (MTDO) with an internal pull-up during reset** — see §3.1 |
| Dosing pump P4 | `pump-4` | 16 | HIGH = ON | `DOSING_PUMP_PINS[3]` | Free on WROOM modules; used for PSRAM on WROVER modules |
| Circulation pump relay | `circulation-0` | 25 | HIGH = ON | `CIRCULATION_PUMP_PIN` | |
| Light relay 1 | `light-1` | 26 | HIGH = ON | `LIGHT_RELAY_1_PIN` | Board terminal R2. **Per machine** (§3.3): wired on hydro-node, nothing on hydro-node2 |
| Light relay 2 | `light-2` | 27 | HIGH = ON | `LIGHT_RELAY_2_PIN` | Board terminal R3. **Per machine** (§3.3): wired on hydro-node, nothing on hydro-node2 |
| Unused MOSFET gate output | `spare-mosfet-0` | 17 | HIGH = ON (logical) | Operator clarification, revision 2.1 (not in the validated source) | **No load connected.** Label « Sortie MOSFET libre — GPIO17 (non connectée) ». See §4.2 |

`OUTPUT_ACTIVE_HIGH = true` in source: HIGH turns a relay/driver ON. The new firmware keeps this in
`src/hardware_profile.h` (`hw::kOutputActiveHigh`) and lists the eight pins in channel order in
`hw::kOutputPins` = {4, 2, 15, 16, 25, 26, 27, 17}.

**Pump-to-bottle mapping is not in the source.** P1 = A, P2 = B, P3 = pH up, P4 = pH down is *not*
assumed: every pump starts with the role `unassigned`, and roles are explicit, unique, persisted
configuration (Paramètres → Installation). Each of the four bottle slots is assigned to a pump
explicitly (Nutriments); nothing is guessed, and GPIO17 can never be assigned a bottle.

### 3.1 Startup behaviour of the outputs

| Window | What controls the pins | Behaviour |
| --- | --- | --- |
| Power-on → ROM and second-stage bootloader (~0.3–0.5 s, not measured) | ESP32 reset state | Pins are inputs with their reset pulls. **GPIO15 has an internal pull-up at reset**: a MOSFET gate on P3 may see a weak high until the application drives it. Whether the pump can actually start in that window depends on the gate driver circuit and was **not measured**. |
| C++ static initialization of the application | `hw::forceAllOutputsOff()` via a static constructor (`init_priority(101)`) | All eight outputs: GPIO function selected, inactive level latched, output driver enabled. This is the earliest point the application can act. |
| `setup()` | `hw::forceAllOutputsOff()` again, then the output arbiter | All eight outputs OFF. Nothing that was ON before a reset is restored: the stored light schedules are evaluated again only once local time is reliable, and no missed transition is replayed. |

The validated firmware set the outputs OFF only inside `setup()`, after a 1 s `delay()` and
`Serial.begin()`; the new firmware does it earlier. Neither can act before the bootloader. **Verify
with a scope or indicator load on P3 (GPIO15) across power-on and reset.** If a pulse is observed, a
hardware pull-down on that gate is the fix — the firmware must not silently move the pump to another
GPIO.

In the **simulation build** (`esp32dev_sim`) all outputs are held at the inactive level and
`hw::writeOutput()` refuses to drive any output ON.

### 3.2 Who writes the outputs

Every output write goes through one output arbiter (`lib/hydro_core/src/hc_outputs.*`, host-tested),
used by the control task under a critical section; pins are synchronized OFF-first. The owner is
`automatic` (controller and schedules), `manual` (the operator's eight latched toggles) or
`maintenance` (OTA, reboot: everything OFF). « ARRÊT DOSAGE » commands P1–P4 OFF; « TOUT ARRÊTER »
commands all eight OFF and suspends the circulation and light schedules until they are resumed
explicitly. Details: `docs/hydroponics_control.md` §5 and §7.

### 3.3 R2 / R3 differ per machine (configuration format 11, 2026-12-16)

Operator statement, 2026-12-16: on **hydro-node** R2 and R3 drive the two light SSRs (120 V AC
loads); on **hydro-node2** nothing is wired to R2 or R3, and its VL53L0X uses the neighbouring
header terminals R4 (GPIO21, SDA), DC (GPIO22, SCL) and RST (GPIO19, XSHUT) (§9.5). R1 (GPIO25) is
the circulation pump SSR on both. R4 itself was never a relay output in this firmware: GPIO21 is
only the I²C SDA line.

Both machines run the same image. Each light carries a saved wiring flag
(`schedule.lightN.connected`, stored as `LightConfig::unwired`, configuration format 11; an older
bundle reads both lights as wired, the behaviour every machine had before). An unwired light:

* is held OFF: `lightRequiredState()` returns OFF whatever its schedule or a stored override says,
  so the arbiter never drives GPIO26/27 HIGH on that machine;
* cannot be forced: validation refuses an override on an unwired light, and declaring a light
  unwired releases a stored override with it (an override sent in the same request is refused, not
  dropped);
* is reported as not connected in `/api/config` `hardware.outputs`, `/api/status`
  `outputs.channels` and `lights[]` (`connected:false`, source `not_connected`), the MQTT `/meta`
  `actuator_instances`, and the console `outputs` (« no relay wired on this machine: held OFF »).

Its schedule times are kept, so declaring the relay wired again restores them. hydro-node2 has
both lights declared unwired since 2026-12-16 (verified across a reboot).

## 4. Measurement: the PHEC instrument on RS-485 (revision 7)

pH, EC, solution temperature, TDS and salinity come from **one** PHEC five-in-one instrument
(PHEC Five-in-One Sensor Product User Manual V1.1) over RS-485 / Modbus RTU. The ESP32 has no RS-485
driver: an **external UART-to-RS-485 transceiver with 3.3 V logic** sits between them, and firmware
cannot replace it.

| Signal | ESP32 side | Bus / instrument side | Status |
| --- | --- | --- | --- |
| UART TX | GPIO23 → converter TXD (read as its input, to DI) | — | **installed 2026-11-17** (operator's wiring), **verified by valid replies** from the instrument the same day (`docs/validation.md` §R7.14) |
| UART RX | GPIO18 ← converter RXD (read as its output, from RO) | — | installed and verified 2026-11-17 |
| Converter power | converter VCC ← ESP32 3V3; converter UART-side GND ↔ ESP32 GND | — | a 3.3–5 V module, so 3.3 V logic. With it on the 3V3 rail and the board on USB, the station Wi-Fi failed at full transmit power and works capped at 9.5 dBm (§4.1) |
| Direction | none: the installed module switches by itself (`auto_direction`) | — | `manual_de_re` (one verified free output → DE and active-low /RE, among GPIO 13, 14, 19, 21, 22, 33) stays available for another module; never an actuator pin, never GPIO17 |
| RS-485 A / B | — | converter A+ ↔ instrument A, converter B− ↔ instrument B | a differential pair, not two GPIOs |
| Instrument power | — | instrument VCC from its own **12 V** supply (rated 9–24 V DC, manual pp. 3, 13); instrument GND and the converter's bus-side GND on the shared system ground | never from a GPIO or the 3.3 V rail |
| Instrument analog outputs | — | left unconnected from this path | unused |

* **UART.** UART2 is remapped to GPIO18/GPIO23; its default GPIO16/17 mapping is never used (GPIO16
  is pump P4, GPIO17 the spare MOSFET). The USB console stays on UART0. RTS/CTS flow control is off.
  Defaults: address 1, 9600 baud, 8N1 (the instrument's documented defaults; confirm on the device).
* **Transceiver profile** (`sensor.transceiver`): `auto_direction` (a module that switches
  direction by itself — the default since 2026-11-17, the installed one), `manual_de_re` (DE and /RE
  driven from the direction pin and released after the last stop bit has left, `uart_wait_tx_done`,
  not when bytes enter a buffer), `unconfirmed` (**the bus is not operated**). Configuration format
  8 replaced, once, any stored wiring that was never confirmed or held the superseded TX 18 / RX 23
  proposal; a different wiring an operator had confirmed is kept and named on the page.
* **The installed converter** (photo `Reference/RS485_transiver_image.jpg`): a MAX485-class board
  whose direction follows its TXD input through an inverter, with a VCC/TXD/RXD/GND header, A+/B−/
  ground terminals, TX and RX indicator LEDs, resettable fuses and TVS diodes. Two resistors next to
  the bus terminals (R13, R14) are probably its bias or termination network: check them before
  adding any. On such boards TXD usually names the module's input, which is the reading behind
  TX = GPIO23; the opposite convention exists, so only a valid reply settles it (the page shows
  « vérifié par réponse »). The ESP32 drives TX at its ~10 mA setting, which is ample for the short
  link and bounds the current should two outputs ever face each other.
* **Supply and Wi-Fi (§4.1).** The node runs with its Wi-Fi transmit power capped at 9.5 dBm
  (`hw::kWifiMaxTxPowerQdBm`).
* **Twisted pair** for A/B, short stubs.
* **Termination:** 120 Ω across A/B at the two physical **ends** of the bus only. Many transceiver
  modules already fit one, and the instrument may as well: check both before adding a resistor; never
  more than two on the bus.
* **Bias (fail-safe):** one deliberate arrangement (pull-up on A, pull-down on B, usually on the
  master's module). Check what the module already fits before adding any; do not stack several.
* **Ground / reference:** with a **non-isolated** transceiver, the instrument supply's 0 V and the
  transceiver's GND must share a reference conductor, or the common-mode range is exceeded. With an
  **isolated** transceiver, the bus-side reference goes to the instrument's 0 V only — never bridge
  the isolation barrier to the ESP32 ground.
* **A/B naming differs between vendors** (some print A as D+, others as D−). Follow each module's
  pin description, not "A = TX". A reversed pair gives no valid replies (timeouts or CRC errors) and
  does not damage standard transceivers.
* **One master only:** no USB/PC Modbus adapter on the bus while the node polls.
* GPIO34 and GPIO32 (the retired analog inputs) are no longer configured or read. GPIO17 is unchanged:
  the spare MOSFET output, not part of any measurement. Never interrupt the instrument's power or
  ground as part of a measurement.

Poll: one FC03 read of 0x0000–0x0004 every 1 s (5 registers, 15-byte reply, 300 ms response
timeout), 3.5-character silence between frames (≈ 3.65 ms at 9600 baud; 1.75 ms above 19200).
Register map, decoding, quality and the fault policy: `docs/hydroponics_control.md` §3. The
**electrode constant** (K = 0.1, 1 or 10) has no identifying register: the operator confirms it
from the label; until then EC, TDS and salinity show as requiring configuration and EC dosing is
blocked. K = 1 ends at 2.000 mS/cm. Calibration (instrument commands): pH buffers 4.00 → 6.86 → 9.18
(register 0x006A), EC with 1408 µS/cm for K = 1 (register 0x007F, `0x007F = 1`).

### 4.1 The 3.3 V rail and Wi-Fi transmit power (found 2026-11-17)

On the COM4 board, powered from a PC's USB port, with the converter on the ESP32's 3V3, the station
behaved like this at full transmit power (18–20 dBm):
- it kept its association and kept receiving beacons;
- its data path died 12–118 s after every connection: no ARP reply, and no reply to its own pings
  either.

Capped at 9.5 dBm, a fresh connection passed 90 of 90 probes over three minutes. Raising the power on
the same connection brought the failure back (`docs/validation.md` §R7.14). The likely cause is the
3.3 V rail sagging under transmit bursts of about 250 mA. The firmware cap is a mitigation; the fixes
are electrical:
- a stiffer 5 V supply than a PC port and a long cable;
- bulk capacitance (for example 470–1000 µF) between 3V3 and GND near the module;
- keeping the converter's own draw small.

Do **not** power the converter from 5 V: its RXD output would then drive GPIO18 at 5 V. The cap costs
range. The node reads −42 to −63 dBm from the router here, a comfortable margin, but a farther
router may need it raised on site with `wifi-txpower`. That is possible once the supply is fixed.

## 4A. Retired: the analog inputs (revisions 1 to 6)

Kept for the record and for reading analog-era records (`localt_hydroponics_profile.md`); revision 7
no longer configures or reads these pins.

| Channel | GPIO | ADC | Attenuation | Resolution | Source |
| --- | --- | --- | --- | --- | --- |
| pH (4–20 mA transmitter over a 150 Ω shunt) | 34 (input-only) | ADC1 | `ADC_11db` | 12-bit | `PH_SENSOR_PIN`, `analogSetPinAttenuation(..., ADC_11db)` |
| EC (analog interface) | 32 | ADC1 | `ADC_0db` | 12-bit | `EC_SENSOR_PIN`, `analogSetPinAttenuation(..., ADC_0db)` |

Acquisition sequence (as revisions 1–6 implemented it in `src/sensor_service.cpp`, now removed):

1. pH first, then EC, in the same cycle.
2. For each channel: 64 iterations of `analogRead()` then `analogReadMilliVolts()` then
   `delayMicroseconds(200)`.
3. Both series sorted; 8 samples discarded at each end; trimmed means of the 48 kept raw counts and of
   the 48 kept calibrated millivolts.

Changes around (not inside) that sequence:

* The legacy firmware acquired inside HTTP handlers and printed a 1 Hz direct ADC debug line. Now a
  dedicated sensor task acquires on its own period (default 1 s) and every reader uses the published
  snapshot; a web request never triggers a conversion.
* Each channel's acquisition midpoint is recorded separately (pH and EC are not simultaneous).
* Kept samples at 4095 / 0 counts are counted to detect clipping.
* Millivolts come from `analogReadMilliVolts()` (the core's ADC calibration), never from
  `raw × 3.3 / 4095`. The calibration scheme in use (eFuse two-point, eFuse Vref or default Vref) is
  reported per record.

### 4A.1 Electrical ranges (analog inputs, no longer applicable)

* **pH shunt:** `I_mA = V_mV / R_Ω`. With 150 Ω, 4 mA → 600 mV and 20 mA → 3000 mV. The ESP-IDF 4.4
  documentation gives **150–2450 mV** as the recommended range at 11 dB. Above ≈ 16.3 mA (2450 mV)
  readings are in the non-linear region, and near 20 mA they approach the top of the ADC range. The
  firmware flags `above_recommended_adc_range` and treats clipping as invalid; it does not change the
  shunt or the attenuation. **Measure the real transmitter current span and the ADC response near
  20 mA during commissioning.**
* **EC at 0 dB:** recommended range **100–950 mV**. The default measurable window in configuration is
  100–950 mV (`calibration.ec.measurable_min_mv/max_mv`); readings outside it are
  `outside_measurable_range`, never believable extremes. The legacy comment says the EC signal "is
  currently very small"; the attenuation is intentionally not changed.

### 4.2 GPIO17: an unused MOSFET output (resolved in revision 2.1, unchanged)

The first cross-check list described a low-side EC ground switch on GPIO17. **No GPIO17 code,
constant or comment exists in the validated source**, and the operator has since confirmed that
GPIO17 drives the gate of an **unused MOSFET with no load connected**. The firmware therefore:

* declares it with the same output abstraction as P1–P4 (logical HIGH = ON, initialized LOW/OFF) as
  `spare-mosfet-0`, labelled « Sortie MOSFET libre — GPIO17 (non connectée) »;
* includes it in boot initialization, output-owner changes, « TOUT ARRÊTER », the OTA and reboot
  barriers, the local status and every sample (`actuators.spare-mosfet-0`, `connected: false`);
* lets the operator switch it **only in Manual mode**;
* makes **no** EC acquisition, enable, settling, calibration or readiness step depend on it (the
  channel quality once reserved for EC switching is never emitted);
* never treats it as a fifth nutrient channel: it has no bottle, no role and no consumption.

### 4A.2 Conversions (analog inputs, revisions 1–6)

The validated source contains **no pH or EC transfer function**. Nothing was invented:

* pH is produced only from an explicit calibration: two buffer solutions against measured loop
  current, or an operator-entered transmitter span at 4 and 20 mA. No 0–14 pH mapping is assumed.
* EC is produced only from an explicit calibration of the measured millivolts (two points, or one
  point through the origin), with a selected basis (uncompensated, or compensated at an explicitly
  entered assumed temperature). The selected basis is used consistently for control, display and
  records; the other value is reported beside it with its provenance.
* Uncalibrated channels report `uncalibrated` and cannot authorize dosing. Raw output testing in
  Manual mode needs no calibration.

## 5. Dosing and container constants of the validated firmware

| Legacy constant | Value | New treatment |
| --- | --- | --- |
| `MAX_TIMED_DOSE_SECONDS` | 300.0 s | `hc::kHardMaxPumpRunMs = 300000` for every **finite** action (automatic dose, test pulse, flow calibration), enforced by the endpoints and by the output arbiter. Manual-mode latches are deliberately not time-limited: they are operator-supervised and stop only on the operator's command, « TOUT ARRÊTER », leaving manual mode, OTA or reboot. |
| `DOSING_FLOW_RATE_LPS` | 0.04 L/s for all pumps, commented "Assumed flow rate for now" | **Not carried and never revived.** Delivery rates start unset and must be measured (Étalonnage → Débit d’une pompe). Without a rate, bottle consumption is reported as uncertain, not invented. |
| `INITIAL_CONTAINER_VOLUME_L` | 10 L | **Not carried and never revived.** Each bottle's capacity and remaining quantity start unknown until the operator enters them. |
| `ADC_SAMPLE_COUNT` / `ADC_TRIM_COUNT` | 64 / 8 | Preserved (`hw::kAdcSampleCount`, `hw::kAdcTrimCount`) |

## 6. Behaviour and interfaces of the validated firmware

| Legacy behaviour | New firmware |
| --- | --- |
| Wi-Fi SSID/password and OTA password hard-coded in source | Secrets in protected NVS. If none is provisioned, the station uses the credentials already stored by the ESP32 Wi-Fi driver (normally left there by the previous firmware) without reading them out. The old OTA password is **not** carried: OTA stays disabled until a new one (12+ characters) is provisioned. |
| Hostname `hydro-node` | Kept for this installation through the build flag `HYDRO_LEGACY_HOSTNAME` (env `esp32dev`), after an mDNS collision probe |
| Optional static IP (disabled) | Not carried; DHCP |
| NTP `pool.ntp.org`, `time.nist.gov` | Replaced by a configurable LAN time server; no public fallback |
| Time zone `EST5EDT,M3.2.0/2,M11.1.0/2` | Default time zone |
| Circulation/light modes `scheduled` / `always_on` / `always_off`, HH:MM schedules across midnight | Preserved; imported once from NVS namespace `hydroConfig` (keys `circ_mode`, `circ_on`, `circ_off`, `light1_*`, `light2_*`) without modifying it |
| Scheduled outputs forced OFF while local time is invalid | Preserved; a batch mixing lease can keep circulation ON (never over an `always_off` mode). Manual mode and « TOUT ARRÊTER » override schedules until an explicit resume. |
| `GET /`, `/api/status`, `/api/sensors`, `/api/schedule`, `/api/dosing` | `/` now serves the local interface; the four read routes remain with compatible key names from snapshots |
| `POST /api/schedule` (no authentication, `Access-Control-Allow-Origin: *`) | Kept, but authenticated, same-origin only, validated and routed through the configuration store |
| `POST /api/dosing/timed` (no authentication, clamped to 300 s) | Removed (`410 Gone`); finite actions use `POST /api/manual-dose` (authenticated, armed, bounded, budgeted, ledgered, bottle-accounted) |
| `POST /api/dosing/hold` (indefinite manual hold, no authentication) | Removed (`410 Gone`). Indefinite operation exists only as the authenticated **Manual mode**: explicit output ownership, eight latched toggles with absolute states checked against an output generation, « TOUT ARRÊTER », never restored after a reset |
| `POST /api/dosing/reset_elapsed`, `reset_all_elapsed` | Kept (authenticated): resets displayed ON-time counters only, never dose budgets or bottle quantities |
| Remaining bottle volume decremented from the assumed flow and 10 L containers | Persistent inventory of four bottle slots: a quantity is known only when entered, decremented by commanded ON time × the calibrated rate of the assigned pump, and marked uncertain when that cannot be computed. See `docs/hydroponics_control.md` §6 |

## 7. Partition layout

The validated image used the Arduino default 4 MB table (nvs 20 KiB, two 1.28 MiB app slots,
1.37 MiB SPIFFS, 64 KiB coredump). The new table `partitions/hydro_4mb.csv` keeps `nvs` and `otadata`
at the same offsets (so the legacy NVS namespace and the Wi-Fi driver's stored credentials survive a
USB installation) and adds dedicated `cfg` (configuration) and `ctrl` (dose ledger, batch progress,
output-mode state and bottle inventory) NVS partitions. The region labelled `journal` held a LittleFS
telemetry journal before revision 2.1; it is now **reserved and unused**: the firmware never mounts,
formats or writes it, and the entry stays so that the table and the `cfg`/`ctrl` offsets never change.
Final sizes and margins are in `docs/validation.md`.

## 9. Level sensors and the DS3231 clock (configuration format 9, 2026-11-20)

One device is installed: the VL53L0X of hydro-node2's solution tank, wired 2026-12-15 and verified
on 2026-12-16 (§9.5). Nothing else below has been measured on the real board, and the other pin
choices must be checked against the PCB before wiring (the validated source names only the pins of
§3 and §4; whether 13, 14, 33, 35, 36 and 39 are free on this board's traces is not documented
anywhere). The schematic puts GPIO19, 21 and 22 on header J8 (terminals RST, R4 and DC).

### 9.1 GPIO audit

| GPIO | Status on this board | Used by format 9 |
| --- | --- | --- |
| 2, 4, 15, 16 | dosing pumps P1–P4 | never |
| 25, 26, 27 | circulation, lights | never |
| 17 | unused MOSFET gate (§4.2) | never |
| 18, 23 | PHEC UART (RX, TX) | never |
| 32, 34 | retired analog inputs; old circuitry may still be attached | never |
| 0, 5, 12 (and 2, 15) | strapping pins | never (12 drives the flash voltage at reset) |
| 1, 3 | console UART | never |
| 6–11 | SPI flash | never |
| **21, 22** | free in firmware | **I²C bus: SDA 21, SCL 22** (DS3231 and VL53L0X). Refused if the PHEC direction pin is configured on either |
| **13, 14, 19, 33** | free in firmware, output-capable | XSHUT and TRIG; 33 also ECHO |
| **35, 36, 39** | input-only | ECHO. 36/39 carry ESP32 errata 3.11 (brief pull-down glitches while some RTC peripherals start) — prefer 35 and 33 |

The firmware validates every tank pin against this table, against the other tank and against the
PHEC direction pin (`hc_tank.cpp`, `tankOutputPinAllowed`, `tankInputPinAllowed`, `validateTankSet`).

### 9.2 Default map (two sensors plus the RTC)

| Device | Solution nutritive | Réserve d’eau | Shared |
| --- | --- | --- | --- |
| VL53L0X | XSHUT **GPIO19**, address **0x30** | XSHUT **GPIO33**, address **0x31** | SDA 21, SCL 22, 3.3 V |
| HC-SR04 | TRIG **GPIO13**, ECHO **GPIO35** | TRIG **GPIO14**, ECHO **GPIO33** | 5 V supply, ECHO divided |
| DS3231 | — | — | SDA 21, SCL 22, address **0x68** (module EEPROM, if any: 0x50–0x57) |

A tank uses one source at a time, so the reserve's XSHUT and ECHO can share GPIO33. Every
combination (manual / VL53L0X / HC-SR04 on either tank) validates without a pin conflict
(`test_tanks`, `test_new_tanks_start_manual_with_distinct_default_pins`).

### 9.3 Wiring notes

* **I²C pull-ups.** Most DS3231 and VL53L0X breakouts carry 4.7–10 kΩ pull-ups to their own VCC. Power
  them from **3.3 V** so the bus never sees 5 V, and with three boards on the bus check that the
  combined pull-up (parallel) stays above ~2 kΩ; remove extras if needed. The ESP32's internal
  pull-ups (~45 kΩ) are not enough on their own for wires of any length. 100 kHz is used.
* **Two VL53L0X.** Both answer 0x29 after power-up. Each needs its own XSHUT line: at start the firmware
  drives every XSHUT low, then releases one sensor at a time and moves it to its tank's address before
  waking the next (ST application note DM00280486). The release is done by switching the pin to
  input: the breakout's own XSHUT pull-up wakes the sensor, so the ESP32 never drives XSHUT above the
  sensor's AVDD. A breakout **without** an XSHUT pull-up needs one (10 kΩ to the sensor's VDD). A single
  VL53L0X may go without XSHUT. A unit that keeps failing is reset and readdressed alone.
* **HC-SR04 ECHO is 5 V.** A classic HC-SR04 runs from 5 V and drives ECHO to 5 V, which the ESP32 must
  not see: use a divider (for example 1 kΩ in series, 2 kΩ to ground → 3.3 V) or a level shifter.
  3.3 V-capable variants (HC-SR04P, RCWL-1601) need no divider but check their datasheet. TRIG at
  3.3 V is accepted by the 5 V module (V_IH ≈ 2 V) — verify on the actual module. Two ultrasonic
  sensors are never triggered within 70 ms of each other (the module needs ≥ 60 ms between
  measurements).
* **DS3231 backup cell.** The cell keeps the module's clock running; it does **not** power the ESP32 or
  the pumps. Many "ZS-042" modules charge the cell through a diode and 200 Ω from VCC: with a
  **non-rechargeable CR2032** that charging path must be removed (cut the diode or resistor), or a
  rechargeable LIR2032 used instead. The oscillator-stop flag (OSF) tells the firmware that time was
  lost (first power-up, flat or missing cell); it is not a battery gauge, and no percentage is shown.
* **Liquid level.** Neither sensor is waterproof. Foam, condensation, splashes, the blind zone (~2–3 cm
  for both), a narrow tank opening (ultrasonic beam ≈ 15°) and the enclosure all distort readings:
  validate on the real surface before trusting a calibration.

### 9.4 What the firmware does with them

* Acquisition in one low-priority task (`src/periph_service.cpp`, priority 2, below the PHEC worker and
  the control task), every I²C transaction under one mutex, bounded timeouts (20 ms I²C, 45 ms echo,
  500 ms VL53L0X data-ready). An absent device or a stuck bus costs a timeout in that task only.
* VL53L0X ranging: 200 ms timing budget (ST's high-accuracy profile, UM2039), ranging back to back;
  the task still takes one sample per tank period. Every start uses a fresh driver object, because
  the Pololu library writes a new address through the object's current one: before 2026-12-16 an
  XSHUT reset (a source change, an address change or the automatic restart after 5 failures) left
  the unit at 0x29 while the object still pointed at the tank's address, and the tank stayed in
  `address_not_taken` until the next reboot. Each start prints one console line, e.g.
  `level: solution VL53L0X at 0x30 (answered at 0x29), XSHUT GPIO19, budget 200 ms`; a failed start
  prints its reason once per run of failures.
* Defaults: one sample per second, median of the last 5 **valid** samples, stale after 5 s without a
  valid sample. Invalid samples never enter the median and never refresh the age.
* Distance → litres only through a calibration made on the tank (two references or a monotonic
  table); outside the references the value is shown as extrapolated and never used for dosing.
* Only the solution tank's volume is used for dosing; a sensor-backed tank with no usable reading
  blocks dosing (`solution_volume_unavailable`) instead of reverting to the old manual figure.
* The DS3231 is read at boot (UTC); a valid module time becomes the node's calendar (quality
  "holdover", source `rtc_ds3231`). It is written only after NTP or a deliberate operator act, then at
  most daily when it drifted by 2 s or more, and verified by reading back.

### 9.5 hydro-node2: VL53L0X on the solution tank (verified 2026-12-16)

Wiring (operator, 2026-12-15; `03_electrique/schemas_de_branchement/capteur_vl53l0x.md`): VCC on the
header's Vcc (3.3 V), GND, SDA on R4 (GPIO21), SCL on DC (GPIO22), XSHUT on RST (GPIO19), GPIO1
unconnected. The sensor is above the liquid, facing down. Configuration: solution tank source
`vl53l0x`, XSHUT 19, address 0x30 (the defaults), capacity 50 L (entered by the operator), no
calibration yet.

| Check | Result |
| --- | --- |
| `i2c-scan` before the tank used the sensor | one device, 0x29; no DS3231 (0x68) |
| XSHUT really resets the unit | after a software reboot (sensor still powered, at 0x30) the start finds it at **0x29** |
| Source manual → vl53l0x → manual → vl53l0x, twice | firmware `6e3bb073`: `address_not_taken` until reboot (reproduced). `044fbffc`: back in range within a second each time, unit at 0x30 |
| Noise, 60 samples at ~0.30 m, 33 ms budget (`6e3bb073`) | mean 301.3 mm, σ 2.83 mm, 295–308 mm; 5-sample window spread ≤ 8 mm (`stable`) 70 % of the time |
| Same, 200 ms budget (`044fbffc`) | mean 303.4 mm, σ 0.92 mm, 302–306 mm; `stable` 100 % of the time, spread ≤ 4 mm |
| Distance → litres on the node | a temporary two-point calibration (400 mm = 10 L, 200 mm = 40 L) gave 24.4 L at 304 mm, state `ok`, `usable`; then removed |
| `periph` task stack | 2024 of 3584 bytes free (minimum) after the start log line |

The ~2 mm shift of the mean between the two budgets is why a calibration must be captured with the
firmware that will use it.

## 8. Facts that still require physical verification

1. Actual flash size of the module (manifest says 4 MB).
2. Output state of P3 (GPIO15) and P2 (GPIO2) during power-on and reset; GPIO17 staying OFF.
3. MOSFET/relay behaviour and polarity on each of the eight outputs with an indicator or test load,
   in an operator-supervised session.
4. **PHEC wiring:** installed and **verified by valid replies on 2026-11-17** (automatic-direction
   converter, TX GPIO23 → TXD, RX GPIO18 ← RXD, instrument on 12 V): TX/RX reading, direction
   switching, A/B polarity and the ground link all work. Still unexamined: the converter's own
   termination and bias resistors. Also the 3.3 V rail under Wi-Fi transmit bursts (§4.1).
5. **PHEC communication:** address 1, 9600 baud, no parity, read back from the instrument on
   2026-11-17. Still open: whether it answers the vendor 0xFE address query; whether odd/even parity
   writes are supported (the manual's parity table is defective, so parity writes stay disabled).
6. **Electrode constant:** **K = 1.0**, read from the label by the operator on 2026-11-17 and
   confirmed in the profile. In solution it reads a steady 1.56 mS/cm. Still open:
   - a check against the 1,408 µS/cm standard;
   - whether the Modbus EC is temperature-compensated, and to which reference (undocumented).
7. **Calibration** with the actual buffer and standard solutions (pH 4.00 / 6.86 / 9.18; EC 1408 µS/cm
   for K = 1), and that the instrument retains the result across a power cycle.
8. Runtime heap: measured on 2026-11-17 (`docs/validation.md` §R7.14). With one page open, about
   70–75 KB free and a 21–45 KB minimum after page loads. With six parallel readers, a 17.4 KB minimum
   behind the 40 KB reply reserve. Revision 2.1 had measured a 25.6 KB minimum.
9. Each pump's delivery rate and minimum reliable pulse, measured into a graduated container.
10. Worst-case output-off latency under Wi-Fi/HTTP/MQTT load (reported live as `max_off_latency_ms`),
    and the sensor-fault stop latency (`sensors.fault.max_stop_latency_ms`); both must be observed on the board.
11. Circulation pump behaviour when commanded ON (no flow sensor exists).
12. Thermal behaviour of pumps, MOSFETs and relays during long runs.
15. **PHEC UART pins are per unit (2026-11-21).** hydro-node2 (`lt-a1b2c3d4e502`) is wired ESP32 TX
    **GPIO18** / RX **GPIO23** to its converter, and is configured that way (sensor object, verified by
    reply); the original hydro-node (`lt-a1b2c3d4e501`) is TX GPIO23 / RX GPIO18. The firmware is the same;
    only the saved configuration differs. See docs/validation.md §UART.
14. **Level sensors and DS3231 (format 9):** hydro-node2's solution-tank VL53L0X is installed and
    verified (§9.5); its tank calibration is still to be made on the real liquid. Everything else
    not installed. Free pins on the PCB, pull-ups, the ECHO
    divider, XSHUT pull-ups, the cell-charging path, and readings on the real liquid surface (§9).
    On 2026-11-20 the operator reported "everything is wired up". On the COM7 board, the console
    `i2c-scan` (read-only, added that day) found **no device at 0x08–0x77**, with SDA and SCL both
    high at idle. The ESP32 enables its own pull-ups on the bus, so "high" proves nothing about the
    module's. No DS3231 (0x68), and not even its EEPROM (0x57), is electrically reachable on
    GPIO21/22. Check, in order: the module's VCC on 3V3 and its GND, SDA on GPIO21 and SCL on GPIO22
    (not swapped, not on other pins), and continuity from the header to the ESP32 pads. Then run
    `i2c-scan` again.
13. Stored data of the connected system: checked on 2026-09-14. The legacy firmware kept its settings
    only in NVS (schedules, Wi-Fi); both were kept and the schedules imported, and a full flash backup
    exists (`flash_backups/`). It stored no calibration; bottle quantities start unknown and must be
    entered.
