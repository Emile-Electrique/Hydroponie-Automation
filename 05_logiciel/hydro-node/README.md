# hydro-node: autonomous hydroponics controller and live LocalT node

Firmware for the existing ESP32 hydroponics board: four MOSFET-driven peristaltic pumps (P1–P4,
whose bottles you assign), one **PHEC five-in-one instrument on RS-485 / Modbus RTU** (pH, EC,
solution temperature, TDS, salinity) behind an external UART-to-RS-485 converter (installed 2026-11-17:
automatic direction, ESP32 TX on GPIO23, RX on GPIO18),
a circulation relay, two light relays, and one unused MOSFET output on GPIO17. Revision 7 replaced
the former analog pH (4–20 mA) and EC inputs. The ESP32 owns every
control decision, output deadline and mixing or stability timer. It serves its own French web
interface without Internet access and, when PC logging is enabled, publishes live records to the
LocalT PC over MQTT. Closing the browser, losing the router or shutting down the PC does not stop a
commissioned controller.

## Per-machine light wiring and the VL53L0X level sensor (2026-12-16)

The two machines differ on header J8: **hydro-node** drives two light SSRs from R2 / R3 (GPIO26 /
GPIO27); **hydro-node2** has nothing on R2 / R3 and a VL53L0X on R4 (SDA, GPIO21), DC (SCL, GPIO22)
and RST (XSHUT, GPIO19) above its solution tank. R1 (GPIO25) is the circulation SSR on both. One
firmware for both: configuration **format 11**, UI contract **11**, sources fingerprint `044fbffc`,
installed on hydro-node2. See [docs/validation.md](docs/validation.md) §LW.

| Area | What changed |
| --- | --- |
| **Light wiring** | Each light has a saved flag `schedule.lightN.connected` (default: wired, also for every older bundle). An unwired light is held OFF, cannot be forced, and is reported `connected:false` everywhere (`/api/config` hardware, `/api/status` lights and channels, MQTT `/meta`, console `outputs`). Éclairage: « Relais branché sur R2 / R3 » on each card, confirmed before unwiring; an unwired card shows « Non branchée » and nothing to command. Details: [docs/hardware_baseline.md](docs/hardware_baseline.md) §3.3 |
| **VL53L0X restart** | Every start now uses a fresh driver object. Before, an XSHUT reset (source or address change, or the automatic restart after 5 failures) put the unit back at 0x29 while the library still wrote through the tank's address, and the tank stayed in `address_not_taken` until a reboot |
| **VL53L0X ranging** | 200 ms timing budget (ST high-accuracy profile), back to back; σ 2.8 → 0.9 mm at 0.3 m on hydro-node2, and the window is `stable` (spread ≤ 8 mm, needed to capture a calibration point) 100 % of the time instead of 70 % |
| **Console** | One `level:` line per sensor start (address it answered at, XSHUT pin, budget) and one per run of failed starts; `outputs` marks an unwired light |

## Machine identity (2026-11-21)

Implements `Reference/21-nov-update/Claude_Hydro_Node2_Deployment_Identity_Prompt.md`. One firmware for
every board; each unit's identity is read or stored on that unit. Configuration **format 10**, UI
contract 10. See [docs/validation.md](docs/validation.md) §ID for the deployment to hydro-node2.

| Field | What it is | Where |
| --- | --- | --- |
| **Identifiant matériel** (`device_id`) | `lt-` + the 12 hex digits of the factory Wi-Fi station MAC, read from eFuse (`esp_read_mac(ESP_MAC_WIFI_STA)`). It is the `node_id` the node already used for its MQTT topics and every PC record, so the PC contract does not change. It stays the same across reboot, firmware update, renaming and a reset of the application settings, and differs from board to board. It is an identifier, not a secret. Nothing is written to eFuse and no MAC address is changed | read-only everywhere |
| **Identifiant court** | The last 6 hex digits: a visual aid in the header badge, never a key | header badge, windows |
| **Nom de la machine** (`network.machine_name`) | A label, 1–32 bytes. A unit never named shows « Hydro-node » + its short ID; no sequence number is invented. Changing it restarts nothing | Connectivité › Système et capteurs › Détails › **Identité**, or the header badge; console `machine-name` |
| **Emplacement** (`network.location`) | Optional, 0–48 bytes | same |
| **Nom réseau** (`network.hostname`) | The mDNS / DHCP name, separate from the display name, with the network stack's rules. Changing it reconnects the station for a few seconds (the page asks first and keeps the numeric address as the recovery route). A name already answered by another device falls back to `hydro-<6 hex>`, and the page says so | same tab (it left Réseau › Avancé) |

What shows the machine: the header (name + short-ID badge), the browser tab title (« Hydro-node 2 —
Nutriments »), the head of every configuration window and every confirmation, the Connectivité ›
Système card, `/api/status` → `node.{device_id, short_id, mac, machine_name, machine_name_set,
location}`, the serial banner and `status`, the diagnostic copy, and the retained MQTT `/meta`
(`machine_name`, `location`; optional in the schema, republished at once on a rename). If **another
controller** starts answering at the same address, the page closes its windows without saving, drops
typed doses, clears the graph and says so. Nothing is resent: every command already carries the
`boot_id` it targets. There is no import of another unit's configuration file, so a unit's identity
cannot arrive that way.

## Interface revision 2 (2026-11-20): one configuration window, compact pages

Implements `Reference/20-nov-update/Claude_Hydroponics_UI_Revision_2_Prompt.md`. Presentation only:
every setting, calibration, default, controller rule, interlock, sensor and RTC path and network
recovery of revision 8 is unchanged (configuration format 9, UI contract 9). One console command was
added for the field check of the I²C wiring: `i2c-scan` (read-only). See
[docs/validation.md](docs/validation.md) §UI2 for what was verified where.

| Area | What changed |
| --- | --- |
| **One window** | Every configuration window (bottle, Boucle de contrôle, tank, calibration, network, clock, logging, details, pH/EC loop, recipe, Remplir, sensor editors) uses one shell: the **same outer size** at a given screen size (about 1100 × 650 on a computer, bounded by the viewport; taller on a portrait tablet; full screen on a phone), with the title and ✕, tabs, content, status line and footer always in the same places. Changing tab, showing an error or a question never resizes or moves it. Nothing scrolls on a computer: two columns, one-line help with the rest in an **Aide** tab, and pages of 4–6 for long lists (Wi-Fi networks, tank calibration points, recipe phases, the readiness list). Questions (discard changes, write the RTC, forget Wi-Fi, restart) appear **inside** the window. A view opened from a window replaces it, with « ‹ window » to go back and the draft kept: windows never stack |
| **Nutriments** | « Réglages partagés des boucles » is gone from the page: **⚙ Boucle de contrôle** (cog and label, one button) opens a window with **Nutriments A+B** (recipe, phase, ratio and solution volume as context; A+B dose per litre with the worked example; mixing wait; delay under the threshold), **Correction pH** (pH+ / pH− per litre, out-of-range delay, mixing wait, corrections per 24 h) and **Sécurité** (« Exiger la circulation » and the live state of each protection). A one-line summary sits beside the button. **Mise en service** is one line: a count, the most relevant missing fact with its action, and « Tout revoir (N) » for the paged list (« Liste complète (N, dont M hors boucles choisies) » when it also holds items of a loop that is not chosen); each « Régler » opens the right window, tab and field. Opening or browsing never starts a pump, changes a loop or saves |
| **Réservoir** | The two tank cards side by side and **Circulation** underneath across both, in the same grid (stacked on a phone). The circulation's cog opens Boucle de contrôle › Sécurité. A configuration taken over from an older version is one line with « Détails… » |
| **Connectivité** | Four short cards in a 2 × 2 grid, each with its cog: **Réseau** (Wi-Fi · Point d’accès · Avancé · Aide), **Horloge** (Heure · RTC · Aide, with the NTP server; a missing DS3231 reads « non installé », neutrally; Internet/time is merged here), **Journalisation PC** (Destination · État · Aide), **Système et capteurs** → Détails (Système · Capteurs · Réseau · Maintenance: Copier le diagnostic, Réinitialiser le Wi-Fi, Redémarrer le nœud, each confirmed) |
| **Navigation** | Only the current main tab looks active (bold, blue underline); a hovered tab gets a light background only, and keyboard focus a dashed outline |

