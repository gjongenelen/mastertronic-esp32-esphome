# Recipes and priming

The ESP32 stores the recipes, resolves includes, validates commands, runs tests and calculates results. The [Home Assistant card](../home-assistant/mastertronic-pi-card.js) reads the menu and sends the selected ID and revision. The STM32 runs finite motor commands and enforces the needle interlocks. Use [card v14 with the matching ESP32 build](mastertronic-pi.md).

## Schedule stirring and tests

The [example automation](../home-assistant/mastertronic-pi-schedule.yaml) can start physical motion from an idle controller. Keep it separate from your configuration while testing. The [time triggers](https://www.home-assistant.io/triggers/time) schedule daily stirring at 10:15 and 20:15. A water test starts at 12:45 each weekday, in order from Monday to Friday (Mg, Ca, NO3, PO4, KH). Times use Home Assistant's local time zone. Adjust them before enabling the automation. Change the ESPHome action name if you use a different node.

Set the time trigger ID to `stir` or the recipe filename without `.mt`, for example `red-sea-mg`. The automation passes `{{ trigger.id }}` directly to the ESP32. Multiple daily times can share one `at` list. Uploaded recipes use the same convention. The ESP loads the latest saved revision at start. Running the automation manually without a trigger ID does nothing.

The action `esphome.mastertronic_monitor_run_task` takes one string field, `task`. It accepts `stir` or a stored recipe ID such as `red-sea-mg`. A successful call means the controller accepted the task. Follow **Tests → Progress & result** for completion. An overlapping request fails immediately and is never queued.

- **Stir** raises Y and moves X to Vial to place the magnet under the carousel. Once the mainboard confirms the position, the controller indexes positions 1 through 12 and runs the mixer at level 20 for 20 seconds per position. It includes unmapped positions, returns to vial 1 and disarms. Allow four minutes plus positioning. The syringe and pumps stay off. Stirring preserves inventory, supply line state and measurements.
- **Water tests** use the same calibration, vial checks, priming, cleanup and results as dashboard runs. Enabling the schedule authorizes automatic motion. Check the physical setup and run each test under supervision before scheduling it. The controller does not directly measure flow through the needle.

The ESP32 waits for the mainboard to acknowledge motion enable before the first step. **Disable motion** or **Stop** cancels the task. A Wi-Fi loss or reboot cancels further commands. The dashboard's manual controls still require **Enable motion**.

## Set up the lines

Start on the bench with clean water and the waste tubes routed to a collection vessel. Check both drain paths. Allow room for the incoming water even if a drain runs slower than expected.

1. With motion disabled, open **Pumps → Prime lines**. Select a supply, enter **Intake** and **Extra drain** in seconds and choose **Save timing**. Repeat for the second line. A new ESP has no preset times.
2. Enable motion and use **Prime only**. Check the inlet delivers a continuous stream without air and that the matching vessel empties. Increase intake for air in the supply tube, or extra drain for residual liquid. Check for drain-back after stopping. Timing cannot detect a blocked tube or an empty source.
3. [Calibrate each pump](mastertronic-pi.md#calibrate-one-pump) at the working frequency. The ESP records each completed manual forward run individually, including pumps started together. **Prime & dose** records only the dose after drainage. For a supply pump, let it finish and then use the matching waste pump to transfer all the water into a measuring cup. Select the supply pump for calibration. Recheck the timings after changing the tubing, water height or stepper frequency.
4. **Prime & dose** accepts a separate 0.1–11 mL fill. Verify vessel capacity first. The dose starts after the mainboard reports that both outputs have stopped. The prime volume is excluded from the dose. Check the collected volume before using reagents.

Expand **Prime lines** below **Run pumps** to find the timing settings. The syringe movement shown under **Last result** belongs to the running recipe.

<img src="images/card-pumps-prime-lines.jpg" width="360" alt="Pumps tab showing the collapsed Prime lines section below the pump group controls">

| Supply | Starts at the same time | Stops at intake time | Stops at intake + extra drain |
| --- | --- | --- | --- |
| Tank water | Sample and C | Sample | C, chamber waste |
| RO water | A and B | A | B, rinse waste |

Each pair uses one timed PUMPS frame. Intake is at least 0.1 s. Extra drain can be zero. Their sum must fit in the 60 s MCU deadline. For example, 1.25 s intake and 0.35 s extra drain run the two pumps for 1.25 and 1.60 s respectively. The settings are independent and saved on the ESP. A stop during a prime sequence cancels the later dose. Ordinary pump controls run exactly the selected channels without priming.

## Automatic supply cycle

The ESP32 manages both lines for **every** built-in and uploaded test. A script starts its measured water doses with both lines filled. Leave priming and final hose reversal out of the script.

1. Drain Rinse and Chamber together with B and C for 10 mL each. If the script opens with `call empty_at_rinse`, combine this drain with the initial empty stroke and wait for Y Home. Other scripts get the drain alone.
2. **Priming tank + C** runs Sample forward for the saved tank intake time and C for that time plus the tank drain tail.
3. **Priming RO + B** runs A forward for the saved RO intake time and B for that time plus the RO drain tail.
4. After the mainboard confirms the last drain has stopped, run the recipe. A failed measurement uses the same filled lines for cleanup.
5. **Emptying supply hoses** reverses Sample and A together, each for its own intake time. The ESP waits for both outputs to stop before completing the run.

The two primes use the saved line times at the start of the test. The waste tails count only on the way in. Check mode validates both pairs without operating any output. An emergency stop, disarm, leak or lost connection cancels the cycle, including any remaining pump commands. Verify the lines manually after an interruption.

## Map the carousel

In **Tests**, choose a recipe and disable motion. Tap the physical vial number, choose an unassigned reagent ID or type one, enter the usable volume in mL, then **Save vial**. Vial 1 is Home. Check indexing and needle alignment first. The [Mastertronic manual, p. 16](https://focustronic.com/wp-content/uploads/2024/04/Mastertronic-User-Manual-7-Ver-2.pdf#page=16) describes the 12 positions and 20 mL vials. Allow for liquid the needle cannot reach.

<img src="images/card-tests-vial-inventory.jpg" width="360" alt="Tests tab showing all 12 vial positions and their estimated volumes, with vial 1 selected for kh_ind">

- Each ID is unique, starts with a lowercase ASCII letter and uses up to 12 lowercase letters, digits or underscores. Use **Clear vial** to release an ID before reassigning it.
- Remaining volume is an estimate in integer microlitres. The ESP checks total demand including repeated calls. It records a single nominal debit before the first draw. A refusal before any movement releases that reservation. A partial draw keeps the nominal debit even if the actual withdrawal was smaller.
- When a stroke ends normally or with a syringe warning, the ESP closes its reservation. An interruption such as **Stop**, loss of contact or power loss during a draw leaves the reservation flagged. Check the actual contents before correcting the volume. Manual jogs, evaporation and manual refills require manual adjustment.

## Run a supervised test

1. Verify the empty and reference syringe ADC values, the 0.800 mL reach, the three saved Y depths, pump directions, drains, clean chamber, optical readings and reagent mapping. Leave enough room at Rinse for the current syringe contents.
2. Press **Check only**. The ESP parses the complete program and checks required stock, saved times, travel and calibration limits without operating any output. This cannot verify physical alignment, liquid levels, flow or reagent identity.
3. After bench verification, enable motion, confirm the checks and choose **Run test**. Stay nearby. The ESP owns the outputs through all waits and runs only one script at a time. **Disable motion** cancels the script. **Stop** requests an emergency shutdown. Closing a browser does not cancel a run.
4. Watch **Progress & result**. A result becomes available after cleanup and hose reversal. Syringe warnings allow the program to continue. Check any flagged vials before repeating. No recipe resumes on boot.

The **Recipe** selector and **Progress & result** can show different tests. Here the card has **Salifert KH** selected while the ESP32 is running **Red Sea Mg** at step 47 of 192.

<img src="images/card-tests-recipe-progress.jpg" width="360" alt="Tests tab with Salifert KH selected and Red Sea Mg running at the X station step">

### Measurement history

**Tests → Progress & result** shows the current step, then the completed value, returned volume and any warnings. The **Recipe** text changes on the next check or run. For history, use the numeric sensors on the ESPHome device.

| Sensor | Recipe parameter | Unit | Decimals |
| --- | --- | --- | --- |
| KH | `kh` | dKH | 2 |
| Ca | `ca` | mg/L | 2 |
| Mg | `mg` | mg/L | 2 |
| NO3 | `no3` | mg/L | 2 |
| PO4 | `po4` | mg/L | 3 |

Each sensor starts unknown and has the measurement state class. The ESP saves only the parameter from a completed test, after the final hose reversal. A measured zero is a value. A check, missing result, aborted run or restart keeps the previous values. Review the progress text for dose or estimation warnings before using a number. The sensors can include flagged estimates. All five parameters have built-in recipes.

For a migration from older firmware, the optional ESPHome substitution `previous_kh` can seed the last recorded KH on a device with no saved measurements. The default is unknown. A stored measurement record takes priority.

### Needle rinse

The shared [rinse_needle block](../recipes/common.mt) starts at Rinse with Y raised. The initial wash before sampling, the wash between reagents, the final wash and recovery after a failed measurement all use the same pair of baths.

1. Run B for the calibrated time for 10 mL to empty Rinse, then lower the needle.
2. Fill Rinse with 7 mL of RO water via A and draw 0.800 mL. Keep the needle submerged for 5 seconds after the draw so water has time to enter before B starts.
3. Drain Rinse with B for another 10 mL equivalent before pressing the plunger down.
4. Empty the syringe with B running for a further 10 mL equivalent. Wait for both to finish. C stays off so the sample remains in Chamber.
5. Keep Y down and repeat steps 2–4 once. A refills the chamber directly after the first empty stroke and its drain finish. Raise Y only after the second bath.

This uses **14 mL of RO per rinse**, or 42 mL for three complete KH rinses, plus the separate RO prime. Previous contents are expelled into drained waste before a fresh bath. An older mainboard runs B after the empty stroke. Use matching firmware for simultaneous operation.

### After a test

- On success the recipe performs its final wash. The ESP then runs Sample and A in reverse together, each for its own saved intake time. B and C stay off. No extra drain time is added. Both intake times are required for every test.
- After titration, `return_remaining` raises Y, selects the vial used for the last draw and lowers Y there to empty the syringe before rinsing. A warning about a draw or an increment does not change the destination. A failed optical reading, missing contrast, missed endpoint or other recoverable measurement failure uses the same return path if reagent was drawn. No draw means no return visit.
- The ESP credits the measured decrease in the syringe, capped at the unused portion of the recorded draw. A missing measurement cannot create a stock credit. **Check return** means that the returned quantity could not be credited. Check the physical vial before adjusting the estimate.
- Returning reagent assumes the needle stays **above the liquid at Chamber**. Check clearance while mixing. Liquid from Chamber must never enter a reagent vial.
- After a failed measurement B and C drain together for 20 and 26 mL equivalent respectively. The controller discards non-reagent contents at Rinse if needed, runs the shared needle rinse and reverses the hoses. The status shows the original failure and **Cleanup complete**. A failed measurement keeps the previous sensor value.
- **Stop**, disabling motion, a leak, lost control link or unconfirmed axis position interrupts movement, including cleanup. The controller cannot start pumps again after shutdown. If cleanup is interrupted, inspect the needle and vessels, drain and rinse manually. Pump times alone cannot verify that a vessel is empty.

### Salifert KH trial

[Salifert KH](../recipes/salifert-kh.mt) adapts Mastertronic program 6, KH_Salifert_00.00.23, from V01.05.77. This is the standard marine range described in the [Mastertronic manual, p. 35](https://focustronic.com/wp-content/uploads/2022/04/Mastertronic_User_Manual.pdf#page=35). Use the matching Mastertronic reagent preparation. No dosing automation is linked to the result.

**Run test** raises Y to Home, moves X to Rinse and lowers Y to the saved Rinse depth. Pump B drains Rinse and pump C drains Chamber. Both start together and each runs for the time calibrated for **10 mL**. The matching mainboard starts both pumps with the empty stroke. On boards without combined drain support, both pumps run together before the stroke. The recipe waits for both drains and the empty step before raising Y or adding water.

The startup drain runs once, even if the syringe is already empty. It does not change vial inventory. **Check only** shows the planned drain without activating outputs. The controllers verify run times and output states. They cannot detect a blocked tube or measure residual liquid. Check that the chamber has room for the first 11 mL flush.

All `syringe 0` steps accept **No travel** or seal rebound after the motor stops. This also applies if a blockage caused the stop. See the [syringe positioning rules](mastertronic-pi.md). A vial draw always checks direction. Only the internal return step can dispense back into the original vial.

Before each syringe stroke the STM32 takes five fresh readings over 10 ms and uses their median. During mixing it holds the last position. It keeps measuring during a stroke even when the drains are running. See [syringe positioning](mastertronic-pi.md) for the sampling intervals. Recipes no longer need 200 ms of steady readings. The manual position command retains its stability check.

**Waiting for syringe position** means the motor is off and the recipe has kept the current step. This applies to emptying, drawing, titrating, returning reagent and cleanup. The mainboard holds a short interruption locally. For a longer interruption the ESP keeps the original absolute target and resumes automatically when it has a usable position. There is no retry count or timeout for this wait. A partial draw keeps its original vial debit. A partial dispense only travels the remaining distance. No optical read or new dose starts during the wait. The needle stays at the station. **Stop** and **Disable motion** cancel the recipe, including a pending restart.

With both controllers updated, an unavailable position before an empty stroke delays the associated drain too. This covers B during a rinse and B+C during startup. Drains already in progress keep their own deadlines. A retry never repeats the water fill. A physical stall with no progress still stops the motor. The controller does not drive back across a missed target.

- **Rinse unverified** means a wash stroke could not be confirmed. The test continues, including the remaining washes. Verify the rinse before relying on any reading.
- **Dose unverified** flags the first uncertain dose. The script continues with the remaining draws, titration increments, optical readings and washes. The warning appears alongside the calculated value. Check any affected vial estimate.
- **Estimated from target** means the final syringe reading was still unavailable after five seconds. The calculation uses the last absolute volume target accepted for the current fill. Rejected starts do not supply a target. Starting a new fill clears the old target. This estimate never controls a motor. If both the reading and the target are missing, the card reports that the volume is unknown.
- **Outside range** appears alongside a calculated KH value beyond the script limits. Treat a flagged result as uncertain. A leak, unexpected needle contact, lost connection, failed X or Y movement, or operator stop still interrupts the recipe.

| Reagent ID | Contents | Nominal withdrawal per complete run |
| --- | --- | --- |
| kh_ind | KH indicator | 0.220 mL |
| kh_reagent | KH titrant | 2 × 0.800 mL |

The inventory uses the commanded indicator stroke of 0.220 mL even though the original inventory adjustment was 0.200 mL.

After the [automatic supply cycle](#automatic-supply-cycle) fills both lines, the script washes Chamber twice with 11 mL, rinses the needle and draws the 7.8 mL sample. Confirm that the inlet line stays full between the chamber flushes and sampling. Air or drain-back can reduce the sample volume. The separate manual tank prime and its saved timing remain available.

After a successful KH measurement, the needle returns the remaining titrant to its vial and completes both baths at Rinse. Pump C then drains Chamber for the time calibrated for 14 mL. Each of the three chamber washes adds 11 mL, mixes for 5 seconds and drains with C for the equivalent of 26 mL. These washes and the sample use **62.8 mL** of tank water per completed test, plus the timed tank prime. The intake time alone cannot determine how much water goes to waste. Finally, Sample and A reverse together for their individual intake times. The controller monitors the outputs and elapsed time. It cannot measure flow or confirm that a hose is empty.

Red readings before and after the indicator set the endpoint at `blank / (blank / dyed)^0.588`. One titrant charge is dispensed first. The second charge advances in trial increments of 0.010 mL, with mixing, settling and a fresh red reading each time. The first reading must be at or below the threshold and a later reading strictly above it. A missing crossing, saturated count, changed sensor or invalid contrast stops the test. The result uses the measured syringe volume `p` in mL at the crossing, before cleanup, with the labeled estimate above as a fallback.

Each `read` sends a single light request. When the illuminated TSL2591 reports zero, the STM32 [restarts the sensor once](mastertronic-pi.md#optical-recovery) within the same request. The LED stays on its original timer. There is no extra dose, mixing step or titration increment. A final zero triggers cleanup without publishing a result. The ESP never repeats the request.

```text
dKH = 6.08 + 7.70 × (0.790 − p)
```

The nominal 0.010 mL increment corresponds to about 0.077 dKH per step. Display precision is not a measured accuracy. The increment, actual delivery, optical timing and endpoint still require comparison against known reference water and a manual test. A clean-water run alone will not produce an indicator transition.

## Marine recipes

Open **Tests → Recipe library → Refresh** after updating the ESP32. Select the kit under **Recipe** and map each ID to the actual reagent vial. All five recipes together need 11 positions. The firmware leaves existing assignments and stock intact. The amounts below are the nominal withdrawals required for one run, before any titrant is returned. The sample excludes chamber washes.

| Recipe and source program | Sample | Reagent IDs and required mL |
| --- | ---: | --- |
| [API Ca](../recipes/api-ca.mt) · 1 | 4.8 mL | `ca_api_1` 0.460, `ca_api_2` 1.140 |
| [Red Sea Mg](../recipes/red-sea-mg.mt) · 2 | 3.8 mL | `mg_rs_a` 0.520, `mg_rs_b` 0.500, `mg_rs_c` 1.620 |
| [Red Sea PO4 Pro](../recipes/red-sea-po4.mt) · 3 | 10.8 mL | `po4_rs_a` 0.350, `po4_rs_b` 0.120 |
| [API NO3 Marine](../recipes/api-no3-marine.mt) · 100 | 4.8 mL | `no3_api_1` 0.460, `no3_api_2` 0.460 |

These are adaptations of the V01.05.77 programs. The original software and program exports are excluded from this repository. Check the [kit and preparation instructions](https://focustronic.com/wp-content/uploads/2024/04/Mastertronic-User-Manual-7-Ver-2.pdf#page=17) and [measurement ranges](https://focustronic.com/wp-content/uploads/2024/04/Mastertronic-User-Manual-7-Ver-2.pdf#page=37). Verify each first run against reference water. Simulations confirm the commands and calculations. Actual liquid delivery, optical response and clearance depend on the installation.

**API NO3 Marine vial 2** needs special attention. Check the [stir bar for your model](https://focustronic.com/wp-content/uploads/2024/04/Mastertronic-User-Manual-7-Ver-2.pdf#page=11). The recipe ramps the mixer from 12 to 30 and runs eight 30 s intervals at 33. The original controller uses `YMOT=5` here. In FW01.04.14 this shortens the normal descent by 100 encoder counts. The script applies this difference to the taught vial depth only for reagent 2. Verify that the needle clears the magnet and can still reach the reagent. Allow for the extra liquid the needle cannot reach.

All five programs use the [shared preparation block](../recipes/assay.mt). After the ESP32 drains the chambers and primes the lines, two 11 mL washes clean Chamber. At the end three more 11 mL chamber washes precede hose reversal. Each [needle rinse](#needle-rinse) uses the same two baths as KH. PO4 follows the normal `PREVPAR=0` path. The optional factory prewash after other kits is outside these five programs.

### Titrations

Both recipes measure red light for 15 s to establish a reference. They use trial steps of 0.010 mL, mix for 3 s, settle for 3 s and measure for 1 s per step. Equality continues the titration. The first reading strictly below the threshold after a step ends it. The calculation uses the remaining syringe volume `p` in mL before returning titrant to its source.

- **Ca** reads the reference after 0.620 mL of reagent 2. At 600 counts or less this version reports a low reference and cleans up. The factory program records its lower limit of 303 in that case. Above 600 the recipe draws another 0.520 mL, targets 22% of the reference and computes `303 + 497 × (0.520 − p)` mg/L.
- **Mg** adds A in five portions with 15 s of mixing after each. It takes the reference after B and before C, dispenses two 0.510 mL portions of C, then titrates from 0.600 mL. It targets 30% of the reference and computes `1000 + 1000 × (0.600 − p)` mg/L.

### Timed colour measurements

Both recipes measure the blank before dispensing reagent 1 or A. The reaction timer includes the last needle rinse. After the timer expires the recipe mixes, settles for 5 s and measures again. Both exposures use the same colour for 20 s each. With `A = log10(blank / final)`, negative calculated concentrations become zero. A reading above the configured concentration range triggers cleanup and leaves the previous sensor value in place.

- **Red Sea Phosphate Pro** uses red light, a timer of 885 s and a final 3 s mix. The standard range is 0–0.200 mg/L. The formula is `(A − 0.002) / 1.78` mg/L.
- **API NO3 Marine** uses green light. After mixing the second dose for 60 s and moving to Rinse, the recipe starts a 270 s timer. The final mix lasts 10 s. The formula is `(A − 0.136) / 0.0425` mg/L, including the marine multiplier of 1.52. The upper limit is 60 mg/L.

## Add a script

Save a UTF-8 file such as `rinse-check.mt`. This example uses both supply lines during preparation, then performs two RO rinse cycles and operates the needle.

```text
recipe Rinse check
include common
begin
call empty_at_rinse
call rinse_needle
```

### Upload or update a recipe

1. Save one recipe as a UTF-8 `.mt` file. The filename without its extension is the stable ID. Start with a lowercase letter and use up to 48 lowercase letters, digits, underscores or hyphens. The line `recipe Name` supplies the display name.
2. With motion disabled, open **Tests → Recipe library**. Select the file and any custom block libraries it includes. The ESP32 already supplies [common.mt](../recipes/common.mt) and [assay.mt](../recipes/assay.mt). A library may contain only block definitions. Select at most eight libraries with one recipe.
3. Choose **Upload recipe**. The ESP32 expands includes and validates the complete script. Confirm the filename and recipe title to save. The same filename updates an existing recipe, even if its title changes. A different filename adds a new one. An invalid update leaves the last saved script intact. Uploading never starts a test.
4. Use **View script** to inspect the expanded version and line numbers. **Refresh** reloads the device menu after changes from another browser. A stale revision cannot start a test. Use **Check only** to verify the current mapping, inventory, timings and calibration.

The ESP32 has eight upload slots. Each holds the recipe and its custom libraries in one NVS record in the `mt_recipes` namespace. Rebooting or updating firmware with the same partition layout preserves uploads. A full flash erase clears them. Keep copies of your original files. New uploads with `include common` use the current firmware blocks on every boot. The revision covers the expanded script. Custom library overrides and older uploads with embedded blocks keep their own copies. Upload those recipes again with `include common` to follow the shared firmware version.

Uploading a file with the same ID as any built-in recipe overrides that recipe. For example, upload just `api-ca.mt` to change the calcium settings. **Restore original** removes that override and reveals the firmware version. **Remove** deletes a user-added recipe. Neither changes vial assignments, pump timing or calibration.

For new firmware defaults, add `.mt` files to `recipes/`. The PlatformIO hook runs [the bundler](../tools/bundle_pi_recipes.py) at compile time. Uploads using the existing instruction set need no firmware build or dashboard changes.

### ESPHome actions

Use the action prefix of the selected ESPHome node. The [native API](https://esphome.io/components/api/) action `recipe_library` returns JSON. It takes string fields `operation`, `recipe_id`, `revision` and `files`. Supply empty strings for unused fields.

- `list` returns the available IDs, titles, slots, revisions and origin. `read` returns the expanded script for a matching ID and revision.
- `inspect` accepts a JSON array encoded in `files`, with one object per file containing `id` and `source`. It returns the validated candidate and previous revision. `save` takes the same files, the candidate ID and that previous revision (or `new`). The controller validates the upload again before committing it.
- `remove` requires the uploaded ID and revision. Library changes require a disarmed, idle controller.

The `water_test` action takes `mode` (`check` or `run`), `recipe_id`, `revision` and `pumps_verified` (boolean). Read the current revision from the menu. A run requires motion to be enabled and verified pump rates and line timings for both supplies. Check mode never moves hardware. Observe the **Recipe** sensor for progress. The previous inline `recipe` action is no longer available.

### Language

Use one command per line, spaces between arguments and a decimal point. A hash starts a comment. A file begins with `recipe Name`, followed by any `slot reagent_id`, library includes and block definitions. A single `begin` starts the program.

| Example | Meaning |
| --- | --- |
| `block rinse_bath fill` … `end` | Define a reusable sequence. Use `$fill` as a whole argument. A block can call one level of helper blocks. |
| `call empty_at_rinse` | At startup, combine the automatic B+C drain with emptying the syringe at Rinse. The block ends with Y raised. Later calls empty the syringe alone. |
| `call rinse_needle` | Lower once, perform both baths and raise once. This uses `call rinse_bath 2 0.800` with Y down. The repeat count (1–12) precedes any arguments. |
| `call rinse_stroke 1 0.800` | Perform one standalone bath starting and ending at Rinse with Y raised. |
| `syringe 0 drain` | Empty at Rinse with B only, with the needle down. |
| `require rinse down` | Check the planned station and Y state at expansion time. |
| `prime tank`, `prime ro` | Legacy uploads only. The compiler ignores these lines. The automatic cycle fills both lines once. |
| `pump sample 7.8`, `pump a 1 reverse` | Sample, a, b or c in mL. Only Sample and A support reverse. Large amounts split into bounded drives. Verify vessel capacity. |
| `y home`, `x rinse`, `y down` | Raise before X or tray travel. Lower to the saved depth at vial, rinse or chamber. End raised. |
| `y down shorter 100` | At an indexed vial, subtract a positive number of counts from the taught depth for this draw and any return of that charge. The remaining depth must be positive. |
| `tray kh_ind` | Select the physical vial mapped to the declared ID. |
| `syringe 0.220` | Absolute 0–0.800 mL with Y down. At a vial only a draw into an empty syringe is allowed. |
| `dispense 0.010` | Subtract mL from the current measured volume at Chamber. |
| `mix 20 3000`, `wait 3000` | Mixer power 1–33 and duration in ms, or a nonblocking wait in ms. |
| `timer 270000` … `await` | Start one reaction timer of 1–1800000 ms. Other steps run in the meantime. Wait only for the time left, including zero. Pair each timer with one await. |
| `read blank red 1000` | Illuminate red, green or blue, wait 700–29000 ms, then store the count returned by the STM32. |
| `require_above start 600` | Start recovery if a direct optical reading is at or below this count. |
| `fraction goal start 0.22` | Set a different register to the direct reading times a factor of 0.001–0.999. |
| `threshold target blank dyed 0.588` | Compute an absorbance fraction from two readings. |
| `until level above target 79` … `end` | Bounded crossing loop, above or below. Only dispense, mix, wait and read are allowed. Refresh the observed register every iteration. |
| `result kh dKH remaining 0.790 7.70 6.08 6.08 12.16` | Parameter, unit, source, pivot, gain, offset, minimum, maximum. Source is a reading or measured syringe volume (`remaining`). Calculates offset + gain × (pivot − source). Legacy `result dKH` selects KH. Other unnamed results are text only. |
| `result po4 mg/L absorbance blank final 0.002 1.78 0 0.200` | Use two distinct direct readings of the same colour, then intercept, positive slope, minimum and maximum. Calculates `max(0, (log10(blank / final) − intercept) / slope)`. |
| `return_remaining` | After the result at Chamber, empty the remaining reagent into the original vial. The destination comes from the actual draw. Ends with Y raised. Select the next X station explicitly. |

The ESP accepts up to 6144 bytes, 320 lines, 180 bytes per line, 16 registers, 16 blocks, 256 expanded steps and 100 cycles per crossing loop. The test time limit is 45 minutes, with up to 10 additional minutes for failure cleanup. Scripts cannot arm the device or issue raw UART commands.

### Offline validation

Run `make test` from the repository root with the [native test dependencies](build.md#controller-and-recipe-tests). The recipe simulator models UART acknowledgements, elapsed time, pump deadlines, ADC feedback and optical counts. The controller suite runs priming against the actual STM32 command engine with simulated pins. Neither test runs the physical mechanism.
