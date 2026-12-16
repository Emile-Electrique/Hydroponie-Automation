# Validation record — hydro-node2 level sensor and light wiring (2026-12-16), hydro-node2 UART pins and machine identity (2026-11-21), interface revision 2 and revision 8 (2026-11-20), revision 7 (2026-10-29)

**Date:** 2026-10-29 · **Firmware:** 0.1.0, revision 7 (PHEC instrument on RS-485) ·
**Hydroponics hardware:** the real board (COM4, CH340, MAC a1:b2:c3:d4:e5:01) runs the **revision 2.1**
image installed on 2026-09-14 with pump power disconnected; only read-only checks followed (§15).

> **Revisions 3 to 7 were built and tested on the development PC and deliberately not flashed.** No
> upload, reset, serial session or output command touched the board while making them. Nothing about
> the RS-485 bus, the PHEC instrument, the outputs, the radio or the runtime heap of revision 7 has been
> observed on hardware. Section R7.9 is the upload checkpoint; §11 still applies before physical use.

Evidence levels used below: **built** (compiles and links for the target), **host-tested** (automated
tests on the development PC), **computed** (derived from sizes measured in the target ELF, not
observed on the board), **mock browser** (the real web interface against `tools/web_mock/server.js`,
a simulated node API that proves nothing about the firmware's own web server or outputs), **needs
hardware**, **needs PC**. A live graph, a mock or a successful build is not evidence of physical
operation or long-term reliability.

## LW. hydro-node2: VL53L0X level sensor and per-machine light wiring (2026-12-16)

Operator statement: R1 (GPIO25) drives the circulation pump SSR; on hydro-node R2 / R3 drive the two
light SSRs, on hydro-node2 nothing is wired to R2 or R3; hydro-node2's solution tank has a VL53L0X on
R4 (SDA, GPIO21), DC (SCL, GPIO22) and RST (XSHUT, GPIO19), facing down at the liquid.
Firmware, page and tests changed; configuration **format 11**, UI contract **11**. Sources fingerprint
`044fbffc`, **installed on hydro-node2** (COM4, USB) on 2026-12-16 after a full flash backup kept
outside the repository (it holds the Wi-Fi credentials). Outputs were all OFF; pump power was not
reported disconnected.

| Change | What |
| --- | --- |
| Light wiring | `LightConfig::unwired`, JSON `schedule.lightN.connected`, appended to the bundle as format 11 (older bundles: both wired). Unwired = held OFF, override refused, reported `connected:false` / `not_connected` (`docs/hardware_baseline.md` §3.3) |
| VL53L0X start | Fresh driver object at every start: an XSHUT reset no longer leaves the tank in `address_not_taken` |
| VL53L0X ranging | 200 ms timing budget, back to back (was 33 ms, 100 ms period) |
| Console | `level:` line per start or failed start; `outputs` marks unwired lights |
| Page | Éclairage: « Relais branché sur R2 / R3 » per card (confirmed before unwiring); an unwired card shows « Non branchée » and nothing to command |

| Evidence | Result |
| --- | --- |
| Host tests | **209/209**; new `test_light_wiring_is_per_machine` (defaults, hold-OFF, refused force, release on unwiring, format 11 round trip, format 10 reads wired, truncation refused); `test_live` checks `/meta` follows the flags; format-8 and format-9 cuts updated for the two new bytes |
| Mock browser | **58/58** at 1366×768, one new check (unwire with confirmation, cancel keeps it, rewire keeps the times, `/api/status` says `not_connected`). At a 448 px pane the existing « cartes de lumière s’étirent » width check fails (the 620 px column is ~95 % of a phone width); not related to this change |
| Build | `esp32dev`: image 1,416,272 B (+1,872 B), **9.96 % of the OTA slot free**: `check_app_size.py` now warns (< 10 %) |
| Other | `gen_schemas.py` regenerated (`config_format_version` 11) and `--check` up to date; 52 adapter tests OK (1 skipped); 14/14 module tests; 42 routes, 0 shadowed |

On hydro-node2:

| Check | Result |
| --- | --- |
| Before flashing (`6e3bb073`) | `i2c-scan`: one device at 0x29 (VL53L0X, not taken; no DS3231). Tank set to `vl53l0x`: ~300 mm. Source manual → vl53l0x: **`address_not_taken`**, unit back at 0x29 (bug reproduced, and XSHUT on GPIO19 proven) |
| Boot on `044fbffc` | config format 10 → 11 read: both lights wired, tank `vl53l0x` kept; `level: solution VL53L0X at 0x30 (answered at 0x29), XSHUT GPIO19, budget 200 ms` |
| Source toggled twice | back in range within a second each time; `i2c-scan` 0x30 |
| Noise, 60 s at ~0.30 m | 33 ms: σ 2.83 mm, 295–308 mm, `stable` 70 %. 200 ms: σ 0.92 mm, 302–306 mm, `stable` 100 % |
| Calibration path | temporary two-point calibration (400 mm = 10 L, 200 mm = 40 L): 24.4 L at 304 mm, `ok`, usable, 48.8 % of the 50 L the operator entered; then removed. Page: calibration window shows 304 mm « stable », both « Capturer » enabled |
| Light wiring | light-1 forced ON while wired: GPIO26 HIGH (nothing connected there); both declared unwired: override released, GPIO26 / 27 OFF, a new force refused with 400 `validation_failed`; still unwired after a reboot; the page's switch round trip (wire, then unwire with confirmation) works on the node |
| `periph` stack | 2024 of 3584 bytes free (minimum) |

Not done: a calibration on the real tank (two known volumes), the DS3231 (still absent on this bus),
any relay or pump test, hydro-node (not connected; it keeps both lights wired by default when it gets
this firmware).

## REC. Two ways out that the page did not offer (2026-12-13)

Page only: `web/` (index, app, labels, styles). No controller, schema, setting or UI-contract change; the
controller already accepted both decisions. **Built and tested on the development PC, not installed on any
board.** Sources fingerprint `03e13018` (the installed build is `6e3bb073`).

| Blocked state | Before | Now |
| --- | --- | --- |
| Restart during a session (`recovery_hold`) | Départ answered `recovery_decision_required` and the page had no way to decide; Arrêter was the only way out and lost the recipe phase | Alert « Décider… », and Départ opens the same window: **Continuer la session** (`recovery_decision: continue`, starts nothing; Départ then resumes the same session and phase) or **Terminer la session…** (confirmed) |
| Dose register full: 8 actions of unknown outcome (`dose_ledger_capacity`) | Every dose, priming and calibration refused, with no way to review them | Alert and a line under Nutriments: **Vérifier…** lists each action with a proposed volume (pro rata of the measured ON time, the full request when unknown); **Valider** or **Tout valider** sends `reconcile` |

| Evidence | Result |
| --- | --- |
| Host tests | **208/208**; 3 new in `test_engine`: a lockout resumes in place after a manual correction, continue after a power loss keeps the session and its phase, a full register is freed by one review |
| Mock browser | **57/57** at 1366×768; 2 new checks (55/55 on the previous page the same day) |
| Build | `esp32dev`: image 1,414,400 B, static RAM 88,800 B (27.1 %) |
| Other | `gen_schemas.py --check` up to date; 52/52 adapter tests; 14/14 module tests; 42 routes, 0 shadowed |

Found while testing, **not changed** (controller):

* A priming or flow-calibration run that ends normally is recorded `interrupted` while the pump's flow is
  still unknown (`ledgerRecordOutcome`). On a new unit, priming and measuring each of the four pumps once
  fills the register. « Tout valider » is the way out until that rule changes.
* `docs/hydroponics_control.md` §4.4 says a pH lockout does not stop EC. `enterFaultHold()` holds the whole
  session: with pH locked out and EC 0.3 mS/cm under its target for an hour, no nutrient dose was given.

## UART. hydro-node2's swapped PHEC UART pins (2026-11-21)

Implements `Reference/21-nov-update/Claude_Hydro_Node2_UART_Pin_Correction.md`. The operator found that
hydro-node2's ESP32 TX and RX lines to the RS-485 converter are swapped relative to the original. This
is a pin-assignment swap: no polarity inversion, no A/B swap, no Modbus change, and the wiring was left
as it is. Pump power on hydro-node2 was confirmed disconnected before the serial operations.

| Step | Result |
| --- | --- |
| Target | COM4, console `status` without reset: `machine "Hydro-node 2"  device_id lt-a1b2c3d4e502`, 192.168.1.72 / `hydro-node2.local`, build `202611211930-bcbbbf35`. Before: sensor `tx_pin 23, rx_pin 18`, auto-direction, no DE/RE, host tuple address 1 / 9600 / 8N1; link **offline**, 217 consecutive failed polls |
| Backups | `flash_backups/hydro-node2-a1b2c3d4e502-{status,config,sensor,diagnostics}-before-uart-swap-*.json`; after the change `…-config-after-uart-swap-*.json` and two identical full reads `…-20261121-151330-pre-routefix-{a,b}.bin`, SHA-256 `9f5f573b…e092` |
| Load order | The pins live in the persisted `sensor` object (format 10). The format-8 wiring migration runs only for configurations older than format 8, and the defaults (TX23/RX18) apply only to a configuration that does not exist yet: nothing restores TX23/RX18 at boot. Validation accepts GPIO18/GPIO23 either way round |
| **Change: configuration only** | `POST /api/config` `{object: "sensor", values: {tx_pin: 18, rx_pin: 23}}` (what Câblage… sends). Sensor revision 3 → 4, configuration revision 17 → 18; transceiver, DE/RE, baud, framing, address unchanged. The PHEC worker, the single UART owner, saw the wiring change between two transactions: it marked the wiring unverified, closed UART2 and reopened it with `uart_set_pin(UART_NUM_2, tx=18, rx=23, …)` (ESP-IDF, named TX then RX). GPIO23 becomes an input with pull-up, GPIO18 the TX output at the lowest drive; no other code touches UART2 |
| Result, no upload | First poll after the write: link **online**, `verified_by_reply` true on TX18/RX23. 121 s: `sample_seq` 1 → 121 (1 Hz), 120 consecutive good, 0 failed |
| Defect found and fixed (firmware) | `GET /api/sensor/diagnostics` and `GET /api/sensor/op?id=` were answered by the `/api/sensor` route on the board. ESPAsyncWebServer matches a plain URI as `^/api/sensor(/.*)?$` and tries routes in registration order; the mock matched exactly and hid it. So Capteur PHEC › Diagnostics and the status of a sensor operation never worked on hardware. `web_service.cpp` registers the longer paths first; `tools/check_routes.py` (new) fails when a route is shadowed (42 routes, 0 shadowed). Uploaded to hydro-node2 only: **`firmware.bin` 1,411,408 B, SHA-256 `be2ddb458737706c756421e049a22622d0b4ff72e46d041731f015d2f885daeb`, build `202611212015-6e3bb073`** |
| Reboot | Reset after the upload: `PHEC: valid reply from address 1 on TX GPIO18 / RX GPIO23 (auto_direction): wiring verified`, `machine "Hydro-node 2"`, `hostname hydro-node2`, heap at « ready » 74.8 KB |
| Bus, 120 s through the production poll | 122 requests, **122 valid replies, 0 timeouts, 0 CRC errors**, 0 wrong address / function / length, 0 echo, 0 extra or truncated, 0 Modbus exceptions, 0 parity / framing / overflow, 0 reconnects; 120/120 polls OK |
| One real poll (trace, 4 s, then off) | Request `01 03 00 00 00 05 85 C9` (address 1, function 0x03, register 0x0000, 5 registers, CRC ok). Reply 47 ms later `01 03 0A 03 8A 01 26 00 D0 00 93 00 BF 3D 9E` (address 1, function 0x03, 10 bytes, 15-byte frame, CRC ok, recomputed independently). Registers 906 / 294 / 208 / 147 / 191 = **pH 9.06, EC 0.294 mS/cm, 20.8 °C, TDS 147 ppm, salinity 191 ppm** |
| Page on hydro-node2 | Communication: « TX / RX / direction GPIO18 / GPIO23 · Direction automatique · vérifié par réponse »; Diagnostics now load: timeouts 0, CRC 0, 264 consecutive valid readings; dashboard live, sample age ≈ 1 s (`docs/screenshots/identity/hydro-node2-*.jpg`) |
| Original hydro-node (read-only) | `lt-a1b2c3d4e501`, build `202611202357-1a59ce0d`: sensor `tx_pin 23, rx_pin 18`, auto-direction, link online. Not flashed, not reconfigured; it still has the route defect until it next receives a build |
| Unchanged on hydro-node2 | Identity, Wi-Fi, recipes, pump and bottle settings, reservoir data, dosing limits, all other GPIOs; no sensor register written; dosing stopped, no session, outputs OFF |

Not done: the « Montage installé » sentence inside Câblage… still describes the 2026-11-17 reference
installation (TXD on GPIO23). The effective pins, shown everywhere else, are the configured ones.

## ID. Machine identity, deployed to hydro-node2 (2026-11-21)

Implements `Reference/21-nov-update/Claude_Hydro_Node2_Deployment_Identity_Prompt.md`: one firmware, a
per-unit identity, and an upload to the unit the operator calls **hydro-node2**. The operator authorized
the code changes, the build, the upload and the verification in the brief. Before any serial operation
they confirmed that pump power on hydro-node2 was disconnected. The bootloader may hold GPIO15 (P3)
high, which has never been measured on this hardware.

### ID.1 Target identification (read-only, before any write)

| Unit | Hardware ID (factory MAC) | Before | Mapping |
| --- | --- | --- | --- |
| **hydro-node2** | `lt-a1b2c3d4e502` (a1:b2:c3:d4:e5:02), ESP32-D0WD-V3 rev 3.1, 4 MB | the only board on USB (**COM4**, CH340, location 1-3), console `status` without a reset; **192.168.1.72** on `wifi-local`; build `202611171953-f9d0afda` (revision 7, format 8); stored hostname `hydro-node`, served as `hydro-d4e502` because the name was already answered (collision); AP name `hydro-node1` | the target |
| original hydro-node | `lt-a1b2c3d4e501` (a1:b2:c3:d4:e5:01) | not on USB; **192.168.1.71**, `hydro-node.local` resolves to it; build `202611202357-1a59ce0d` | read-only observation only: not flashed, not renamed |

`hydro-node2.local` did not resolve before the update. The partition table read from COM4 equals
`partitions/hydro_4mb.csv`. Upload method: serial esptool, `pio run -e esp32dev -t upload --upload-port
COM4`, with the MAC checked by esptool immediately before each upload.

### ID.2 What changed

| Area | Change |
| --- | --- |
| Core | `hc_config`: format **10** = `network.machine_name` (1–32 bytes, empty = never named) and `network.location` (0–48 bytes), validated (safe UTF-8, no control characters, no leading or trailing space), and `machineDisplayName()` → « Hydro-node <6 hex> » for an unnamed unit. `hc_config_json`: `machine_name` (`null` returns to the default, `""` refused) and `location`. `hc_live`: optional `machine_name` / `location` in `/meta` |
| Firmware | `/api/status` `node.{device_id, short_id, mac, machine_name, machine_name_set, location}`. `device_id` = the existing `node_id` from `esp_read_mac(ESP_MAC_WIFI_STA)` (eFuse base MAC), so MQTT topics and PC records keep their key. Serial banner and `status` print the machine. Console `machine-name <name|->`, `location <text|->`. `/meta` republished at once after a network change. A new SSID, password or hostname restarts the station after 2 s, so the reply reaches the browser (found on the board, ID.4). UI contract 10 |
| Page | Header name + short-ID badge (opens Identité); tab title « <machine> — <page> »; the machine in every window head and confirmation; Connectivité › Système et capteurs › Détails › **Identité** (name, location, hostname; full ID, short ID, MAC, firmware/build, effective hostname and collision, address, « Copier les détails »); the hostname left Réseau › Avancé; the diagnostic copy carries the identity; a configuration changed elsewhere is re-read while no window is open. **Another controller answering** at the same address: windows closed without saving, typed doses cleared, graph reset, alert « Une autre machine répond… », nothing resent |
| Tools | Mock: identity fields with the firmware's rules, `POST /mock/identity?other=1` (another controller). Harness: 2 new checks (55 in all). `gen_schemas.py`: `machine_name`, `location` optional in `/meta`; schemas and registries regenerated |

### ID.3 Evidence before the upload

| Evidence | Result |
| --- | --- |
| Host tests | **205/205** (2 new: format 10 round trip, format 9 → 10 with no migration report, truncated identity refused, default name; validation of names, location and hostname, `null` back to the default). `/meta` with and without a name (`test_live`) |
| PC | 52/52 adapter tests; `gen_schemas.py --check` up to date |
| Mock browser | **55/55** at 1366×768. `hydroChecks.layout()` passes at 1366×768 and 390×844, with the Identité tab in the window sweep (same size, no scrolling) |
| Build | `esp32dev`, no warnings; static RAM 88,800 B (27.1 %); image 1,411,408 B |

### ID.4 Deployment to hydro-node2

| Step | Result |
| --- | --- |
| Backups | Status and configuration over HTTP: `flash_backups/hydro-node2-a1b2c3d4e502-{status,config}-before-identity-*.json`. Two full 4 MB reads, identical: `flash_backups/hydro-node2-a1b2c3d4e502-20261121-142355-pre-identity-{a,b}.bin`, SHA-256 `e8d6c5536f227f717f3daca386164172381748d2c938a9f699730449ae379790` (private: Wi-Fi data and the AP key). Rollback = write that image back |
| First upload | Build `202611211926-b7a6fe72`. Config 8 → 10 migrated: revision 11 → 12. Changed only: `network.rtc_enabled` (default on), the two tanks (Manuel, nothing entered), pump `cal_method` « unknown », and the four mixing waits that were **never set** received the 5 min commissioning default, the existing format-9 rule (recorded here because the one-boot notice was gone after the next reset). Roles stay unassigned, flows and quantities unknown, the reservoir unset: nothing was copied from the other unit |
| Provisioning | From the page on the board (Identité): name « Hydro-node 2 », hostname `hydro-node2`, location blank. **Found:** the save applied, but the page reported « issue inconnue », because the station was restarted before the reply left. Fixed in the firmware (2 s delay) and the page (re-reads the configuration after an unknown outcome) |
| Installed | **`firmware.bin` 1,411,408 B, SHA-256 `f01e0716d01a0e96a52ee4f9b9d6306f9cf2cd75c9e7746810d1b07e09fec1fc`, build `202611211930-bcbbbf35`**. Boot: `machine "Hydro-node 2"  device_id lt-a1b2c3d4e502`, config loaded, `hostname hydro-node2`, heap at « ready » 74.8 KB |
| Reboot | A reset after the upload: same `device_id`, name, hostname and location |
| Addresses | `hydro-node2.local` → **192.168.1.72** (resolved by this PC) and serves `lt-a1b2c3d4e502`; `hydro-node.local` → 192.168.1.71 (the original). App URL **http://hydro-node2.local/**, numeric fallback **http://192.168.1.72/** |
| UI / API agree | From `hydro-node2.local`: header « Hydro-node 2 », badge `d4e502`, title « Hydro-node 2 — Tableau de bord », Identité tab and `/api/status` all name `lt-a1b2c3d4e502` / « Hydro-node 2 » / `hydro-node2` |
| Rename | « Hydro-node 2 (essai) » then back: the header, title and API followed; `device_id` and `boot_id` unchanged (no restart); hostname unchanged |
| Hostname | `hydro-node2x` then back to `hydro-node2` from the numeric address: each save confirmed in the window, succeeded in 3 s, link live again; `hydro-node2.local` resolves again afterwards |
| Preserved | Wi-Fi `wifi-local`, AP name `hydro-node1`, sensor wiring/K, schedules, time zone; no session, no dose, all outputs OFF, loops off. Config revision 17 (12 after the migration, then the five identity writes above) |
| Side by side (read-only) | The original at .118: `lt-a1b2c3d4e501`, header « hydro-node », build `202611202357-1a59ce0d` (no identity element: not updated, by design) |

### ID.5 Not verified, or open

* **PC logging** is off on hydro-node2, so `/meta` with `machine_name` and the `config_changed` record
  were not observed on a broker: host-tested and schema-checked only.
* **Another controller answering**: tested on the mock (`/mock/identity`); on hardware only the side-by-side
  read-only comparison.
* Copy actions (diagnostic, identity) use the clipboard: the buttons are checked; the copied text was not
  read back in a browser.
* The **original hydro-node** shows no identity until it receives this build (not requested). Both units'
  access points are still named `hydro-node1` (the operator's earlier choice, kept). The name can be
  changed in Réseau › Point d’accès.
* **Physical state of hydro-node2:** the PHEC sensor is offline (no reply), no DS3231, pumps unassigned
  with no flow. The page says so; nothing was invented.
* **Heap low-water (UI2.4) persists:** `heap_min` 21,940 B after this session's page loads, and one
  `503 low_memory` status read during them.

## UI2. Interface revision 2 (2026-11-20): one configuration window, compact pages

Implements `Reference/20-nov-update/Claude_Hydroponics_UI_Revision_2_Prompt.md`. Presentation only:
configuration format 9 and UI contract 9 are unchanged, and no setting, default, calibration,
controller rule, interlock, sensor or RTC path, or network recovery changed. One read-only console
command was added. The operator authorized the upload in the request ("make sure to upload the
program to the connected device, pumps and lights aren't wired up").

### UI2.1 What changed

| Area | Change |
| --- | --- |
| Shell (`web/index.html`, `app.css`, `app.js`) | `#dlg-panel` (tabs) and `#dlg-overlay` (one view) share the `.cfgwin` template: head (title, subtitle, status, « Arrêter la pompe », ✕), tab strip, body, status line, footer, and an in-window question layer (`.cfg-confirm`). The size is derived from the viewport only: `min(1100px, 100vw − 32px)` × `min(650px, 100dvh − 32px)`; `min(900px, …)` high on a narrow, tall screen (portrait tablet); full screen at ≤ 640 px wide or ≤ 520 px high. A view opened from a window replaces it (`closeOverlay(true)`), shows « ‹ window » in the strip, and returns with the draft intact. `pager()` and `helpTab()` keep content within the body. `openPanel` errors may name `{section, focus}`: the window switches tab and focuses the field |
| Nutriments | The page section « Réglages partagés des boucles » is removed. `#btn-loop` (« ⚙ Boucle de contrôle ») opens tabs Nutriments A+B / Correction pH / Sécurité / Aide (`openLoopPanel`), with `#loop-summary` beside it. `#readiness` is one line: a count for the chosen loops, the first item and its action, and « Tout revoir (N) » (or « Liste complète (N, dont M hors boucles choisies) ») opening the list, six per page. Each « Régler » opens the loop window on the right tab and field |
| Réservoir | `#tank-cards` holds the two tank cards and `#card-circulation`, which spans both columns (`grid-column: 1 / -1`). The cog on Circulation opens Boucle de contrôle › Sécurité on « Exiger la circulation ». The migration notice is one line plus « Détails… » |
| Connectivité | `#conn-cards`: Réseau (Wi-Fi with networks six per page and a CSS signal icon / Point d’accès / Avancé / Aide), Horloge (Heure with NTP server and the three ways to set the clock / RTC / Aide; Internet/time merged here; « non installé » is neutral), Journalisation PC (Destination / État / Aide), Système et capteurs → Détails (Système / Capteurs / Réseau / Maintenance). « Réinitialiser le Wi-Fi » is disabled when no network is saved |
| Other windows | Tank calibration points and recipe phases are paged (4 and 5 per page; at most 8 phases, as in `kEcPhaseMax`). The pH and EC loop views use two columns and link to the loop window without dropping a draft (`gotoLoopPanel`). Texts that pointed to the old locations are updated |
| Navigation | One active main tab (bold, blue underline); a hovered tab only gets a background; keyboard focus a dashed outline |
| Firmware | `periph::i2cScan()` and console `i2c-scan`: probes 0x08–0x77 one address per bus-mutex hold, reports the idle SDA/SCL levels, never starts the bus, writes to no device. Label for the `periph` task |
| Tools | `tools/web_tests/browser_checks.js`: confirmations read inside the window; 4 new checks (Boucle de contrôle, every window at one size, circulation geometry, single active tab) and a layout sweep of every window and tab; 53 checks in all. `tools/heap_watch.py` loads the two files the page really has (it still requested the six files of the old page) |

### UI2.2 Evidence

| Evidence | Result |
| --- | --- |
| Builds | `esp32dev` builds without warnings: production image **1,405,920 B** (166,944 B free in the 1,572,864 B slot); static RAM 88,472 B (27.0 %, unchanged) |
| Host tests | `pio test -e host_test`: **203/203** |
| PC | 52/52 adapter tests; `gen_schemas.py --check` up to date; module test 14/14 |
| Mock browser | **53/53** on `web/` at 1850×1000, again at 1366×768, and on the **exact embedded page** unpacked from `web_assets.h` under the firmware's CSP at 1366×768. `hydroChecks.layout()` passes at **1850×1000, 1366×768, 768×1024 and 390×844**, on `web/` and on the embedded page. At each size it opens every window (bottle, Boucle de contrôle, Remplir, readiness list, tank configuration and calibration, pH, EC, recipe, Réseau, Horloge, Journalisation, Détails, electrode profile) and every tab, and checks: the same outer rect as the first window, one dialog open, no horizontal overflow, no vertical scroll except on a phone, no inner scrolling area, the footer reachable. An error state, a question and a nested view with « ‹ Boucle de contrôle » keep the rect and the draft. After the sweep: no dose started, `config_revision` unchanged, loops unchanged. Circulation left/right equal the solution's left and the reserve's right to < 1 px. Exactly one main tab is active on every page |
| Screenshots | `docs/screenshots/ui-rev2/` (mock, 1366×768, 1850×1000 and 390×844) |
| Not tested | A real phone or tablet; keyboard zoom; screen readers beyond the roles and labels the checks read |

### UI2.3 Installation on the COM7 board (MAC a1:b2:c3:d4:e5:01)

| Step | Result |
| --- | --- |
| Before | Build `202611201824-81d0ccea` (revision 8), on `wifi-local` at 192.168.1.71, no session, outputs off, configuration revision 47. Bottles now linked P1–P4 with flows entered by the operator since the revision 8 install. Status and configuration saved over HTTP (`flash_backups/board2-COM7-*-before-ui2-*.json`) |
| Identity | `esptool read_mac` a1:b2:c3:d4:e5:01, ESP32-D0WD-V3 rev 3.1 (checked before each of the three uploads) |
| Backups | Two full 4 MB reads, identical: `flash_backups/hydro-node-a1b2c3d4e501-20261120-184823-pre-ui2-{a,b}.bin`, SHA-256 `97500fbf…7266` (private: Wi-Fi data and the access-point key) |
| Installed | **`firmware.bin` 1,405,920 B, SHA-256 `1298a4f3ec5165e69a4a86d0f98b9726a048d4565f4f5230638e9fc09da0d36c`, build `202611202357-1a59ce0d`**. It follows `202611202350-e941d050` (first install) and `202611202353-55ae2833`, which added the line levels to `i2c-scan`; the last change is the readiness button wording. Boot: config loaded, control storage ok, DS3231 absent, PHEC verified by reply, `wifi configured`, heap at « ready » 74.3 KB |
| After | `config_revision` 47 and every configuration object identical to before. No session, all eight outputs commanded OFF, on `wifi-local` at **http://192.168.1.71/**. The board serves `/` (16,361 B gzip), `/app.bundle.js` (126,599 B) and both favicons with the CSP. The page from the board: no console error; Boucle de contrôle 1100×650 centred; circulation 325–1525 px under tanks 325–919 and 931–1525; four Connectivité cards with no scroll; RTC « non installé » |
| `i2c-scan` | `SDA GPIO21 high, SCL GPIO22 high at idle … 0 device(s)`. The operator reported everything wired, yet no device answers anywhere from 0x08 to 0x77, not even a DS3231 module's EEPROM (0x57). The ESP32 enables its own pull-ups, so "high" does not prove the module's. See `docs/hardware_baseline.md`, item 14 |

### UI2.4 Open issue measured on the board: heap low-water under concurrent HTTP and WebSocket load

`tools/heap_watch.py` (read-only) on the final image: idle 62.8 KB free; cold page loads with the real
assets 45.9–59.4 KB free, largest block ≥ 38.9 KB. With two WebSocket sessions and status reads
overlapping, free memory fell to 32.6 KB and the **boot-time minimum to 15,104 B**. A few
`/api/status` reads got `503 low_memory`, which is the 40 KB guard doing its job. The script's
thresholds (40,960 B minimum, 16,384 B block) are not met. This is **not new**: the revision 8 image
reported a 3,752 B minimum after 5 h 21 min of uptime before this update. The page revision does not
change the server or the message sizes (the bundle grew by about 6 KB of flash, not RAM). Nothing
failed during the run. It needs its own investigation (per-client WebSocket buffers, concurrent
status encoding).

## R8. Revision 8 (2026-11-20): Nutriments, two reservoirs, DS3231, connectivity

Implements `Reference/20-nov-update/Claude_Hydroponics_UX_Reservoirs_RTC_Prompt.md`. Configuration
format **8 → 9**. The operator authorized the upload in the request ("the Device is connected and you can
upload the changes directly, pumps and lights are all disconnected").

### R8.1 What changed

| Area | Change |
| --- | --- |
| Core (`lib/hydro_core`) | `hc_tank.*` (new, pure): two tanks, pin audit, VL53L0X address rules, two-point and table calibration with monotonic/separation/range validation, distance → litres with extrapolation flag, median filter of valid samples only, staleness, alarms with persistence and hysteresis, encoding, JSON. `hc_rtc.*` (new, pure): DS3231 register encode/decode, validity (12-hour mode, BCD, impossible dates, 2024–2099), refresh policy. `hc_config.*`: format 9 (tanks object `tanks`, `network.rtc_enabled`, pump `cal_method` / `cal_utc_ms`), commissioning defaults (5 min mixing wait, pH 30 s) for a NEW installation only, `kMissSolutionCalibration`. `hc_migration.*`: format < 9 maps the reservoir to the solution tank (nothing moves) and fills only UNSET mixing waits. `hc_engine.*`: the solution volume from the environment (manual figure or the sensor's usable reading, never a fallback), `solution_volume_unavailable` / `solution_low`, timed calibration and priming runs without a flow, no mixing wait after a run that did not reach the reservoir |
| Firmware (`src/`) | `periph_service.*` (new): I²C on GPIO21/22 under one mutex, DS3231 read at boot / every minute / written after NTP or an operator act and read back, VL53L0X start with sequential XSHUT addressing and per-unit recovery, HC-SR04 edge-timed echoes staggered ≥ 70 ms, per-tank evaluation and alarms, one compact config copy, 3.5 KB stack. `time_service`: RTC source, trusted-sync flag, on-demand NTP. `web_service`: `/api/manual-dose` modes `calibrate` / `prime`, `/api/time` actions (`local`, `ntp_sync`, `rtc_write`, `update_rtc`), `/api/wifi/forget`. `web_json`: `tanks[]`, `time.rtc`, `time.ntp_host`, `node.ui_contract`, the batch volume dosing really uses. `maintenance_service`: candidate state `obtaining_address`, Wi-Fi reset, **fix of the network-promotion revision (R8.4)**. RAM recovered by section getters (`ConfigStore::getSensor/getNetwork/getPeriph`) instead of full copies |
| Page (`web/`) | Nutriments rebuilt (readiness list, four bottle cards, shared loop settings with worked A+B example); a wide three-section settings panel with the guided calibration; Réservoir with two tank cards, configuration panel and field-calibration wizard (live distance, stability, captures, curve); Connectivité with four separate links, Horloge (RTC, time zone, four actions), staged connection, Wi-Fi reset, folded diagnostics; bottle ↔ pump linking; UI contract check; MOSFET favicon (`favicon.svg`, `favicon.ico` from `tools/gen_favicon.py`) |
| Mock and harness | `tools/web_mock`: tanks with simulated distances (`/mock/tank`), RTC (`/mock/rtc`), staged Wi-Fi connection, Wi-Fi reset, calibration runs, time actions. `tools/web_tests/browser_checks.js`: 13 checks rewritten or added (49 in all) and `hydroChecks.layout()` for window sizes |

### R8.2 Defaults implemented

| Item | Behaviour |
| --- | --- |
| Existing installations | Every stored value kept (verified on the COM7 board, R8.5). Only a mixing wait that was never set receives 5 min, listed in the migration card for review |
| Session after setup or reboot | Stopped; Départ is explicit (unchanged; nothing is replayed) |
| Bottle names | The operator's name, else the pump's role name, else « Pompe N » / « Flacon N » |
| Pump flow, bottle quantities | Unknown until measured or entered; never invented |
| Recipe, targets, A:B ratio | The stored recipe; a new installation keeps the existing « Laitue » preset (1:1) and the EC loop stays off until chosen |
| Circulation required | Enabled |
| Mixing wait (per loop) | 5 min on a new installation (`kDefaultMixingWaitMs`) |
| pH out-of-range delay | 30 s on a new installation (`kDefaultPhPersistenceS`); a stored value wins (the COM7 board keeps 120 s) |
| Calibration run | 10 s proposed, 1–60 s accepted (priming 0.5–30 s), and never above the pump's maximum pulse |
| Tank acquisition | 1 sample/s, median of 5 valid samples, stale after 5 s, stable capture spread 8 mm |
| New tank source | Manuel |
| RTC | Detected if present (`rtc_enabled = 1`); absence blocks nothing |
| Wi-Fi | Access point from boot when no network is saved (unchanged) |
| Dose bounds, cumulative limits, pulse range | **No default.** They stay unset (dosing blocked, listed in the readiness list) until the operator enters them; « Proposer les impulsions depuis le débit » derives the pulse range from the per-dose bounds and the measured flow, to be verified on the pump. No universal pH dose is proposed |

### R8.3 Evidence

| Evidence | Result |
| --- | --- |
| Builds | `esp32dev` and `esp32dev_sim` build **without warnings**. Production image 1,394,768 B (178,096 B free in the 1,572,864 B slot); static RAM 88,472 B (27.0 %); page 136,920 B gzip |
| Host tests | `pio test -e host_test`: **203/203** in 9 suites (182 before). New `test_tanks` (16): pins, two VL53L0X, two-point and table calibration (references reproduced, intermediate levels, reversed / too close / out of range refused), name vs sensor change, JSON keeps the previous calibration on failure, median and staleness of valid samples only, extrapolation never usable, alarm persistence and hysteresis, encoding round trip and worst-case size, format 8 → 9 migration, DS3231 round trip and validity, RTC refresh policy. `test_engine` (+5): calibration without a flow, bounds, no mixing wait after a vessel run, Arrêter stops a run, sensor solution volume unknown |
| PC | 52/52 adapter tests; `gen_schemas.py --check` up to date (registry regenerated for the new enum names) |
| Mock browser | **49/49** browser checks, twice: once on `web/`, once on the **exact embedded page** unpacked from `web_assets.h` under the firmware's CSP. `hydroChecks.layout()` passes at **1920×1080, 1366×768, 768×1024 and 390×844** (no horizontal overflow, Arrêter reachable, panel inside the window, Enregistrer reachable). Module test 14/14 |
| Not tested | Keyboard zoom beyond the four sizes; a real phone |

### R8.4 Defect found on the board and fixed: the saved network was lost

The COM7 board, before the update: `status` said `wifi connected … wifi-local`, but the stored
configuration (console `config`) had `wifi_ssid ""`, network revision 15. Cause: when a network chosen
from the page works, `promoteCandidate()` stored it **without advancing `config_revision`**. The control
task and the web view adopt an outside commit only when that revision moves, so both kept the old,
empty SSID. The next setting saved from the page (here, a pH band change) wrote that stale copy back,
erasing the network. At the next boot the node would have come up on its access point only.
`promoteCandidate()` now advances `config_revision`. On the board, the network was restored with the
console (`wifi-ssid wifi-local`, the open network the operator chose on 2026-11-19) and survived two
reboots.

### R8.5 Installation on the COM7 board (MAC a1:b2:c3:d4:e5:01)

| Step | Result |
| --- | --- |
| Before | Build `202611191908-26535c28`, on `wifi-local` at 192.168.1.71, no session, outputs `0x00`, pH loop selected, roles unassigned and **bottles linked to no pump** (rev 2.1 migration). Configuration and status saved over HTTP (`flash_backups/board2-COM7-*-before-20261120.json`) |
| Identity | `esptool read_mac` a1:b2:c3:d4:e5:01, ESP32-D0WD-V3 rev 3.1, 4 MB |
| Backups | Two full 4 MB reads, identical: `flash_backups/hydro-node-a1b2c3d4e501-20261120-pre-rev8-{a,b}.bin`, SHA-256 `50e6c4bd…0f3e` (private: they contain Wi-Fi data and the access-point key) |
| First image | Build `202611201803-143f058b`: config 8 → 9 migrated, boot clean, DS3231 « absent » (none fitted), PHEC verified by reply. **Found:** idle heap 61 KB (76 KB before), and `/api/status` (10.7 KB) refused with `503 low_memory` at 50 KB free. Cause: a full 2.3 KB configuration copy in two more places, a persistent network scratch copy, larger encode buffers and the new task. Fixed by section getters, a compact peripheral copy, a 3.5 KB stack (measured: 1.1 KB used) and 2.5 KB encode buffers |
| Second image | Build `202611201811-73edb77c`: boot heap at « ready » **74.4 KB**; with the station only, 67.7 KB free and the status reply served |
| Installed | **`firmware.bin` 1,394,784 B, SHA-256 `6281ff637b597b26a3ffac2f3a4b8f220454804601614fca56604be82ab6df90`, build `202611201824-81d0ccea`** (after `202611201822-da176b6e`, which differed only by a tank-card wording fix). Boot: config loaded, control storage ok, DS3231 absent, PHEC verified by reply, `wifi configured`, heap at « ready » 73.9 KB. On `wifi-local` at **http://192.168.1.71/**, no session, outputs `0x00` |
| Settings after the update | Unchanged: pH band 5.60–9.00, pH persistence 120 s, mixing waits 600 s on all four pumps (none defaulted), sensor wiring/K = 1, the recipe, light and circulation settings, AP name `hydro-node1`, time zone, NTP host `pool.ntp.org`. New: both tanks « Manuel », nothing entered; `rtc_enabled` true |
| On the board, read-only | `/api/status`: `ui_contract` 9, `time.rtc` present = false (`rtc_absent`), tanks `manual_unset`, loops `no_session` / `disabled`, `system.tasks` includes `periph` (3584 B stack, 2512 B minimum free). Page, bundle and both favicons served (200). The page from the board: live, readiness list, four bottle cards saying « Pompe à relier » with the reason, no console error except one 503 retried during the cold load |

### R8.6 Not verified (needs hardware or a phone)

* No VL53L0X, HC-SR04 or DS3231 is installed: acquisition, the two-VL53L0X address sequence,
  ultrasonic staggering, echo level shifting, RTC read at boot, OSF handling, write and read-back are
  **built and host-tested logic only**. The pins are free in firmware; whether they are free on the PCB
  is unknown (`docs/hardware_baseline.md` §9).
* No pump ran: pumps and lights are disconnected. The calibration and priming runs were exercised on the
  mock only; on the board they would start the output exactly like an operator dose.
* The staged connection (« Obtention d’une adresse ») and Wi-Fi reset were exercised on the mock; on
  the board only the console path was used.
* A real phone over `hydro-node1`.

---

## R7. Revision 7 (2026-10-29): the PHEC instrument

Implements `Reference/29-oct-update/Claude_Hydroponics_RS485_PHEC_Update.md`.

### R7.1 What changed

| Area | Change |
| --- | --- |
| Measurement | The analog pH (4–20 mA, GPIO34) and EC (GPIO32) inputs are retired. pH, EC, temperature, TDS and salinity come from one PHEC instrument over RS-485 / Modbus RTU (UART2 on GPIO18/GPIO23, external transceiver; profiles `unconfirmed` → bus not operated, `auto_direction`, `manual_de_re`). One FC03 read of 0x0000–0x0004 per second is one frame |
| Core | `hc_phec.*` (pure): CRC-16/MODBUS, RTU framing and validation, register map, electrode profiles K = 0.1/1/10, per-channel quality, link and measurement states, per-loop gates, median 1/3, calibration-window arithmetic, persisted sensor journal |
| Firmware | `rs485_transport.*` (UART2 owner, DE release after `uart_wait_tx_done`), `phec_service.*` (one bus worker: polling, retries, reconnect, typed operations with request-id deduplication and expected revision, calibration wizard steps, discovery, reporting test, maintenance lease). `sensor_service.*` deleted |
| Control | A fault gate stops every dosing output, ends the session (`sensor_fault`) and latches; acknowledgement only on a healthy sensor, starts nothing. Départ needs qualified readings; maintenance excludes dosing; EC targets beyond the electrode range refused |
| Interface | « Capteur PHEC » tab (Mesures / Communication / Étalonnage / Diagnostics) replaces Étalonnage; dashboard row for temperature, TDS, salinity and a sensor chip; 1 s WebSocket heartbeat; the page's own measurement clock |
| Migration | First boot on a revision-2.1 store: §R7.6 and `docs/hydroponics_control.md` §12.2 |
| Contract | Samples carry five channels with raw words, `sample_sequence`, link and measurement state; new event bodies; analog-era records keep their meaning through `registry.json` → `legacy_profiles.analog_adc_v1` |
| Persistence | Configuration format 5 → **6** (sensor object, retained older-firmware references), then **7** on 2026-10-30 (the access point's name, §R7.11). Ledger format unchanged (5) |

### R7.2 Evidence

| Area | Level | Result |
| --- | --- | --- |
| `esp32dev` and `esp32dev_sim` | built | Both build; no compiler warnings |
| Portable core (`lib/hydro_core`) | host-tested | **182 test cases in 8 suites, all passed**: `test_engine` 59, `test_foundation` 51, `test_phec` 24, `test_records` 14, `test_inventory` 12, `test_outputs` 9, `test_live` 7, `test_services` 6 |
| Wire contract | generated + host-tested | `python tools/gen_schemas.py --check`: **104 outputs up to date** |
| PC adapter | host-tested | **52 Python tests passed**, including the JSON-Schema ↔ parser agreement over every non-legacy fixture (jsonschema present) and the historical analog fixtures |
| Browser modules | host-tested | session history **14/14**; `node --check` on every page script |
| Web interface | mock browser | **38 harness checks, passed in two consecutive runs** in the same page (the second without reloading); the 38th, added on 2026-10-30, covers the access-point overlay (§R7.12) |
| Migration from revision 2.1's store | host-tested | Literal format-2 fixture: retained pH volumes and circulation schedule, exact conversion with a session volume, owed waits rebuilt, re-entry clears references, older secrets layout. **Not exercised on the board's own stored data** |
| Control-revision rule | host-tested + mock browser | Pure rule tested; the mock enforces the firmware's codes and the harness drives current/stale/missing. The firmware's HTTP path is **built only** |
| Heartbeat and reconnection | mock browser + source reading | No full-status read per heartbeat, advancing age, stale identification, revision after reconnection: in the mock. The firmware pushes a full document when a WebSocket client connects (`g_push_now` on `WS_EVT_CONNECT`): **built only** |
| RS-485 transport, PHEC worker | hardware | Valid replies on the real bus through the installed converter: address 1, 9600 8N1, **TX GPIO23 / RX GPIO18**, automatic direction; the instrument's own address, baud and parity registers read back and match; measurement polls 87/87 after a reboot (§R7.14). Calibration commands: built only |
| Runtime heap of revision 7 | hardware | Idle: 77–84 KB free on the station (§R7.14), 81,900 B with the access point only (§R7.10). One page open: about 70–75 KB, minimum 21–45 KB after page loads. Six parallel readers for 30 s: minimum **17,404 B** with the 40 KB reply reserve, 180 of 471 reads refused with 503, no failure (§R7.14) |
| COM4 board (2026-10-30, 2026-11-17) | hardware, console + HTTP + browser | Fresh install and access point `hydro-node1` (§R7.10–R7.12). 2026-11-17: the format-8 firmware installed, the instrument answering, the station on `wifi-local` serving the app with live telemetry, reboot persistence; the station needs the transmit power cap (§R7.14). Electrode K confirmed as 1.0 from its label; EC reads a steady 1.56 mS/cm in solution. Outputs and calibration: not tested |

### R7.3 Build, flash and partition headroom (computed from the build)

| Build | Static RAM (.data + .bss) | Flash used (PlatformIO) | `firmware.bin` | Free in the 1,572,864 B slot |
| --- | --- | --- | --- | --- |
| `esp32dev`, revision 6 | 86,640 B (26.4 %) | 1,208,177 B | 1,214,752 B | 358,112 B (22.8 %) |
| `esp32dev`, **revision 7** | **85,200 B (26.0 %)** | 1,273,569 B | **1,280,144 B** | **292,720 B (18.6 %)** |
| `esp32dev_sim`, revision 7 | 85,284 B (26.0 %) | 1,273,569 B | 1,280,144 B | 292,720 B (18.6 %) |
| `esp32dev`, revision 7 with the `object_rev` fix (installed 2026-10-30) | 85,200 B (26.0 %) | 1,273,745 B | 1,280,320 B | 292,544 B (18.6 %) |
| `esp32dev`, revision 7 + access-point settings (installed 2026-10-30, §R7.11) | 85,416 B (26.1 %) | 1,274,557 B | 1,281,136 B | 291,728 B (18.5 %) |
| `esp32dev_sim`, revision 7 + access-point settings | 85,516 B (26.1 %) | 1,274,601 B | 1,281,184 B | 291,680 B (18.5 %) |
| `esp32dev`, **revision 7 + access-point page** (installed 2026-10-30, §R7.12) | **85,416 B (26.1 %)** | 1,275,645 B | **1,282,224 B** | **290,640 B (18.5 %)** |
| `esp32dev_sim`, revision 7 + access-point page | 85,516 B (26.1 %) | 1,275,705 B | 1,282,288 B | 290,576 B (18.5 %) |
| `esp32dev`, installed converter + open Wi-Fi (2026-11-17, §R7.13; installed, then superseded the same day) | 85,424 B (26.1 %) | 1,278,721 B | 1,285,296 B | 287,568 B (18.3 %) |
| `esp32dev`, commissioning fixes (2026-11-17, §R7.14; soak, load and reboot tests) | 85,496 B (26.1 %) | 1,286,325 B | 1,292,896 B | 279,968 B (17.8 %) |
| `esp32dev`, **+ sensor-revision fix** (installed 2026-11-17, §R7.14) | **85,496 B (26.1 %)** | 1,286,385 B | **1,292,960 B** | **279,904 B (17.8 %)** |
| `esp32dev_sim`, + sensor-revision fix | 85,580 B (26.1 %) | 1,285,277 B | 1,291,856 B | 281,008 B (17.9 %) |
| `esp32dev`, **+ captive portal, `wifi-forget`, phone flow** (installed on the second board 2026-11-19, §R7.15) | **85,632 B (26.1 %)** | 1,291,117 B | **1,297,696 B** | **275,168 B (17.5 %)** |
| `esp32dev_sim`, same sources | — | — | 1,296,592 B | 276,272 B (17.6 %) |
| `esp32dev`, **+ phone chart, EC prompt, two-file page** (installed on the second board 2026-11-19, §R7.16) | **85,632 B (26.1 %)** | 1,288,905 B | **1,295,488 B** | **277,376 B (17.6 %)** |
| `esp32dev_sim`, same sources | 85,716 B (26.2 %) | 1,287,801 B | 1,294,384 B | 278,480 B (17.7 %) |
| `esp32dev_sim`, installed converter + open Wi-Fi | 85,524 B (26.1 %) | 1,277,641 B | 1,284,224 B | 288,640 B (18.4 %) |

Change against revision 6: static RAM **−1,440 B** (the boot-only ledger, storage re-init, config
decode and console status buffers now come from the heap and are returned; the PHEC records were
kept small); image **+65,392 B** (Modbus/PHEC core and worker, the sensor tab, migration code).
The slot keeps 18.6 % free, above the 10 % warning of `tools/check_app_size.py`. The two images
differ (different SHA-256; only the simulation image carries the « SIMULATION » banners); the equal
sizes are a coincidence of image padding.

The partition table (§4) is unchanged since 2026-09-14, so a USB upload writes the bootloader
(0x1000), partition table (0x8000), OTA selector (0xE000) and application (0x10000) only, and
leaves `nvs`, `cfg` and `ctrl` — where the migration reads the revision-2.1 data — untouched.

### R7.4 Static RAM is not runtime heap

The numbers above are **static** allocations from the ELF. They say nothing about the heap the
running node keeps free while Wi-Fi, AsyncTCP, the web server, MQTT, WebSocket clients and the PHEC
worker allocate and release memory. Revision 2.1 **measured** a 25,636 B minimum free heap after
three HTTP requests on the real board (acceptance ≥ 40 KiB) and the cause was never isolated. That
finding **remains open**: revision 7's lower static RAM is not evidence that it is resolved.

What revision 7 does about it in software: the live WebSocket push is skipped when the largest free
block cannot hold the document plus 4 KiB; a page no longer reads the full status every second
(R7.7); boot-only buffers are returned to the heap. None of this is measured.

**Runtime check to run after the upload** (`tools/heap_watch.py`, read-only: GETs and a read-only
WebSocket, no serial port):

```powershell
python tools/heap_watch.py --host hydro-node.local --polling-s 300 --page-loads 30 --reconnects 30 --csv heap-r7.csv
```

It reads `GET /api/status` → `system.heap_free`, `system.heap_min` (lowest since boot) and
`system.heap_largest_block` through three phases — the node alone (sensor polling), repeated full
page loads, repeated WebSocket reconnections — and fails if `heap_min` < 40,960 B or the largest
block < 16,384 B, or if the node rebooted during the run. Run it once with the instrument polling
(link online) and once with the bus offline (backoff path). A pass is evidence for that run only;
the 40 KiB acceptance and a long soak (hours, with a browser left open) still need hardware. Its
mechanics were checked against the mock (whose heap numbers are fixed, so that run measures nothing).

### R7.5 Browser checks and defects found in this round

The 37 checks add, for revision 7: the sensor tab's four views; sensor operations idempotent per
`request_id`; a sensor fault stops, ends and latches, with acknowledgement only once recovered;
calibration excludes dosing; the dashboard's monitoring row; the control-revision rules (Départ stale
→ 409, missing → 400; manual dose missing → 400; Arrêter stale, missing and replayed → accepted and
nothing starts); the heartbeat (no full-status reads in 7 s of heartbeats, age advancing with no
message, stale readings unavailable and identified, « Lien perdu » and « Nœud injoignable »,
recovery, current control revision after a forced WebSocket drop with at most two full reads); and
the first boot after revision 2.1 (migration summary, pH reference kept and never copied into the
field, re-entry clears it, circulation choice with neither button marked, OFF as an explicit choice,
exact conversion announced when a session volume exists).

Defects found and fixed:

| Defect | Fix |
| --- | --- |
| Since revisions 3–6 the page never sent `expected_control_revision`: on the real node Départ, Arrêter, loop changes, manual doses and age changes would all have been refused | The page sends it; the firmware exempts Arrêter; one rule (`checkControlRevision`) now serves every producer, host-tested |
| The 1 s heartbeat made the page fetch the full status on every new frame (one HTTP read per second per browser, on a node with an open heap finding) | The heartbeat updates link, gates and age only; the full document arrives with the configured push |
| The displayed age froze when messages stopped, and the sensor chip could still say « En ligne » | The page keeps its own measurement clock; staleness is judged from the newest frame announced; the chip says « Mesure périmée » / « Nœud injoignable » |
| Alarm and response-check events still named `ph-0` / `ec-0` | `phec-0/ph` / `phec-0/ec` |
| The contract still declared `required_inputs_for_selected_mode` while the serializer writes `…_selected_loops`; the fault-stop `sensor_fault` body did not validate | Generator fixed; `sensor_fault` has two declared variants and a rule tying them to `dosing_stopped` |
| The migration dropped revision 2.1's absolute pH volumes and scheduled circulation silently | Retained for reference and shown, re-entry or an explicit choice required (§R7.6) |
| **On hardware:** `ControlSnap::object_rev[9]` indexed up to `kObjLast` = 9. GCC exploited the out-of-bounds write and the loop ran on through memory, zeroing FreeRTOS globals: a boot crash loop on the first real boot | Array sized `kObjLast + 1` with a `static_assert`; found with a hardware watchpoint (§R7.10) |
| A power cut between the configuration rewrite and the session end could leave an analog-era session alive | The configuration is rewritten only after the session has ended and the ledger is saved |
| Harness: headings in capitals defeated text matching; a race between a pulse's start and end; a second run read stale alert text and an earlier run's operation | Case-insensitive matching of headings; waits for the node's end-of-pulse event, the visible alert, the page's enabled Départ and this run's own `request_id` (all stricter) |

### R7.6 Migration review: revision 2.1 (formats 2/2) → revision 7 (formats 6/5)

Full table: `docs/hydroponics_control.md` §12.2. The points the operator asked about:

* **The pH correction volumes.** Revision 2.1 stored `ph_up_pulse_ul` and `ph_down_pulse_ul`: the
  absolute volume of one pH+ or pH− correction, whatever the reservoir volume. Revision 4+ doses pH in
  mL **per litre** times the reservoir volume, and revision 2.1's configuration holds no reservoir
  volume. If the session that was active at the update recorded one (operator-entered), it becomes
  the reservoir volume and both volumes convert exactly (2.000 mL at 40 L → 0.050 mL/L; the next
  correction doses the same 2.000 mL). Otherwise the per-litre fields stay empty — never zero — the
  old figures stay stored and shown beside them, and the pH loop reports `ph_pulse_volume` until the
  operator enters them. Which case applies depends on the board's data, which has not been read.
* **Circulation OFF** is a **change to the saved setting**, not a first-boot precaution. Revision 3+
  has no circulation scheduler; an always-ON selection carries over as ON, but revision 2.1 runs the
  circulation **on a schedule** imported from the legacy firmware (§15). That schedule has no
  equivalent: the output is saved OFF, the old times are kept and shown, and neither ON nor OFF is
  shown as chosen until the operator chooses.
* **Preserved:** recipe (as recipe 1), pH band, pump roles and flow rates (flagged as reconstructed),
  pulse and volume limits, bottles, dose accounting, light schedules, Wi-Fi, hostname, MQTT, NTP and
  time zone, secrets. Owed post-dose waits are rebuilt from the ledger. The analog calibration is
  archived read-only and never used.
* **Ended and inhibited:** a running session is ended (`sensor_source_changed`); dosing stays
  impossible until the PHEC wiring and, for EC, the electrode constant are confirmed.

### R7.7 Control revision and heartbeat

| Command | Revision | Firmware / mock answer |
| --- | --- | --- |
| Arrêter | current, stale or missing | accepted; dosing outputs commanded OFF first; repeated or replayed → accepted, nothing starts |
| Départ, set_loops, ack, recovery, reconcile | current | applied |
| same | stale | `409 stale_control_revision` with `current_control_revision` |
| same | missing | `400 expected_control_revision_required` |
| Manual dose, session age | missing / stale | 400 / 409 as above |

Page state: on load the page reads `/api/status` once; a new WebSocket connection gets a full document
at once (firmware `g_push_now`, mock likewise); after its own commands the page refreshes once; the
1 s heartbeat refreshes link, gates and frame age only. Measured in the mock: **≤ 1 page read of
`/api/status` in 7 s** of heartbeats; after a forced WebSocket drop with a revision change while
disconnected, the page held the current revision within 6 s with **≤ 2 full reads**. With pushes and
heartbeats both silenced, the displayed age kept increasing (≥ 1.5 s in 2.5 s), readings became
unavailable once older than the freshness limit, and the header and chip reported the lost node.

### R7.8 Not verified (needs hardware)

Verified on the board on 2026-11-17 (§R7.14), and so no longer open:
- the transceiver (automatic direction) and the TX/RX orientation;
- A/B polarity and the bus wiring as installed (valid replies);
- the actual address, baud and parity (read back from the instrument);
- the stored-wiring migration on the board's own data;
- the heap under polling and bursts.

Still open: the vendor 0xFE query; parity writes (disabled: defective manual table); EC against
a known standard (K = 1.0 confirmed; 1.56 mS/cm read in solution); the Modbus EC compensation basis; calibration-standard
compatibility and retention across power cycles; bench comparison of PHEC readings against a
reference meter; poll timing and the sensor-fault stop latency on the ESP32; every output; the
3.3 V supply under full Wi-Fi transmit power.

### R7.9 Upload checkpoint (as prepared on 2026-10-29)

| Item | Value |
| --- | --- |
| Image to install | **`.pio/build/esp32dev/firmware.bin`** (production; never `esp32dev_sim`) — 1,280,144 B, SHA-256 `f02c9388045ebdf3fb05e2280066e2ac73f0b49cc54fae1a92bb0b24894d04e2`, built 2026-10-29 21:31 from the final sources |
| Written with it | `bootloader.bin` @0x1000 (`3d234a74…abf8`), `partitions.bin` @0x8000 (`8c9d82c4…0260`), `boot_app0.bin` @0xE000 (`f94c5d78…17f0`), application @0x10000 |
| Command | `pio run -e esp32dev -t upload --upload-port COM4` (builds nothing new if sources are unchanged) |
| Before writing | pump power isolated; `esptool read_mac` = a1:b2:c3:d4:e5:01; two full 4 MB reads to `flash_backups\` with identical SHA-256 |
| Recovery | `esptool write_flash 0x0 <backup>.bin` restores revision 2.1 **and** its format-2 settings, ledger and Wi-Fi data. Re-uploading only an older application is not enough: revision 7 rewrites the configuration in format 6 (format 7 since 2026-10-30) |
| After writing (read-only) | serial boot banner with DTR/RTS deasserted; `GET /api/status`, `/api/config` (migration summary), `/api/sensor`; then `tools/heap_watch.py` |
| **Attempt, 2026-10-29** (outcome: §R7.10) | Authorized by the operator with pump power isolated. `esptool read_mac` on COM4 (CH340, ESP32-D0WD-V3 rev 3.1) returned **a1:b2:c3:d4:e5:02**, not the recorded a1:b2:c3:d4:e5:01. **Stopped at the identity check: no backup, no write** (esptool reset the board into its bootloader and back). `hydro-node.local` and 10.0.0.20 did not answer. Revision 7 remains unflashed until the operator says which board is connected. The operator then identified it as the hydroponics controller. Two identical full backups were taken (`flash_backups/hydro-node-a1b2c3d4e502-20261029-215002-{a,b}.bin`, SHA-256 `61650000…00f0`). Inspection: Espressif **ESP-AT v2.3.0.0** with the ESP-AT partition table and **no hydro-node data** (no `cfg`/`ctrl` partitions, configuration, ledger or saved network), so there is nothing to migrate. **Stopped again before writing**: a fresh install is a different operation from the reviewed migration |

---

### R7.10 Installation on the COM4 board (2026-10-30)

| Step | Result |
| --- | --- |
| Board | MAC a1:b2:c3:d4:e5:02, ESP32-D0WD-V3 rev 3.1, 4 MB flash (not mirrored). Identified by the operator as the hydroponics controller; it held Espressif **ESP-AT v2.3.0.0** and no hydro-node data. Pump power isolated (operator) |
| Backup | Two full 4 MB reads, identical: `flash_backups/hydro-node-a1b2c3d4e502-20261029-215002-{a,b}.bin`, SHA-256 `616500000dcf6fab433ce39d04479d6ad458daecca967f3820c1bcbacd8c00f0`. The new layout's `nvs`, `cfg`, `ctrl` and reserved regions were blank (0xFF): no erase needed |
| First write | The 2026-10-29 image (`f02c9388…04e2`): bootloader, partition table, OTA selector, application, each hash-verified by esptool |
| **First boot: crash loop** | 42 panics in 25 s: first a stack-canary debug exception whose task pointer was NULL, then `LoadProhibited` in `xTaskIncrementTick` with `pxDelayedTaskList == NULL`. The board was parked in its ROM bootloader. About 18,700 boots elapsed before that (boot counter 18,715) |
| Diagnosis | `-fstack-usage` excluded a stack overflow; ELF addresses showed FreeRTOS's own `.bss` variables zeroed. A diagnostic build armed **hardware watchpoint 0 on `pxDelayedTaskList`** on both cores and trapped the store: `publishSnapshot()` writing `ControlSnap::object_rev[o]` with the loop index at **6,342** |
| Cause | `object_rev` was declared `[9]` while revision 7 made `kObjLast` 9 (the sensor object). The write to `object_rev[9]` is undefined behaviour; GCC (-Os, xtensa 8.4) used it to drop the loop's exit test, so the loop wrote revision values (mostly zero) upward through about 12.7 KB of memory into the lwIP, esp_timer and FreeRTOS globals. No compiler warning, even with `-Wall -Warray-bounds=2`. It escaped every earlier check because revisions 3–7 had never run on an ESP32 (host tests cover the portable core; the mock covers the page) |
| Fix | `object_rev[hc::kObjLast + 1]` plus a `static_assert` that the array holds every object (`src/shared_state.h`, `src/control_service.cpp`). An audit of every inclusive enum bound and every fixed-size array indexed by a revision-7 enum found no other case. Both targets rebuilt without warnings; 177/177 host tests |
| Installed image | **`.pio/build/esp32dev/firmware.bin`, 1,280,320 B, SHA-256 `108604c2771ac5f4e0d4b170e7dd4028ab12397d462e264fe92773219d8c1de8`**, build `202610300547-f9afa94d`, application written at 0x10000 and hash-verified (bootloader `3d234a74…`, partitions `8c9d82c4…` unchanged). Never install the `f02c9388…` image |
| Boot (console, read-only) | No panic, no reboot. `node_id lt-a1b2c3d4e502`; configuration saved with defaults; control storage initialized empty; no Wi-Fi credentials, so the access point **`HYDRO-E502`** at 192.168.4.1 came up after 366 ms; outputs all commanded OFF; loops off; PHEC `not_configured` (wiring unconfirmed: bus not operated); clock unsynced, so scheduled lights stay OFF; OTA needs a credential |
| Heap, idle (real board) | After boot: free 81,900 B, minimum 79,192 B, largest block 77,812 B, with the access point up, no station, no browser, PHEC idle. **This is the idle figure only**: the 40 KiB acceptance under sensor polling, page loads and browser reconnections (§R7.4) still needs the node on the LAN |
| Task stacks (minimum free) | phec 4,140 / 5,120 B · control 6,380 / 8,192 B · async_tcp 7,680 / 8,192 B · loop 5,052 / 8,192 B (MQTT not running: PC logging off) |
| Logs | `flash_backups/hydro-node-a1b2c3d4e502-first-boot-rev7-20261029.log` (crash loop) and `…-boot-rev7-fixed-20261030.log` (clean boot); private: they contain the access-point key |
| Not done | HTTP checks and `tools/heap_watch.py` (the node is not on the LAN until its Wi-Fi is set through `HYDRO-E502`); every output, the RS-485 wiring, the instrument, calibration |

The access point's name is printed in capitals (`HYDRO-E502`): the firmware upper-cases the whole
SSID, not only the MAC digits. The README now says so.

### R7.11 The access point's name and password, set on the COM4 board (2026-10-30)

The operator asked for the node to stay on its own access point, named `hydro-node1`, with a
password of their choosing, instead of joining a router network. Neither could be set: the name was
fixed to `HYDRO-` and the MAC digits, and the password was derived from the MAC.

| Step | Result |
| --- | --- |
| Change | `network.ap_ssid` (configuration **format 7**, appended after the format-6 fields; empty = `HYDRO-XXXX`) and the secret `ap_password` made settable (8–16 printable ASCII; the stored field stays 16 so the earlier image still reads the blob). Console `ap-ssid` and `ap-password`; the same keys through `/api/config` and `/api/secrets`. A change restarts the running access point in place two seconds later (`restartAp()`, no reboot). A format-6 bundle is read as it is and stored once as format 7; it is **not** reported as a migration (`completeMigration` converts only formats older than the PHEC one). The page did not edit the two settings yet (§R7.12) |
| Tests | 179/179 host test cases (new: a format-6 bundle decodes with no migration report; the name and key rules; the key never in JSON). Fixtures regenerated, `gen_schemas.py --check` 104 up to date, 52/52 PC tests. Browser checks not rerun: the page is unchanged (the mock's network object only gained `ap_ssid`) |
| Build | `esp32dev` and `esp32dev_sim` without warnings. Installed image **`.pio/build/esp32dev/firmware.bin`, 1,281,136 B, SHA-256 `96d404b3dd630d9ba1eb16062863fd36af120e91a257802a4e8eb5596fc01939`**, build `202610301319-5186c6e0` |
| Board and backup | `esptool read_mac`: **a1:b2:c3:d4:e5:02**. Two full reads, identical: `flash_backups/hydro-node-a1b2c3d4e502-20261030-092230-{a,b}.bin`, SHA-256 `42ad750bcd98fc10c037b0cee188b210375be67cb96f9b4bcc69e1e033ac5d76`. Their application slot hashes to the installed `108604c2…` image, and the OTA selector boots slot 0 |
| Write | Application only, at 0x10000, hash-verified by esptool. Bootloader, partition table, configuration and ledger untouched |
| Console | First boot: configuration loaded (format 6, stored once as format 7), `HYDRO-E502` with the derived key. `ap-ssid hydro-node1` → `[200] applied` (network revision 2) and the access point came back as `hydro-node1`; `ap-password` → `[200] applied` (revision 3) and it came back with the operator's key. `config` shows `"ap_ssid":"hydro-node1"` and no key. After `reboot`: `hydro-node1` up 354 ms after boot with that key; outputs commanded `0x00`; loops off; PHEC not configured |
| Over the air | Windows Wi-Fi scan on the PC beside the board (`WlanScan`, no connection): `hydro-node1`, WPA2-Personal, CCMP, BSSID a1:b2:c3:d4:e5:03 (the soft-AP MAC), channel 1, 802.11n. The password was not tried from a client |
| Heap and stacks (idle) | After the reboot: free 81,480 B, minimum 78,764 B, largest block 77,812 B. Before it, just after the two access-point restarts: free 77,500 B, minimum 75,352 B. Minimum free stack: phec 3,924 / 5,120 B, control 6,180 / 8,192 B, async_tcp 7,684 / 8,192 B, loop 5,244 / 8,192 B |
| Log | `flash_backups/hydro-node-a1b2c3d4e502-ap-hydro-node1-20261030.log` (private: the key appears in it) |
| Not done | Joining the access point; the HTTP checks; `tools/heap_watch.py` (it needs a client on that network); outputs, RS-485, instrument, calibration |

### R7.12 The access point's settings on the page (2026-10-30)

At the operator's request the two settings became editable from the page.

| Step | Result |
| --- | --- |
| Page | Connectivité → « Nœud / réseau » gains « Point d’accès… » beside « Réseau… ». Its overlay: « Nom du réseau » (prefilled with the saved name; empty = `HYDRO-XXXX`), « Nouveau mot de passe » (a password field that starts empty; empty keeps the current key), « Revenir au mot de passe d’origine », and the warning that saving drops every device on the access point, this one included, while the node does not restart. The page refuses a name over 32 bytes and a key outside 8–16 printable ASCII characters before sending anything. The name goes through `/api/config` first, then the key through `/api/secrets`, after which the configuration is read again (a stored secret advances the network revision) |
| Mock | `/api/secrets` validates like `hc_config_json.cpp` and bumps the network revision; the status names the access point from `network.ap_ssid` (`HYDRO-E5F6` by default, after the mock's MAC); a change drops the WebSockets two seconds later while the access point is up; `GET /mock/ap` reports the name, the key kind (never the key) and the restarts |
| Browser checks | **38/38, twice in a row in the same page.** The new check: invalid keys (too short, too long, accented) refused in the page with nothing sent; a valid name and key saved; the access point restarts; the page shows the new name and reconnects; the key absent from `/api/config`; then back to `HYDRO-E5F6` and the derived key. At 375 px both buttons fit on one row with no horizontal scroll |
| Build | Both targets without warnings. Installed image **`.pio/build/esp32dev/firmware.bin`, 1,282,224 B, SHA-256 `11dbf4da23c0b6d33a24218a128799456129b47394f97e1e131f6271e0746f98`**, build `202610301400-30bfcb6a`. The embedded `/app.js`, decompressed from `src/generated/web_assets.h`, holds the overlay |
| Board and backup | `read_mac` a1:b2:c3:d4:e5:02. Two identical full reads: `flash_backups/hydro-node-a1b2c3d4e502-20261030-100612-{a,b}.bin`, SHA-256 `b1d21eda6590b6d6b75ac3d8ee1ef890e1c2fe78674577d78f6c393fd856b110`; their application slot is the `96d404b3…` image of §R7.11 |
| Write and boot | Application only, at 0x10000, hash-verified. Boot (console, read-only): `hydro-node1` up 353 ms after boot with the operator's key (compared in the private log, not printed); configuration loaded; outputs `0x00`; heap free 81,480 B, minimum 78,764 B, largest block 77,812 B; minimum free stack phec 3,924, control 6,388, async_tcp 7,684, loop 5,244 B. A Wi-Fi scan from the PC sees `hydro-node1`, WPA2-Personal, BSSID a1:b2:c3:d4:e5:03 |
| Log | `flash_backups/hydro-node-a1b2c3d4e502-boot-ap-page-20261030.log` (private: the key appears in it) |
| Not done | The overlay has not been used on the board itself: that needs a phone or laptop on `hydro-node1`. The HTTP checks and `tools/heap_watch.py` likewise |

### R7.13 The installed converter and the open Wi-Fi network (2026-11-17)

The operator installed the PHEC instrument and a 3.3–5 V UART-to-RS-485 converter with automatic
direction control (`Reference/17-nov-update/Updated_Commissioning_Prompt.md`; the specification file
beside it is identical to the 29 October one, already implemented):

| Terminal | Connected to |
| --- | --- |
| Converter VCC | ESP32 3V3 |
| Converter TX/TXD | ESP32 GPIO23 |
| Converter RX/RXD | ESP32 GPIO18 |
| Converter bus-side GND, instrument GND | shared system ground |
| Converter A+ / B− | instrument RS-485 A / B |
| Instrument VCC | its own 12 V supply |

Read as the module's input and output, TXD and RXD give ESP32 **TX = GPIO23, RX = GPIO18**
(`Serial2.begin(9600, SERIAL_8N1, 18, 23)`, RX first). Revision 7 had proposed the reverse
(TX 18 / RX 23) before the hardware existed. The converter's photo shows a MAX485 board whose direction
follows its TXD input, which fits that reading, but **only a valid reply from the instrument
confirms it**, and the software is built to show the difference.

| Change | Result |
| --- | --- |
| Sensor defaults | `auto_direction`, TX 23, RX 18, no DE/RE output (`sensorApplyInstalledWiring`). The electrode stays unconfirmed: pH and temperature are acquired and can qualify without it; EC, TDS and salinity keep their raw words and wait for K (host test `test_unknown_electrode_still_acquires_ph_and_temperature`) |
| Stored configuration | **Format 8**, same layout as 7. `completeMigration` replaces, once, a stored wiring that was never confirmed or still held TX 18 / RX 23, advances the sensor and configuration revisions, and reports `sensor_wiring` (from → to) to the page and console; a different confirmed wiring is kept and named. Five cases host-tested, with the electrode and pump calibration shown untouched. The COM4 board stores format 7 with the unconfirmed TX 18 / RX 23 default, so its first boot takes the installed wiring |
| Wiring evidence | The worker marks the wiring verified on the first CRC-valid frame (reply or Modbus exception) after the bus opens with it, prints `PHEC: valid reply … wiring verified` on the console, and the sensor document gains `hardware.verified_by_reply` and `installed_profile`. Communication shows « vérifié par réponse » or « déclaré, sans réponse »; the wiring overlay names the installed setup and warns that vendors label TXD both ways |
| TX drive | The UART TX pin runs at the ~10 mA drive setting (`GPIO_DRIVE_CAP_1`): ample for the short link to a logic input, and a bound on the current should the module's TXD prove to be an output |
| Open Wi-Fi | An SSID with no password is a saved network (it used to need both); `wifi-password -` clears the password on the console; the scan reports `open` and the chooser marks « ouvert ». AP fallback unchanged: the access point `hydro-node1` comes up 10 s after boot if `wifi-local` is not usable, and goes away 30 s after the station is stable with no client on it |
| Identity | `hardware_profile` = `esp32dev-hydro-node-v3-phec-rs485-autodir-tx23-rx18` (in `/meta`) |
| Tests | 181/181 host cases; fixtures regenerated, `gen_schemas.py --check` 104 up to date (registry `config_format_version` 8); 52/52 PC tests; session history 14/14; **38/38 browser checks, twice in a row** (the mock now has the installed wiring and an open `wifi-local`) |
| Build | Both targets without warnings. Candidate image **`.pio/build/esp32dev/firmware.bin`, 1,285,296 B, SHA-256 `999663b154f9fef59b16e566d6591b9431b32ebc9fd0a5486ff1abe86cd43588`**, build `202611171622-9b9db06f` |
| On the board | Installed on 2026-11-17, then superseded the same day by the commissioning fixes: §R7.14 |

### R7.14 Commissioning on the COM4 board (2026-11-17)

Authorized in the operator's commissioning prompt: identity check, backup, upload, launching the
app, "without another general upload-approval request". Pump power isolated (operator); dosing
stopped throughout.

| Step | Result |
| --- | --- |
| Board and backup | COM4 (CH340); `read_mac` **a1:b2:c3:d4:e5:02**, ESP32-D0WD-V3 rev 3.1. Read first over a non-resetting console: <br>• build `202610301400-30bfcb6a`, access point `hydro-node1`, no saved Wi-Fi <br>• loops off, no session, outputs `0x00` <br>• PHEC offline, stored wiring `auto_direction` TX 18 / RX 23 <br>Two identical full reads, `flash_backups/hydro-node-a1b2c3d4e502-20261117-130006-{a,b}.bin`, SHA-256 `daeb5c78b4086521542a78ac947958e809555d5464f84cf73fad4fb041a77478`. Their application slot is the `11dbf4da…` image (§R7.12), and the OTA selector boots slot 0. Before the corrective writes, two identical reads of the data partitions: `…-20261117-134502-{nvs-otadata,data}-{a,b}.bin` |
| First write and boot | `999663b1…` (§R7.13), application only, hash-verified. The first boot printed: <br>• `PHEC wiring: installed_converter (stored: auto_direction, TX GPIO18 / RX GPIO23)` <br>• `PHEC: valid reply from address 1 on TX GPIO23 / RX GPIO18 (auto_direction): wiring verified` <br>The stored wiring was replaced once, as designed. **The instrument's replies confirm the operator's reading of TXD/RXD**: with TX 18 / RX 23 the bus had stayed silent |
| Wi-Fi `wifi-local` | `wifi-ssid wifi-local` with no password: `[200] applied`; the station was up at 192.168.1.72 within 14 s. `/api/config`: `wifi_ssid wifi-local`, `wifi_password_set false`, `ap_ssid hydro-node1` (network revision 4) |
| App | `http://192.168.1.72/` is served by the board, and the dashboard is live (« En direct »). Capteur PHEC › Communication: <br>• address 1 and 9600 baud agree with the instrument's own registers (`0x9600`, parity code 0) <br>• reporting interval 0, « désactivé vérifié » <br>• TX/RX « GPIO23 / GPIO18 · Direction automatique · vérifié par réponse » <br>• electrode K « à confirmer » |
| Faults found | (1) **A panic** (reset reason `panic`) about 19 minutes after the first boot, with the page open. Nothing was listening on the console at the time, and continuous logging afterwards never saw it again. <br>(2) **The station's data path died.** After each connection the node answered for 12–118 s, then passed no traffic at all: no ARP reply, and 0 of 4 of its own pings to the gateway and to the PC. Meanwhile it stayed associated (RSSI updating, status `connected`) until the router dropped it minutes later, and the access-point fallback then cycled. <br>(3) **`ap on` withdrew the access point in the same pass**: an unsigned underflow in `apMayStop`. <br>(4) **A page reconnecting** took the free heap from about 56 KB to 16.8 KB |
| Diagnosis of (2) | Ruled out in turn, on the board: <br>• the blank-configuration `softAPdisconnect` (removed) <br>• the mode switch (a gateway check was added) <br>• Wi-Fi power save (the driver reported it off throughout) <br>• the page and the web server (it failed with the page closed and only a 2-s probe) <br>• the channel <br>• a second `wifi-local` access point (there is one BSSID, `a1:b2:c3:d4:e5:ff`, channel 6, 802.11g, open) <br>**Transmit power** decided it. Capped at 9.5 dBm on a fresh connection: 90 of 90 probes over 3 minutes. Raised to 18 dBm on the same connection: it failed again at +118 s. Lowered again: it came back. The likely cause is the 3.3 V rail sagging under full-power bursts with the RS-485 converter on it |
| Fixes | **Wi-Fi:** <br>• Transmit power ceiling `hw::kWifiMaxTxPowerQdBm` = 44 (11 dBm requested, 9.5 dBm reported). It is enforced after every mode change and connection and checked every 2 s; the console `wifi-txpower` changes it for one boot <br>• `apMayStop` and `apShouldServe` read a stamp later than `now` as "just now"; host test `test_an_access_point_raised_on_request_is_not_withdrawn_at_once` <br>• The access point takes the station's channel <br>• Stopping it: the mode switch alone, power save forced off, then four gateway pings. Only if none answers does the node re-associate, with the fallback held off 45 s while DHCP completes <br>• The node's first retry after a drop waits 30 s, leaving the driver's reconnection to go first <br>**HTTP:** <br>• a JSON reply over 1 KB that would leave less than 40 KB of heap is refused with `503 low_memory`; so is the WebSocket frame <br>• a page file is refused below 16 KB of heap <br>• the page retries `/api/config` and `/api/capabilities` <br>**Console:** `ping`, `wifi-proto`, and BSSID, channel and power in `status` |
| Installed image | **`.pio/build/esp32dev/firmware.bin`, 1,292,960 B, SHA-256 `1e8222b95055afbc4a2e625b90fd99f1e391dff741c1dbab8fa8220c773868fd`**, build `202611171953-f9d0afda`: the image below plus the sensor-revision fix. Application only, hash-verified, after two identical reads of the data partitions (`…-20261117-145536-*`). The image below, `7689dfcf…` (build `202611171933-8a223a69`), carries the soak, load and reboot results. Intermediate images written while diagnosing, all superseded: `72a38961…`, `e2728a5e…`, `05dd7b9c…`, `d43b0f66…`, `6921b611…`, `7a24d120…` |
| Soak | On `7a24d120…`, which has the same Wi-Fi code as the installed image (only the heap thresholds changed after it). The page was open on the sensor tab, a probe ran every 2 s for 5 min, and `ap on` was sent at +2 min. Result: **150 of 150** answered. The access point came up on channel 6, stayed 30 s and stopped, followed by `Station checked: the gateway answered 4 of 4 pings` |
| Load (installed image) | Six parallel readers of `/api/status`, `/api/config`, `/api/sensor`, `/api/sensor/diagnostics` and `/api/capabilities` for 30 s, with the page open: <br>• 291 answered and 180 refused with 503; no failure, no restart <br>• minimum free heap **17,404 B** (4,712 B under the earlier 24 KB reserve) |
| Decoded sample (after the reboot below) | seq 87, link online, state valid: <br>• **pH 9.43** (word 943, 0x03AF, quality ok) <br>• **temperature 23.1 °C** (231, 0x00E7, ok) <br>• EC, TDS, salinity: words 0x0000, quality `electrode_profile_unconfirmed` <br>Polls since boot: 87, 0 failed |
| Reboot and persistence (installed image) | Console `reboot` (boot 18734, reset `software`): <br>• configuration loaded, and `wifi-local` rejoined at 192.168.1.72 with the access point not raised <br>• transmit power capped, and `PHEC: valid reply … wiring verified` again <br>• 30 of 30 probes over 60 s <br>Saved sensor (revision 2): `auto_direction`, TX 23, RX 18, no DE, electrode `unconfirmed`, poll 1000 ms, timeout 300 ms. Saved network (revision 4): `wifi-local`, open; access point `hydro-node1` |
| Electrode K | The operator read **K = 1.0** from the electrode's label. It was set from the page (Capteur PHEC › Communication › « Modifier… », K = 1,0 cm⁻¹, « Vérifié sur l’étiquette » ticked): « Profil enregistré », « confirmé ». After the requalification: <br>• EC, TDS and salinity decode at 0.000 mS/cm, 0 ppm and 0 ppm (all words 0x0000), quality ok <br>• the EC gate is ready <br>• the electrode reads 0–2,000 µS/cm, 1 µS/cm resolution, ±20 µS/cm, standard 1,408 µS/cm <br>The EC word had read exactly 0 since the first reply. At about 14:58 it changed to a steady **1.562 mS/cm** (words 1562–1564): <br>• TDS 781 ppm, salinity 1,015 ppm, quality ok, both gates ready <br>• the temperature fell over the same minutes from 23.7 to 22.3 °C <br>This is consistent with the probe being placed in a solution. The profile survived a restart |
| Sensor revision fix | `bumpRevision()` had no case for the sensor object (revision 7). Its writes advanced only `config_revision`, so the sensor's `expected_revision` check never saw a concurrent edit, and records kept the old `revisions.sensor`. Now fixed, with a `static_assert` that every object is handled. On the board: re-saving K = 1.0 returned `revision 3` (it had stayed 2); the same write repeated with `expected_revision 2` was refused with **409** |
| State left | Monitor mode, loops off, no session, dosing not armed, every output commanded OFF. The clock is unsynced (no NTP host); set it from the browser. Minimum free stack: phec 3,176 / 5,120 B |
| Tests | 182/182 host cases; 38/38 browser checks, twice; `gen_schemas.py --check`, 104 up to date; 52/52 PC tests; both images without warnings |
| Logs | `flash_backups/hydro-node-a1b2c3d4e502-*20261117*.log` (private: the access-point key appears in them) |
| Not done | <br>• EC (1.56 mS/cm) not compared with the 1,408 µS/cm standard <br>• pH has stayed at 9.44, which is implausible for a nutrient solution: the electrode is uncalibrated, so calibrate it with buffers before relying on it <br>• no output tested <br>• The cause of the panic: not reproduced; heap exhaustion is the likeliest candidate, and replies are now guarded <br>• The supply itself: the transmit power cap is a mitigation |

### R7.15 The second board: revision 2.1 upgraded, captive portal (2026-11-19)

The operator asked for the program on a second machine with the same hardware. Its access point
was to be `hydro-node1` with a password they gave. They also asked:
- for `wifi-local`, with the node booting as an access point until they configure it;
- for open (passwordless) networks to be joinable;
- for the connection to be easy and seamless on a phone.

Pump power was isolated (operator).

| Step | Result |
| --- | --- |
| Board | COM7 (CH340). The console, read without a reset: the **revision 2.1 node** `lt-a1b2c3d4e501`, build `202609141336-b9159841`: <br>• on another network at 10.0.0.20, clock synced <br>• `ph_only_auto`, uncommissioned <br>• outputs `0x10` (circulation ON), operator password set <br>`read_mac` **a1:b2:c3:d4:e5:01**, ESP32-D0WD-V3 rev 3.1 |
| Backup | Two full reads, identical: `flash_backups/hydro-node-a1b2c3d4e501-20261119-130304-{a,b}.bin`, SHA-256 `3d3f188b0fdc6b6850ab244ce340b66e204d4cc7f5933ea17a01526c4852906e`. <br>• The partition table and bootloader are byte-identical to this build's <br>• The OTA selector boots slot 0, which holds revision 2.1 (1,194,016 B) <br>• `cfg` holds its settings <br>So only the application was written, and the migration runs on the board's own data |
| Firmware changes | **Captive portal:** while the access point is up, its DNS answers every name with the node (TTL 5 s). A request whose Host is a name other than `*.local`, for a path the node does not serve, gets a 302 to `http://192.168.4.1/`. These are the phone's connectivity checks, so the phone opens the application in its sign-in sheet. The portal stops with the access point. <br>**`wifi-forget` (console):** clears the saved network and the Wi-Fi driver's own flash record, which older firmware filled and `startStation()` would reuse. The node then serves its access point from boot. <br>**Page:** <br>• a node with no network says so in the alert bar, with « Choisir un réseau… » <br>• an open network hides the password field <br>• after success, the new address is a link, with the steps to rejoin that network; the access point stays while the device uses it |
| Tests | Both images build without warnings. **39/39 browser checks, twice**, including the new « réseau ouvert choisi depuis un téléphone ». The flow was walked through at 375 px with no horizontal scroll. Host cases are unchanged (`lib/` untouched) |
| Installed image | **`.pio/build/esp32dev/firmware.bin`, 1,297,696 B, SHA-256 `d642f00f523be4541e3305df7f8c68967374c1b9b2ee79ee1a0599f48d2966bd`**, build `202611191737-1b491676`. Application only, hash-verified |
| First boot | Configuration and ledger loaded; outputs `0x00`; TX power capped at 9.5 dBm. `PHEC: valid reply from address 1 on TX GPIO23 / RX GPIO18 (auto_direction): wiring verified`, so it is the same converter and instrument. Migration format 2 → 8, ledger 2: <br>• circulation `schedule_retired_output_off_choose_on_or_off` (was 06:00–20:00) <br>• reservoir to enter <br>• pH volumes: nothing to migrate <br>• analog calibration archived, read-only <br>The migrated network was not reachable at the capped power, so the default access point came up at 10 s |
| Access point | `ap-ssid hydro-node1`, then `ap-password …`: both `[200] applied`. The access point restarted in place with the requested key (checked in the private log, not printed) |
| Captive portal, on the board | Station put on `wifi-local` temporarily (192.168.1.71) while the access point was still up. From the PC: <br>• DNS at the node's address: `captive.apple.com`, `connectivitycheck.gstatic.com` and `example.org` all → **192.168.4.1** <br>• `/hotspot-detect.html` (captive.apple.com), `/generate_204` (connectivitycheck.gstatic.com), `/connecttest.txt` and `/success.txt` → **302 `http://192.168.4.1/`** <br>• the node's own address: unknown path 404, API 200; `/` under a foreign name serves the application <br>After the access point stopped (gateway 4/4): no DNS answer, the redirect a 404. 30/30 probes over 60 s; sensor valid, 194/0 polls |
| Final state | `wifi-forget` (driver record erased, network cleared), then `reboot`: `hydro-node1` up **391 ms after boot**, `wifi NO CREDENTIALS`, wiring verified again. A PC Wi-Fi scan (no connection): `hydro-node1`, WPA2-Personal/CCMP, BSSID `a1:b2:c3:d4:e5:04`, channel 1 |
| Logs | `flash_backups/board2-COM7-console-before-*.log`, `hydro-node-a1b2c3d4e501-console-20261119.log` (private: the access-point key appears in it) |
| Not done | <br>• **The phone flow on a real phone:** sign-in sheet, choosing `wifi-local`, rejoining it. Joining the access point from this PC would have cut its internet. Choosing `wifi-local` moves the access point from channel 1 to the router's channel 6, so the phone drops off for a few seconds and rejoins; the page reconnects by itself <br>• electrode K on this board <br>• circulation ON/OFF, reservoir volume, lights (unscheduled) <br>• no output tested |

### R7.16 The second board on a phone: chart, EC and page memory (2026-11-19)

The operator, on a phone over `hydro-node1`, reported:
- the EC value could not be seen;
- the pH was « out of bound » in the graph.

Pump power isolated (operator) for the writes below.

| Item | Result |
| --- | --- |
| Cause: pH | At phone width the chart got about **104 px** (the toolbar wraps to two rows inside a 190 px card in a viewport-height grid). The plot area was about 70 px, so pH 8.6 ran along the top edge, with the 5.6–6.0 band squeezed at the bottom. Reproduced in the mock with a new `/mock/phec?ph=` hook. The axis maths was right |
| Cause: EC | The board's electrode K is unconfirmed, so EC, TDS and salinity are not interpreted (by design). The EC card showed « — » with no reason, and only the TDS and salinity cards said why |
| Page fixes | <br>• At ≤ 760 px the chart has its own 240 px height; the dashboard rows size to their content, and the page scrolls <br>• Axis margin 12 % (was 8 %) <br>• Without K, the EC card says « Électrode K à confirmer » <br>• The alert bar says so too, with « Choisir K… », which opens the electrode profile editor <br>Browser check « EC sans constante K : la raison et le réglage » added (40 checks) |
| Page memory, measured | One cold page load from the PC at phone width, the board on `wifi-local`: <br>• **8 files, up to 6 at a time:** the free-heap low-water mark fell from 62.5 KB to **16.9 KB**. From the operator's phone over the access point it had fallen to 11.4 KB |
| Page memory, fix | `tools/build_web_assets.py` folds the page into **2 downloads**: <br>• `index.html` with both stylesheets inlined (the CSP allows inline styles) <br>• `/app.bundle.js`, the five scripts concatenated in order <br>The separate files are no longer embedded, and `web/` is unchanged (the mock serves it as before). Same cold load: low-water mark **44.4 KB** (from 72.8 KB at rest). One 503 from the reply guard during the startup burst, retried by the page |
| A first attempt that broke the page | Inlining the scripts too worked in the mock but **not on the board**: its CSP sends `script-src 'self'`, so the browser blocked the inline script and the page stayed blank. The mock sent no CSP, and that is why it passed. It was caught on the board, reflashed within minutes, and the page was never left that way. **The mock now sends the firmware's exact CSP** for `.html`, so such a page fails there too |
| Tests | 40/40 browser checks: on `web/` (three runs), and on the **exact embedded `index.html` + `app.bundle.js`** extracted from `web_assets.h`, under the CSP. A narrow pane (510 px) makes « éclairage » fail on both page forms alike; earlier back-to-back runs on one mock instance showed different one-off timing failures, and a fresh mock passed 40/40. Both images build without warnings |
| Installed | **`firmware.bin` 1,295,488 B, SHA-256 `aa05fbc6295bf0adbd7dbb9c5ebc84bd0a66cb5644b2420130b1215e84f74f20`**, build `202611191908-26535c28`. Before it, `164c0e8c…` (page fixes, separate files) and `eae65a74…` (the broken inline attempt) were written; the data partitions were backed up twice (`…-20261119-134316-*`). Verified on the board through `wifi-local`: <br>• the page is served as two files, styled, live (pH 8.63), with the K prompt and the 240 px chart <br>Then `wifi-forget` and reboot: `hydro-node1` up 395 ms after boot, no saved network, outputs `0x00` |
| Electrode K | **K = 1.0** at the operator's word (the same electrode as the first board). Set through `/api/config` with the board on `wifi-local` temporarily: `[200] applied`, sensor revision 1 → 2. Readings: <br>• **EC 0.332 mS/cm** (word 332, ok), TDS 166 ppm, salinity 215 ppm <br>• pH 8.62, 18.6 °C <br>• both gates ready <br>Then `wifi-forget`: `hydro-node1` only, no saved network, outputs `0x00`. An EC of 0.33 mS/cm reads like unfertilized tap water, for which pH 8.6 is plausible |
| Noted | pH band 5.60–**9.00** on this board: the maximum was raised from the page since the morning. pH and EC are uncalibrated |

---

The sections below are the record of revision 6 and earlier, kept unchanged except where noted.

## 0. What changed in revision 3

| Area | Change |
| --- | --- |
| Control model | Mutually exclusive `control.mode` replaced by **independent `ec_enabled` / `ph_enabled` loops**. `mode` is derived (`monitor` / `loops`) and kept only for records |
| EC | Fixed profile band replaced by an **ordered EC recipe**: phases with a duration in days, a target, and an A:B ratio applied to delivered **volume**. The working band is built around the active phase target |
| pH | Midpoint/setpoint removed from the operator flow: **`pH minimum` and `pH maximum`** only. No correction chases the middle of the band |
| Session | Baseline and startup-recipe phases retired. A grow session is created deliberately, **starts stopped**, and its recipe follows calendar time from its persisted start timestamp |
| Operator doses | Global manual mode and the eight latched outputs retired. A dosing pump runs only as **one finite ON interval** derived from the pump's calibrated flow, refused while automatic dosing runs |
| Bottles | `Remplir` sets the recorded amount to the configured capacity (absolute, never additive). Flow calibration is a measured **volume / time** pair; the rate is derived |
| Lights and circulation | Per-light schedule and a temporary override **until that light's next boundary**; circulation is a direct operator selection with no schedule and no dosing lease |
| Reservoir | Top-up, resulting volume, basis and confirmation age retired: one absolute `Volume actuel (L)`, where zero and unknown stay distinct |
| Interface | Nine tabs merged into **six** (Tableau de bord, Nutriments, Éclairage, Paramètres, Étalonnage, Connectivité), a blue/metallic-grey **dark** palette that does not follow the system setting, and a graph on a **fixed relative-time axis** |

### Revision 4 (2026-09-17), on top of the above

| Area | Change |
| --- | --- |
| Session controls | `Lancer une session` / `Arrêter` and the session's state, recipe, **active phase ratio**, elapsed time and both readings live once, in the global header, visible from every tab. « Tout arrêter » and « ? » are removed from the interface |
| Bottle settings | ONE overlay per bottle, opened by the same gear from Tableau de bord and Nutriments. It carries every operator-adjustable dosing setting; the global « Réglages du dosage » page is gone. `Doser` → `Injecter` |
| Dose strength | One shared `ec_dose_ml_per_l` (combined A+B) replaces the per-recipe `dose_ml_per_l`; pH corrections become `ph_up_ml_per_l` / `ph_down_ml_per_l`. A pair is scaled **together** to fit both bottles' `min`/`max_action_ml`, never one component alone, and never enlarged past a minimum |
| Time between doses | One `post_dose_wait_s` per bottle replaces `min_correction_interval_s` and `inter_stage_mix_s`. It blocks both bottles of its loop, applies between A and B, applies to injections, and survives Start/Stop and reboot |
| Committed A:B event | One trigger commits A **and** B. EC reaching the setpoint during A's wait does not cancel, resize or retrigger B |
| Calibration | Blocked while dosing runs or an injection is in flight, enforced in the controller. A read-only `Déclenchement du dosage` note states the real trigger durations and the real EC threshold |
| Lighting | Overrides HOLD until `Appliquer`; no expiry exists or is shown |
| Recipes | Up to five saved, one selected for the next session. A session snapshots the recipe it was created with |
| Telemetry | Each bottle carries an explicit `level_state` (`ok`/`low`/`empty`/`unknown`), and a `bottle_level_changed` event marks each transition once |
| Persistence | Config format 3 → 4, ledger format 3 → 4. Formats 1, 2 and 3 still decode and migrate once |
| Persistence | Configuration format 2 → **3**, dose ledger format 2 → **3** (adds the applied recipe phase). Formats 1 and 2 are still decoded and migrated once |
| PC wire | `manual_intervention_review_required` retired from the sample and health documents; `ec_loop_enabled` / `ph_loop_enabled` take its place. Four new event kinds |

### Revision 5 (2026-09-18), on top of the above

| Area | Change |
| --- | --- |
| Commissioning | A node with **no saved network** serves its own access point `Hydro-XXXX` from boot, with no waiting period and **no shipped credentials** (the development SSID is gone from the defaults; an empty SSID is now a valid shipped state, not a validation error) |
| Fallback | A configured node that cannot use its saved network raises the access point at a **boot-relative 10,000 ms deadline**, alongside the station (AP+STA), and keeps retrying the saved network at 30 s / 60 s / 120 s. A network that worked and then failed for **10 continuous seconds** does the same. No reboot in any of these paths |
| Fallback (defect fixed) | Before this revision the boot deadline also governed operation: once ten seconds had passed, *any* momentary loss raised the access point immediately, so the ten-second outage rule never applied. The two rules are now separate — the boot deadline stops governing as soon as the saved network has worked once this boot |
| Choosing a network | Connectivité → « Réseau… »: scan with signal strength, manual SSID, password, « Connecter ». Credentials are **candidates** tried for 20 s; the saved network is replaced only on success and preserved on failure. The access point survives ≥30 s of stable station **and** ≥30 s with no client. Unsupported authentication is named, not offered |
| Isolation | A network change never restarts a session, never cancels a committed B portion, never resets a budget and never touches the lighting or circulation overrides |
| Clocks | Every duration, wait, timeout and budget is monotonic; the calendar is used only for light schedules, the recipe phase and record timestamps. `time.source_kind` (`none` / `ntp` / `operator_browser`) is published |
| Clock recovery | « Utiliser l'heure de cet appareil » sets the node clock from the browser, showing the proposed time first; a node that already holds a valid clock requires a second, explicit confirmation |
| Offline sessions | A session can be created with **no clock at all** (monotonic anchor + boot sequence) and is **dated, not restarted**, when a clock arrives in the same power-on. A session that already has a calendar anchor is never measured against the monotonic one, so losing the clock cannot rewind it through completed phases |
| Unknowable age | A monotonically anchored session that survives a power cut reports `age_basis: "unresolved"`, publishes `session_day` / `remaining_days` as `null`, retains its last applied phase, and offers « Âge de la session… ». The answer becomes a real start date; committed pairs are never rewritten |
| Persistence | Ledger format 4 → **5** (session monotonic anchor and age basis); configuration format 4 → **5** (retires `network.ap_auto_first_boot` and `network.ap_timeout_min`, whose bytes are consumed from older bundles). Earlier formats still decode and migrate once |
| Retired | The on-demand maintenance access point `hydro-<mac6>-maint` and its two settings; the refusal to create a session while the clock is unusable |

### Revision 6 (2026-09-18), on top of the above

Implements `Reference/17-sept-update/late_night_push/claude_hydroponics_revision_05.md`. The note is
named "revision 05"; it is recorded here as **revision 6** because the unnumbered access-point and
offline-timing note of the same night was already delivered as revision 5.

| Area | Change |
| --- | --- |
| Session lifecycle | **Arrêter now ends the session and prepares phase 1**; **Départ** starts a fresh one. The create / Start / Stop(pause) / end model is gone from every path: `kOpCreateBatch`, `kOpEndBatch`, `kOpPause` and `kOpResume` answer `retired_command`, and the `/api/batch create`/`end` and `/api/control pause`/`resume` actions answer `400 retired_action`. The `paused` phase is never entered |
| What a reset preserves | Recipe, loops, reservoir, bottles, calibrations and dosing parameters, **and the accounting**: consumption, the hourly and daily budgets (ledger buckets, outside any session) and any post-dose wait still owed. Only the per-session total restarts. Lights and circulation are untouched, and a network change is not a stop |
| Loop selection | The pH and EC **reading cards** are the only loop switches, and only while stopped. A new `kOpSetLoops` carries the **desired** state of both loops rather than a toggle, so two clients converge; `canApplyConfig` also refuses a `control` object that changes `ec_enabled`/`ph_enabled` while a session runs |
| Header | `Lancer une session` → **Départ**; `Phase 1/3` → `Phase 1`; `A:B 1:1` → `1:1`; the pH/EC value badges become **text-only selection indicators** (green, blue, or muted grey), not clickable and carrying no measurement. After Arrêter the elapsed time shows `—` and phase 1 is prepared |
| Tabs | `Paramètres` → **Réservoir**: the absolute volume and circulation, nothing else. `#control`, `#params` and `#settings` redirect there. The loop settings moved behind the gear on each reading card, together with that loop's trigger note |
| Éclairage | Lumière 1 above Lumière 2 in one centred, width-bounded column; `Appliquer` becomes **Schedule**, between `Forcer ON` and `Forcer OFF`. Exactly one of the three is selected and names the command source; `Schedule` stays highlighted through the scheduled OFF period, and an invalid draft releases nothing |
| Étalonnage | Two centred cards; the permanent red `Arrêter le dosage pour étalonner` is replaced by a message shown only on an attempted edit or capture, beside it. The fields are `readonly` rather than `disabled` so the attempt is detectable; the controller refuses the write regardless. `Déclenchement du dosage` is gone from this tab |
| Connectivité | Exactly four cards in a 2 × 2 grid: Réseau, Horloge, Journalisation PC, Système. The sensor and readiness cards are removed as duplicates of what the calibration page and the header already say |
| Bottle colours | One colour per **role** (A amber, B cyan, pH+ pink, pH− coral) on the level bar and a border accent, in both Tableau de bord and Nutriments. Identity is the role, not the editable name, and low/empty stay written |
| Injection marks | The graph draws a small pulse per commanded ON interval in a narrow bottom band, from the node's own start/end events. `RecentEvent` gains millisecond timestamps and the commanded ON duration, and the bounded batch grows from 6 to 10 entries, so an injection shorter than the telemetry period is not missed |

## 1. Summary (revision 6; revision 7: §R7.2)

| Area | Status |
| --- | --- |
| Firmware `esp32dev` and simulation `esp32dev_sim` | Built; no compiler warnings |
| Portable core (`lib/hydro_core`: controller, output arbiter, bottle inventory, records, live profile, configuration, ledger, requests, access-point timing) | Host-tested: **140 test cases in 7 suites, all passed** |
| Wire contract (schemas, registry, fixtures from the real serializers) and PC handoff | **48 Python tests passed**; generated artifacts up to date |
| Browser modules and web interface | 14 session-history tests and **30 browser-harness checks** passed (twice in a row, the second without reloading); syntax checked; mock-browser walkthrough (§9) found and fixed eight defects |
| Access-point and outage timing | Host-tested against a **simulated boot clock** (`hc_net_timing`): 5 test cases covering the immediate unconfigured access point, the 10,000 ms boot deadline, the 10 s outage rule, the 30 s + 30 s teardown and the bounded backoff. **The radio itself is not exercised** |
| Local web authentication | **Disabled by build configuration** (`HYDRO_WEB_AUTH=0`): any client that can reach the node can operate it. Stored credentials untouched (§9) |
| Services in `src/` (sensors, control task, actuator, MQTT, time, Wi-Fi, web, auth, OTA) | Built only; not executed anywhere |
| Migration from a stored revision-2 configuration and ledger | Host-tested against a literal format-2 fixture; **not exercised on the board's own stored data** |
| Real hydroponics board | Runs the 2026-09-14 image. Outputs, sensors, calibration and dosing not tested |
| PC collector, long duration | Not tested |

## 2. Reproducible commands

```powershell
pio run -e esp32dev
pio run -e esp32dev_sim
pio test -e host_test
powershell -NoProfile -ExecutionPolicy Bypass -File tools/gen_fixtures.ps1
python tools/gen_schemas.py --check
python -m unittest discover -s pc_integration/tests -v
node --check web/app.js web/chart.js web/labels.js web/session_history.js
node tools/web_tests/session_history.test.js
node tools/web_mock/server.js            # then http://localhost:8787 (simulated API)
# in that page's console: load /mock/tests/browser_checks.js, then
#   await window.hydroChecks.run()       # 38 interaction checks (revision 7, access point included)
```

Toolchain: PlatformIO espressif32 6.11.0, Arduino-ESP32 2.0.17 (ESP-IDF 4.4.7), xtensa GCC 8.4.0;
host tests with platformio/windows_x86 1.2.0 (MinGW GCC 5.1) and Unity; Python 3.13.3 (jsonschema
4.26.0 present for the optional schema cross-check); Node.js 24.18.0. Object sizes were read with the
toolchain's GDB from each `firmware.elf`.

## 3. Builds and flash budget

| Build | Static RAM (.data + .bss) | Flash used (PlatformIO) | `firmware.bin` | Free in the 1,572,864 B slot |
| --- | --- | --- | --- | --- |
| `esp32dev`, last build before revision 2.1 (2026-09-13) | 87,576 B (26.7 %) | 1,243,037 B | 1,249,616 B | 323,248 B (20.6 %) |
| `esp32dev`, revision 2.1 | **78,808 B (24.1 %)** | 1,187,437 B | **1,194,016 B** | **378,848 B (24.1 %)** |
| `esp32dev_sim`, revision 2.1 | 78,740 B (24.0 %) | 1,181,653 B | 1,188,224 B | 384,640 B (24.5 %) |
| `esp32dev`, web revision 2026-09-15 | **79,160 B (24.2 %)** | 1,207,821 B | **1,214,400 B** | **358,464 B (22.8 %)** |
| `esp32dev_sim`, web revision 2026-09-15 | 79,092 B (24.1 %) | 1,201,877 B | 1,208,480 B | 364,384 B (23.2 %) |
| `esp32dev`, **revision 3** | **78,888 B (24.1 %)** | 1,178,229 B | **1,184,800 B** | **388,064 B (24.7 %)** |
| `esp32dev_sim`, **revision 3** | 78,820 B (24.0 %) | 1,172,321 B | 1,178,896 B | 393,968 B (25.0 %) |
| `esp32dev`, **revision 3 + pump timing settings** | **78,888 B (24.1 %)** | 1,179,829 B | **1,186,400 B** | **386,464 B (24.6 %)** |
| `esp32dev_sim`, **revision 3 + pump timing settings** | 78,820 B (24.0 %) | 1,173,921 B | 1,180,496 B | 392,368 B (24.9 %) |
| `esp32dev`, **revision 4** | **83,464 B (25.5 %)** | 1,190,349 B | **1,196,928 B** | **375,936 B (23.9 %)** |
| `esp32dev_sim`, **revision 4** | 83,396 B (25.5 %) | 1,184,497 B | 1,191,072 B | 381,792 B (24.3 %) |
| `esp32dev`, **revision 5** | **85,752 B (26.2 %)** | 1,201,717 B | **1,208,288 B** | **364,576 B (23.2 %)** |
| `esp32dev_sim`, **revision 5** | 85,684 B (26.1 %) | 1,195,761 B | 1,202,336 B | 370,528 B (23.6 %) |
| `esp32dev`, **revision 6** | **86,640 B (26.4 %)** | 1,208,177 B | **1,214,752 B** | **358,112 B (22.8 %)** |
| `esp32dev_sim`, **revision 6** | 86,572 B (26.4 %) | 1,202,185 B | 1,208,768 B | 364,096 B (23.1 %) |

Measured change for `esp32dev`, revision 2.1 against the build before it: static RAM −8,768 B
(−10.0 %), image −55,600 B, slot margin +55,600 B.

The 2026-09-17 row is the same firmware with the pump-timing editors added to the embedded page: no
C++ changed, so static RAM is identical and the image grows by **+1,600 B** of `app.js` and
`app.css`.

Measured change for **revision 4**: static RAM **+4,576 B**, image **+10,528 B**. The RAM comes from
the collection of five recipes (held twice, in the live bundle and in the scratch copy used to
validate a write) and from the grow session's recipe snapshot in the ledger. The persisted blobs
themselves still fit the existing 2,048-byte buffers, which `test_persisted_blobs_fit_their_buffers`
now measures with the largest valid configuration rather than assuming. **This is the one figure to
re-measure on hardware:** revision 2.1 observed a 25.6 KB free-heap minimum, and 4.6 KB of that
headroom is now static.

Measured change for **revision 6** against revision 5: static RAM **+888 B**, image **+6,464 B**.
The RAM is the enlarged event batch (`kRecentEvents` 6 → 10, each entry carrying a 64-bit monotonic
timestamp and the commanded ON duration), held twice as usual. The image is the two new operator
commands, the reworked page (loop overlays, the Réservoir tab, the three lighting controls, the
pulse band) and its stylesheet. Nothing was added to the node's stored state: the injection marks
are drawn in the browser from a bounded batch of events the node already emitted, and no history
store was created for them.

Measured change for **revision 5** against revision 4: static RAM **+2,288 B**, image **+11,360 B**.
The RAM is the Wi-Fi state machine's own state — the scan table (16 rows of SSID, RSSI and a support
flag), the candidate's staged credentials, and the network fields added to the shared snapshot, which
is held twice (live and web render copy). The image growth is the scan and candidate logic, the new
`/api/wifi/*` and `/api/time` endpoints, and the network and clock cards in the embedded page.
**Together with revision 4 this is now 6,864 B of static RAM added since revision 2.1, against a
25.6 KB free-heap minimum observed then — re-measuring the heap on hardware is the single most
important physical check**, and the Wi-Fi scan buffers make it more urgent, not less, because they
are allocated while the radio is already at its most memory-hungry.

Measured change for **revision 3** against the web revision of 2026-09-15: static RAM **−272 B** and
image **−29,600 B**. The retired startup recipe, scheduled feeding and global manual mode removed
more code than the recipe phases, the per-loop status and the new interface added; the slot margin
is the largest it has been.

Measured change for the **web revision of 2026-09-15** against revision 2.1: static RAM **+352 B**
(the bounded six-entry action-outcome projection added to the control snapshot, held in the shared
state and in the web render copy), image **+20,384 B**, slot margin −20,384 B (22.8 % still free).
The web interface is now **10 files, 90,932 B gzip-compressed** in the image (7 files and 68,648 B
before): the page was split into `labels.js`, `chart.js` and `session_history.js`
beside `app.js`, and gained the keyboard registry, the combined chart and the draft/conflict model.
Nothing was added to the ESP32's runtime data: no telemetry buffer, no flash write, and the graph's
one-hour history lives only in the browser.
`tools/check_app_size.py` fails the build if the image does not fit a slot and warns below 10 % free.

The record of 2026-09-13 reported 74,312 B of static RAM; a later boot-memory fix (large objects
allocated in each service's `begin()`, several small copies made static) raised it to the 87,576 B of
the "before" build above, which is the build revision 2.1 started from.

## 4. Partition layout (`partitions/hydro_4mb.csv`, 4 MB flash, unchanged)

| Partition | Type | Offset | Size | Use |
| --- | --- | --- | --- | --- |
| `nvs` | data/nvs | 0x9000 | 20 KiB | Wi-Fi driver, secrets namespace, identity counters; same offset as the validated firmware |
| `otadata` | data/ota | 0xE000 | 8 KiB | OTA boot selection |
| `app0` | app/ota_0 | 0x10000 | 1536 KiB | Application slot A |
| `app1` | app/ota_1 | 0x190000 | 1536 KiB | Application slot B |
| `cfg` | data/nvs | 0x310000 | 32 KiB | Versioned configuration bundle |
| `ctrl` | data/nvs | 0x318000 | 64 KiB | Dose ledger, batch progress, output-mode state, bottle inventory |
| `journal` | data/spiffs | 0x328000 | 864 KiB | **Reserved, unused** since revision 2.1: never mounted, formatted or written; kept so the table and offsets never change |

The flash size itself comes from the board manifest; confirm it with `esptool flash_id` during the
first supervised session (README §2).

## 5. RAM, tasks, queues and flash writes

Boot-time application heap, **computed** from object sizes measured in each ELF and the allocation
sites in the sources. Not included: Wi-Fi, lwIP, TCP and mDNS buffers, requests in progress (bodies up
to 4,096 B), the `esp_timer` system task, and small mutexes.

| Allocation | Before (2026-09-13 build) | Revision 2.1 |
| --- | --- | --- |
| `hc::Engine` | 14,664 B | 13,496 B |
| `hc::RequestCache` | 5,664 B | 3,776 B |
| `hc::HistoryCache` (RAM graph history) | 22,692 B | removed |
| `hc::Journal` + `journal::Outbox` | 15,896 + 5,160 B | removed |
| Render buffers | HTTP 10,240 + WebSocket 8,192 B (their state and configuration copies were static) | one shared 16,384 B buffer + `SharedState` 1,792 B + `ConfigBundle` 1,072 B = 19,248 B |
| Task-local configuration copies (journal, actuator) | 2,192 B | removed |
| MQTT (scratch, client buffers and object) | 10,968 B, always | 18,121 B **only while PC logging is enabled** (scratch 7,169, buffers 768 + 7,424, client 216, configuration 1,072, two sample slots 1,472) |
| Queues | control 12 × 224, observation 1 × 40, journal 12 × 472, actuator 4 × 16, ACK 4 × 260 = 9,496 B | control 8 × 248, observation 1 × 40 = 2,024 B; with PC logging also events 8 × 232 and system events 4 × 144 = 2,432 B |
| Task stacks | actuator 4,096, sensor 4,096, control 8,192, journal 8,192, MQTT 8,192, AsyncTCP 8,192, Arduino loop 8,192 = 49,152 B | sensor 4,096, control 8,192, AsyncTCP 8,192, Arduino loop 8,192 = 28,672 B; MQTT 8,192 B with PC logging |
| **Total** | **154,316 B ≈ 150.7 KiB** | **67,216 B ≈ 65.6 KiB** with PC logging off; **95,961 B ≈ 93.7 KiB** with it on |

Computed reduction: −87,100 B (−56 %) with PC logging off, −58,355 B (−38 %) with it on.

| Item | Before | Revision 2.1 |
| --- | --- | --- |
| Application tasks | 7 | 4, plus MQTT only while PC logging is enabled |
| Application queues | 5 | 2, plus 2 only while PC logging is enabled |
| Measurement history in RAM | 720 points + 64 events on the node | none on the node (browser tab only) |
| Telemetry flash writes | continuous journal writes (≈39 B/s of samples) | none |
| `ctrl` NVS writes | dose intent/outcome, batch transitions | the same, plus inventory edits, manual-run start and stop, and at most one checkpoint per 60 s per latched pump |

Runtime instrumentation: the console command `tasks` and `/api/status` (`system.tasks`) report each
task's stack size and minimum free stack; `/api/status` and `/health` report free, minimum and
largest-block heap. **None of these runtime values has been observed on the board.** Acceptance
on hardware, after 24 h with two browser tabs, PC logging on and some manual-mode use: minimum free
heap ≥ 40 KiB, largest free block ≥ 16 KiB, and every task keeping at least 1 KiB of stack.

## 6. Message sizes

| Message | Size |
| --- | --- |
| Sample JSON | 2,726–4,432 B in the fixtures; worst case 6,449 B with every list full and every bottle uncertain (limit 7,168 B) |
| Event JSON | 492–1,093 B in the fixtures (limit 3,072 B) |
| `/meta`, `/health`, `/availability`, last will | 2,861 B, 1,105 B, 238 B, 132 B (fixtures) |
| Collector heartbeat | 224–229 B (limit 512 B) |

With PC logging on, one sample every 5 s is about 0.6–0.9 KB/s on the LAN; nothing is stored on the
node.

## 7. Host tests: `pio test -e host_test` (140 test cases, all passed)

**test_engine (32)** — the scenarios the revision-3 brief asks for, plus the durability protections
kept from revision 2:

*Independent loops.* pH-only operates without EC (no EC calibration, EC reading absent) · EC-only
operates without pH (no pH calibration, pH reading absent) · a lost EC reading blocks EC only, with
`measurement_unavailable`, while the pH loop keeps correcting · both loops enabled never command two
pumps at once · disabling the EC loop cancels its pending work and leaves the session and the pH loop
running.

*EC recipe.* The recipe advances 0.6 → 1.4 → 1.5 mS/cm on simulated grow-session calendar time, one
`ec_phase_advanced` event per transition, then holds its final phase instead of restarting · **1:1
and 150:100 are volume proportions**: on pumps calibrated at 2 and 4 mL/s, a 10 mL correction gives
2500/1250 ms at 1:1 and 3000/1000 ms at 150:100 — equal ON times would mean the ratio had been
applied to time · EC above the phase target never adds nutrients (`above_target`) · a lost clock
exposes `phase_timing_unknown` and keeps the last phase index instead of restarting phase 1, and no
EC dose is issued while it is unknown.

*pH band.* Inside the band nothing is requested, the loop reports `in_band`, and the published pH
target is **null** — the value used (5.95) is deliberately far from the midpoint · persistent high pH
gives one down pulse, then waits through mixing, stability and the correction interval.

*Session lifecycle.* Start is idempotent and does not reset the session · Stop clears pending work
and keeps the session, its identity and both loops' `dosing_stopped` reason · Start never creates a
session, and a second create with a different request id is refused while one is active · a new
session starts stopped and doses nothing before Start · a reboot keeps the session identity and its
recipe phase, enters `recovery_hold` and replays no dose · a reservoir change does not reset the
recipe phase · a zero reservoir blocks EC dosing.

*Operator doses.* The duration comes from the calibrated flow with no arming step, and **33 mL at
16.5 mL/s is a 2000 ms interval** · a dose is refused while automatic dosing runs and accepted once
it is stopped · Start is refused while a dose runs (`manual_dose_running`) · a second dose is refused
rather than queued, and no queued dose runs later · stopping a 40 mL dose after ~5 s deducts only the
part that ran · `Remplir` sets the recorded amount to the capacity, cannot exceed it on a second
click, and commands no pump.

*Durability and protections.* An intent write failure never commands ON and holds · power loss after
the intent and before the outcome is uncertain, in `recovery_hold` · a tiny demand is not rounded up
to the minimum reliable pulse · an empty bottle inhibits the automatic dose (`bottle_empty`) · the
circulation requirement blocks dosing with `circulation_off` and the engine never requests
circulation itself · stop is idempotent · OTA stops a running dose and a failed OTA requires a
review.

**test_foundation**, on the settings this interface writes:
`test_installation_json_pump_timing_from_the_overlay` applies the exact `installation` object the
bottle overlay produces — three untouched pumps reduced to their instance, the fourth carrying its
calibration pair, both pulse bounds and the four volume limits, plus the pH correction volume — and
asserts the derived rate, that the pump becomes plannable (`planVolumePulse` returns a 2000 ms
interval for 33 mL), that a null really unsets a bound and makes the same pump refuse every dose
(`kDosePulseRangeUnset`), and that each rule the overlay checks locally — one bound alone, a minimum
above the maximum, a per-dose limit above the hourly one, a pH correction above that pump's
per-action limit, zero daily corrections — is refused by the controller too, on a scratch bundle the
way `control_service` does it, leaving the live configuration untouched.

## 8. Contract and PC handoff: `python -m unittest discover -s pc_integration/tests -v` (48 passed)

* 64 records generated by the firmware serializers cover every record kind (sample + 41 event kinds);
  identities are unique; 10 invalid records and 3 invalid collector heartbeats fail with their expected
  error codes; the four retired kinds are refused.
* The JSON Schemas and the parser accept and reject exactly the same 83 fixture files (records, status
  documents, heartbeats); `tools/gen_schemas.py --check` confirms the registry, schemas and fixture
  copies match the firmware sources.
* Parser edge cases: full unsigned 64-bit `record_seq` range, duplicate keys, NaN/Infinity, per-kind
  size limits, encoding errors, cross-field rules (including output-ownership consistency, unknown
  bottle quantities never zero, bottle slot order); registry declares QoS 0, no ACK, no commands.
* Collector heartbeat: builder reproduces the fixture bytes; the node's readiness rule (ready, database
  ready, profile accepted); rejections.
* Normalization: exact decimals, per-channel times, disabled EC as null with a reason, stale channels
  keeping their original time, ownership and eight outputs in sample state, bottle rows keeping unknown
  quantities unknown, action rows, coverage gaps reported and never filled.
* Storage with SQLite: committed when `handle` returns; identical duplicates stored once; conflicts
  recorded; identity-less records rejected; invalid content stored raw or discarded by policy; every
  valid fixture stored with typed rows; unchanged bottle states not stored again (and stored again
  after a restart); maximum `record_seq` exact; store health; a database from the earlier harness gains
  the new columns without losing rows. The harness subscribes to records at QoS 0 and never to `/ack`
  or `/commands`.
* Live-contract watch: sequence gaps and new boots are observations; regressions, records from a
  previous boot, bursts and late samples are findings.
* `run_harness.py` and `publish_fixtures.py` import without paho-mqtt (not installed); the MQTT paths,
  the PostgreSQL store and the SQL file were not executed.

## 9. Web interface

Evidence level for everything in this section: **mock browser**. It exercises the real
`web/` assets in a Chromium-based pane against `tools/web_mock/server.js`, a simulated node API. It
proves nothing about the ESP32's own web server, its WebSocket push, or any physical output.

### 9.1 Automated checks

* `node tools/web_tests/session_history.test.js` — **14 of 14 passed**: one point per acquisition
  cycle rather than per push; an acquisition outage while snapshots keep arriving becomes a gap; a
  per-channel stall (EC moving while pH does not) leaves pH null rather than refreshed; invalid and
  stale readings kept but drawn apart, unknown never zero; a reading older than `max_sensor_age_ms`
  is not valid; EC disabled leaves pH normal and EC absent; a restart breaks the line; an
  out-of-order snapshot is rejected; **two hours of synthetic samples at both 2 s and 1 s leave only
  the last hour**, within the capacity and the ~97 KiB bound; history expires during disconnection
  with no new data; markers bounded and pruned; **no export helper exists on the module**.
* `tools/web_tests/browser_checks.js` — **30 of 30 checks passed** in the pane, driving the real DOM,
  real key events and real requests:
  * the retired surface is gone from every tab: no manual mode, no « Reprendre les programmes », no
    GPIO17 or spare output, and none of the removed dashboard panels (« Action en cours »,
    « Sorties commandées », « Lot et volume », « Zones du profil », the window/point-count note, the
    global low-bottle banner);
  * no authentication surface and `enabled:false` reported; no measurement export anywhere (text,
    download triggers, module, route);
  * exactly six tabs in the documented order, with an absorbing tab for each retired route; keys 1–6
    select them, and a digit typed into a dose field or a light time does **not** change tab and does
    not steal focus;
  * the overview has exactly two routine buttons (Start, Stop), a readable band or target beside each
    reading, one chart, and four bottle indicators each with a blue bar and a percentage, quantity or
    `Inconnu` — an unknown quantity is never shown as 0 %;
  * the relative-time axis: `Live` at 0, `t-1min` at −60 s, `t-2min` at −120 s, a tick step that is a
    whole number of minutes and **does not change as time passes**, three scopes only, and no
    navigation arrows, live-follow control or band selector;
  * Nutriments shows four cards with no document scrolling, no GPIO or internal pump id on the main
    card, and every card carries a gear, a bar, `Remplir`, a dose field and `Doser`;
  * a measured dose: an empty volume produces a local error beside the field; a valid volume starts
    with one click and no confirmation, turns that card's button into `Arrêter`, disables every other
    card's dose action and that card's `Remplir`, and stops on `Arrêter`; `Remplir` then updates the
    level without a dialog and a second click does not exceed the capacity;
  * the bottle overlay holds exactly the intended fields — name, capacity, current quantity, flow
    calibration, the two pulse durations and the four volume limits — recomputes `33 mL / 2 s =
    16,5 mL/s` as the numbers are typed, shows the pump and GPIO as read-only text with no editable
    GPIO, and closes on Escape/Annuler without saving;
  * the pump timing on that same overlay: the node’s values are shown as they are (200 ms, 30000 ms,
    60/200/800/2000 mL), a single pulse bound, a minimum above the maximum, a per-dose limit above
    the hourly one and a pH correction larger than the per-dose limit are each refused **before any
    write** with the reason beside the Save button, a valid change reaches the node, and the shared
    `Réglages du dosage` carries the daily pH-correction limit and refuses zero; the pH correction
    volume appears only on a pH pump’s card;
  * Éclairage shows two light cards and one circulation card; times are 24-hour (never AM/PM);
    identical ON and OFF times are refused with a message beside the card and no dialog; `Forcer ON`
    becomes visibly active with its expiry, and clicking it again releases it;
  * the two loop switches are independent — disabling EC leaves the pH switch untouched — and no
    mutually exclusive mode selector remains;
  * the reservoir is one `Volume actuel (L)` field with none of the retired water-event fields, and
    an empty value is refused locally;
  * the recipe editor lists phases with duration, EC target and ratio, adds a phase defaulting to
    **7 j**, gives each phase a removal control, and shows the effective ratio including
    « hérité »;
  * Étalonnage shows sensor cards with `Capturer` beside each point and the placement instruction,
    no pump-flow editor, no operator-entered calibration id, and no raw `null` on screen;
  * Connectivité shows the five health groups plus per-function readiness, without the retired
    commissioning matrix or boot-id clutter, and distinguishes the broker from the collector;
  * no `/api/history`, `/api/events` or `/api/export` request reaches the node while browsing;
  * the session controls and the session's state are visible on **every one of the six tabs**, exist
    exactly once, carry the labels `Lancer une session` and `Arrêter`, and announce the **active
    phase's** ratio rather than the recipe default; « Tout arrêter », « ? » and the global dosing
    settings are absent from the interface, and neither routine action opens a confirmation;
  * elapsed grow time at the stated boundaries, against the page's own formatter:
    `<1h` under an hour, `1h` at one hour, `1.5h` at 90 minutes, `23.9h` at 23 h 59 (truncated, not
    rounded into a day), `1j` at 24 h, `2j` at 48 h, `32j` at 32 days, `—` with no session;
  * `Quantité actuelle` writes through: 650 mL is stored and read back, **zero** is stored as an
    empty bottle with `level_state: "empty"`, a value above the capacity is refused beside the field
    with the overlay still open, and the node itself returns 409 for a correction attempted while
    dosing runs;
  * the same gear on the Tableau de bord and in Nutriments opens the same overlay with the same
    title, the same fields and the same values; the shared A+B amount reads identically under A and
    under B; every manual action button says `Injecter`;
  * a bottle's overlay carries its preferred amount with the millilitres it comes to at the current
    reservoir volume, its per-dose bounds, its post-dose wait, the loop's trigger duration, the
    cumulative limits and the pulse durations, each shared value labelled by its scope, and each of
    the controller's rules refused locally before any write;
  * an injection that has just run refuses the next one with the post-dose wait, and does not queue
    it;
  * a forced light shows no expiry, stays forced when the button is pressed again and when the time
    fields are edited, and returns to its schedule only on `Appliquer` — including with the times
    unchanged;
  * the recipe selector lists the saved recipes, says the selection is for the next session, offers
    creation, and the editor no longer carries a dose strength;
  * **everything the page loads comes from the node**: every script, stylesheet, image and font URL
    in the document is same-origin and answers 200. The check earns its keep — it caught a stray
    404 `<script>` tag injected by the test runner itself before the suite was run cleanly;
  * **the access point is presented as a working state**: « Point d'accès · aucun réseau enregistré »
    for an unconfigured node and « Point d'accès · réseau enregistré indisponible » for a fallback,
    each with `192.168.4.1` as the address, no word suggesting a failure, and all six tabs still
    reachable while it is up;
  * **a network is chosen without a reboot**: the scan fills the list with signal indicators, an
    unsupported authentication is listed disabled and named, a wrong password leaves the overlay
    open with « Mot de passe refusé » and the saved network untouched, the right one reports
    « Connecté à LocalT » with the access point still active, and no confirmation dialog appears;
  * **the clock is set from the browser**: « Heure à régler » is announced, the proposed time is
    shown before confirming, the result is attributed to the browser, and a second attempt on a
    valid clock asks « Remplacer… » first;
  * **an unresolved session age is asked for, not invented**: « âge à confirmer » is shown,
    `session_day` is null rather than 0, the progression is held, the correction button appears,
    and entering 9 days turns the basis into `calendar` and removes the button.

  * **Arrêter termine la session, Départ en lance une neuve**: a second Départ does not replace the
    running session; Arrêter ends it, stops dosing, prepares phase 1 and clears the elapsed time to
    `—`; a repeated Arrêter is harmless; the four retired routes each answer **400 `retired_action`**
    (the probe sends the node's own anti-CSRF header, so it tests the retirement and not the guard
    beside it); and the next Départ produces a **different session identity**, at phase 1, with an
    elapsed time under two minutes;
  * **boucles choisies sur les cartes de lecture**: no loop switch exists anywhere else; the card
    body changes that loop and leaves the other alone; the gear opens the loop's settings — the pH
    band for pH, the recipe for EC, each with its own trigger note — without changing the selection;
    and while a session runs the card changes nothing and says why;
  * **éclairage : pile centrée, Forcer ON / Schedule / Forcer OFF**: Lumière 1 is above Lumière 2 in
    one bounded column; the three controls appear in that exact order with no second `Appliquer`;
    invalid times release no override and claim nothing; and returning to the schedule leaves
    exactly one control selected, `Schedule`;
  * **impulsions d'injection sur le graphique**: an A:B event produces two separate marks of 1,400 ms
    and 900 ms with a real gap between them, a **300 ms** injection is captured at its true width
    (the case a two-second poll of the ON flag would miss entirely), every mark has a start, an end
    and a pump, and no two marks share an identity.

The suite was run **twice in a row, the second time without reloading the page**, to show the checks
leave the interface in a state they can run from again. Both runs: 30 of 30. The only console errors
during a clean run are three HTTP status lines (410, 409, 409) from the checks that deliberately
exercise the node's rejection paths — a replayed request id and a stale boot id.

### 9.2 Manual walkthrough

* Layout inspected in the pane at desktop width and at **430×820**: the six tabs fit without
  document-level scrolling on the conduct pages, the chart takes the remaining height, and the
  narrow layout stacks (readings, then Start/Stop, then chart, then a two-column bottle strip)
  instead of clipping controls.
* The dark palette holds **with `prefers-color-scheme: light` emulated in the pane** (`body` stays
  `rgb(11, 14, 19)`): metallic blue-grey surfaces, blue reserved for primary actions and level bars,
  and status colours distinct from the action blue. The light declension is opt-in only, through
  `data-theme="light"` on `<html>`, and nothing in the page sets it.
* The overview showed `pH 5,95 · Plage 5,60–6,00` and `EC 1,520 mS/cm · Cible 1,400`, with
  `Laitue · Phase 2/3`, matching the formatting the brief asked for.
* Console clean apart from the expected 410/409 the harness itself provokes on retired routes and
  refused writes: with the page simply running, eight seconds of observation recorded no JavaScript
  error and no failed request.
* The graph was inspected after the restyle: black plot area, EC measurement and EC setpoint both
  continuous (blue and dark purple), the two pH limits dotted green with **no fill between them**,
  the grid retained, and the stationary relative-time labels unchanged.
* Header layout checked at desktop width and at **375×812**: two rows, no horizontal document
  scrolling, and the bottle overlay scrolls inside its own bounds with three columns of limits.

### 9.3 Defects found and fixed during this revision

1. **Ledger format constant not bumped:** the encoder wrote the new recipe-phase byte while the
   decoder, still seeing format 2, skipped it — every ledger decode failed by one byte. Found by the
   host tests; the constant is now 3 and formats 1 and 2 are still decoded.
2. **`hidden` overridden by a display rule:** `.pill { display: inline-flex }` beat the user-agent
   `[hidden]` rule, so the simulation badge showed permanently. `[hidden] { display: none !important }`
   now applies to every element.
3. **The content area did not fill the window:** the shell was a four-row grid, so hiding the alert
   line moved the content into an `auto` row and left the page short. The shell is a flex column now.
4. **The chart canvas pushed its card:** a flex item's automatic minimum kept the canvas at its own
   height. `min-height: 0` plus a `ResizeObserver` now keep it inside the space it is given.
5. **Axis labels were too dense:** the tick step allowed 30 s, producing « t-9min30s ». Only whole
   minutes are considered now, with a wider minimum spacing.
6. **Digits reached the tab shortcuts from a field:** the guard checked only `document.activeElement`.
   It now also checks the event target, so a value typed into a volume, time or calibration field can
   never change tab.
### Revision 6 defects found and fixed

19. **A loop could be taken away from a running session.** `canApplyConfig` let a `control` object
    through whatever its `ec_enabled`/`ph_enabled` said, so a second browser — or a page opened
    before the session started — could switch a loop off mid-session through the configuration
    route, behind the reading cards. It is now refused with `session_running`, and the test that
    asserted the old behaviour was rewritten to assert the new rule.
20. **`Appliquer` on invalid times claimed success.** The lighting check now confirms that an
    invalid draft releases no override and leaves the selected control source unchanged; the page
    already returned early, but nothing verified it, and the button's new name makes the promise
    explicit ("Schedule" is how one comes back from a forced state).
21. **The retired-route probe tested the wrong thing.** The harness's raw `fetch` lacked the node's
    anti-CSRF header, so all four retired routes answered `403 cross_site_request_refused` and the
    check passed on a refusal that had nothing to do with the retirement. It now sends the same
    header the page sends and requires `400 retired_action`.
22. **A bounded pulse list made a length assertion meaningless.** The injection-pulse check compared
    list lengths, which stops growing once the bound is reached, so it failed on a second run in the
    same page. It now identifies the **new** mark by its event identity.
23. **The mock had two stops.** `/api/stop` and `/api/outputs/all-off` cleared `running` without
    ending the session, leaving a state the node can no longer be in — a session that exists but is
    not running — and the next Départ then reported success while starting nothing. Every stop path
    in the mock now ends the session, and each session gets its own identity.

### Revision 5 defects found and fixed

15. **The ten-second outage rule never applied.** The access-point decision raised the AP whenever
    the boot-relative deadline had passed *and* the station was unusable. Ten seconds after boot that
    is always true, so any momentary loss — one missed beacon, a DHCP renewal — raised the access
    point immediately, and the "ten continuous seconds" rule the note asks for existed only in the
    comment. Found by extracting the decision into `hc_net_timing` and driving it with a simulated
    clock: the new outage test failed on the first run. The boot deadline now stops governing as
    soon as the saved network has worked once in this boot, after which only the outage rule applies.
16. **A lost clock rewound a running session.** The first version of `sessionElapsedMs` fell back to
    the session's monotonic anchor when the calendar was unavailable. For a session anchored on the
    calendar that anchor measures the current boot, not the session, so a seven-day session dropped
    to minutes old and back through phases it had already completed. A calendar-anchored session is
    now measured against the calendar and only against it; without one its age is unresolved and the
    last applied phase is retained.
17. **A development SSID shipped in the defaults.** `configDefaults` wrote `"LocalT"`, so a node out
    of its box claimed a saved network it had never been given and waited for it instead of serving
    its access point. The default is now empty, and `validateNetwork` accepts an empty SSID as the
    shipped state while still refusing unsafe text.
18. **The harness read the API instead of the page.** Three new checks changed the simulated node's
    state, waited for `/api/status` to report it, then asserted on the DOM — but the page only
    redraws when its own snapshot arrives on the WebSocket, two seconds later. The checks now wait
    for the rendered card text. The behaviour they test was never wrong; the checks were.

### Revision 4 defects found and fixed

9. **`Quantité actuelle` never reached the node.** The overlay wrote the bottle twice — `configure`
   then `correct` — and built the second request from the live snapshot, which had not been
   refreshed yet. The second write therefore carried the revision the first had just superseded and
   was refused with `stale_inventory_revision`, so the name and capacity changed and the quantity
   silently did not. Reproduced in the pane before touching anything (the 409 is in the captured
   request log). The overlay now sends only what actually changed and chains on the `bottle_revision`
   the accepted response returns.
10. **Nothing spaced corrections once the global interval was retired.** With `post_dose_wait_s`
    unset, the EC loop dosed at every decision interval and reached the ineffective-response hold in
    minutes. Caught by an existing engine scenario. The wait is now a commissioning item
    (`post_dose_wait`), and migration carries the longer of the two retired timers into it.
11. **Pressing the active force button released the override.** A leftover revision-3 toggle made the
    button a hidden return-to-schedule. It is idempotent now, in the page and in the controller.
12. **An empty bottle was reported as a setup problem.** Capping the A:B pair by the bottle's
    remaining quantity made the window empty, which surfaced as « limites incompatibles » instead of
    « bouteille vide ». Readiness is judged before the pair is planned.

### Revision 3 defects (kept for the record)

7. **The dark palette followed the system setting:** the dark tokens were on `:root`, but a light
   media query redefined them, so a machine set to light showed the light declension of an interface
   that is read in front of the installation, often in low light. The light tokens moved to an
   explicit `:root[data-theme="light"]`, which nothing sets; the dark ones now apply unconditionally.
8. **No editor for the pump pulse bounds or the dose limits:** without `min_pulse_ms` and
   `max_pulse_ms` the controller refuses every dose of that pump (`kDosePulseRangeUnset`), and
   `checkBudget` needs the four volume limits, yet revision 3 exposed none of them — a loop could
   block on « plage d’impulsion non configurée » with nowhere to fix it. Both groups, plus the pH
   correction volume and its daily limit, are back in the settings.

### 9.4 Not tested

The ESP32's own web server and WebSocket push; the node's `live.period_ms` actually changing the
push rate on hardware; the `action_results` projection against a real ledger; migration of the
board's own stored revision-2 configuration and ledger (only a literal format-2 fixture was
exercised); slow or multiple simultaneous clients; real phones and real assistive technology.

## 10. Acceptance checks

### 10.1 Revision 3 brief (2026-09-16 notes)

Each line names the check that demonstrates the requested behaviour and where it runs.

| Requested | Evidence | Level |
| --- | --- | --- |
| pH-only works without EC; EC-only without pH; both work with coordinated dosing | `test_ph_only_operates_without_ec`, `test_ec_only_operates_without_ph`, `test_both_loops_never_run_two_pumps_at_once` | host-tested |
| A missing EC reading blocks EC only | `test_lost_ec_reading_blocks_ec_only` | host-tested |
| Disabling a loop cancels its own work only | `test_disabling_ec_leaves_the_session_and_the_ph_loop` | host-tested |
| A recipe progresses 0.6 → 1.4 → 1.5 mS/cm by its durations, using simulated time | `test_recipe_advances_through_its_phases_on_session_time` | host-tested |
| `1:1` and `150:100` give the intended volume proportions despite different pump calibrations | `test_ratio_1_1_splits_by_volume`, `test_ratio_150_100_splits_by_volume` (2 and 4 mL/s pumps) | host-tested |
| The pH loop requests nothing inside its band and pursues no midpoint | `test_ph_inside_its_band_requests_nothing` (published target is null) | host-tested |
| Start/Stop, refresh, reconnect and reboot do not duplicate dosing or reset a session | `test_start_is_idempotent_and_stop_clears_pending_work`, `test_start_never_creates_a_session`, `test_new_session_starts_stopped`, `test_reboot_keeps_the_session_and_replays_nothing` | host-tested |
| The overview has two routine buttons, readable targets, one graph, four bottle indicators, and the removed panels are gone | browser harness: overview and retired-surface checks | mock browser |
| Relative-time labels stay stationary while data ages; overlays use the correct axes; gaps stay visible | browser harness: relative-time axis check; `session_history.test.js` gap tests | mock browser, host-tested |
| Four combined cards, no desktop page scrolling, compact settings overlay | browser harness: Nutriments and overlay checks | mock browser |
| GPIO17 absent from the UI; circulation on GPIO25 in Éclairage; the four dosing assignments preserved | browser harness: retired surface, lights; `hc_fixtures` keeps P1 A, P2 B, P3 pH+, P4 pH− | mock browser, host-tested |
| 33 mL / 2 s = 16.5 mL/s, and a 33 mL request is a nominal 2 s ON interval | `test_manual_dose_33ml_at_16_5_ml_per_s_is_two_seconds`; overlay recomputation in the harness | host-tested, mock browser |
| Operator doses allowed while stopped, blocked while running, never indefinite or queued | `test_manual_dose_blocked_while_running_allowed_when_stopped`, `test_start_is_refused_while_a_manual_dose_runs`, `test_second_manual_dose_is_refused_not_queued` | host-tested |
| Early stop deducts only the estimated dispensed volume; duplicate requests do not dose twice | `test_stop_cancels_a_manual_dose_and_deducts_only_what_ran`; `request_id` idempotency (`test_services`) | host-tested |
| `Remplir` sets the bottle to capacity without activating an output or resetting dose budgets | `test_refill_full_sets_capacity_and_commands_nothing`; harness refill check | host-tested, mock browser |
| Enter saves and closes; Esc leaves persisted values unchanged; untouched fields do not overwrite newer state | harness overlay check; the overlay sends only explicit edits and re-reads the bottle revision between writes | mock browser |
| Light schedules and overrides usable while dosing runs or is stopped; one light never affects the other | harness lights check; `test_light_schedule_and_override` (ON inclusive, OFF exclusive, midnight, identical times refused, expiry at the next boundary, forced without a clock) | mock browser, host-tested |
| GPIO25 toggled in both dosing states, with no retired schedule taking it back | circulation has no scheduler left; `test_circulation_requirement_blocks_dosing_not_the_operator` asserts the engine never requests it | host-tested |
| Ordinary dosing Stop leaves lights and circulation unchanged | Stop acts on the dosing pumps only (§10 of the control document); harness Start/Stop check | host-tested, mock browser |
| Six-tab navigation, redirects, contextual shortcuts, no GPIO17 or global manual mode | harness: six tabs, redirects, keys 1–6, typing guard, retired surface | mock browser |
| The single reservoir field persists and feeds future calculations without resetting a phase | `test_reservoir_change_does_not_reset_the_recipe`, `test_zero_reservoir_blocks_ec_dosing`, `test_control_json_loops_and_reservoir` | host-tested |
| Pump pulse settings available in Nutriments, preserving their behaviour and the A:B ratios | harness `impulsions et limites d’une pompe`: the two pulse durations, the four volume limits and the pH correction volume are edited in the card overlay, the daily pH limit in the shared dosing overlay, each rule refused before any write; ratio tests above | mock browser, host-tested |
| Blue and metallic-grey dark palette | §9.2: the dark tokens apply even with the system set to light; the light declension needs an explicit `data-theme="light"` | mock browser |
| Sensor calibration completes and cancels; stale captures refused; reference readings kept out of regulation | harness calibration check; a capture is refused unless the reading is valid; the draft is separate from the active calibration | mock browser |
| PC disconnected: logging reported offline while standalone control continues | Connectivité separates broker from collector (harness); live-only delivery unchanged (§8) | mock browser |
| Inspection at the supplied desktop size and a smaller viewport | §9.2 | mock browser |
| **Not demonstrated on hardware** | every line above is host-tested or mock-browser only | needs hardware |

### 10.2 Revision 4 brief (2026-09-17 note)

Each line names the check that demonstrates the requested behaviour and where it runs.

| Requested | Evidence | Level |
| --- | --- | --- |
| A bottle's `Quantité actuelle` is written, accepted, persisted and shown on both pages; zero is a valid empty bottle; a value above the capacity is refused beside the field | harness `quantité actuelle : écrite, refusée, partagée`; `test_inventory_edits_are_refused_while_dosing` | mock browser, host-tested |
| Inventory changes blocked while running and while an injection executes, **on the controller** | `test_inventory_edits_are_refused_while_dosing` (rejects with `automatic_dosing_running`); the harness sees the node answer 409 | host-tested, mock browser |
| Session controls and status in the global header on all six tabs; no « Tout arrêter », no « ? »; effective phase ratio | harness `commandes et état de session dans le bandeau`, `surface retirée` | mock browser |
| Elapsed-time boundaries at 1 h / 24 h / 48 h, truncated not rounded | harness `temps écoulé : <1h, 1h, 1.5h, 1j, 2j`, against the page's own formatter | mock browser |
| `Arrêter` stops dosing promptly while lights and circulation keep their state and their overrides | §9.2 walkthrough (light forced ON and circulation ON before and after); `test_stop_cancels_a_manual_dose_and_deducts_only_what_ran` | mock browser, host-tested |
| One shared EC preferred A+B amount, ratio-preserving planning, unequal pump flows | `test_one_shared_amount_divided_by_the_phase_ratio` (4 mL A at 2 mL/s = 2000 ms, 6 mL B at 4 mL/s = 1500 ms) | host-tested |
| Editing the shared amount from A updates the value shown under B, without doubling | harness `même superposition depuis les deux onglets` | mock browser |
| Feasible min/max bounds, and an impossible combination that dispenses nothing | `test_an_oversized_pair_is_scaled_together_not_clamped_apart`, `test_incompatible_ab_bounds_dispense_nothing` | host-tested |
| A 10 mL event at 4:6 injects 4 mL A, waits, then exactly 6 mL B **even when EC reaches or crosses the setpoint during the wait**; no second trigger, no duplicate B | `test_ec_reaching_target_during_the_wait_does_not_cancel_b` | host-tested |
| A's wait blocks both A and B until it elapses, measured from A's output-off; B's own wait then governs | `test_post_dose_wait_blocks_both_bottles_of_the_loop` | host-tested |
| The pH equivalent, and a wait in one loop is not a wait in the other | `test_ph_wait_is_its_own_and_does_not_become_an_ec_wait` | host-tested |
| An injection arriving too early is refused with the remaining time, never queued | `test_manual_injection_is_refused_during_the_wait`; harness `dose mesurée` | host-tested, mock browser |
| Persistence, post-dose wait and stability kept as separate conditions | §6.1 of the control document; `decide()` evaluates the three independently, and the pH test shows one loop acting while the other waits | host-tested |
| Calibration mutations blocked while running, in the controller | `test_calibration_is_locked_while_dosing_runs`; the mock returns 409 and the harness sees the disabled controls with live readings still shown | host-tested, mock browser |
| The trigger note reflects actual controller behaviour, including the EC threshold when a deadband moves it | §9.2: `pH hors plage pendant 2 min · EC sous le seuil (1,300 mS/cm) pendant 2 min`, read from `ec_persistence_s` / `ph_persistence_s` and the published band | mock browser |
| A light forced ON/OFF stays forced across boundaries and reconnects, until `Appliquer` — including with the schedule fields unchanged | `test_light_schedule_and_override` (every minute of the day, both directions); harness `éclairage` | host-tested, mock browser |
| Create, select and edit recipes through the visible controls, capped at five, without altering an active session snapshot | `test_a_session_keeps_the_recipe_it_started_with`; harness `éditeur de recette` and the §9.2 walkthrough (five reached, `+` disabled, header still on Laitue) | host-tested, mock browser |
| A bottle's low state in node telemetry and PC records, agreeing with each other | `level_state` in every sample and in `BottleRow`; the parser refuses a level that disagrees with the quantity; `bottle_level_changed` marks each transition once | host-tested, contract-tested |
| Solid EC trace, purple setpoint, black plot area, unfilled pH band, dotted green boundaries, retained grid | §9.2 visual inspection | mock browser |
| Migration without doubling doses or relaxing limits | `test_format2_configuration_migrates` (one wait from the longer retired timer, the tighter operator ceiling folded into `max_pulse_ms`, one persistence value into two, pH amounts left unset with the gap reported) | host-tested |
| **Not demonstrated on hardware** | every line above is host-tested or mock-browser only | needs hardware |

### 10.3 Revision 5 brief (2026-09-18 note, `claude_hydroponics_ap_offline_timing.md`)

The note asks for focused scenarios rather than a broad sweep. Each is named below with what
actually demonstrates it and where that runs.

| Requested | Evidence | Level |
| --- | --- | --- |
| A shipped, unconfigured node is reachable on its own access point with **no waiting period** and no development credentials | `test_an_unconfigured_node_serves_its_access_point_immediately`; `configDefaults` ships an empty SSID and `validateNetwork` accepts it; harness `point d'accès : un état de marche` reads « Point d'accès · aucun réseau enregistré » and the address `192.168.4.1` | host-tested, mock browser |
| A configured node whose network is absent raises the access point at a **boot-relative 10,000 ms deadline**, not restarted by each attempt | `test_the_fallback_deadline_is_ten_seconds_from_boot`: `kApReasonNone` at 0 ms, 5,000 ms and **9,999 ms**; `kApReasonBootDeadline` at **10,000 ms** and still at 60,000 ms | host-tested (simulated clock) |
| A network that worked and stops for **ten continuous seconds** restores the access point; a shorter blip does not | `test_a_ten_second_outage_restores_the_access_point`: nothing at 0 s and at 9,999 ms of outage, `kApReasonOutage` at exactly 10,000 ms, an hour into a running session | host-tested (simulated clock) |
| Station and access point together (AP+STA); the saved network is kept and retried; **no reboots** | `WiFi.mode(WIFI_AP_STA)` in `startAp()`; `superviseNetwork` calls `WiFi.reconnect()` and never `ESP.restart()`; `test_retries_back_off_to_a_ceiling` (30 s, 60 s, 120 s, then 120 s) | built, host-tested |
| The identical full application over the access point, everything bundled locally, endpoints derived from the page host | harness `tout est servi par le nœud` (every `script`, `link`, `img` and stylesheet URL is same-origin and returns 200; a foreign URL fails the check, as it did when a stray 404 tag was injected); `api()` builds every path relative to `location` | mock browser |
| A Réseau section with state, actual address, scan list with signal, Actualiser, selection, manual SSID, password, Connecter, progress and error | harness `choix du réseau sans redémarrage`: the list fills, `████`-style signal appears, an unsupported network is listed **disabled** and named « non pris en charge », `Actualiser` is present, the save button reads « Connecter » | mock browser |
| Credentials are candidates: staged, attempted, promoted on success, previous preserved on failure | harness, same check: a wrong password leaves the overlay open with « Mot de passe refusé » and `network.saved_network` unchanged; the correct one reports « Connecté à LocalT » and `saved_network: true`. `kCandidateTimeoutUs` bounds the attempt at 20 s | mock browser |
| The access point outlives the reconnection (≥30 s stable station **and** ≥30 s with no client) | `test_the_access_point_outlives_the_reconnection`: refused at 1 s stable, refused at 40 s stable with a recent client, allowed at 40 s + 40 s, refused again while a candidate is pending. The harness confirms `access_point.active` is still true right after a successful connection | host-tested, mock browser |
| A network change does not restart sessions, cancel committed B portions, reset budgets or alter overrides | `applyNetworkChange()` touches the Wi-Fi driver, mDNS and the time service only — it holds no reference to the engine, the ledger or the output arbiter; the engine is never called from the maintenance task | built, by inspection |
| Separate clocks: monotonic for every duration, calendar only for schedules and record labels | §11 of the control document, built from the code; every wait in `hc_engine` takes `env.now_ms`; `sessionElapsedMs` is the only place the calendar enters control | host-tested, by inspection |
| A session started with no calendar runs normally and is dated later without restarting | `test_a_session_started_offline_is_dated_when_the_clock_arrives`: an hour of monotonic running, then a clock arrives and the elapsed time is carried across (`after ≥ before` and `after < before + 60 s`), basis `monotonic` → `calendar`, session still active | host-tested |
| The final recipe phase continues indefinitely | « Maintien final »: `refreshPhase` holds the last phase's target after its duration; unchanged from revision 3 and covered by the existing recipe tests | host-tested |
| Calendar time recovered without Internet; a valid clock is not overwritten by every browser | harness `horloge réglable depuis le navigateur`: « Heure à régler » is shown, the proposed time is displayed before confirming, the clock is set and reported as « réglée depuis un navigateur », and a second attempt on a valid clock raises « Remplacer… » which the check cancels | mock browser |
| An unresolved age is offered as a correction, never invented | `test_an_unanchored_session_exposes_its_age_rather_than_guessing` (restart under a new boot sequence: basis `unresolved`, `session_elapsed_s` unset, phase **0**, session preserved; the operator's 9 days produce `session_day == 9` and phase 1); harness `âge de session non résolu` (« âge à confirmer », the button appears, 9 days accepted, basis becomes `calendar`, the button disappears) | host-tested, mock browser |
| A calendar-anchored session is **not** rewound by a lost clock | `test_a_lost_clock_retains_the_phase_instead_of_rewinding`: a seven-day session loses its clock, keeps phase 1, reports `unresolved`, and returns to phase 1 when the clock comes back | host-tested |
| Conservative cooldowns and no replay after power loss | §12.1 of the control document; `test_ledger_reboot_recovery_is_conservative`, `test_ledger_interrupted_keeps_full_reservation_until_reconciled` | host-tested |
| Critical state persisted, no measurement backlog | ledger format 5 round-trips the session anchor and basis; `test_persisted_blobs_fit_their_buffers`; `session_history.test.js` confirms no export helper and browser-only history | host-tested |
| **The radio, a real router and a real phone** | not exercised: no `softAP` bring-up time, no association, no real wrong-password behaviour, no RSSI from real hardware, no measured `ready_ms` | **needs hardware** |

#### The ten seconds, as measured

| Instant (boot-relative) | Decision | Where it comes from |
| --- | --- | --- |
| 0 ms, no saved network | access point serves | `kApReasonUnconfigured` |
| 0 ms, saved network | station attempt only | `kApReasonNone` |
| 5,000 ms, saved network absent | station attempt only | `kApReasonNone` |
| **9,999 ms** | still only the station | `kApReasonNone` |
| **10,000 ms** | access point joins the station | `kApReasonBootDeadline` |
| 60,000 ms | access point still up, station still retried | `kApReasonBootDeadline` + backoff |

These are decision instants from `hc::apShouldServe` driven by a simulated clock, in
`test_the_fallback_deadline_is_ten_seconds_from_boot`. **They are not a measurement of the radio.**
The node publishes what the radio actually did in `network.access_point.ready_ms`, and prints it on
the serial console (`Access point "Hydro-XXXX" ready at 192.168.4.1 after N ms`), so the real figure
can be read the first time the image is flashed. That line has never been observed.

### 10.4 Revision 6 brief (`claude_hydroponics_revision_05.md`, §9)

| Requested | Evidence | Level |
| --- | --- | --- |
| The simplified header on every tab: Départ/Arrêter, `Phase 1` format, ratio without the `A:B` prefix, PH/EC as text without readings | harness `commandes et état de session dans le bandeau` (the phase label carries no `n/m`, the ratio is exactly `ratio_a:ratio_b`, and each indicator is a non-button reading only `PH` or `EC`) | mock browser |
| **Arrêter during an injection**: immediate cancellation, then the session ends | `test_stop_during_an_injection_ends_the_session_after_the_pump_stops` (the output stops on the spot, the action is recorded interrupted, the session is gone and the phase is 1) | host-tested |
| **Arrêter during an A→B cooldown**: the committed B is cancelled and never reappears | `test_stop_between_a_and_b_cancels_b_for_good` (an hour of further simulation produces no B) | host-tested |
| **Arrêter in a later phase**: phase 1 is prepared | `test_start_is_idempotent_and_stop_clears_pending_work`; harness `Arrêter termine la session…` (`recipe_phase.index == 0`, `session_day` null, header elapsed `—`) | host-tested, mock browser |
| Départ starts a fresh session **without replaying pending work or resetting budgets and cooldowns** | `test_a_new_session_inherits_the_waits_and_budgets_it_should`: the day's usage for pump 1 is identical across the stop and the new Départ, and the new session cannot dose while the ten-minute wait is still owed | host-tested |
| A repeated Départ creates no second session and repeats no injection | `test_start_is_idempotent_and_stop_clears_pending_work`; `opStart` returns `already_running`, and a retried `request_id` that already started a session is answered `already_handled` | host-tested |
| Starting with no loop selected is refused with a short reason; monitoring remains | `test_depart_without_a_loop_is_refused_and_creates_nothing` (`no_loop_enabled`, no session left behind, mode still `monitor`) | host-tested |
| No Nouvelle session / Terminer control and **no old resume path** anywhere | `test_the_old_create_pause_resume_path_is_gone` (all four commands answer `retired_command`); harness probes the four routes and requires **400 `retired_action`**; harness `réservoir` confirms the tab carries neither control | host-tested, mock browser |
| A network reconnection preserves a running session | `applyNetworkChange()` holds no reference to the engine or the ledger; §11 of the control document | built, by inspection |
| Toggling each reading card while stopped; blocked while running | `test_loops_are_chosen_while_stopped_and_refused_while_running` (desired value, not a toggle; `session_running` while active); `test_a_loop_cannot_be_switched_off_under_a_running_session` (`canApplyConfig` refuses the configuration route too); harness `boucles choisies sur les cartes de lecture` | host-tested, mock browser |
| Gear clicks, keyboard input and overlay saves never toggle a loop | the gear and the card body are **sibling buttons**, never nested; harness checks the selection is unchanged after opening and closing each overlay | mock browser |
| Réservoir holds the single volume entry and the circulation toggle, with loop settings on the overview gears | harness `réservoir : une seule valeur absolue` (Circulation present, no loop or session panel, ON/OFF never shown as `Marche` beside an OFF output) | mock browser |
| Consistent bottle colours, and accurate pulse markers for short, long, manual, automatic and A/B-sequenced injections, with no OFF baseline and no connecting line | harness `impulsions d'injection sur le graphique`: 1,400 ms A, a real gap, 900 ms B, and a **300 ms** pulse at its true width; each mark is drawn only over its own interval, so no baseline can exist; colours come from the bottle **role** | mock browser |
| The centred light stack and mutually exclusive active-blue Forcer ON / Schedule / Forcer OFF, including Schedule while the output is OFF | harness `éclairage : pile centrée…` (stacked, same column, bounded width, exact button order, exactly one active, `Schedule` active after returning to the schedule) | mock browser |
| Calibration has no permanent stop warning; an attempted edit while running produces a local message and is rejected by the controller | harness `étalonnage`; the fields are `readonly` (focusable, so the attempt is detectable) and the message appears on `focus`/`beforeinput`/keypress; `test_calibration_is_locked_while_dosing_runs` for the controller's own refusal | mock browser, host-tested |
| Trigger notes in the relevant loop overlay, calibration centred, Connectivité tidy at the supplied size and smaller | harness `boucles choisies…` (a trigger note in each overlay, and the pH overlay does not repeat the EC one) and `connectivité : santé réelle` (**exactly four cards**); inspected in the pane at 800×600 and at 430×820 | mock browser |
| **Not demonstrated on hardware** | every line above is host-tested or mock-browser only: no pump was commanded, no output switched, no session run on the board | needs hardware |

### 10.5 Revision 2.1 brief

| Check | Evidence here | Still needed |
| --- | --- | --- |
| Extended PC downtime | No measurement history in RAM or flash by construction; control, outputs and inventory host tests need no network; memory budgets §5 | Board run with broker and PC off for hours: heap stable, only control-transition NVS writes |
| PC returns | Pending records cleared on every connection change; freshness bound host-tested; the harness flags bursts, regressions and late samples (tested offline) | Node, broker and harness run |
| Browser refresh | Mock browser: the graph restarts empty while node state comes from the node; the history module never uses browser storage (test) | Board |
| Device restart | Host-tested: ledger, inventory, session identity and recipe phase survive, run markers become uncertainty, outputs start OFF and nothing is replayed; mock restart shows a graph gap | Controlled power cuts with indicator loads |
| Manual prolonged operation | **Retired in revision 3**: there is no latched output left, so no output can stay ON without a deadline | — |
| Operator-dose bottle consumption | Host-tested: consumption applied once with the outcome, an early stop deducts only what ran, an unknown rate never invents millilitres | Calibrated pumps into containers |
| Interrupted inventory update | Host-tested: consumption atomic with the outcome, never deducted twice, a reset leaves the bottle uncertain, never falsely full | Power cuts during a run |
| Refills and reassignment | Host-tested: revision checks, one bottle per pump, no budget reset; mock browser refusals | — |
| Output ownership | Host-tested: old deadlines cannot switch off a newer dose, stops invalidate pending ON requests, maintenance blocks every command | Board |
| Automatic regression | The durability, budget, recovery and OTA scenarios all still pass among the 32 engine tests | Real chemistry and sensors |
| Resource use | Static RAM and image measured; heap, tasks and queues computed (§3, §5) | Runtime heap and stack figures (§5) |
| Real hardware context | The board's identity (MAC) was checked before any write and a full flash backup preceded the installation; the legacy schedules and Wi-Fi credentials were kept, no default or test-board value replaced real data, and the bottles start unknown (§15) | Supervised output, sensor and dosing tests (§11) |

## 11. Hardware validation plan (operator-supervised, in order; dosing blocked until step 7)

> Revision 3 additionally needs, on the board: that the stored revision-2 configuration and dose
> ledger migrate as §0 describes (read the page back and compare the pH band, the EC margins, the
> recipe's first phase, the ratio, each pump's reconstructed calibration pair, the light schedules
> and the circulation selection **before** enabling any loop), and that a light override expires at
> the right boundary across a real midnight and a daylight-saving change.

1. *(Done 2026-09-14, §15.)* Before any change: note which firmware the connected system runs, back
   up its whole flash (`esptool read_flash`), and keep the backup private. Do not erase a board that
   already runs hydro-node.
2. *(Done 2026-09-14, §15.)* `esptool flash_id` (4 MB); installation per README §2; boot status;
   configuration and control storage states; confirm the stored configuration, calibrations and
   bottles survived (or that the legacy schedules were imported).
3. With a scope or logic analyser on GPIO4, 2, 15, 16, 17, 25, 26 and 27: levels through power-on, reset
   and USB flashing. GPIO15's internal pull-up and GPIO2's strapping role need particular attention.
4. Indicator loads instead of pumps: each light from Éclairage (schedule and both overrides, including
   an overnight window and an override released at its boundary); the circulation toggle in both
   dosing states; a measured dose on each pump from Nutriments with the session stopped, checking the
   ON interval against `volume ÷ flow`; « TOUT ARRÊTER »; a reboot (every output must come back OFF,
   then follow the stored schedules once time is reliable); stop latency (`max_off_latency_ms`) under
   Wi-Fi, two browser tabs and PC logging.
5. pH input: loop currents of 4, 12 and 20 mA from a calibrated source; ADC readings, clipping and the
   `above_recommended_adc_range` warning; two-point buffer calibration.
6. EC input at 0 dB: voltage range of the actual EC interface; two-point calibration; decide whether EC
   stays enabled.
7. Pumps into graduated cylinders: enter the measured volume/time pair in each card's settings, check
   the shortest reliable pulse and repeatability, then the limits; compare an operator dose's bottle
   estimate with the measured volume; a power cut during a dose (bottle marked uncertain). Then check
   that an A:B correction delivers the phase's ratio **by volume** on pumps with different rates.
8. Network: router loss, maintenance AP, hostname collision, broker outage, collector heartbeat on and
   off (badge states), NTP absence and steps.
9. Heap and stacks over 24 h (`tasks`, `/health`) against the §5 acceptance values.
10. OTA: success, interrupted upload, and a deliberately failing image to observe rollback; outputs OFF
    during the transfer.
11. Long-duration operation, reported separately.

## 12. PC validation still needed

The harness scenarios of `pc_integration/README.md` with a node on a real broker, then the production
collector adapter, readiness heartbeat and UI per `pc_integration/COLLECTOR_CHECKLIST.md`, including
the AS7341 regression.

## 13. Known limitations and risks

* **Heap margin:** the first runtime reading on the board showed a minimum free heap of 25,636 B after
  three HTTP requests (acceptance ≥ 40 KiB). The cause (JSON response streaming, Wi-Fi receive
  buffering, or both) is not isolated yet (§15). Stack margins looked comfortable in that reading.
* **pH ADC range:** 20 mA across 150 Ω gives 3000 mV, above the 11 dB recommended range.
* **Reset-time output levels** on GPIO15 and GPIO2 not observed.
* **OTA rollback** enabled in the bootloader configuration with a 60 s deferred confirmation, not
  exercised.
* **No output can be left ON without a deadline** since revision 3: the latched manual switches are
  gone, and every pump run is one finite interval the node itself ends. A forced light, by contrast,
  is deliberately held until its schedule's next boundary — or indefinitely while the clock is
  unusable, where no expiry can honestly be computed.
* **Bottle estimates** come from commanded ON time and calibrated rates, not measured flow.
* **Live-only logging** loses data during PC, broker or network outages by design, and QoS 0 can lose
  individual records.
* **Services in `src/` are untested at run time**, including the lazy MQTT start, the collector
  heartbeat handling on the device and the web request timeouts against the ESP32 server.
* **EC transfer function** is known only after the operator's calibration.
* **PC collector adapter** not implemented (repository absent): integration pending.
* **No battery-backed clock.** Every power cut starts the node at `unsynced`, and the node cannot
  know how long it was off. This is the root of the remaining calendar limits below; it is a property
  of the board, not of the firmware, and no amount of software removes it.
* **A session started without a clock cannot have its age recovered after a power cut.** While the
  node stays powered the monotonic anchor is exact. Across a power cut it is meaningless, so the age
  becomes `unresolved` and the operator is asked for it in days. Consequences: the answer is only as
  good as the operator's memory; **day-level granularity only**, so a phase boundary can land up to a
  day early or late; and the period the node was off is simply absent from the session's elapsed
  time. A session created while the clock was valid has none of these problems.
* **A wrong browser clock is accepted if confirmed.** « Utiliser l'heure de cet appareil » shows the
  proposed time and asks a second time before replacing a valid clock, but a phone in the wrong time
  zone, confirmed twice, moves the light schedules. Nothing cross-checks it — there is nothing to
  cross-check against without a network.
* **The access point's security is one fixed password.** It is derived from the MAC, never changes,
  and cannot be rotated from the page. It is printed on the serial console when the access point
  comes up and appears nowhere else, so it stays secret only as long as the console output does.
  Anyone who has it can operate the node, including its pumps, because local web authentication is
  disabled in this build.
* **Wi-Fi scanning is the memory risk to watch.** The scan table and the candidate's staged
  credentials are allocated while the radio is at its most memory-hungry, on a node whose observed
  free-heap minimum was already 25.6 KB against a 40 KiB acceptance target. Nothing about revision 5
  has been run on hardware.
* **Hidden networks are supported only by typing the SSID.** They do not appear in the scan, and a
  typing error is reported as « Réseau introuvable » — which is also what an out-of-range network
  reports, so the two are indistinguishable from the page.
* **Enterprise (802.1X) networks are not supported.** They are listed and named as unsupported rather
  than offered, which is honest but not a solution; such a node needs a different network.
* **Arrêter is now destructive to the session, by design.** There is no undo: the elapsed time and
  the phase of the session that was running are gone, and the next Départ starts at phase 1. A stop
  pressed by mistake on a three-week grow cannot be taken back from the page. The only recovery is
  « Âge de la session… » on Réservoir, which re-dates a session by hand and is meant for a clock
  that was never resolved — it will do here, but it is a repair, not an undo, and it is day-granular.
* **Injection marks live in the browser only.** They are built from a bounded batch of node events
  that the page happens to receive; a page opened after an injection never sees it, a reload loses
  every mark, and a gap in the link can drop events the node has already discarded. They are a live
  reading aid, not a record. The record is the PC history, which is live-only itself.

## 14. Earlier results (superseded design)

The record of 2026-09-13 described the durable-journal design: builds of both environments; 100 host
test cases (test_engine 33, test_foundation 29, test_journal 13, test_records 15, test_services 10); 37
Python tests of the parser and the commit-before-ACK logic; and a browser smoke test that found and
fixed two UI defects. Revision 2.1 replaced or removed much of that code (telemetry journal, ACK, RAM
history cache), so those results are kept as history, not as evidence about the current firmware.
Earlier still, at the operator's request, a previous build was installed on a different ESP32 (the
AS7341 node's board, without hydroponics hardware) only to view the web page; that session is not
evidence for this revision either.

## 15. Installation on the real board (2026-09-14)

At the operator's request, with the dosing pumps' power disconnected (confirmed by the operator):

| Step | Result |
| --- | --- |
| Identification without opening the port | `pio device list`: CH340 on COM4. `http://hydro-node.local/api/status` answered with the legacy firmware's JSON (circulation ON by schedule). ARP: MAC a1:b2:c3:d4:e5:01 |
| `esptool flash_id` | ESP32-D0WD-V3 rev 3.1, MAC a1:b2:c3:d4:e5:01 (matches), 4 MB flash |
| Full backup | `flash_backups/hydro-node-legacy-a1b2c3d4e501-20260914-093407.bin`: 4,194,304 B, SHA-256 `cb47e734…8433`, partition table identical to the legacy `partitions.bin`, valid bootloader and application headers. **Contains credentials: private.** |
| Erase | `erase_region 0x310000 0xF0000` (legacy spiffs and coredump, unused by the legacy firmware); MAC checked again |
| Upload | `pio run -e esp32dev -t upload`: bootloader, partition table, OTA selector and application (1,194,016 B) written, every hash verified |
| First console status (port opened without reset) | node `lt-a1b2c3d4e501`; Wi-Fi connected with the same IP and hostname `hydro-node`; PC logging off; configuration `defaults_saved`, control storage `initialized_empty`; mode `monitor`, phase `idle`; owner `automatic`, all outputs OFF; operator password not set |
| Time | `ntp-host pool.ntp.org` set on the console (operator's choice); clock synced within 30 s (EST5EDT) |
| Read back over HTTP | Legacy schedules imported (circulation scheduled 06:00–20:00, both lights always OFF); circulation relay commanded ON by that schedule, every other output OFF, GPIO17 reported not connected; all four bottles `unknown`; readiness policy `block_when_empty`; inhibitions `no_active_batch`, `monitor_mode`, `ph_input_unavailable`; no alarm; no control-storage write |
| Sensors (uncalibrated, not interpreted) | pH input 1,830–1,862 mV (≈12.2–12.4 mA through 150 Ω), quality `uncalibrated`. EC input quality `adc_clipped_high` with a trimmed mean between 285 and 391 mV: some of the 64 readings reach full scale, to examine during EC commissioning |
| Heap | Free 91,636 B (minimum 88,460 B) about 6 s after boot; free 88,760 B (minimum 86,156 B) after time sync; after three read-only HTTP requests (`/api/status` 7,337 B, `/api/config` 5,547 B): free 83,532–84,892 B, largest block 65,524–81,908 B, **minimum 25,636 B** |
| Task stacks (minimum free) | sensor 2,592 of 4,096 B; control 5,252 of 8,192 B; async_tcp 5,780 of 8,192 B; Arduino loop 5,600 of 8,192 B; MQTT not running |

Not done: no output was switched by hand, no sensor or pump calibration, no batch, no PC logging, no
OTA. The heap minimum is below the §5 acceptance value. Before long unattended operation or enabling
PC logging, measure it under controlled load (reboot, then one browser tab, then repeated requests)
to find out whether the dip comes from the JSON response streaming or from Wi-Fi receive buffering.