## Revision 8 (2026-11-20): Nutriments, two reservoirs, RTC, connectivity

Implements `Reference/20-nov-update/Claude_Hydroponics_UX_Reservoirs_RTC_Prompt.md`. Configuration
**format 9**. Installed on the COM7 board (MAC a1:b2:c3:d4:e5:01) the same day; see
[docs/validation.md](docs/validation.md) §R8 for exactly what was verified where.

| Area | What changed |
| --- | --- |
| **Nutriments** | A short **« Prêt pour le dosage automatique ? »** list names the few physical facts still missing (pump link and role, flow, solution volume, recipe, limits) with a button to each. Four bottle cards, each with its role, remaining quantity *estimated* against capacity, a truthful state (Prête, À étalonner, Quantité inconnue, Pompe à relier, Désactivée, Vide, Basse…) and the reason, the flow in mL/s with **Étalonner**, a manual dose with its duration preview and **Injecter**, **Remplir…** (bottle full / added quantity / exact quantity) and **Réglages**. The shared loop settings (A+B dose per litre with a worked example at the real solution volume and phase ratio, pH doses per litre, out-of-range delays, mixing waits, corrections per 24 h, « Exiger la circulation ») now live behind **⚙ Boucle de contrôle** (interface revision 2) |
| **Réglages panel** | A wide panel (up to ~1160 px; full screen on a phone) with three sections — **Flacon** (name, linked pump, role, capacity, estimated quantity, low threshold), **Étalonnage** (current flow, origin and date; guided measurement; or a flow measured earlier, marked « saisi par l’opérateur »), **Dosage et limites** (per-dose bounds, pulse range with a proposal from the flow, hourly / 24 h / session limits). Edits survive switching sections; Annuler asks before discarding; nothing is written before Enregistrer; « Arrêter la pompe » is in its header whenever a pump runs |
| **Guided calibration** | Prime (0.5–30 s) and measure (1–60 s, default 10 s) into a graduated vessel **without any prior flow**. The run is bounded by the controller and the pump's maximum pulse, serialized with every other pump action, stopped by Arrêter, and never starts a mixing wait or counts against dose budgets (nothing enters the reservoir). The flow is computed from the **measured** run time and the volume read |
| **Two reservoirs** | Réservoir shows « Solution nutritive » and « Réserve d’eau », each with its own name, capacity, source (**Manuel**, **VL53L0X**, **HC-SR04**), acquisition, calibration and alarms. Only the solution's volume enters dose calculations; a sensor-backed solution with a stale, invalid, uncalibrated or extrapolated reading **blocks** dosing instead of reverting to the old manual figure. Field calibration: two references (not necessarily empty and full) or a monotonic table, captured when the reading is stable or typed, with a curve preview; reversed or too-close references are refused; Annuler keeps the previous calibration |
| **DS3231 (optional)** | Detected on I²C (SDA 21 / SCL 22, 0x68). At boot a valid module time (oscillator-stop flag clear, fields valid) becomes the calendar; it is written only after NTP or a deliberate operator act, then at most daily on a 2 s drift, and read back. Connectivité › Horloge shows local time, source and RTC state; its window holds the time zone (Montréal/Toronto preselected), the NTP server and four actions: Synchroniser via Internet, Utiliser l’heure de cet appareil, Régler manuellement, Mettre à jour le RTC |
| **Connectivité** | Separate states — browser ↔ node, the node's Wi-Fi (with the app's numeric address, clickable and copyable), time, sensors — so an offline Internet never makes a working local system look broken (four cards since interface revision 2). The network chooser shows Connexion → Obtention d’une adresse → Connecté, a lock for secured networks, a password visibility toggle, and after success where to find the node. **« Réinitialiser le Wi-Fi… »** forgets only the network (confirmed), separate from restarting the node. Diagnostics fold away |
| **Defaults** | A new installation: 5 min mixing wait after every delivery, pH correction after 30 s out of band, circulation required, both tanks manual, RTC detected if present. An older installation keeps every value it had; only a mixing wait that was never set receives the 5 min default (listed for review) |
| **Favicon** | A MOSFET symbol (`/favicon.svg`, `/favicon.ico` 16/32 px), served by the node |
| **Fixed** | A network chosen from the page was stored without advancing the configuration revision, so the next setting saved from the page wrote the empty SSID back over it (found on the COM7 board). Fixed in `promoteCandidate()` |

## What to know first

