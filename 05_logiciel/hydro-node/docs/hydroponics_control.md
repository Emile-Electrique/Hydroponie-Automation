# Hydroponics control — two independent loops, EC recipe phases, outputs, bottles and restart policy

The controller is `hc::Engine` (`lib/hydro_core/src/hc_engine.*`), output ownership is
`hc::OutputArbiter` (`hc_outputs.*`) and the bottle inventory is `hc_inventory.*`. They are pure and
deterministic: time, observations, circulation state and storage health are inputs; the dose ledger
(which also holds the inventory) is persisted and outputs are commanded through ports. The same code
runs in the firmware (control task) and in the host tests (`test/test_engine` 32 scenarios,
`test/test_outputs`, `test/test_inventory`, all passing — see `docs/validation.md`).

Nothing in this document has been validated on the real hydroponic system yet. The timing,
stability, warning and lockout values are **proposed engineering defaults** to tune for this
installation.

## 1. Independent dimensions

The operator no longer selects one mutually exclusive mode. **EC and pH are two independent loops**,
each with its own activation, its own target configuration, its own sensor validity and its own
blocked reason. `control.mode` is derived (`monitor` when neither is enabled, `loops` otherwise) and
exists only so records, events and the PC profile keep one stable vocabulary.

| Dimension | Values | Changed by |
| --- | --- | --- |
| EC loop (`control.ec_enabled`) | on / off | the EC reading card, while stopped (§4.3) |
| pH loop (`control.ph_enabled`) | on / off | the pH reading card, while stopped (§4.3) |
| Lifecycle (`phase`) | `uncommissioned`, `idle`, `maintenance`, `fault_hold`, `recovery_hold`, `ota_maintenance` (`paused` is retired and never entered) | the controller and operator decisions |
| Action substate | `ready`, `dosing`, `inter_stage_mix`, `final_mix`, `wait_stable`, `cooldown` | the controller |
| EC recipe phase | index into the ordered phases, or *unknown* | grow-session calendar time only |
| Output owner | `automatic`, `maintenance` | the OTA and reboot barriers |
| Lights | per light: schedule, override, or neither | Éclairage (each light independently) |
| Circulation | selected ON / OFF | Éclairage (direct operator selection) |
| Outputs suspended | active / suspended | « TOUT ARRÊTER » suspends the lights and circulation until the operator commands one again |
| PC logging | enabled / disabled | Connectivité (never touches control) |
| Browser | any number of observers | never the clock, storage or controller of anything |

| Loop enabled | Nutrients | pH |
| --- | --- | --- |
| neither | none automatic | none automatic; monitoring continues |
| pH only | none automatic | directional pulses on the pH band |
| EC only | one A+B correction when EC stays below the active phase's band | none automatic |
| both | as above, EC evaluated first within a decision | as above |

Enabling one loop never requires the other. Disabling a loop cancels **its** pending automatic work
and stops **its** outputs, without resetting the other loop or the grow session. A missing or
invalid EC reading blocks EC regulation only; a missing or invalid pH reading blocks pH regulation
only. Protections that genuinely affect the shared system (dose ledger unavailable, circulation
interlock, OTA, an operator dose in flight) still stop both.

pH does not measure nutrient depletion, and EC identifies neither individual nutrients nor the A:B
balance: the A:B ratio always comes from the recipe.

## 2. EC recipe, pH band and thresholds

### 2.1 EC recipe

An EC recipe is an **ordered list of phases**, at least one. Each phase has:

| Field | Meaning |
| --- | --- |
| `days` | duration in grow-session days; a newly added phase defaults to **7 j** |
| `target_ms_cm` | the EC this phase regulates to |
| `ratio_a` : `ratio_b` | relative parts of delivered nutrient **volume**; `0:0` inherits the recipe ratio |

A recipe carries a default A:B ratio (initially `1:1`). **How much** a correction delivers is not
part of it: `installation.ec_dose_ml_per_l` is ONE shared amount of combined A+B per litre of
reservoir, so two recipes can never carry two different multipliers for the same pumps. It is
multiplied by the reservoir volume exactly once, and the active phase's ratio divides that single
total: for a total V and a positive ratio a:b the component volumes are `V × a/(a+b)` and
`V × b/(a+b)`. Each share is then converted into a run time by **that pump's own calibration**, so
different flow rates cannot distort the intended proportion, and a pulse constraint can never turn a
volume ratio into equal ON times. The remainder of the division goes to the second share, so the two
always add up to exactly V.

Up to **five** recipes are stored, with one selected. The selection and any edit apply to the NEXT
session: a grow session snapshots the recipe it was created with, and regulates on that snapshot for
its whole life. The identity of the snapshot is the recipe's stable `id`.

**Fitting the pair to the bottles.** Each bottle has a `min_action_ml` / `max_action_ml` window,
intersected with what its reliable pulse range can deliver and with what its remaining hourly, daily,
session and inventory allowances permit. The planner works on the combined total: it finds the band
of totals both bottles accept and takes the one nearest the preferred amount. If the preferred total
is too large, the PAIR is scaled down together — never one component alone, which would change the
proportion. If it is too small for what the pumps can deliver, the correction is **refused**
(`below_minimum_per_dose`) rather than enlarged: a tiny demand is never rounded up. If no total
satisfies both windows, nothing is dosed and the loop reports `ratio_bounds_incompatible`
(« Limites A:B incompatibles »); the convenient half is never dosed alone.

Illustrative recipe (the values the operator asked for, not a validated crop recommendation):

| Phase | Duration | EC target | A:B ratio |
| --- | --- | --- | --- |
| 1 | 7 j | 0.6 mS/cm | 1:1 (inherited) |
| 2 | 7 j | 1.4 mS/cm | 150:100 |
| 3 | 7 j | 1.5 mS/cm | 1:1 (inherited) |

**Phase timing.** The active phase comes from the grow session's persisted start timestamp and the
cumulative durations: whole elapsed days, in calendar time, counted from the Départ that created
the session. Arrêter ends that session, so the next Départ starts a new one at phase 1 with a new
age; nothing carries the old age forward. After the last
phase's duration has elapsed the final target and ratio are kept as a maintenance state
(`Maintien final`) until the session ends — the recipe never restarts, and this does not stop pH
regulation. A phase change applies its target **and** its ratio together from the next dosing cycle;
an A/B cycle already executing keeps the ratio it started with.

**Unreconstructable timing.** If the session start timestamp is missing or the clock is unusable,
the phase is reported as *unknown* (`phase_timing_unknown`) and the EC loop waits. Phase 1 is never
silently restarted and no elapsed duration is guessed. Creating a session with the EC loop enabled
is refused while the clock is invalid.

**A lower target in a later phase** is not something nutrients can achieve. While EC is above the
active band the EC loop reports `above_target` and adds nothing; no dilution hardware is invented.

**Templates and the running session.** The recipe is configuration. Editing it does not rewrite a
running session's identity or its phase clock, and ordinary recipe edits need no confirmation
dialog.

### 2.2 pH band

The operator edits two settings, `pH minimum` and `pH maximum`. Inside the band no correction is
requested; outside it, one bounded directional pulse, with the existing settling and anti-oscillation
behaviour. **No objective chases the centre of the band**, and `LoopStatus::target` is published as
null for pH. Validation requires the lower boundary below the upper one. The stored warning and hard
bounds are kept outside the chosen band; migration preserves the boundaries the installation was
configured with rather than substituting new values.

### 2.3 Thresholds