| Topic | Behaviour |
| --- | --- |
| **Measurements** (revision 7, tab « Capteur PHEC ») | One PHEC instrument read over RS-485 once per second: the five values of one Modbus frame share one receipt time. EC is shown in mS/cm and is **sensor-reported** — its temperature basis is undocumented, so it is never labelled EC25. Temperature, TDS and salinity are monitored only, never dosing loops. The tab has four views: Mesures, Communication (wiring, serial settings, discovery), Étalonnage (the instrument's own pH and EC calibration commands) and Diagnostics (link counters, known manual errata). The installed converter's wiring (automatic direction, TX GPIO23, RX GPIO18) is the default for a new configuration. The TX/RX pair is **per-unit configuration** (Capteur PHEC › Communication › Câblage…, GPIO18/GPIO23 either way round), kept across reboots and firmware updates: **hydro-node2 is wired TX GPIO18 / RX GPIO23** (2026-11-21), the original hydro-node TX23/RX18. The page says whether a valid reply from the instrument has verified the wiring. EC stays unavailable until the electrode constant (K) is confirmed; pH and temperature do not wait for it. |
| **Sensor faults** | Readings must settle and qualify before Départ. If a reading a running session depends on fails (link lost, stale, invalid, temperature out of range…), **every dosing pump stops at once, the session ends, and a latch holds** until « Acquitter », which works only once the sensor is healthy again and starts nothing. A single missed poll is not a fault. A calibration takes the instrument and excludes all dosing until it is finished. |
| **One session lifecycle** | Two buttons in the header, on every tab. **Départ** starts a *new* session: phase 1, elapsed time zero, with the recipe and the loops selected at that moment. **Arrêter** stops the pumps, cancels a committed B portion, **ends the session** and prepares phase 1 for the next Départ. There is no paused session and no resume: a session exists exactly while it runs. Repeating either button is harmless. |
| **What a reset does not touch** | Arrêter preserves the selected recipe, the chosen loops, the reservoir volume, bottle quantities, calibrations and every dosing setting. It also preserves the **accounting**: consumption, the hourly and daily budgets, and any post-dose wait still owed. Stopping and starting again is not a way to get a fresh allowance or to skip a cooldown. Lights and circulation are untouched. |
| **Choosing the loops** | The pH and EC reading cards on Tableau de bord *are* the loop switches — clicking the card body selects or deselects that loop, **while the session is stopped**. There is no switch anywhere else. The gear on each card opens that loop's own settings (the pH band, or the recipe), with the trigger explanation for that loop. While a session runs the card says so and changes nothing, and the controller refuses the change whatever a stale page does. |
| **Two independent loops** | EC and pH are selected separately, on their reading cards. Either one alone, both, or neither — with neither, the node still monitors. A missing EC reading blocks EC only; a missing pH reading blocks pH only. They share one dosing scheduler, so two pumps never run at once. |
| **EC recipe** | An ordered list of phases, each with a duration in days, an EC target in mS/cm and an effective A:B ratio. The recipe follows the grow session's calendar time from its persisted start timestamp. After the last phase's duration the final target is maintained (« Maintien final »); it never restarts. A:B parts are proportions of delivered **volume**, converted to run times by each pump's own calibration. |
| **pH band** | Two settings, `pH minimum` and `pH maximum`. Inside the band nothing is requested; outside it, one bounded pulse in the right direction. No correction aims at the middle of the band. |
| **Automatic control** | Finite, bounded actions only. Every dose is written to the controller's storage before its pump turns ON, runs one pump at a time against a deadline, and counts against per-action, hourly, daily and per-session budgets. After a reset nothing is repeated: the node asks for a review. |
| **Operator doses** (tab « Nutriments ») | While dosing is stopped, each bottle card takes a volume in mL and dispenses it as **one finite ON interval**: `duration = volume ÷ calibrated flow`. One click starts it, one click stops it, one at a time. There is no indefinite ON switch and no manual mode. |
| **Bottles** (tab « Nutriments ») | Four bottles kept in the controller's storage: name, linked pump, capacity, remaining quantity and how it is known. `Remplir…` records a refill: bottle full (`current = capacity`), a quantity added, or the exact quantity now in it. Consumption is estimated from commanded ON time × the pump's calibrated rate. An unknown quantity stays unknown (never 0), and a power cut during a run makes the estimate uncertain. A bottle linked to no pump says so and cannot dose; Réglages › Flacon links it (the pump of the same number is proposed, never assumed). |
| **Lights** (tab « Éclairage ») | Lumière 1 above Lumière 2, in one centred column. Each has its ON/OFF times and exactly three controls, in this order: **Forcer ON — Schedule — Forcer OFF**. Exactly one is selected, and it says where the command comes from; the ON/OFF pill above says what the output is actually doing, so `Schedule` stays highlighted through the scheduled OFF period. `Schedule` saves the times, releases the override and follows the schedule — it works with the times unchanged, which is how you come back from a forced state. An override holds indefinitely; pressing the active button again changes nothing. |
| **Circulation** (tab « Réservoir ») | A direct ON/OFF selection on GPIO25: no schedule, and no dosing decision switches it. Départ and Arrêter never touch it. « Exiger la circulation » (Nutriments › Boucle de contrôle › Sécurité, also the cog on the Circulation card) makes automatic dosing wait for it. |
| **Reservoirs** (tab « Réservoir ») | Two tanks, « Solution nutritive » and « Réserve d’eau », independent of the four bottles. The solution's volume is the only one used for dosing; the reserve is never added to it. Each tank: Manuel (you type the volume), VL53L0X or HC-SR04 (a calibrated distance sensor; see [docs/hardware_baseline.md](docs/hardware_baseline.md) §9 for pins and wiring). No refill pump or valve exists or is switched. |
| **Bottle colours and injection marks** | Each bottle carries a colour by its **role** — Nutriment A amber, Nutriment B cyan, pH+ pink, pH− coral — on its level bar and on the graph. Renaming a bottle does not change its colour, and low or empty is always written out, never left to colour alone. Whenever a pump is commanded ON, a small mark in that colour is drawn in a narrow band at the bottom of the graph, over the interval it actually ran. A 300 ms injection appears at its true width; an A:B event shows A, a gap, then B, with nothing joining them. |
| **Graph** (tab « Tableau de bord ») | One combined chart with a **fixed relative-time axis**: `Live` at the right edge, `t-1min`, `t-2min`… at stationary positions, and the measurements moving left as they age. pH on the left axis (green), EC on the right (blue), independent scales. Three scopes — 10 min (default), 30 min, 1 h — as three windows on **at most one hour** kept in that browser tab's memory. Reloading starts empty. The node stores no measurement history and exports nothing. |
| **PC logging** | Live only. Records reach the PC only while logging is enabled, the broker is connected **and** the PC collector is running; nothing is buffered, retried or sent later, so PC graphs show gaps for those periods. A green network indicator alone never means history is being saved. |
| **Reachable without a network** | A node with no saved network serves its own Wi-Fi access point as soon as it boots, with no waiting period: `HYDRO-XXXX` by default, or the name and password set for it (§3). A node with a saved network tries it and, if it is not usable **ten seconds after power-on**, raises the access point alongside the attempt (AP+STA) without giving the saved network up. A network that had been working and stops for ten continuous seconds does the same. The access point serves the identical application, and nothing is ever fetched from the Internet. |
| **Choosing a network from the page** | Connectivité → Réseau ⚙ › Wi-Fi scans, shows signal strength, and takes an SSID and password. They are tried as **candidates** for 20 s: the saved network is replaced only if the new one actually works, and the access point stays up for at least 30 s of stable connection and 30 s with no client, so the operator's phone is never cut off mid-page. A network change never restarts the session, never cancels a committed dose and never touches the lighting or circulation overrides. |
| **Clock** | Durations, waits and timeouts run on the node's own monotonic clock and never depend on the calendar. The calendar is needed only for light schedules, recipe phases and PC record labels, and can be set from the browser (« Utiliser l'heure de cet appareil ») when there is no NTP server. A session started with no calendar is anchored monotonically and dated later, without restarting. |
| **Stored on the node** | Settings, calibrations, bottle inventory, the grow session and its recipe phase, the dose ledger and the light/circulation selections survive reboots, browser closes and PC outages. |
| **GPIO17** | Unused MOSFET output with no load. Its hardware definition is kept; it is **absent from the interface** and is never assigned to a dosing pump. |
| **Connected system** | The board on COM4 (MAC a1:b2:c3:d4:e5:02, identified by the operator as the hydroponics controller) received a **fresh install of revision 7 on 2026-10-30**, with pump power isolated, after two identical full flash backups (`flash_backups/`, private). It previously held Espressif's stock AT firmware and no hydroponics data, so nothing was migrated: it starts from factory defaults and must be commissioned. Since 2026-10-30 it serves its own access point **`hydro-node1`**, with a password chosen by the operator (§3). The board that ran revision 2.1 (MAC a1:b2:c3:d4:e5:01) and its settings were not connected. On 2026-11-17 the operator installed the PHEC converter and the instrument and asked for the open Wi-Fi network `wifi-local`, with the access point kept as fallback. That firmware is **installed** (build `202611171953-f9d0afda`): the instrument answers at address 1, 9600 8N1 on **TX GPIO23 / RX GPIO18** (wiring verified by reply), the node is on `wifi-local` at `http://192.168.1.72/`, and the settings survived a reboot. The board's Wi-Fi only stays usable with its transmit power capped (9.5 dBm, `docs/validation.md` §R7.14). The electrode constant is confirmed as **K = 1.0** (from its label), and EC reads a steady 1.56 mS/cm in solution. Neither pH nor EC is calibrated yet. **Second board** (COM7, MAC a1:b2:c3:d4:e5:01, formerly revision 2.1): upgraded on 2026-11-19 with its settings migrated (build `202611191737-1b491676`, `docs/validation.md` §R7.15). The same converter answers on TX 23 / RX 18. It serves `hydro-node1` from boot with no saved network, until a phone chooses one: the captive portal opens the app on the phone. Since build `202611191908-26535c28` (§R7.16): <br>• the chart has its own height on a phone <br>• a missing electrode K is explained, with « Choisir K… » <br>• the page arrives as two files instead of eight, so a phone's first load no longer drains the heap <br>Electrode K = 1.0 is confirmed on this board too; it read EC 0.33 mS/cm. |

**Status (revision 7, 2026-10-29; installed 2026-10-30; converter and station Wi-Fi 2026-11-17).** Both firmware images build without warnings; 182 host test
cases pass in 8 suites (controller, PHEC protocol and quality, outputs, bottle inventory, records,
live PC profile, services, configuration migration); 52 Python tests of the PC adapter (including
the JSON-Schema agreement check), 14 browser-module tests and 38 browser-harness interaction checks
pass (two consecutive runs); the web interface was exercised against a local mock of the node API.
On 2026-10-30 revision 7 was installed fresh on the COM4 board and boots cleanly (after a boot
crash found and fixed on that board, `docs/validation.md` §R7.10); the same day its access point was renamed `hydro-node1` with an operator-chosen password
(§R7.11). On 2026-11-17 the RS-485 bus, the instrument, station Wi-Fi, the served page with live
telemetry, and the heap under polling and bursts were measured on the board (§R7.14).
**No output has been tested, nothing is calibrated, the pumps are disconnected, and nothing has been
tested against the PC collector.** Real dosing stays blocked until the commissioning below is
complete. See [docs/validation.md](docs/validation.md) for exactly what was and was not verified.

**2026-11-17 (configuration format 8).** The installed converter is the firmware's sensor wiring; an
older stored wiring is replaced by it once; open Wi-Fi networks are supported; and the page shows
whether a valid reply has verified the TX/RX reading. Installed on the board the same day (§R7.13,
§R7.14). Commissioning on the board then found:
- the station Wi-Fi failing at full transmit power;
- the access point lifecycle misbehaving: `ap on` withdrew it at once, and stopping it disturbed the
  station;
- large replies able to exhaust the heap.

All three are fixed and re-tested on the board.

| Document | Content |
| --- | --- |
| [docs/hardware_baseline.md](docs/hardware_baseline.md) | Wiring, polarity, acquisition and limits confirmed from the validated source and the GPIO17 clarification; facts still to verify |
| [docs/hydroponics_control.md](docs/hydroponics_control.md) | State machine, the two independent loops, EC recipe phases, output ownership, bottle inventory, timing, budgets, restart policy |
| [docs/localt_hydroponics_profile.md](docs/localt_hydroponics_profile.md) | MQTT topics, live-only delivery, records, collector readiness, PC mapping |
| [docs/schemas/](docs/schemas/) | JSON Schemas, registry, serializer-generated fixtures |
| [docs/validation.md](docs/validation.md) | Builds, tests, memory before and after, partitions, what needs hardware or PC validation |
| [docs/review_resolution.md](docs/review_resolution.md) | How the earlier review findings were resolved or retired |
| [docs/LocalT_continuity_report.md](docs/LocalT_continuity_report.md) | Architecture continuity report for the next LocalT node |
| [pc_integration/](pc_integration/) | Handoff for the PC repository: parser, SQL guidance, live harness, checklist (integration pending) |

## Safety first

* Nothing uploads firmware automatically. Build first; install only deliberately, in an
  operator-supervised session (section 2). The connected system may hold configuration,
  calibrations and bottle quantities worth keeping: back them up and do not erase them.
* A fresh node starts with **both loops disabled** and every calibration-dependent value unset, so no
  automatic dose can run. An operator dose is one finite interval derived from the pump's calibrated
  flow and stays within the configured and hardware limits (300 s ceiling).
* There is no latched manual output any more: a dosing pump only ever runs against a deadline.
* For the first sessions on the real board, disconnect pump power or replace the pumps with
  indicator loads, and verify each output's polarity and reset behaviour
  ([docs/hardware_baseline.md](docs/hardware_baseline.md) lists GPIO2 and GPIO15 reset notes).
* **Stops**, on every page and without logging in: `Arrêter` in the header stops dosing, including a
  running operator dose (`POST /api/stop`). The blanket stop is no longer a button — it stays
  available as `POST /api/outputs/all-off` and as the console commands `stop` and `all-off`, which
  switch all eight outputs OFF and hold the lights and circulation OFF until commanded again or
  until `resume-schedules`.
* The local page is plain HTTP on the LAN: the operator password authenticates, it does not encrypt.

## 1. Build and test (no hardware needed)

Requires PlatformIO Core (the VS Code extension installs it; its CLI is
`%USERPROFILE%\.platformio\penv\Scripts\pio.exe`), Python 3.8+ and, for the browser-module test,
Node.js. Dependencies are pinned in [platformio.ini](platformio.ini) and resolve from the local
PlatformIO cache.

```powershell
pio run -e esp32dev                 # controller image for the board (build only)
pio run -e esp32dev_sim             # simulation: outputs held OFF, plant model, identity sim-<mac>
pio test -e host_test               # 182 host test cases (MinGW)
python -m unittest discover -s pc_integration/tests -v
python tools/gen_schemas.py --check # registry, schemas and fixture copies up to date
node tools/web_tests/session_history.test.js
```

| Component | Version |
| --- | --- |
| Platform / framework | espressif32 6.11.0 / Arduino-ESP32 2.0.17 (ESP-IDF 4.4.7), xtensa GCC 8.4.0 |
| Libraries | 256dpi/MQTT 2.5.3, esp32async/AsyncTCP 3.5.0, esp32async/ESPAsyncWebServer 3.12.0, bblanchon/ArduinoJson 7.4.3 |
| Charts (bundled in the image) | uPlot 1.6.32 (MIT, `web/vendor/`) |
| Host tests | platformio/windows_x86 1.2.0 (MinGW GCC 5.1), Unity |

The web interface (`web/`) is compressed into the application image at build time by
`tools/build_web_assets.py`; there is no filesystem image. **Never run `pio run -t uploadfs`.**

## 2. Installing on a board (operator-supervised)

Every step below opens the serial port and resets the ESP32. Do it only while you are at the system,
with pump power disconnected or indicator loads connected. Replace `COMx` with the board's port (the
connected system currently appears as COM4).

1. Find out which firmware the board runs (its web page or boot messages) and confirm the flash size
   (expected 4 MB):

   ```powershell
   $py = "$env:USERPROFILE\.platformio\penv\Scripts\python.exe"
   $esptool = "$env:USERPROFILE\.platformio\packages\tool-esptoolpy\esptool.py"
   & $py $esptool --chip esp32 --port COMx flash_id
   ```

2. **Back up the whole flash first.** The file contains Wi-Fi credentials (and, for the legacy
   firmware, its OTA password): keep it private.

   ```powershell
   & $py $esptool --chip esp32 --port COMx read_flash 0 0x400000 hydro-node-backup.bin
   ```

3. Choose the path that matches the board:
   * **Legacy validated firmware** (Arduino default partition table): erase only the former SPIFFS
     region that the new `cfg`, `ctrl` and reserved partitions reuse, so the controller never finds
     unreadable storage. `nvs` (Wi-Fi driver credentials, legacy schedules) and `otadata` are kept;
     the schedules are imported once.

     ```powershell
     & $py $esptool --chip esp32 --port COMx erase_region 0x310000 0xF0000
     ```

   * **Already running hydro-node firmware:** do **not** erase anything. The upload writes the
     bootloader, partition table, OTA selector and application only; configuration, calibrations,
     the dose ledger and the bottle inventory stay, and older storage formats are migrated once (a
     remaining bottle quantity that was never stored stays unknown).

4. Build and upload, then open the serial monitor (115200 baud):

   ```powershell
   pio run -e esp32dev -t upload --upload-port COMx
   pio device monitor -e esp32dev --port COMx
   ```

5. The banner shows `node_id` (`lt-` + the MAC), the `boot_id`, the reset reason, the configuration
   and control-storage states, the hostname, Wi-Fi state and, while no operator password exists, an
   8-digit **web setup code** valid for this boot. Every output starts OFF.
6. Storage the firmware will not initialize on its own (it never formats after a read error): if
   configuration or control storage is reported unavailable, run `storage-init-config CONFIRM` or
   `storage-init-control CONFIRM`, or use the matching buttons on the Connectivité page. Both refuse
   to run while that storage is healthy, so readable settings, ledger and bottles are never erased.
   Dosing stays inhibited while control storage is unavailable.

USB recovery is the same `upload` command; configuration and control partitions survive it.
Returning to the validated firmware is described in
[Reference/legacy_validated_firmware/README.md](Reference/legacy_validated_firmware/README.md).

### 2.1 The connected board: revision 2.1 → revision 7

The board holds a **format-2** configuration and ledger written by revision 2.1. Revision 7 migrates
them at its first boot ([docs/hydroponics_control.md](docs/hydroponics_control.md) §12.2), and the
page lists what it carried over under Réservoir. In short:

* **Kept:** recipe, pH band, pump roles, rates and limits, bottles and their quantities, dose
  accounting, light schedules, Wi-Fi, hostname, PC-logging and time settings, secrets.
* **Ended:** a running session (its readings came from the analog inputs). Dosing stays impossible
  until the PHEC sensor is commissioned (wiring, electrode constant) — §5.
* **Converted only if exact:** the pH corrections were absolute millilitres per correction. If the
  session that was running recorded a reservoir volume, that volume is adopted and each pH volume
  converts to mL/L exactly; otherwise the per-litre fields stay empty, the old figures are shown
  beside them, and the pH loop waits for you to enter the amounts.