| Setting | Default | Semantics |
| --- | --- | --- |
| pH band | 5.6–6.0 | **inclusive** |
| pH warning | < 5.3 / > 6.3 | **strict**, raised after `warning_persistence_s` (120 s) |
| pH hard lockout | < 4.8 / > 6.8 | **strict**, immediate |
| EC deadband | phase target ± 0.10 mS/cm | built around the **active phase target**, never stored as absolute bounds |
| EC warning | phase target ± 0.30 mS/cm | strict |
| EC hard lockout | phase target ± 1.00 mS/cm | strict; clamped at zero, ordering kept strict |
| Reservoir volume | unset | one absolute value in litres; **zero means empty** and blocks dosing that needs water; unknown and zero stay distinct |
| Acquisition / local live push / PC publication | 1 s / 2 s / 5 s | |
| Decision interval | 30 s | |
| Continuous deviation required | 120 s | |
| Minimum final mixing | 300 s | after every correction |
| Stable window | 120 s | full, fresh coverage required |
| Minimum interval between corrections | per bottle | `installation.pumps[i].post_dose_wait_s`, from that pump's own output-off; see §6.1 |
| Maximum settle | 1200 s | from output-off, including mixing |
| Maximum input age | 10 s | |
| Stability | pH range ≤ 0.05, \|slope\| ≤ 0.02 pH/min; EC range ≤ 0.03, \|slope\| ≤ 0.02 mS/cm/min | least-squares slope over the window |
| Delay between the two halves of an A:B pair | the first pump's own post-dose wait | one setting, not a second timer beside it |
| Operator injection ceiling | that pump's `max_pulse_ms` and `max_action_ml` | the retired global `manual_max_run_s` was folded into whichever pump maximum it was tighter than |
| Ineffective corrections before hold | 3 | |
| Reversal without review | not allowed | |
| Circulation required to dose | yes | commanded, not measured; enforced on the **dosing** side |
| Bottle readiness policy for automatic doses | `block_when_empty` | `warn_only`, `block_when_empty`, `require_known` (§8) |

Validation enforces an ordered, nested pH band (`hard_low < warn_low < band_low ≤ target ≤
band_high < warn_high < hard_high`), nested EC margins (deadband ≤ warning ≤ hard lockout, and not
zero on both sides), and bounded timing values.

Calibration-dependent values start **unset** and block the loop that needs them: pump roles,
delivery rates, reliable pulse range, per-action/hour/24 h/session limits, pH pulse volumes, daily
pH pulse limit, the nutrient volume per correction, the reservoir volume, the recipe and both sensor
calibrations. All of them are editable from the interface: the per-pump ones (rate, pulse range,
volume limits, and the pH correction volume on a pH pump) live in that bottle's gear overlay under
Nutriments, the daily pH pulse limit and the operator-dose ceiling in « Réglages du dosage… » on
the same tab, the pH band and the recipe behind their loop's gear on Tableau de bord, the
reservoir volume under Réservoir, and the PHEC wiring and electrode profile under Capteur PHEC →
Communication (instrument calibration is maintenance, not a commissioning item). What is missing is computed **per loop**
(`commissioningMissingEc`, `commissioningMissingPh`): a disabled loop is never a commissioning
failure, and missing EC setup can never block pH-only operation. Bottle quantities are not
commissioning items: they start unknown and matter only through the readiness policy.

## 3. Measurement handling (revision 7: the PHEC instrument)

pH, EC, solution temperature, TDS and salinity come from **one** PHEC instrument on RS-485 / Modbus
RTU (`lib/hydro_core/src/hc_phec.*`, `src/phec_service.*`; wiring in `docs/hardware_baseline.md` §4).
One FC03 read of registers 0x0000–0x0004 is one **frame**: the five channels share one controller
receipt time and one `sample_sequence`. Polling, filtering, freshness and readiness below are
application design, not manufacturer guarantees, and are configurable (`sensor` object).

* **Transport.** One PHEC worker task owns UART2 and the bus; nothing else transmits. A frame is
  accepted only with the right address, function, byte count 10, exact length 15 and CRC. Exceptions,
  timeouts, wrong-slave frames, FC06 echoes and trailing bytes are counted and never published. Reads
  may retry within the poll budget; **writes are never retried blindly** — a communication or
  calibration write whose result cannot be confirmed becomes `OUTCOME_UNKNOWN` and keeps the bus in
  maintenance until it is resolved.
* **Decoding.** pH = word / 100; temperature is signed / 10; EC, TDS and salinity use the scale of the
  **operator-confirmed electrode profile** (K = 0.1, 1 or 10). Without a confirmed profile they are
  null with `electrode_profile_unconfirmed` (their raw words are kept, never zero) and EC dosing is
  impossible. EC is kept internally in µS/cm and shown in mS/cm. A reading at or within one
  resolution step of full scale is `at_full_scale`: displayed, never used for an automatic correction.
  Temperature outside 0–60 °C is `outside_operating_range`.
* **Compensation.** The instrument's Modbus EC temperature reference is undocumented: EC is
  `sensor_reported_not_documented`, never labelled EC25, and no second correction is applied. TDS and
  salinity are read from their own registers, never recomputed from EC.
* **Quality and readiness.** Link states `not_configured`, `connecting`, `online`, `degraded`,
  `offline`; measurement states `unconfigured`, `settling`, `valid`, `invalid`, `stale`,
  `calibrating`, `maintenance`. After a (re)connection or a configuration change the readings
  **settle** (10 s) and must **qualify** (3 consecutive good polls) before a loop may use them. A
  frame older than the freshness limit (3 s) is stale. Offline polling backs off from 2 s to 10 s.
* **Per-loop gates.** Each loop sees one gate (`ready`, or the first blocking reason in a fixed
  order: wiring unconfirmed, maintenance, write outcome unknown, offline, stale, degraded, electrode
  profile, channel invalid, temperature, at full scale, reporting unverified, settling,
  qualifying). Settling, qualifying, degraded and at-full-scale **inhibit** a new correction;
  everything else is a **fault**.
* **Filtering.** The controller regulates on a median of the last 1 or 3 accepted frames (default 3),
  reset whenever the gate closes. The page may smooth the display (3 s time constant, 0–10 s); the
  controller never uses the smoothed value, and charts plot measured values.
* **Fault policy.** A fault gate on a loop the running session regulates — or a local staleness check
  in the controller itself — stops **every** dosing output at once (`stop_reason sensor_fault`), ends
  the session (`batch_ended` reason `sensor_fault`) and **latches**. A single failed poll is not a
  fault: a bounded injection finishes while its reading stays fresh. The latch survives a reboot.
  **Acquitter** clears it only once the sensor is healthy again, and starts nothing: Départ stays the
  operator's next gesture. A pH-only session is not stopped by an EC-only problem.
* **Départ and manual doses.** Départ (and resuming a held session) needs every selected loop's gate
  `ready`, no latch and no maintenance (`sensor_not_ready`, `sensor_fault_unacknowledged`,
  `sensor_maintenance`). An operator dose needs a fresh usable reading of its own loop.
* **Maintenance excludes dosing.** Calibration, communication changes, discovery and the reporting
  test take the instrument through a maintenance lease (60 s, renewed by the open page); while it is
  held every dose is refused. Ending a calibration requires confirming that the probes are back in
  the reservoir, then a restart settle of at least 20 s.
* **EC range.** An automatic EC target at or above the confirmed electrode's full scale minus one
  resolution step is refused (`ec_target_outside_sensor_range`); K = 1 ends at 2.000 mS/cm.

## 4. Lifecycle

```mermaid
stateDiagram-v2
    [*] --> Idle: boot, no session
    [*] --> Uncommissioned: an enabled loop still needs configuration
    [*] --> RecoveryHold: session active or action uncertain at reset
    Uncommissioned --> Idle: the enabled loops are configured
    Idle --> Maintenance: Départ (creates the session and runs it)
    Maintenance --> Idle: Arrêter (ends the session, prepares phase 1)
    Maintenance --> FaultHold: lockout, wrong direction, ineffective, settle timeout...
    FaultHold --> Maintenance: Départ once the condition has cleared
    FaultHold --> Idle: Arrêter
    RecoveryHold --> Maintenance: continue, once the review is done
    RecoveryHold --> FaultHold: continue while a hold was unresolved
    RecoveryHold --> Idle: end session, or Arrêter
    Maintenance --> OtaMaintenance: OTA begins
    OtaMaintenance --> FaultHold: OTA failed during a dose
    OtaMaintenance --> Maintenance: OTA failed, nothing interrupted (fresh mixing)
```

There is no `Paused` state left: a session exists exactly while it runs. The retired `baseline` and
`startup_recipe` phases are gone with the startup recipe, so a session goes straight to regulation
the moment the operator presses Départ.

### 4.1 New grow session

1. A session is created by **Départ**, and by nothing else. There is no separate creation step and
   no volume or confirmation list to fill in: the reservoir volume is a setting, and the loops carry
   their own readiness.