* **Changed:** a circulation that ran on a **schedule** (the case here) has no equivalent any more:
  it is saved OFF until you choose Circulation ON or OFF on the Réservoir tab, where the old times
  are shown.
* Owed post-dose waits are rebuilt from the dose ledger; nothing is replayed.

The image to install is the **production** build `.pio/build/esp32dev/firmware.bin` (`pio run -e
esp32dev`), never `esp32dev_sim`, whose banner reads « SIMULATION ». The partition table is the one
installed on 2026-09-14, so `nvs`, `cfg` and `ctrl` are not touched by the upload.

**Backup and recovery.** Before writing anything, read the whole 4 MB flash twice and compare the
two files (identical hashes prove a good read); keep them private, they contain Wi-Fi credentials:

```powershell
& $py $esptool --chip esp32 --port COM4 read_mac
& $py $esptool --chip esp32 --port COM4 read_flash 0 0x400000 flash_backups\hydro-node-rev21-<date>-a.bin
& $py $esptool --chip esp32 --port COM4 read_flash 0 0x400000 flash_backups\hydro-node-rev21-<date>-b.bin
Get-FileHash flash_backups\hydro-node-rev21-<date>-*.bin -Algorithm SHA256
```

To return to exactly the state before the upload — revision 2.1 **and** its format-2 settings,
ledger and Wi-Fi data — write the backup back whole:

```powershell
& $py $esptool --chip esp32 --port COM4 write_flash 0x0 flash_backups\hydro-node-rev21-<date>-a.bin
```

Restoring only the application is not enough to go back: revision 7 rewrites the configuration in
format 8, which revision 2.1 cannot read.

## 3. Network access and the operator account

A node is commissioned from a phone or a laptop, with no router, no Internet and no serial cable.

### Connecting to the node's own access point

1. Power the node. If it has **no saved network**, its access point is up as soon as the radio is —
   there is no waiting period, because there is nothing to wait for. If it **has** a saved network
   that does not answer, the access point joins the attempt **ten seconds after power-on**; the
   saved network is kept and retried in the background the whole time.
2. On a phone or laptop, join the node's Wi-Fi network. Unless it has been renamed (below), it is
   named **`HYDRO-XXXX`** (the whole name in capitals), where `XXXX` is the last four hexadecimal
   digits of the node's MAC address. The board on COM4 (MAC `a1:b2:c3:d4:e5:02`) was renamed
   **`hydro-node1`** on 2026-10-30.
3. The default WPA2 password is twelve characters derived from that same MAC. It is **printed on the
   serial console when the access point comes up** and is never shown on the page, in `/meta`, in
   records, in MQTT or in the ordinary logs. Read it once over USB and keep it; it changes only if you
   set your own (below). The COM4 board uses the password its operator chose.
4. Open **`http://192.168.4.1/`**. That is the whole application — the same six tabs, the same
   controls, the same live state. Nothing on the page is fetched from the Internet, and every
   endpoint it calls is derived from the address you typed, so it works identically on the access
   point, on the LAN and through the hostname.

The access point is a normal operating state, not a failure: the page says so, and says why
(« aucun réseau enregistré » or « réseau enregistré indisponible »). Control never stops while it is
up, and the node does not reboot to raise or drop it.

### Naming the access point

The name and the WPA2 password can be replaced from the page, **Connectivité → Réseau ⚙ › Point d’accès**,
or over USB and the API (the page and the console both go through that API):

| Setting | Page (Réseau › Point d’accès) | Serial console | API | Accepted |
| --- | --- | --- | --- | --- |
| Name | « Nom du réseau »; empty restores `HYDRO-XXXX` | `ap-ssid <name>`; `ap-ssid -` restores `HYDRO-XXXX` | `network.ap_ssid` (`POST /api/config`) | 1–32 bytes, kept exactly as typed (case included), no leading or trailing space |
| Password | « Nouveau mot de passe » (empty keeps the current one); « Revenir au mot de passe d’origine » | `ap-password <key>`; `ap-password -` restores the MAC-derived key | `ap_password` (`POST /api/secrets`) | 8–16 printable ASCII characters |

The page checks both before sending anything, never shows a password (its field starts empty), and
says before saving that every device on the access point — including the one in use — will be
disconnected.

A change reaches the running access point two seconds later, without a reboot: connected phones and
laptops drop off and must rejoin with the new name or password. Both are stored on the node and
survive reboots. The name is public — it is broadcast, and `/api/config` and `/api/status` show
it. The password is write-only: like the default one, it appears only on the serial console when the
access point comes up. WPA2 needs at least 8 characters; the node stores at most 16, so that an
older image installed back can still read its secrets.

### Putting the node on your Wi-Fi

**From a phone (no saved network yet).**
1. Join the node's access point (`hydro-node1` on the COM4 and COM7 boards; `HYDRO-XXXX` unless
   renamed). Its DNS answers every name with the node (a captive portal), so the phone opens the
   application by itself in its sign-in sheet. If it does not, open any `http://` address, or
   `http://192.168.4.1/`.
2. The alert bar says the node is on no network: tap « Choisir un réseau… ».
3. Pick the network. For an open network (« ouvert », for example `wifi-local`) the password field
   disappears. Tap « Connecter ».
4. The overlay then gives the node's new address as a link, for example `http://192.168.1.60/`, and
   `http://hydro-node.local/` on an iPhone or computer. Join that network on the phone and tap the
   link. The access point stays up while the phone is still on it.

A node with no saved network serves its access point from boot. `wifi-forget` on the console returns
a node to that state: it clears the saved network and the copy older firmware left in the Wi-Fi
driver.

From the page: **Connectivité → Réseau ⚙ › Wi-Fi**. The tab lists, six per page, the networks the node can see with
a signal indicator, names the ones whose security it cannot join instead of offering them, marks
open networks « ouvert » (leave the password empty), and accepts a manual SSID for a hidden network.
« Actualiser » rescans. An open network is a saved network like any other: the SSID alone is enough,
and the access point remains the fallback.

What you type is tried as a **candidate** for 20 seconds. If it works it becomes the saved network;
if it does not, the previous one is untouched and the page says why (« Mot de passe refusé »,
« Réseau introuvable »…) with the overlay still open so you can correct it. Either way the node
does not reboot, and the access point stays up until the new connection has been stable for 30
seconds **and** no client has used the access point for 30 seconds — your phone does not follow the
new network by itself.

Retries after a failure are bounded: 30 s, then 60 s, then 120 s forever. Never a reboot loop. The
driver's own reconnection gets the first try: the node's first retry waits 30 s from the drop.

* **Transmit power is capped at 9.5 dBm** (`hw::kWifiMaxTxPowerQdBm`). On the COM4 board, at full
  power (18–20 dBm), the station stayed associated but stopped passing any traffic 12–118 s after
  every connection; at the cap it ran clean (§R7.14). The likely cause is the 3.3 V rail sagging
  under transmit bursts now that the RS-485 converter shares it: a stiffer supply is the real fix.
  `wifi-txpower <dBm>` changes the cap for one boot, to test a site.
* **The access point follows the station's channel** while the station is associated. `ap on` keeps
  it up until it has been idle for 30 s. When it stops, the node pings the gateway four times and
  re-associates only if nothing answers. The fallback access point is then held off for 45 s while
  DHCP completes.

* **Console equivalents** (USB): `wifi-ssid <ssid>` and `wifi-password <passphrase>`
  (`wifi-password -` for an open network such as `wifi-local`), applied without reboot; `status` prints the current address; `ap on` / `ap off` force the access point.
* **Open the page** at `http://hydro-node.local/` (the enrolled hostname is kept), or at the IP shown
  by `status`. New nodes use `hydro-<mac6>.local`; a hostname collision is reported and the IP keeps
  working.
* **Local web authentication is DISABLED in this build.** The page opens directly and **every client
  that can reach the node can operate it**, including the pumps. This is a deliberate, temporary
  setting: `HYDRO_WEB_AUTH` in `src/app_config.h`, which defaults to `0`. Rebuild with
  `-D HYDRO_WEB_AUTH=1` to restore the operator password; the stored password hash, the console
  command `auth-password`, and the lockout logic are all still in place and untouched. Put the node
  on a network you trust, or restore the password, before treating it as protected. The node reports
  the effective mode honestly in `GET /api/auth/state` and in `system.web_auth`.
* **Wi-Fi, MQTT and OTA credentials are unaffected** by that switch. Secrets stay write-only: the
  page, `/meta`, records and logs never show them.

## 4. PC logging and time

PC logging is disabled by default; a node without a PC is a normal, fully working node.

1. On the PC: a LAN NTP server and the Mosquitto broker. Give each node its own broker account whose
   username is its `node_id`, allowed to publish only its own `records`, `availability`, `meta` and
   `health`, and to read `localt/v1/collector/status`
   ([example ACL](pc_integration/harness/mosquitto/acl.conf.example)).
2. On the node, in the « Réseau, journalisation PC et heure » and secrets forms of the page, or on
   the console:

   ```text
   ntp-host 192.168.1.50                (your PC's LAN address; no public fallback)
   timezone EST5EDT,M3.2.0/2,M11.1.0/2  (POSIX TZ, used for schedules and display)
   mqtt-host 192.168.1.50
   mqtt-port 1883
   mqtt-user lt-<12-hex-mac>
   mqtt-password <password>
   logging on
   ```

3. The PC collector must store `localt.hydroponics.v1` records and publish its readiness heartbeat.
   That adapter does not exist in the PC repository yet: until it does, records published by the node
   are not stored anywhere ([pc_integration/](pc_integration/), integration pending).
4. Connectivité separates Wi-Fi, the broker connection and collector readiness (« collecteur prêt »,
   « pas prêt », « aucun battement récent », « état inconnu »), with published and discarded counts.
   Discarded records are expected while the PC is not collecting; nothing is resent.

### Two clocks, on purpose

The node keeps its durations on a **monotonic** clock that starts at zero every boot: every dose
deadline, mixing wait, stability window, post-dose wait, cooldown and connection timeout is measured
with it. None of them can be disturbed by the calendar moving, and all of them work on a node that
has never known the date.

The **calendar** is used for three things only: light schedules, the EC recipe's phase, and the
timestamps on PC records. Connectivité states it in one line — « Synchronisée » (from NTP),
« Heure locale » (running on its own since the last synchronisation) or « Heure à régler ».

### The optional DS3231 clock

With a DS3231 module on SDA GPIO21 / SCL GPIO22 (3.3 V; wiring and the cell-charging caveat in
[docs/hardware_baseline.md](docs/hardware_baseline.md) §9), a node that boots without network takes its
calendar from the module, as long as the module's oscillator-stop flag is clear and its registers
decode to a plausible date. The module is kept in UTC; the time zone turns it into local time, so a
daylight-saving change never rewrites it. It is written only after NTP or after you set the clock
yourself (« Utiliser l’heure de cet appareil », « Régler manuellement… » with « Écrire aussi le RTC »,
or « Mettre à jour le RTC »), then at most once a day when it drifted by 2 s or more, and every write
is read back. Durations, doses, waits and budgets never use the calendar: a clock jump changes none
of them, and no missed dose is replayed after an outage — Départ stays the operator's action.

### Setting the clock with no Internet

**Connectivité → Horloge ⚙ › Heure → « Utiliser l'heure de cet appareil »** sends the browser's clock to the node. The
proposed time is shown before you confirm, so a phone set to the wrong zone is caught rather than
adopted. A node that already has a valid clock is not overwritten silently: replacing it asks a
second, explicit question, so opening the page on a stale device does not move the schedules.

### What still needs the calendar

Without a valid clock, records carry `utc_ms: null` and `quality: "unsynced"`, and scheduled lights
stay OFF while local time is invalid (a forced light stays forced, with no invented expiry, and an
override survives a reboot). Both loops keep running on monotonic time.

A grow session no longer needs a clock to start: with none available it is anchored on the node's
monotonic clock, runs its recipe normally, and is **dated** — not restarted — the moment a clock
arrives in the same power-on. Its elapsed time is carried across.

What cannot be recovered is the age of a session that was started without a clock and then lost
power before one arrived: the node has no battery-backed clock, so it cannot know how long it was
off. It says so (« âge à confirmer »), holds the recipe on its last applied phase rather than
rewinding it to day one, and offers **« Âge de la session… »** for the operator to enter the age in
days. That answer becomes a real start date and the phase follows from it, applying to subsequent
events only — a committed A:B pair is never rewritten.

## 5. Commissioning and calibration

Do the first steps with indicator loads or pump power disconnected. Nutriments → « Mise en
service » counts what each chosen loop still needs and names the first item; « Tout revoir » lists
them all, each with a button to the right window, tab and field. A loop that is not chosen is not a
failure.

1. **Bottles and pumps.** **Réglages** on a bottle card (the gear on the Tableau de bord opens the
   same panel) has three sections. **Flacon**: name, the pump linked to this bottle, that pump's role
   (choosing a role another pump holds swaps the two), `Capacité pleine`, `Quantité estimée`, low
   threshold. The pump's GPIO is shown read-only; renaming changes the display name only. A quantity
   is only editable between doses: while the session runs or an injection is in flight, the
   controller refuses the change itself.
2. **Flow.** **Étalonner** on the card (or Réglages › Étalonnage): put the pump's outlet in a graduated
   vessel, optionally **Amorcer** (0.5–30 s), then **Démarrer la mesure** (1–60 s, 10 s proposed). The
   controller runs it and stops it; read the collected volume and type it: the flow is volume ÷ the
   measured run time, saved with Enregistrer and marked « mesure guidée ». No prior flow is needed. A
   flow measured earlier can be typed instead (`33 mL en 2 s`), marked « saisi par l’opérateur ».
   That rate is used for automatic dosing and for operator injections alike.
3. **How much a correction delivers.** Nutriments › **⚙ Boucle de contrôle** (Nutriments A+B and Correction pH).
   `Dose A+B par litre (mL/L)` is **one total** for the pair, multiplied by the solution volume exactly
   once and then divided by the phase's A:B ratio; the card shows the worked example
   (`60,0 L × 0,500 mL/L = 30,00 mL de A+B → A 18,00 mL puis B 12,00 mL`) and says when a part
   would fall below a pump's reliable minimum (refused, never rounded up). `Dose pH+ / pH− par litre`
   are each bottle's own amount; only the bottle the error calls for is ever dispensed. No universal
   pH dose exists: start from the product sheet and small trials.
4. **Per-dose bounds and the wait.** Réglages › Dosage et limites: `Minimum par dose` and `Maximum par
   dose` are the volume window of one dose from that bottle; the A:B planner scales the pair against
   them, together, so the ratio is preserved. `Temps de mélange après dose (min)` is set per loop in
   the shared settings (5 min proposed on a new installation): it starts when a pump that delivered
   into the reservoir turns OFF and blocks the next dosing event of **both bottles in its loop**,
   including the second half of an A:B pair and any operator injection. A calibration or priming run
   into a vessel starts none.
5. **Pulse and cumulative limits.** Réglages › Dosage et limites. Under `Durée d’impulsion (ms)`, measure the shortest pulse that
   delivers reliably and enter it as `Minimale fiable`, with the longest single run you accept as
   `Maximale acceptée` (10 ms – 300 s; set both or neither). « Proposer les impulsions depuis le débit »
   fills the pulses that deliver your per-dose bounds at the calibrated flow — to verify on the pump. **The controller refuses every dose of a pump
   whose pulse range is unset**, and the loop stops on « plage d’impulsion non configurée ». Under
   `Limites cumulées (mL)`, set `Par heure`, `Par 24 h` and `Par session`; each must not exceed the
   next, and the maximum per dose must not exceed the hourly one. The remaining shared values sit in
   the same overlay, labelled by scope: `Durée hors plage avant correction (s)` for that loop,
   `Corrections de pH par 24 h` on the pH cards, and the circulation requirement.