2. The dose ledger must be healthy and no action may be in flight. A clock is **not** required: a
   session with no calendar is anchored on the node's own monotonic time and dated later (§11.1).
3. The session identity `b<boot_seq>-<n>`, its `request_id`, its start anchor and the configuration
   revision are **persisted before anything else can happen**. A retry of the same request returns
   the same session; it never produces a second one.
4. The session begins running. Its recipe is a copy taken at that moment, and the loops it regulates
   are the ones selected then (§4.3).

### 4.2 Départ and Arrêter

There is one lifecycle and it has two commands. A grow session exists **exactly while it runs**:
there is no paused session, no separate creation, and no resume. The operator commands that existed
for those states are gone from every path, not merely hidden from the page.

**Départ** (`kOpStart`, `POST /api/control {"action":"start"}`)

1. Checks, before anything is created: control storage healthy, no action in flight, at least one
   loop selected, commissioning complete. A refusal names its reason and **leaves no session
   behind** — the operator never has to clean up after a Départ that could not run.
2. Creates the session: a new identity, phase 1, elapsed time zero, a **copy** of the recipe
   selected at that moment, and the loops selected at that moment.
3. Enters regulation immediately.
4. Is idempotent. A repeated click, or the same request retried, returns `already_running` and never
   creates a second session or restarts this one. A request id that already started a session cannot
   start another after that session has ended.
5. On a session held by a fault, Départ clears the hold and continues **that same session** rather
   than discarding it — a hold is not a reason to throw away three weeks of growing. The hold's own
   conditions still have to be satisfied (§10).

**Arrêter** (`kOpStop`, `POST /api/control {"action":"stop"}`)

1. Commands the four dosing outputs OFF, before the engine is even told.
2. Cancels pending automatic and operator work, **including the B half of a committed A:B event**.
   That B never reappears: it belongs to the session that is ending.
3. Ends the session and prepares **phase 1** for the next Départ. The elapsed time and the phase are
   gone from the interface rather than left showing an age that no longer means anything.
4. When a pump is actually running, the session ends once that pump has stopped and its outcome has
   been written — the interrupted action is recorded as interrupted, never as completed.
5. Is idempotent. Repeating it is harmless and leaves the same stopped, prepared state.

**What Arrêter does not touch.** The selected recipe, the chosen loops, the reservoir volume, the
bottle quantities, the calibrations and every dosing parameter are preserved, and so is the
accounting:

| Carried across a stop and a fresh Départ | Why it must be |
| --- | --- |
| Bottle quantities and their estimate basis | what was dispensed was dispensed |
| Hourly and daily dose budgets | they live in the ledger's monotonic buckets, outside any session; a reset is not a fresh allowance |
| A post-dose wait already owed | a pump that really ran started a wait about the reservoir, not about the session |
| The pH reversal window and any cooldown | a safety wait cannot be shortened by pressing a button twice |
| Past records, injection marks and history | the old session's record is not rewritten; an incomplete sequence stays recorded as interrupted |
| Light states, schedules, overrides, circulation | dosing never commanded them, so ending a session does not release them |

Only the **per-session** total restarts, because it is the total of a session that no longer exists.

**Network changes are not Arrêter.** A Wi-Fi change, an access-point fallback or a browser
reconnecting never ends a session, cancels committed work or resets a budget (§11, §12.1). The
maintenance task holds no reference to the engine.

**The final phase still holds indefinitely.** Past the sum of its durations the last phase's target
is maintained (« Maintien final ») until the operator presses Arrêter — it never wraps and never
restarts.

### 4.3 Which loops a session runs

A loop is selected on its own reading card on Tableau de bord, and nowhere else. The card body is
the control; the gear beside it opens that loop's settings and never changes the selection.

Selection is possible **only while no session is running**. The controller enforces it twice: the
operator command `kOpSetLoops` is rejected with `session_running`, and `canApplyConfig` refuses a
`control` object whose `ec_enabled` or `ph_enabled` differs while a session is active. A second
browser, or a page left open from before, cannot go around the card.

The command carries the **desired** state of both loops rather than "toggle this one", so two
clients pressing the same card converge on the same answer instead of handing the loop back and
forth. Asking for the state that already holds is accepted as `loops_unchanged`.

With no loop selected, Départ is refused with `no_loop_enabled`. Monitoring is unaffected: the node
measures, displays and records either way.

### 4.4 Regulation decision

Evaluated every 30 s while the action substate is `ready`. Holds and alarms are processed first
(bounds on every observation). Shared conditions first, then each loop on its own:

1. Dose ledger unhealthy → nothing (`fault_hold / dose_ledger_failure` from the tick).
2. Circulation required but not commanded → both loops report `circulation_off`. The requirement is
   enforced **on the dosing side**; the operator's circulation selection is never overridden.
3. **EC loop**, when enabled: measurement usable → phase known → reservoir volume known and non-zero
   → shared A+B amount per litre configured → **its post-dose wait elapsed** → stable → **not above
   the band** (otherwise `above_target`) → below the band continuously for `ec_persistence_s` → one
   complete A-then-B correction. The total is `ec_dose_ml_per_l × reservoir`, scaled as a pair to
   the bottles' windows, split by the phase's effective ratio, each share converted by its own
   pump's calibration. **The whole pair is planned, bounded and checked against every limit and the
   bottle readiness policy before the first half starts.**
4. **pH loop**, when enabled: measurement usable → **its post-dose wait elapsed** → stable → below or
   above the band continuously for `ph_persistence_s` → no reversal of the last direction within
   the reversal window unless allowed (`fault_hold / reversal_review`) → daily pulse limit → role and
   amount per litre configured → pulse limits, budgets and bottle readiness → **one** dose from the
   single bottle the direction calls for. pH+ and pH− are never dispensed as a pair. Returning
   inside the band ends the demand; nothing aims at the middle.
5. Only one dosing pump runs at a time, so with both loops enabled EC is evaluated first and pH takes
   the next decision. A loop blocked for its own reason never prevents the other from acting, and a
   wait in one loop is never a wait in the other.
6. After any correction: final mixing, stability window, a **response check**, and the post-dose wait
   of the bottle that dispensed.

Response check: with an unset threshold the check is **disabled**, reported as
`check_disabled_uncharacterized`. Otherwise a change along the expected direction of at least the
threshold is `expected_direction` (resets the ineffective count); a change of at least the threshold
in the opposite direction is `wrong_direction` (`fault_hold`); anything else is
`insufficient_response`, and `max_ineffective` consecutive insufficient responses give
`fault_hold / correction_ineffective`. There is no gain escalation and no PID-to-pump output.

Other holds: not stable within 1200 s of output-off (`settle_timeout`); circulation not commanded
while mixing (the mixing timer restarts; `circulation_loss` after the settle limit); pH beyond a hard
bound while the pH loop is enabled (`ph_hard_lockout`); EC beyond a hard bound of the active phase
while the EC loop is enabled (`ec_hard_lockout`). Each lockout stops its own loop; a pH lockout does
not stop EC, and an EC lockout does not stop pH.

### 4.5 Per-loop status and simultaneous reasons

Each loop publishes `enabled`, `regulating` and a single `blocked` reason
(`LoopBlock`: `disabled`, `dosing_stopped`, `no_session`, `measurement_unavailable`,
`sensor_not_calibrated`, `setup_incomplete`, `phase_timing_unknown`, `reservoir_volume_unknown`,
`circulation_off`, `dose_ledger_unavailable`, `bottle_empty`, `dose_limit_reached`, `fault_hold`,
`manual_dose_running`, `mixing`, `waiting_for_stability`, `cooldown`, `in_band`, `above_target`),
plus its active boundaries. pH publishes **no** target: nothing chases the middle of its band.

`inhibitions[]` still lists every current reason no automatic action can run, and `last_decision`
explains the most recent evaluation. Both are in the local UI, `/api/status`, `/health` and every
sample sent to the PC.

## 5. Output ownership and arbitration

All eight outputs are written by one output arbiter, used by the control task under a critical
section; pins are updated OFF-first. There is no global manual ownership any more.