6. **PHEC wiring** (Capteur PHEC › Communication). The converter installed on 2026-11-17 is preset
   ([docs/hardware_baseline.md](docs/hardware_baseline.md) §4): automatic direction, its TXD on
   GPIO23 (ESP32 TX), its RXD on GPIO18 (ESP32 RX), no DE/RE output, the instrument on its own 12 V
   supply. The node polls it from the first boot at the documented address 1, 9600 baud, 8N1. The
   TX/RX reading of the converter's terminal names is **verified only by the instrument's answer**:
   the TX/RX row reads « vérifié par réponse » (and the console prints `PHEC: valid reply … wiring
   verified`) once a CRC-valid frame has arrived, « déclaré, sans réponse » before. If it stays
   unanswered: power, A/B, the shared ground, then « Câblage… » to swap TX and RX. « Tester la
   liaison » reads the five registers once; « Relire les paramètres » shows the instrument's own
   address, baud rate, parity and active reporting; « Rechercher le capteur » looks for it at the
   supported settings. « Câblage… » still takes another wiring (`manual_de_re` with its direction
   pin, or `unconfirmed`, which stops the bus).
7. **Electrode constant and calibration.** Confirm the electrode constant K (0.1, 1 or 10) from the
   instrument or electrode label; no register reports it. Until then EC, TDS and salinity show as
   requiring configuration and the EC loop reports `ec_electrode_profile_unconfirmed`. With K = 1 the
   EC range ends at 2.000 mS/cm, and a recipe target above it is refused. The instrument's own
   calibration (Capteur PHEC › Étalonnage) is maintenance, not a prerequisite: pH 4.00 → 6.86 → 9.18
   and, for K = 1, EC 1408 µS/cm. The page waits for a stable reading, sends one command per point
   and then verifies the result; ending asks you to confirm the probes are back in the reservoir.
   Every dose is refused while a calibration is open.
8. **Réservoir.** Onglet Réservoir → the « Solution nutritive » card. With a manual source, type
   `Volume actuel (L)` on the card: saving replaces the previous figure; zero means an empty tank and
   blocks dosing that needs water; unknown and zero stay distinct. With a level sensor: **Configurer**
   (source, pins or address, acquisition, alarms), then **Étalonner**: wait for « stable », capture a
   low reference and enter its litres, capture a high reference and enter its litres (two known levels
   are enough; 0 L only if the tank is really empty), check the curve and the current estimate, then
   Enregistrer. An irregular tank takes a table of up to eight points. A reading outside the
   references is shown as extrapolated and never used for dosing. Circulation is on the same tab.
9. **Loops and recipes.** On Tableau de bord, the gear on the **pH card** sets `pH minimum` /
   `pH maximum`; the gear on the **EC card** chooses the recipe under `Recette · prochaine session`.
   `+` creates one (five maximum) with a suggested name, one phase and the 7-day default; a valid EC
   target is required before it can be saved. `Modifier cette recette…` edits the selected one in
   place. Selecting or editing never rewrites a session already under way — the header keeps showing
   the recipe that session actually follows. Each gear also states what actually triggers a
   correction on that loop; there is no separate `Déclenchement du dosage` panel any more.
10. **Choose the loops.** On Tableau de bord, click the pH card, the EC card, or both. This is the
    only place a loop is selected, and it works only while no session is running.
11. **Départ.** The green button in the header starts a new session: phase 1, elapsed time zero, with
    the recipe and loops selected at that moment. It is refused — with its reason — while a
    calibration procedure is open, while an injection runs, with no loop chosen, with the
    commissioning incomplete, while a selected loop's readings are still settling or qualifying, or
    while a sensor fault is latched. Nothing is created when it is refused.

Daily use: `Départ` and `Arrêter` in the header, `Remplir` when you refill a bottle, and
a measured injection from a bottle card when dosing is stopped. After a reset with an active session, the overview shows
a review before automatic dosing resumes; the node never replays a dose.

## 6. Operator doses and outputs (tabs « Nutriments » and « Éclairage »)

1. Open the page (no login: see section 3).
2. **Nutriments** holds one card per bottle and its pump. While the session is **En marche**, the
   loops own the pumps and the manual `Doser` actions are unavailable. While dosing is **Arrêt**:
   enter a volume in mL, press `Doser`, and the controller computes `volume ÷ calibrated flow`,
   switches that pump ON and switches it OFF itself at the end. `Doser` becomes `Arrêter` for that
   card while it runs; every other card's dose action is disabled until it finishes.
   A single click starts a valid request — there is no confirmation and no queue.
3. `Remplir` declares the bottle physically refilled and sets the recorded amount to the configured
   capacity. It is an inventory update, not a pump command; repeated clicks cannot exceed the
   capacity, and it is refused while that pump is dispensing.
4. **Éclairage** holds one card per light (GPIO26, GPIO27) and one for circulation (GPIO25). Each
   light takes `Heure ON` and `Heure OFF` in 24-hour `HH:MM` and has `Forcer ON` / `Forcer OFF`.
   ON is inclusive, OFF exclusive, and 20:00 → 06:00 crosses midnight. Schedules are evaluated on
   the node, and stay OFF while local time is invalid (`Horloge indisponible`).
5. **Override policy (explicit default):** a forced light stays forced **until you press
   `Schedule`**. No expiry exists, none is computed and none is shown, so the state does not depend
   on the clock and is not released by a reboot, a reconnection or a schedule boundary. Pressing the
   button that is already active is not a release — it is the same state. This is deliberate: an
   override is an operator's decision about the room, and only an operator ends it.
6. **There is no « TOUT ARRÊTER » button.** It was removed from the interface in revision 4: `Arrêter`
   in the header stops dosing, and lights and circulation are commanded individually. The console
   keeps `all-off` and `resume-schedules` for a physical intervention over USB.

Console equivalents: `stop`, `all-off`, `resume-schedules`, `outputs`. The retired `manual` and
`output` commands answer with the tab that replaced them.

## 7. Bottles and estimates

* Each bottle keeps its name, the pump it feeds, the capacity, the remaining quantity and how that
  quantity is known. Everything is edited in one compact overlay per bottle, reachable by the same
  gear from the Tableau de bord and from Nutriments — one component, one set of values, one write.
* `Quantité actuelle` is an **absolute** amount in mL: saving 650 means the bottle now holds an
  estimated 650 mL. Zero is a valid empty bottle, not a missing value. It is validated against the
  capacity, reported beside the field when refused, and refused by the controller while dosing runs
  or an injection is in flight. Correcting it resets neither the dose budgets nor the calibration.
* An edit is refused while that bottle's pump runs, or when the bottle changed since the overlay was
  opened. A field you did not touch is not sent, so an untouched `Quantité actuelle` never overwrites
  newer consumption. Refills never reset dose budgets.
* Estimates come from commanded ON time × calibrated rate: not measured flow. Without a calibrated
  rate the card says `Débit à définir` and no dose can be requested. During a run the estimate is
  saved when the pump stops; after a power cut the last saved value is kept and marked uncertain.
* If a dose is stopped early, only the quantity estimated for the part that actually ran is deducted.
* A bottle problem is shown on its own card (`Basse`, `Vide`); there is no global banner.
* Circulation, lights and GPIO17 never consume a bottle.

## 8. OTA updates

1. Provision a unique OTA credential (12–64 characters): console `ota-password <password>` or the
   secrets form. Without it OTA is disabled.
2. Upload from the PC (prompts for the credential without echo):

   ```powershell
   powershell -NoProfile -ExecutionPolicy Bypass -File tools\ota_upload.ps1 -NodeAddress 192.168.1.60
   ```

Before writing flash the node commands all eight outputs OFF (light overrides and the circulation
selection are not restored until the node boots and evaluates them again), records any interrupted dose, commits its dose ledger and bottle inventory, and announces
`updating` to the PC; it refuses the update if that takes more than 3 s. A failed update keeps the
current image, with an interrupted dose left in review. A successful one reboots with a new
`boot_id`, every output OFF and the normal recovery policy. The Arduino core's configuration enables
bootloader rollback; the new image confirms itself after 60 s of healthy operation. That rollback
path has not been tested on the board. ArduinoOTA authenticates uploads; it does not encrypt or sign
them. USB (section 2) is always the recovery route.

## 9. Graph, local data and PC history

The overview's graph uses a **fixed relative-time axis**: the labels (`Live`, `t-1min`, `t-2min`…)
stay at the same screen positions and the measurements move left as they age. A sample's position
comes from its acquisition timestamp minus the current time, never from its rank in the buffer.
Choosing another duration changes the visible window; there is no separate navigation mode.

Overlays follow the enabled loops: the pH band is shaded between its two boundaries on the left
axis, and the active phase's EC setpoint is a reference line on the right axis. A disabled loop
shows no target but keeps its measurement. A phase change inside the window is a restrained vertical
marker, and the earlier EC setpoint is kept as a step — the newest target is never applied
retroactively. Real gaps stay gaps: no line is drawn across an acquisition interruption.

| Where | Coverage |
| --- | --- |
| Browser graph | **At most the last hour** received by that browser tab, in RAM only (bounded ring, about 97 KiB), with explicit breaks where the page lost the node, the node restarted or acquisition stopped. Nothing is stored in the browser or on the node, and **the node interface exports nothing** |
| Node | Current state only: settings, calibrations, session progress and its recipe phase, dose ledger, bottle inventory, and the last few events used as graph markers |
| PC archive | What the collector received while it was running, once the PC adapter exists; missing stretches are expected gaps |

## 10. Simulation build

`pio run -e esp32dev_sim -t upload --upload-port COMx` installs a build whose outputs are held OFF,
whose ADC readings come from a plant model, whose identity is `sim-<mac>` and whose records say
`"simulated": true`. Use it on a spare board to try the interface, the two loops, bottles, sessions and
the state machine, or to exercise the PC harness. Never enroll its records as observations of a real
node, and never install it over a system whose stored configuration you need.

## 11. Serial console (115200 baud)

| Command | Effect |
| --- | --- |
| `help`, `status`, `config` | Commands; one-screen status; redacted configuration |
| `setup-code` | Web setup code for this boot (while no operator password exists) |
| `auth-password <password>` | Set the operator password (10–64 characters); ends sessions |
| `wifi-ssid <ssid>`, `wifi-password <passphrase\|->` (`-` = open network), `hostname <name>` | Station settings |
| `ntp-host <host\|->`, `timezone <POSIX TZ>` | Time source and zone (`-` clears) |
| `mqtt-host <host\|->`, `mqtt-port <n>`, `mqtt-user <user\|->`, `mqtt-password <pw\|->` | Broker |
| `logging on\|off` | PC logging (live only) |
| `ota-password <password>` | OTA credential (empty disables OTA) |
| `ap on\|off` | Force the access point up or down (it manages itself otherwise) |
| `ap-ssid <name\|->` | Access point name (`-` = `HYDRO-XXXX` from the MAC) |
| `ap-password <key\|->` | Access point WPA2 password, 8–16 characters (`-` = the MAC-derived one) |
| `wifi-forget` | Forget the saved network, including the Wi-Fi driver's own copy: the node serves its access point from boot until a network is chosen |
| `ping <a.b.c.d>` | Four pings from the node (whether it reaches a LAN host from its side) |
| `wifi-txpower [dBm]` | Transmit power cap for this boot, 2–20 dBm (not saved; the hardware profile's 9.5 dBm returns at restart) |
| `wifi-proto [bg\|bgn]` | Station 802.11 modes for this boot (not saved), applied by a reconnection |
| `stop` | Dosing pumps P1–P4 OFF now, including a running operator dose |
| `all-off` | TOUT ARRÊTER: all eight outputs OFF; lights and circulation held OFF |
| `outputs` | Output states |
| `resume-schedules` | Light schedules and the circulation selection write their outputs again |
| `tasks` | Task stack high-water marks and heap |
| `storage-init-control CONFIRM`, `storage-init-config CONFIRM` | Initialize unavailable or unreadable control/configuration storage |
| `reboot` | Every output OFF, then a controlled restart |

## 12. Troubleshooting

| Symptom | Check |
| --- | --- |
| Page not reachable | Join the node's own Wi-Fi (`HYDRO-XXXX` unless renamed; the COM4 board: `hydro-node1`) and open `http://192.168.4.1/` (§3) — it is there within ten seconds of power-on whenever the saved network is not usable. Over USB: `status` for the IP, or `ap on` |
| Reachable for a minute after connecting, then not, while `status` still says `wifi connected` | The station's data path failing while its association stays up: on the COM4 board, transmit power. `status` shows the cap (`tx power`); `ping <gateway>` from the console shows whether the node itself still gets through. Try `wifi-txpower 8`, and stiffen the 3.3 V supply (§R7.14) |
| Some page reads answer 503 `low_memory` | The node refused a large reply because the heap was short (several viewers at once); the page retries by itself |
| Wi-Fi password refused | « Réseau… » reports « Mot de passe refusé » and keeps the previous network. Nothing was saved; correct it in the same overlay |
| `Réseau introuvable` | Out of range, or the SSID was mistyped for a hidden network — the page cannot tell these apart |
| A network is listed but greyed out | Its authentication is not supported (enterprise/802.1X). The node cannot join it |
| `Injecter` is unavailable | The card says why: the session is running (Arrêter first), another pump is running, the bottle is linked to no pump, the pump has no role, or no calibrated flow (« Étalonner ») |
| A bottle card says « Pompe à relier » | Réglages › Flacon › « Pompe reliée »: the pump of the same number is proposed; check the tubing, then Enregistrer. Linking keeps the limits that pump already had |
| `solution_volume_unavailable` | The solution tank uses a level sensor and its reading is stale, invalid, uncalibrated or outside the calibrated references. Réservoir shows which; dosing waits for a valid reading (it never falls back to the old manual figure) |
| `solution_low` | The solution tank's low alarm is active and set to block dosing (Réservoir › Configurer › Alarmes) |
| Horloge: « présent, heure non valide (oscillateur arrêté) » | The DS3231 lost time (first power-up, flat or missing cell). Set the clock (network, this device or by hand) with « Écrire aussi le RTC », or « Mettre à jour le RTC » |
| The page says it does not match the firmware | A browser kept an older page: reload it (the alert offers « Recharger ») |
| Circulation or a light stays OFF | Outputs held OFF after a console `all-off`: command the output again, or `resume-schedules`; or local time is invalid (`Horloge indisponible`) |
| A loop says `Bloqué` | The overview and Connectivité name the one reason: measurement unavailable, sensor not calibrated, setup incomplete, reservoir volume unknown, circulation off, bottle empty, dose limit reached, or the EC phase timing unknown |
| EC never doses | EC above the phase target: nutrients cannot lower it. Check the phase's target and the reservoir volume |
| `phase_timing_unknown` | The session's age cannot be established. Either the clock is invalid — set it in Connectivité, including from the browser — or the session was started without a clock and the node lost power since, in which case Réservoir offers « Âge de la session… ». The phase is never guessed |
| « âge à confirmer » on the session card | The node cannot know how long it was without power. Enter the session's age in days; the recipe phase follows from it |
| « La machine a redémarré pendant une session » | « Décider… »: **Continuer la session** keeps the session, its phase and budgets and starts nothing; then Départ. **Terminer la session…** ends it |
| « Registre de doses plein » / `dose_ledger_capacity` | Eight actions of unknown outcome are waiting: « Vérifier… » (also under Nutriments), correct the volumes if you know them, then « Tout valider » |
| Bottle shows « incertain » | The pump ran without a calibrated rate, a run was cut by a reset, or consumption exceeded the estimate: correct the quantity in that card's settings |
| `dose_ledger_unavailable` | Control storage unavailable or unreadable: `storage-init-control CONFIRM` (dosing stays inhibited until then) |
| Collector « aucun battement récent » or « état inconnu » | The PC collector is not running or does not publish its heartbeat yet ([pc_integration/](pc_integration/)); broker ACL |
| Clock `unsynced` | `ntp-host` must be a reachable LAN NTP server — or, with no server at all, Connectivité → « Utiliser l'heure de cet appareil » |
| OTA refused | Credential not set, or the maintenance barrier was not reached within 3 s |
| pH `above_recommended_adc_range` | High loop current approaches the ADC limit at 11 dB; see [docs/hardware_baseline.md](docs/hardware_baseline.md) |