| Owner | Writes | Outputs |
| --- | --- | --- |
| `automatic` | the controller's finite doses (automatic or operator-requested), the light schedules and overrides, the operator's circulation selection | P1–P4 only through finite doses; circulation and lights; never GPIO17 |
| `maintenance` | the OTA and reboot barriers | all eight OFF; every command refused |

Precedence: maintenance → stops (« TOUT ARRÊTER », dosing stop, faults) → finite doses → the light
and circulation states the operator asked for.

* **Output generation.** It increases on every stop and « TOUT ARRÊTER ». A request carries the boot
  identity it was made against, so a delayed or repeated command can never act on another boot
  (`stale_boot`).
* **Finite doses** run one pump at a time with a deadline timer and a control-task backstop. Each
  dose has a token: a deadline carrying an older token is ignored, so an old timer can never switch
  off a newer dose. A lost browser connection or a page refresh cannot leave a pump ON: the deadline
  lives on the node.
* **« TOUT ARRÊTER »** switches all eight outputs OFF and suspends the light and circulation outputs
  until the operator commands one of them again. A schedule tick never cancels it. The suspension is
  runtime state: after a reboot the node evaluates the stored schedules again under the existing safe
  initialization policy.
* **Stopping never waits** for storage, a session or the network: outputs go OFF first, accounting
  follows.

## 6. Finite actions and dose accounting

Every path that runs a pump for a bounded time — an automatic correction or an operator-requested
dose — ends in the output arbiter. There is no other way to run a dosing pump.

* Duration: `duration_ms = 1000 × requested_mL / rate_mL_per_s`, rounded to the millisecond. It must
  lie within the pump's measured reliable pulse range, the per-action limit and the **300 s hardware
  ceiling**. A demand below the minimum reliable pulse is **never rounded up**: it is blocked
  (`below_minimum_reliable_pulse`).
* Budgets per pump: rolling hour (conservatively covers 1–2 h), rolling 24 h (24–25 h) and per
  session, including operator doses routed into the reservoir. The full planned amount is
  **reserved before ON**.
* Ledger order: the intent (with reservation, session progress and the bottle's run marker) is
  written to the `ctrl` NVS partition **before** the pump is commanded ON; the outcome, with the
  bottle consumption, after it is OFF. A failed intent write never commands ON
  (`fault_hold / dose_ledger_failure`).
* Completed: the reservation is reduced to the estimate `measured ON time × rate`. Interrupted: the
  **full reservation is kept as uncertain** until an operator reconciles it with an estimate (0 to
  requested). Refused by the output stage: released.
* The ledger keeps the 8 most recent actions; when every slot holds an unreconciled uncertain action,
  new work is refused rather than forgetting uncertainty.
* Across a reset the elapsed time is unknown: all earlier budget usage is merged into the current hour
  of the new boot, so it can only expire **later** than it really happened. No reservation is expired
  by a fabricated clock.
* Acknowledging alarms, resetting displayed ON counters, and refilling, replacing or correcting a
  bottle never change budgets.

Operator injections (§7) need **no arming step**. They respect that pump's minimum and maximum
pulse, its minimum and maximum per dose, its loop's post-dose wait and the hardware ceiling, and are
ledgered exactly like an automatic dose. They are accepted only while automatic dosing is stopped, so
they never compete with a loop for the same hardware.

### 6.1 Time between dosing events

`installation.pumps[i].post_dose_wait_s` is one coherent setting per bottle, and the only one: there
is no separate "delay after this bottle" and "minimum interval between events".

* The timer starts when **that pump turns OFF**, not when the request was made or sent.
* It blocks the next dosing event of **either bottle in the same loop** (EC = nutrient A and B;
  pH = pH+ and pH−), including two consecutive doses from the same bottle.
* It also applies **between the two halves of an A:B pair**: the delay after A is A's own wait.
* It applies to real dispensing events, automatic or operator-requested. A dose stopped early still
  ran, so it still starts the wait. A command refused before the output moved does not.
* An operator injection that arrives too early is **refused** with the remaining time
  (`post_dose_wait_not_elapsed`), never queued to fire later by itself.
* The DEADLINE is persisted, not the duration, so editing the setting cannot retroactively shorten a
  wait already under way. Starting or stopping a session, ending one, or refreshing the browser does
  not erase it; it is stored outside the session state for that reason. Across a reboot the deadline
  is recovered from UTC when the clock is usable, and otherwise the full wait is served again from
  boot — a wait can only end later than it really would, never earlier.
* It is a per-loop condition, kept distinct from the two others: **persistence before triggering**
  (`ec_persistence_s` / `ph_persistence_s`, how long fresh valid readings keep asking for a
  correction) and the existing **stability/mixing** requirements. A new correction needs all three;
  none of them is counted twice.

### 6.2 A committed A:B event

One EC trigger commits one complete A-then-B event. Its ratio, its two component volumes and its
timing are decided once, before A starts, under a single operation identity, and that plan is kept
across the wait:

* B does **not** need a second below-target trigger, and no new persistence interval.
* A normal change in the EC reading during A's wait — including EC reaching or crossing the ordinary
  setpoint — does not cancel, resize or retrigger B. Ordinary target attainment is the expected
  result of the correction being under way, not an interruption.
* Stop, actual faults, an invalid sensor state and the existing hard limits still take precedence.
* Configuration objects that decide a dose are refused while a pair is owed, so a newly edited
  ratio, preferred amount or reservoir volume cannot be read halfway through an event.
* After B finishes, B's own wait and the settling rules apply before the sensor is re-evaluated for
  a new event. An interrupted execution records the partial correction; the remainder is never
  replayed after a restart.

## 7. Operator-requested doses

The global manual mode is retired. A dosing pump only ever runs as **one finite ON interval**.

**Calibration and priming runs (format 9).** Two more finite kinds exist for the flow-calibration
wizard: `flow_calibration` (1–60 s) and `test_pulse` priming (0.5–30 s), both a **duration** and both
**into a measuring vessel** (`into_reservoir = false`). They need no calibrated flow — that is what
they measure — and are bounded by the pump's maximum pulse when one is set. They obey every rule of
section 7 that protects the hardware (one pump at a time, refused while the session runs or the
instrument is in maintenance, recorded before the output turns ON, stopped by Arrêter, ended by the
firmware deadline even if the browser goes away) and none that protects the solution: no
measurement interlock, no mixing wait before or after, no dose budget. The bottle's estimate falls by
rate × time when a rate exists; without one the bottle is marked uncertain rather than guessed.

1. While the grow session is **En marche**, the enabled loops own the pumps and an operator dose is
   refused (`automatic_dosing_running`). While dosing is **Arrêt**, an operator dose is allowed.
2. The request is a **volume in mL**. The controller computes
   `duration_seconds = requested_volume_ml / calibrated_flow_ml_per_second`, commands that pump ON
   and switches it OFF itself at the end. "Pulse" means one continuous ON interval followed by OFF:
   not PWM, not a repeated train, never an indefinite toggle. There is no free-duration input.
3. The request is refused, with its reason, rather than silently truncated or replaced by the
   preferred amount: `rate_unset` (no calibration), `zero_duration`, `above_hardware_ceiling`
   (300 s), `above_max_pulse` / `below_minimum_reliable_pulse` (that pump's pulse range),
   `above_per_action_limit` / `below_minimum_per_dose` (that bottle's per-dose window),
   `post_dose_wait_not_elapsed` (§6.1), or the bottle readiness policy.
4. **One at a time.** A second request while one runs is refused (`dose_in_progress`), never queued.
   The interface disables the other cards' dose actions while one runs.
5. **Ownership never switches mid-dose.** Départ is refused while an operator dose runs
   (`manual_dose_running`); Arrêter cancels the dose instead.
6. A request carries a stable `request_id`, so repeated clicks, retries or reconnects cannot execute
   the same dose twice. The flow rate used is captured when the dose is accepted, so editing the
   calibration cannot change a dose already executing.
7. An ordinary stopped session permits operator doses; an emergency stop, OTA maintenance or a
   blocking hardware fault does not. Existing interlocks are not bypassed.
8. Accounting is the same as for an automatic dose (§6): intent before ON, outcome after OFF, and on
   an early stop only the quantity estimated for the part that actually ran is deducted — never the
   whole request, and never twice.

## 8. Bottle inventory

Four slots with stable identities `bottle-1`…`bottle-4`, stored in the control partition with the
dose ledger. Each has a label, the pump it feeds (or none), a capacity when known, the remaining
quantity when known with its basis (`entered`, `estimated`, `unknown`), a set of uncertainty reasons,
a low-quantity threshold and a revision.

* **Unknown is never zero.** A new bottle has an unknown remaining quantity, and the legacy firmware's
  10 L containers and 0.04 L/s flow are never used. A capacity stored by configuration format 1
  becomes the bottle's capacity with the remaining quantity unknown
  (`migrated_without_remaining_quantity`).
* **Edits** (Nutriments, one overlay per card): `configure` (name, capacity, low threshold),
  `refill_full` (« Remplir »: `current = capacity`, absolute, never additive, refused without a
  configured capacity), `refill` (an added or resulting quantity), `replace` (another container) and
  `correct` (measured remaining quantity). Every edit is checked against the bottle's revision,
  idempotent through its request id, refused while that bottle's pump runs, written before it takes
  effect, and published as `inventory_changed`. A pump feeds at most one bottle; renaming a bottle
  changes its display name only — never its pump, its chemical role or its GPIO.
* **Consumption** = commanded ON time × the calibrated delivery rate of the pump feeding the bottle:
  * every finite action — an automatic correction or an operator dose — saves a run marker with the
    intent, and the consumption is applied in the same ledger write as the action's outcome, so a
    reset can never subtract it twice. An action stopped early deducts only the quantity estimated
    for the part that ran. There is no other path that turns a pump ON.
* **No invented millilitres.** Without a calibrated rate the quantity is left unchanged and marked
  `delivery_rate_unknown`; a start never confirmed by the output stage gives `start_unconfirmed`;
  consumption beyond the estimate displays 0 with `consumption_exceeded_estimate`; a transition that
  cannot be written gives `persistence_failed`.
* **Power loss during a run.** At boot every marker left behind becomes `reset_during_run`: the last
  saved estimate is kept, never presented as exact, and no running time is inferred from a clock. The
  operator measures and corrects.
* Circulation, lights and GPIO17 never consume a bottle.
* **Readiness for automatic doses** (`installation.inventory_gate`): `warn_only` never blocks (low and
  uncertain bottles are alarms only); `block_when_empty` (default) blocks when a known remaining
  quantity is below the dose; `require_known` also blocks when the pump has no bottle or its quantity
  is unknown or uncertain. The same policy applies to an operator dose, so a card refuses a dose its
  bottle cannot supply. A bottle problem is shown on its own card (`Basse`, `Vide`), never as a
  global banner. Alarms: `bottle_estimated_low`, `bottle_inventory_uncertain`; inhibitions:
  `bottle_estimated_empty`, `bottle_inventory_unknown`.

## 9. Retired behaviours

These existed in revision 2 and are gone. Their protections were kept where they still apply; what
disappeared is the operating model, not the safety.

| Retired | Replaced by |
| --- | --- |
| Mutually exclusive `control.mode` (`ph_ec_auto`, `ph_only_auto`, `ph_only_scheduled_nutrients`) | two independent loop switches; `mode` is derived for records only |
| Startup recipe (`baseline`, `startup_recipe` phases, startup quantities, stage plan) | the EC recipe's ordered phases; a session starts stopped and goes straight to regulation |
| Scheduled nutrient feeding (interval and calendar) | the EC loop's own phase targets |
| Global manual mode and the eight latched outputs | finite operator injections (§7), per-light schedules and overrides, a direct circulation selection |
| `timing.min_correction_interval_s` and `recipe.inter_stage_mix_s` as operator settings | one `Attente après dose` per bottle (§6.1). `min_correction_interval_s` remains only inside the pH reversal window |
| `installation.manual_max_run_s`, a global ceiling on one operator dose | each pump's own `max_pulse_ms` and `max_action_ml`; on migration the retired ceiling is folded into whichever pump maximum it was tighter than |
| `recipe.dose_ml_per_l`, one dose strength per recipe | `installation.ec_dose_ml_per_l`, ONE shared combined A+B amount per litre, edited from the A or B bottle |
| Absolute `ph_up_pulse_ml` / `ph_down_pulse_ml` | `ph_up_ml_per_l` / `ph_down_ml_per_l`, scaled by the reservoir volume like the EC amount |
| The on-demand **maintenance access point** (`hydro-<mac6>-maint`), its `network.ap_auto_first_boot` switch and its `network.ap_timeout_min` lifetime | the access point is no longer a mode to turn on. A node with no saved network serves `Hydro-XXXX` from boot; a configured one raises it ten seconds after power-on if its network is not usable, alongside the station (AP+STA); it goes away only once the station has been stable for 30 s and no client has used it for 30 s. Both settings are dropped at configuration format 5 and their bytes are consumed from older bundles |
| Refusing to create a grow session while the clock was unusable | a session may be created with no clock at all, anchored monotonically and dated when a clock arrives (§11.1) |
| The four-command lifecycle: create a session, Start, Stop (pause), end the session — and the `paused` phase they moved through | **Départ** and **Arrêter** (§4.2). A session exists exactly while it runs. `kOpCreateBatch`, `kOpEndBatch`, `kOpPause` and `kOpResume` are refused as `retired_command`, and `POST /api/batch` with `create` or `end`, and `POST /api/control` with `pause` or `resume`, answer `400 retired_action`. No button, route, shortcut or console command reaches the old model |
| Loop switches in a settings page, applied at any time | the pH and EC **reading cards** are the switches, and only while stopped (§4.3). The desired state is sent, not a toggle |
| The `Paramètres` tab, with its loop cards and its session panel | the **Réservoir** tab: the absolute volume and circulation, nothing else. `#control`, `#params` and `#settings` redirect there |
| A `Déclenchement du dosage` card in Étalonnage, describing both loops at once | one trigger note inside each loop's own settings overlay, describing that loop only |
| A permanent `Arrêter le dosage pour étalonner` warning on the calibration cards | the message appears only when an edit or a capture is attempted while dosing runs, beside the attempt, and clears afterwards. The controller refuses the write either way |
| `Appliquer` beside the light times | **Schedule**, between `Forcer ON` and `Forcer OFF`: exactly one of the three is selected and names the source of the command |
| Circulation on the Éclairage tab | circulation on **Réservoir**, with an explicit ON/OFF selection instead of a `Marche` label beside an OFF output |
| All-blue bottle level bars | one colour per bottle **role**, on the bar and on the graph, with low and empty still written out |
| A light override expiring at the next schedule boundary | an override that holds until `Appliquer` (§15) |
| The global « Tout arrêter » control in the interface | the header's `Arrêter`, which stops dosing only. The all-outputs stop stays available at `POST /api/outputs/all-off` and on the serial console |
| `Appoint d'eau`, `Confirmer le volume`, volume confirmation age | one absolute `Volume actuel (L)` setting (§13) |
| Batch creation confirmations and the effective-mixed-volume form | a deliberate "new session" action; the reservoir volume is a setting |
| Circulation schedule and the batch circulation lease | a direct operator selection; the dosing side enforces the interlock |
| Fixed absolute EC band in the profile | margins around the active phase target |

A legacy configuration is migrated once and keeps the boundaries it was configured with: the EC band
becomes margins around the target (which becomes the first phase's target), the A:B increments
become a ratio plus one volume per correction, a stored flow rate is kept and shown as an equivalent
volume/time pair flagged as reconstructed rather than measured, an always-ON light becomes "no
schedule plus a standing override", and the retired mode selector becomes the two loop flags. The
retired circulation scheduler is **not** carried over: only a deliberate always-ON selection
survives, so nothing can switch circulation later on its own.

Revision 4 moves four more values, each exactly once and without doubling anything:

* the recipe's combined amount per litre becomes `installation.ec_dose_ml_per_l`, reused as it
  stands because it already WAS the total of one correction;
* the longer of `min_correction_interval_s` and `inter_stage_mix_s` becomes every pump's
  `post_dose_wait_s`, so no spacing is tightened;
* `manual_max_run_ms`, where it was tighter than a pump's `max_pulse_ms`, becomes that pump's
  maximum pulse;
* `timing.persistence_s` becomes both `ec_persistence_s` and `ph_persistence_s` with the same value,
  so trigger behaviour is unchanged until the operator separates them.

The **absolute** pH correction volumes are the one value that cannot be carried over blindly:
expressing them per litre needs a reservoir volume, and a format-1/2 configuration has none. They
are therefore left UNSET and the pH loop reports `ph_pulse_volume` as missing, rather than dosing an
invented amount. After migrating the installed node, enter `Volume actuel (L)` and the two
`Dose préférée par litre` values before enabling the pH loop.

## 10. Stops, interruptions and holds

| Trigger | Effect |
| --- | --- |
| Dosing stop — `POST /api/stop`, console `stop` | P1–P4 commanded OFF at once (no session, revision or storage wait). A running action — automatic or operator-requested — ends `interrupted`, with only the quantity that actually ran deducted; an active session is paused. Idempotent. |
| « TOUT ARRÊTER » — `POST /api/outputs/all-off`, console `all-off` | All eight outputs OFF at once and the output generation advanced (earlier ON requests become stale); the same controller stop as above; lights and circulation held OFF until the operator commands one of them again. No session needed. |
| Stop (Tableau de bord) | Automatic dosing stops and pending automatic work is cleared. The recipe, bottle quantities, session identity, crop age and the lighting/circulation selections are untouched. |
| Required input invalid or stale during an automatic dose | Stop; action `interrupted`; `fault_hold / sensor_fault` |
| Circulation not commanded under a dose that requires it | Stop; `fault_hold / circulation_loss` |
| Output stage did not confirm the start within 3 s | Stop; outcome uncertain (`interrupted`) |
| OTA begins | Maintenance owner: all eight outputs OFF; `ota_maintenance`; an interrupted action → `fault_hold / ota_interrupted_action` if the OTA fails |
| Dose-ledger write fails | No new dose; `fault_hold / dose_ledger_failure` |

An interrupted action into the reservoir is **never resumed**. *Reprendre / réarmer* re-checks the
condition behind the hold (a hard lockout that persists is refused), clears the latched alarm, and
restarts mixing, stability and the correction interval.

## 11. Two clocks, and which one each thing uses

The node has two independent notions of time and never confuses them.

**Monotonic** (`esp_timer_get_time()`) starts at zero on every power-on, only ever moves forward,
and exists on a node that has never known the date. Every duration lives here.

**Calendar** (UTC, plus a POSIX `TZ` for display) has to be told to the node, by NTP or by an
operator's browser. It may be absent, wrong, or jump when it is corrected. Only three things need
it, and each of them fails visibly rather than silently when it is missing.

| Thing measured | Basis | Why |
| --- | --- | --- |
| Pump ON deadline, per-action ceiling | monotonic | a pump must stop on time on a node with no clock |
| Post-dose wait, mixing, stability window | monotonic | they measure the reservoir, not the date |
| pH reversal window, cooldowns, holds | monotonic | a corrected calendar must never shorten a safety wait |
| Wi-Fi attempt, access-point deadline, retry backoff, scan cache | monotonic | commissioning happens before any clock exists |
| Hourly, daily and per-session dose budgets | monotonic | a clock correction cannot hand out a fresh allowance |
| Session age and EC recipe phase | calendar, with a monotonic fallback *at creation only* (§11.1) | phases are days long and must survive reboots |
| Light schedules and their overrides | calendar (local time) | an operator sets 06:00, not "in 14 hours" |
| `utc_ms` on PC records | calendar, or `null` | a record with no date says so |

Monotonic timestamps from different boots are **not comparable**, so anything persisted with one is
stored together with the boot sequence that produced it and is rejected if the two do not match.

### 11.1 A session that starts without a clock

A grow session no longer requires a clock to exist. At creation it takes whichever anchor it can:

* a **calendar** anchor when the clock is usable — the normal case, and the only one that survives a
  power cut;
* otherwise a **monotonic** anchor plus the boot sequence, which is enough to run the recipe
  correctly for as long as the node stays powered.

A monotonically anchored session is **dated, not restarted**, the moment a clock arrives in the same
power-on: the elapsed time already accumulated is subtracted from the new date to produce a real
start timestamp, and the phase continues from where it was.

Once a session HAS a calendar anchor it is measured against the calendar and **only** against it.
Losing the clock afterwards does not fall back to the monotonic anchor — that anchor measures this
boot, not the session, and falling back to it would move a three-week session into its first hours
and back through phases it has already completed. Instead the age becomes **unresolved**: the node
says `phase_timing_unknown`, retains the phase it last applied, and the EC loop waits.

The status exposes which basis is in force (`batch.age_basis`: `calendar`, `monotonic`,
`unresolved`), and an unresolved age publishes `session_day` and `remaining_days` as `null` — never
as zero.

### 11.2 An age nobody can know

A session started with no clock, whose node then lost power before a clock arrived, has an age that
cannot be reconstructed: the board has no battery-backed clock and cannot know how long it was off.
The node does not guess it. It reports the age as unresolved, holds the recipe on its last applied
phase, and offers the operator **« Âge de la session… »** — a number of days. That answer becomes a
real start date (`utc_now − age`), the phase follows from it, and the change is recorded as
`session_age_set_by_operator`. It applies to subsequent decisions only: a committed A:B pair is
never rewritten, and the correction is refused outright while an action is running.

## 12. Reset and recovery

1. All eight outputs are forced OFF in a static constructor, before `setup()`.
2. A new `boot_id` is generated; the boot sequence counter advances.
3. The configuration is loaded, including the light schedules, their overrides and the circulation
   selection; outputs stay OFF until the schedules are evaluated with reliable time. Missed
   transitions are not replayed.
4. The dose ledger and inventory are loaded **before** any new action: every intent without an outcome
   becomes `uncertain_after_reset` (full reservation kept); every bottle run marker becomes
   `reset_during_run`; an active session enters `recovery_hold`, remembering the phase and hold reason
   active at the reset. An unfinished operator dose is never replayed.
5. The session identity and its recipe phase survive the reset: the phase is recomputed from the
   persisted start timestamp, and the persisted phase index keeps the transition from being reported
   twice.
6. The operator reviews uncertain actions and decides:
   * **Continuer** — an unresolved fault hold from before the reset is restored; otherwise the session
     returns to **Arrêt**, and Start stays the operator's own action.
   * **Terminer la session**.
7. Nothing is replayed. Without a usable clock the EC phase is reported as unknown rather than
   guessed, and the EC loop waits; the pH loop is unaffected.
8. After a reset the correction interval counts from the boot, and a pH reversal is treated as recent
   (conservative).

If the `ctrl` partition cannot be opened or its ledger does not decode, the controller monitors but
never doses, and the UI asks for an explicit storage initialization (never automatic while a readable
ledger exists). A configuration or ledger written in the previous storage format is read once, its
valid values migrated, and rewritten in the current format (§12.2).

### 12.1 What a power cut does to each thing

The node cannot know how long it was off. Everything below follows from that one fact: nothing is
replayed, nothing is credited, and every wait restarts conservatively.

| Thing | After power returns | Why |
| --- | --- | --- |
| Settings, calibrations, bottles, session, recipe phase, ledger | restored from storage | they are the operator's work, not measurements |
| Light schedules and **overrides** | restored; outputs stay OFF until local time is reliable | a forced light must not silently release because the node rebooted |
| Missed light transitions | **not replayed** | the moment has passed; only the current state matters |
| A dose whose intent was written but whose outcome was not | `uncertain_after_reset`, full reservation kept | the pump may have run; the conservative reading is that it did |
| An unfinished operator dose | discarded, never resumed | resuming an unattended pump is not a decision the node may make |
| Hourly / daily / session budgets | **not reset**: they are recomputed from the ledger, which survived | otherwise a reboot would hand out a fresh allowance |
| Post-dose wait (per loop, saved in the ledger) | served by the calendar when the saved deadline and the clock are both known; otherwise in full again from boot | it may end later than it really would, never earlier |
| Mixing, stability, pH reversal window | restart from this boot, in full | a partly elapsed window cannot be measured across a power cut |
| Session with a **calendar** anchor | age recomputed from the stored start date | the calendar spans the outage |
| Session with a **monotonic** anchor only | age **unresolved**; phase retained; operator asked (§11.2) | the outage length is unknowable |
| Wi-Fi | saved network retried immediately; access point ten seconds later if it does not answer | the operator must be able to reach the node |
| Clock | `unsynced` until NTP or a browser supplies one | the node never invents a date |
| Measurement history | gone, and never was stored | the node keeps state, not a backlog |

Nothing in this table depends on the node having been reachable, logged or watched while it was off.

### 12.2 First boot on an older firmware's stores (revision 7)

The board on COM4 runs revision 2.1, which stores **configuration format 2** and **ledger format 2**.
The first boot of revision 7 reads both, converts what converts exactly, keeps what cannot be
converted **for reference**, and asks the operator for the rest. Nothing is guessed and nothing
becomes zero. `decodeBundle()` handles what the configuration holds by itself;
`completeMigration()` (`hc_migration.*`, host-tested) handles what needs the ledger as well, before
the controller starts. The configuration is rewritten in the current format only **after** the old session
has been ended and the ledger saved (`ConfigStore::commitMigrated`), so a power cut in between repeats
the migration instead of skipping half of it. The page shows the outcome under Réservoir
(« Configuration reprise de la version précédente ») until the next reboot.

| Stored in revision 2.1 | After the first boot of revision 7 |
| --- | --- |
| Session (batch) running | **Ended** (`batch_ended`, reason `sensor_source_changed`): its readings came from the analog inputs. Its accounting is kept. |
| PHEC wiring (configuration format 8, 2026-11-17) | A stored wiring never confirmed, or holding the superseded TX 18 / RX 23 proposal, becomes the installed converter's (automatic direction, TX GPIO23, RX GPIO18, no DE/RE); the sensor revision advances and the page names the change. A different wiring an operator confirmed is kept and named. Pump calibration, recipes and every other setting are untouched. |
| Analog pH/EC calibration | Archived read-only, never used. The PHEC sensor must be commissioned (wiring/transceiver profile, electrode profile) before any dosing: until then the loops report `phec_wiring_unconfirmed` / `ec_electrode_profile_unconfirmed`. |
| Recipe (one; EC band, A/B increments per litre) | Kept as recipe 1: the band becomes margins around the target, the increments a ratio plus one A+B amount per litre (exact). |
| pH band | Kept (re-centred). |
| Pump roles, flow rate, pulse and volume limits | Kept. A stored rate is shown as an equivalent volume/time pair flagged « reconstituées, pas une mesure ». A tighter old global operator-dose ceiling is folded into each pump's maximum pulse. |
| Correction spacing (between corrections / between A and B) | One post-dose wait per bottle = the **longer** of the two (never shorter). |
| **pH correction volumes** (`ph_up_pulse_ul`, `ph_down_pulse_ul`: mL per pH+ / pH− correction, whatever the volume) | Revision 4+ doses pH in **mL per litre** × reservoir volume. If the session that was running recorded a volume (operator-entered), that volume becomes the reservoir volume and each volume converts exactly (2.000 mL at 40 L → 0.050 mL/L: the next correction doses the same 2.000 mL). Otherwise the per-litre field stays **empty**, the old figure is kept and shown beside it (« Version précédente : 2,000 mL par correction ») and the pH loop reports `ph_pulse_volume` until the operator types the per-litre amount, which clears the reference. |
| Reservoir volume | Revision 2.1 kept it only on the session: taken from the session that was active, else **unknown** (`reservoir_volume` missing) — never zero. |
| Daily pH correction limit, inventory gate | Kept. |
| Light schedules | Kept: times kept; an always-ON light becomes « Forcé ON »; always-OFF becomes no schedule (OFF). |
| **Circulation** | Revision 3+ has no circulation scheduler. An always-ON selection stays ON. A **schedule** (the real board: ON by schedule) has no equivalent: the output is saved **OFF** — a permanent change of the saved setting, not a first-boot pause — and the old times are kept and shown (« programmation 06:00 → 22:00 ») with neither button marked chosen, until the operator presses Circulation ON or OFF. With « Exiger la circulation pour doser », dosing waits for ON. |
| Bottles: labels, capacities, quantities, uncertainty | Kept unchanged (ledger inventory). |
| Dose accounting: hourly/daily/session budgets, uncertain actions | Kept unchanged; an uncertain action still needs review. |
| **Owed post-dose waits** | A format-2 ledger saved none. The newest dose of each loop in the action ring becomes that loop's wait, from when the pump stopped: served by the calendar when the clock is known, otherwise in full from boot. |
| Wi-Fi network, hostname, PC logging, MQTT, NTP, time zone | Kept. The Wi-Fi password: from the secrets blob (an older blob without the access-point key still decodes), else the credentials held by the Wi-Fi driver. |
| Operator-password and OTA secrets | Kept as stored (web authentication stays disabled by build flag). |

## 13. Reservoir volume

**Format 9 (2026-11-20): two tanks.** The reservoir of earlier formats is now the tank « Solution
nutritive »; a second tank, « Réserve d’eau », has the same settings and is **never** used for dosing,
never added to the solution and never taken as a dosing volume. Each tank's volume comes from one source:

| Source | Volume used | When it is unknown |
| --- | --- | --- |
| Manuel | the operator's entry below (for the solution: `control.reservoir_ml`, the pre-format-9 field, so nothing moved at migration) | not entered |
| VL53L0X / HC-SR04 | median of the last valid distances (5 by default), converted through the tank's own calibration (two references, or a monotonic table, piecewise-linear) | no valid sample for `stale_ms` (5 s), no calibration made with **this** sensor type, or a distance outside the calibrated references (shown as extrapolated) |

For the solution tank, an unknown sensor volume **blocks** EC and pH corrections
(`solution_volume_unavailable`); the old manual figure is never used in its place. The volume is
read **once per decision**: an A:B event's two halves are planned from the same figure before A runs,
and the B half is never resized. A low alarm (with hysteresis and a persistence delay) can block
dosing too (`solution_low`, the default when a low threshold is set); a stale or invalid reading
neither raises nor clears an alarm. The reserve's alarms block nothing: no operation depends on it
and no refill actuator exists. Renaming a tank keeps its calibration; selecting another sensor type
leaves it stored but unused; « capteur déplacé » clears it.

The manual entry, as before: `Volume actuel (L)`, the amount currently in the tank as the operator
enters it.

* Saving **replaces** the previous recorded volume; it is not an increment. There is no separate
  top-up, no resulting-volume field, no basis selector and no confirmation age.
* A finite non-negative amount is accepted. **Zero represents an empty reservoir** and blocks dosing
  that requires water; unknown and zero stay distinct states.
* The value is persisted and used wherever the dosing calculation depends on reservoir volume. An
  edit does not create a session, reset the recipe phase, replay a startup dose or reset dose
  budgets.
* A new volume applies to future decisions: pending volume-dependent work is recomputed rather than
  executed with an obsolete figure, and a pulse already accepted is never resized mid-execution.
* The volume is an operator estimate without level sensing; nothing infers evaporation, uptake or
  leaks from EC or pH.

## 14. Configuration changes

Objects that affect dosing (profile, recipe, installation, calibration, timing, control) are refused
only while **an action or an A:B pair is in progress**: a pulse already executing is never resized or
rerouted. Everything else — enabling or disabling a loop, editing the recipe, correcting the
reservoir volume, adjusting the pH band — is accepted while the session runs, and never requires
stopping it first.

**Control revision.** Operator commands that decide something — Départ, loop selection, a manual
dose, recovery and reconcile decisions, acknowledgements — carry the `control_revision` the page
showed. A missing one is refused (`400 expected_control_revision_required`), a stale one too
(`409 stale_control_revision`, with the current revision): the decision was taken on a state that has
changed. **Arrêter is the exception:** it is accepted with a current, stale or missing revision, it
commands the dosing outputs OFF before the controller even sees it, and repeating it (or replaying the
same `request_id`) starts nothing (`checkControlRevision()`, `hc_requests.*`).

Every change needs the object's expected revision (stale edits are refused), is validated, **written
before it is applied**, bumps the object revision and the global `config_revision`, resets the
affected decision windows and cancels pending volume-dependent work, and is published (while PC
logging is active) as a redacted `config_changed` event. Schedule and network changes apply at any
time.

The access point's name (`network.ap_ssid`) and WPA2 password (the secret `ap_password`) are network
settings, set from Connectivité → « Point d’accès… », the serial console or the API. A change reaches
the running access point two seconds later — long enough for the answer
to the request that made it — and its clients rejoin with the new settings. Nothing reboots, and the
station, the session and the outputs are not touched.

The radio itself is not configuration (`docs/validation.md` §R7.14):
- The transmit power is capped by the hardware profile (9.5 dBm on the COM4 board).
- While the station is associated, the access point uses the station's channel.
- When the access point stops, a few gateway pings decide whether the station needs a fresh
  association.

None of this touches dosing, which runs in other tasks. Large HTTP replies are refused with
`503 low_memory` when they would leave less than 40 KB of heap. Acknowledgements of operations are
never refused, so an operation that ran is never reported as refused.

Changing a loop's activation is published as `loop_enabled` and bumps the control revision. Disabling
a loop clears **its** deviation windows and its pending pair; the other loop and the session are
untouched.

## 15. Lights and circulation

Each light (GPIO26, GPIO27) has its own daily ON/OFF pair and its own override. Schedules
are evaluated **on the node**, from the configured local time zone and a valid node clock; the
browser and the PC never decide when a light switches.

* ON is **inclusive**, OFF **exclusive**, and `on_min > off_min` crosses midnight. The required state
  is derived from the interval, so a reconnection or a missed polling instant cannot lose a
  transition. Identical ON and OFF times are refused rather than read as 24 h either way.
* A light with no usable schedule simply follows its override, if any. A scheduled light stays OFF
  while local time is invalid (the validated fail-safe), reported as `Horloge indisponible`.
* **Override policy:** `Forcer ON` / `Forcer OFF` **hold indefinitely**. A schedule boundary, a
  recipe phase change, dosing Start/Stop, a browser or PC reconnection and a reboot all leave the
  override exactly as it was, and no expiry time is displayed, because none exists. The state shown
  is simply `Forcé ON`, `Forcé OFF` or `Horaire`.
* **`Appliquer` is the only release.** It saves that light's time fields, clears its override and
  makes the output follow the schedule's current required state immediately. It works when the time
  values are unchanged, because applying the existing schedule is how one returns to it. Editing the
  time fields alone never clears an override before `Appliquer` is accepted, and setting the
  override already in force is idempotent — never a hidden return to the schedule.
* A forced light keeps its state even without a usable clock: nothing about the override depends on
  the calendar any more.
* The override is persisted with the schedule, so it survives the safe reboot lifecycle. Fault
  protections still apply: no override bypasses an actual hardware fault, and restoring
  configuration never bypasses emergency-stop handling. A change applies to one light only.
* **Wiring, per machine (configuration format 11).** Each light also says whether a relay is wired
  to its output on *this* machine (`schedule.lightN.connected`; hydro-node has both, hydro-node2
  neither). An unwired light is held OFF whatever its schedule or override says, cannot be forced
  (the override is refused), and is reported `connected:false` with source `not_connected`.
  Declaring it unwired releases a stored override; its times are kept for the day a relay is wired
  again. The Éclairage card shows « Non branchée » and the switch « Relais branché sur R2 / R3 »
  (`docs/hardware_baseline.md` §3.3).

**Circulation** (GPIO25) is a direct operator ON/OFF selection. There is no circulation schedule, no
delayed start and no dosing lease; the retired scheduler is disabled so it cannot silently undo a
toggle later. Dosing Start/Stop, session creation, phase changes and disabling a loop never switch
circulation or the lights. When the dosing process requires circulation, the requirement is enforced
on the **dosing** side with a `circulation_off` reason — the operator's selection is not overridden.
A circulation schedule carried over from revision 2.1 is kept for reference only, with the output
OFF, until the operator chooses ON or OFF (§12.2).

Ordinary dosing Stop controls the dosing pumps only. The explicitly global emergency stop stays a
separate operation and still takes precedence over every output request. Commanded ON is not
measured flow or light.

## 16. OTA policy

Before any flash write:

1. The maintenance owner commands all eight outputs OFF at once. Lights and circulation stay OFF
   during the transfer and are evaluated again after the reboot.
2. The controller enters `ota_maintenance`, marks a running action interrupted, and commits the
   ledger and inventory.
3. An `ota_started` record is offered to a connected PC; MQTT announces `updating` and stops
   publishing.

If this barrier is not reached within 3 s the update is refused. On failure maintenance ownership ends,
the controller resumes monitoring, and an interrupted dose stays in review hold. On success the node
reboots into §12.

## 17. Evidence

Host-tested scenarios:

* `test/test_engine` (32 scenarios): **pH-only operates without EC** and **EC-only without pH**; a
  lost EC reading blocks EC only while pH keeps correcting; both loops never command two pumps at
  once; disabling EC leaves the session and the pH loop running; the recipe advances
  0.6 → 1.4 → 1.5 mS/cm on session calendar time and then maintains its final phase; **1:1 and
  150:100 split by volume**, giving different ON times on pumps calibrated at 2 and 4 mL/s; EC above
  the target never adds nutrients; a lost clock exposes `phase_timing_unknown` instead of restarting
  phase 1; pH inside its band requests nothing and publishes no target; persistent high pH gives one
  pulse then waits; Start is idempotent and Stop clears pending work without losing the session;
  Start never creates a session; a new session starts stopped; a reboot keeps the session and its
  phase and replays nothing; an operator dose uses the calibrated flow with no arming (33 mL at
  16.5 mL/s is a 2 s interval); it is blocked while running and allowed when stopped; Start is
  refused while a dose runs; a second dose is refused, not queued; a stop deducts only what ran;
  `Remplir` sets the capacity without commanding a pump; intent write failure never commands ON;
  power loss after intent is uncertain; a tiny demand is not rounded up; an empty bottle inhibits the
  dose; the circulation requirement blocks dosing without touching the operator's selection; stop is
  idempotent; OTA stops a dose and failure requires review; a reservoir change does not reset the
  recipe; a zero reservoir blocks EC dosing.
* `test/test_outputs`: all OFF under automatic ownership at start; a stop invalidates pending ON
  requests; an old deadline never switches off a newer dose; GPIO17 has no automatic owner; finite
  dose deadline and one pump at a time; dose limits and the circulation requirement; maintenance
  switches everything OFF and blocks commands.
* `test/test_inventory`: a new inventory is unknown, not zero; revision-checked configuration never
  assigns a pump twice; a refill never assumes full; replace and correct; edits refused while the pump
  runs; action consumption applied once with the outcome; a reset during an action leaves the bottle
  uncertain; an unconfirmed start or unknown rate never invents millilitres; consumption beyond the
  estimate clamps at zero and is uncertain; readiness gates; a refill leaves dose budgets unchanged; a
  format-1 ledger migrates keeping every uncertain action.

Revision 7 additions (`test_phec`, `test_engine`, `test_foundation`, `test_services`):

* `test/test_phec` (23): CRC-16/MODBUS golden vectors (the manual's printed `23 70` is rejected,
  `87 BC` accepted), exact-length/byte-count/address/function validation, exception frames, the
  three electrode scales, signed temperature, full-scale detection, gate order, settle and
  qualification, freshness, the calibration window and the sensor journal codec.
* `test/test_engine`: lost EC ends a two-loop session and latches; a pH-only session ignores EC; one
  failed poll does not stop a dose; offline during A interrupts and latches; acknowledgement on a
  healthy sensor starts nothing; Départ needs qualification; maintenance excludes dosing; a manual
  dose needs its reading; an analog-era session is ended at the first boot; an EC target beyond the
  electrode range is refused.
* `test/test_foundation`: format 2 → 6 keeps recipes, limits, lights and network, retains the pH
  volumes and the circulation schedule; the session volume converts pH exactly; without it nothing is
  invented and re-entry clears the reference; owed waits are rebuilt from the ring; a secrets blob
  without the access-point key decodes.
* `test/test_services`: the control-revision rule (Arrêter current/stale/missing accepted; other
  commands stale → 409, missing → 400).

Not established by these tests: real chemistry, sensor behaviour on the bus, transceiver wiring,
pump delivery, or timing and heap on the ESP32 under load (see `docs/validation.md`).
