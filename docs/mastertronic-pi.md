# Controller reference

For existing conversions. See the [build notes](build.md) to work on the software offline. For a stock unit, start with [hardware installation](hardware.md).

This ESPHome firmware replaces the Raspberry Pi with an ESP32. The mainboard must already speak the 36-byte MTIO binary protocol. The ESP32 uses v2 commands and checks for the v2.1 extended jog flag. For supervised STM32 updates, see [Mainboard firmware and reset](#mainboard-firmware-and-reset). Use the [STM32 application](../stm32/) from this project. The factory ASCII protocol is incompatible. The [recipe guide](recipes.md) covers line priming, reusable blocks, reagent inventory, Salifert KH and [four other marine tests](recipes.md#marine-recipes).

## Everyday use

The Home Assistant device page has six controls. The optional card adds guided maintenance and group runs.

| Control | Function |
| --- | --- |
| Enable Motion | Request permission once. Turn off to cancel pending work and disarm all outputs. |
| Pump | Choose Sample, A, B or C. Sample and A also have reverse options. |
| Volume | Enter 0.1–7 mL. Zero means unset. |
| Run Pump | Run the selected pump once. The ESP tracks each pump’s last independent forward delivery. |
| Run RGB Test | Measure dark, red, green and blue in sequence. |
| Emergency Stop | Request immediate shutdown and latch the controller offline until manual reconnection or ESP restart. |

First check **Mainboard**, **Leak**, **Fault** and **Active Outputs**. After enabling motion, wait for **Ready**. Selection and volume changes never start a run. Motion stays enabled while idle and connected. Use **Disable motion** when finished. Every drive still has a finite deadline. The pump and volume reset on ESP restart. Check the saved calibration factors before relying on delivered volume.

**Status** reports the current activity. **Last Result** reports the most recent request. **RGB Result** contains raw dark, red, green and blue counts. A successful zero is a reading. A missing or failed scan leaves the complete result unavailable. The card subtracts the dark count from each illuminated reading. These values do not measure concentrations.

## Optional Home Assistant card

The card runs in a dashboard and uses Home Assistant's existing ESPHome connection. Install a single JavaScript module for all devices and all dashboards. The Tests tab and timed line priming require the matching ESP32 build. Use the matching STM32 build for a simultaneous syringe empty stroke and B-only drain at Rinse.

1. Open File editor on the Home Assistant host. Upload [mastertronic-pi-card.js](../home-assistant/mastertronic-pi-card.js) to the `www` folder next to `configuration.yaml`. You can also create the file in that folder, paste the entire script and save it. If you just created `www`, restart Home Assistant once. Only put the public JavaScript file there.
2. Open **Settings → Dashboards → ⋮ → Resources**. Add `/local/mastertronic-pi-card.js?v=14` as a **JavaScript module**. If an earlier version is already listed, edit its URL in place. Reload the browser page. See [Register resources](https://contributors.home-assistant.io/frontend/custom-ui/resources/).
3. Edit your dashboard. Choose **Add card → Mastertronic Pi**. The [visual editor](https://contributors.home-assistant.io/frontend/custom-ui/card-editor/) preselects a single recognized board. With several boards, choose **ESPHome device**. Check **ESPHome actions** matches that same board. If automatic detection is unavailable, choose the node that provides its pump group action.
4. Set an optional **Card title** and **Start tab**. Open **Entity mapping** to resolve missing or ambiguous names. Each list shows only entities of the expected type on the selected device. Verify the emergency stop and motion switch. Save when the selected device, actions and mappings are correct. Editor previews cannot operate the hardware.

The five tabs share one card. Add it again with a different device, title or starting tab to create separate views. Changing device clears the previous entity overrides, action selection and pending form values. The saved calibration on the ESP32 is unaffected.

**Last result** follows the controller across tabs. Here the **Pumps** tab shows Y returning home during a recipe. Manual controls are dimmed while the recipe runs.

<img src="images/card-pumps-recipe-status.jpg" width="360" alt="Pumps tab during a recipe, with Moving - Y home under Last result">

### Controls and calibration

- **Pumps** runs one or more channels by volume or duration. Leave unused pumps blank. Switching units clears the entries and pulse target. Timed runs allow up to 60,000 ms per pump, with a 3 ms minimum for Sample. A nonzero sample pulse target also needs enough time to finish. Selected pumps start together and stop independently. A bad input rejects the whole group.
- **Pumps → Prime lines** saves separate intake and extra drain times for tank and RO water. Use **Prime only** to verify emptying and **Prime & dose** to follow the drain with a measured fill.
- **Tests** lists recipes from the ESP32 and shows progress. Open **Recipe library** to upload or replace a .mt file while motion is disabled. The controller checks prerequisites and executes the stored version. Select a vial to assign a reagent and enter the remaining volume. Salifert KH raises Y and empties the syringe at Rinse before priming. After titration the remaining reagent goes back to its source vial. The shared needle rinse uses two 0.800 mL rounds. After success or a recoverable failure the controller empties both supply hoses. See [Recipes and priming](recipes.md).
- **KH, Ca, Mg, NO3 and PO4** retain individual results for Home Assistant graphs. See [Measurement history](recipes.md#measurement-history) for units and recipe syntax.
- **Motion** lets you select an absolute target or jog the selected axis manually. Start with 30 ms and clear travel. Direction 1 and 2 have neutral labels until you verify direction 1 visually and save it while disarmed. Older boards allow 100 ms and extended boards allow 500 ms. The mixer uses speed 1–33 and a 30,000 ms maximum.
- **Optics** displays raw and dark-corrected readings. With the chamber closed, run consecutive scans at the same fill level. To establish a baseline, use clear water, run a complete scan, disable motion and save the reference. Each color must exceed dark and stay below saturation. Later scans from the same sensor show relative transmission under **Optics**. A scan alone never saves a reference.
- **Setup** offers pump calibration, syringe calibration, position references, guided checks, LCD text and stepper frequency. To calibrate a pump, select its last delivery and enter the measured volume when the outputs are idle. Check delivery independently. For syringe volume, see [Syringe calibration](#syringe-calibration). Contact patterns alone cannot identify a unique position. Guided checks wait for the operator at every step.

**Stop** is the emergency stop. Check that the hardware stopped. Use **Reconnect** after inspecting the machine. To end a normal session, use **Disable motion**. **Clear Faults** is for a disarmed, dry board after the fault cause has been corrected.

### Move to position

Select **Motion → Axis**, choose the position or enter a final volume, then press **Move to position** once. Selecting a target alone does nothing. Wait for **Ready** and check **Last Result**. The STM32 runs the move with local feedback. **Disable motion** stops it and **Stop** ends the session. A stopped move never resumes automatically.

<img src="images/card-motion-x-home.jpg" width="360" alt="Motion tab with X axis and Home selected, a 30 ms manual jog and the syringe reading">

| Axis | Target | How it works |
| --- | --- | --- |
| Y | Home · raised | Raises the needle to PB13 low. A confirmed home position needs no further movement. |
| Y | Down | Lowers the needle from Home to the working depth for the confirmed X station. At Vial the carousel must also be indexed. |
| X | Home, Vial, Rinse, Chamber | Approaches the PB14 reference from the same direction each time. The board counts PA12 encoder edges from there. |
| Carousel | Home, Vial 1–12 | Home and vial 1 refer to the same position. The MCU establishes the origin once and then takes the shorter route between numbered vials. |
| Syringe | Final mL | Converts the requested volume to an ADC target using the saved zero and reference. Enter 0 to empty. The drive profile depends on the type of stroke. The board checks position after releasing the brake. |

Raise Y before selecting X or Carousel. If **Move Y home first** appears, select Y, move it home, then select the original target again. The device never adds a second axis move automatically. Check the travel path and verify alignment visually on first use with no reagents or connected sample lines. The X station names follow the original X1, X2 and X3 command mapping. Stored contact patterns are diagnostic snapshots. Several stations can share one pattern.

For **Y → Down**, install the matching STM32 application, ESP32 firmware and card. Use this sequence for each station.

1. Select **Y → Home · raised**. Check needle clearance.
2. Move **X** to **Rinse**, **Chamber** or **Vial**. For **Vial**, select **Carousel → Home** or a numbered vial. Check the actual vial number and alignment before lowering.
3. Select **Y → Down** and check the station in the hint. Press **Move to position**. Wait for **Reached - Y down**.
4. Return **Y** to **Home · raised** before moving X or the carousel. The STM32 enforces this for position commands and manual jogs, including guided tests. Disarming, clearing faults and reconnecting do not release a descent lock. A blocked request is never replayed.

**Down** is an encoder target. The original FW01.04.14 uses 1,650 falling PA7 edges at Vial and Rinse (YMOT=2), or 730 at Chamber (YMOT=3), minus the signed correction in word 2 of page 63. PB13 detects the upper reference only. If travel stops partway, raise Y before another descent. If the upper contact contradicts a recorded descent, check the sensor and physical position before proceeding. A new session, X jog, interrupted X travel or change of the X contact invalidates the station. X Home alone does not establish a working station.

### Teach a separate Y depth at each station

The three tiles under **Motion → Y axis** show the saved Vial, Rinse and Chamber depths. The highlighted tile follows the confirmed X station. **Factory** means that station still uses its original depth. All numbered vials share the Vial depth. [API NO3 Marine](recipes.md#marine-recipes) shortens the descent for its second reagent by 100 counts to clear the stir bar. This step leaves the saved Vial depth and manual movement unchanged.

1. Enable motion and move **Y → Home · raised**. Move **X** to the desired station using **Move to position**. At Vial, also select a carousel vial or Home. Check alignment.
2. Select **Y axis** and lower the needle using short **Manual jog** taps. The first tap may stop when the top switch releases. The live pulse count increases as the needle descends. Tap Up to trim it. You can also adjust a completed Down move.
3. Wait for the motor to stop. Press **Disable motion**, then **Save Y down** for the station shown. The same action is available under **Setup → Position reference → Y down**. Check the saved number on the tile. Saving never starts a move.
4. Re-enable motion and return Y to Home. Select **Y → Down** to check the stored target. Return Home before changing stations. Repeat for the other stations.

The ESP32 stores the three counts in a separate preference. An untracked descent, cancelled motion or a board restart requires a fresh Home and station selection. Old contact patterns cannot supply a depth. Save again to replace just the selected station. The `save_reference` points are `y_down_vial`, `y_down_rinse` and `y_down_chamber`, with `volume_ml` set to zero.

The carousel first finds the PF5 reference flag, then aligns the first complete PA4 marker and applies the stored tray correction. That position is vial 1. With a known position, 11 → 10 goes back one slot, 12 → 1 goes forward one slot and selecting the current vial leaves the motor off. A reverse move ends with a short forward alignment on the same edge used in the other direction. **Home** also uses the shortest route when the position is known.

Only a completed alignment establishes a slot in MCU RAM. A new session, manual carousel jog, interrupted carousel move or unexpected change of tray contacts at rest invalidates it. The next request reacquires the reference. **Marker not found** means the requested slot was never confirmed. Keep the needle raised and check the physical number under the needle before using the tray. A complete unobserved rotation or skipped mark cannot be ruled out by the two contacts alone.

During the initial search, the home signal can stay low for much of a turn. Movement on PA4 keeps the search going. The board stops if the slot sensor is silent for four seconds, the flag stays missing for over 13 complete markers, or the search reaches 30 seconds. A saved **Carousel home** pattern is a diagnostic contact reading. It cannot change the physical origin.

The syringe target is absolute. The range is 0–0.800 mL, further limited by the calibrated ADC range of 32–4063. Manual moves require a stable starting signal. Recipe moves use the current filtered reading. At or below the empty mark the displayed volume is zero.

The STM32 triggers a single syringe ADC conversion every 50 ms at rest, including during calibration. Before a stroke it collects five fresh samples at 2 ms intervals. This takes 10 ms. The motor and any associated drains wait for that window. Stop, Disarm and Kill can cancel the request during this time.

The board samples every 2 ms during a stroke and every 10 ms during the final brake and settling period or for 300 ms after a timed jog. While the mixer, pumps, X, Y or carousel run alone, the ADC pauses and the display holds the last reading. Sampling resumes with a fresh window. During simultaneous emptying and draining, the syringe takes priority.

The reported position is the median of the last five conversions. Two isolated extreme readings among five cannot push the median beyond the other three. A median outside 32–4063 or a missing conversion makes the position unavailable until five fresh in-range readings arrive.

During a position move, each new filtered ADC reading farther toward the target counts as progress. The STM32 allows 500 ms without progress for the seal to start moving or take up slack. Repeated readings over the same range do not restart this timer. **No travel** stops the motor. The STM32 move deadline is 15 seconds. The first draw in the Salifert KH rinse uses 0.800 mL of rinse water.

The [recipe runner](recipes.md) handles syringe feedback separately from other axes. In a recipe, **No travel** on the syringe never disarms the controller. With progress toward the requested volume the ESP can finish the same stroke after the readings settle. A flat signal ends the stroke and leaves a warning. The recipe continues through later draws, titration, optical readings and cleanup. The card shows the calculated value alongside any dose warning. Manual position commands still finish with the original motor report.

The STM32 keeps the same position command through up to 500 ms of missing syringe feedback. It brakes the motor, retains the direction and target, and waits for five fresh conversions. The channel stays busy while the motor is paused. Once readings return, the board checks the remaining travel before it drives again. The pause does not consume the stall allowance. The overall move deadline, contact interlocks, heartbeat and stop commands stay active. For a longer interruption the [recipe runner](recipes.md) keeps the absolute target on the ESP32. Waiting for feedback is excluded from recipe and cleanup time limits.

An explicit `syringe 0` command drives toward the saved zero. Once the mainboard stops the motor, **No travel** and **Stopped short or overshot** finish that stroke without a retry, an additional ADC threshold or a settling delay on the ESP. The next recipe step can start immediately. **Stroke complete** only confirms that the command ended. A blocked plunger can give the same response as a closed one. Verify that the syringe actually empties before relying on a result. The volume display still uses the measured ADC and the original calibration, so seal rebound may show a small positive volume. Positive volume targets and measured titration steps still require position feedback.

The STM32 uses four profiles for syringe position moves. Percentages describe motor drive time in each 20 ms window.

- **Empty** uses continuous drive (100%) down to the zero target at every station, including the return to a vial.
- **Titration** uses continuous drive (100%) for each relative `dispense` at Chamber. The ESP32 sends the absolute target once per dose and retains it across any interruption. A final step to zero uses the empty profile.
- **Absolute partial dispense with Y down at Chamber** uses 75% drive (15 ms on, 5 ms braking) for the final 225 ADC counts. This includes manual moves to a lower positive volume and recipe `syringe` targets at that station. Longer moves start at full drive.
- **Draw and other partial moves** retain the gradual slowdown over the final 225 counts (about 0.05 mL at 4,500 counts/mL). Manual timed jogs are unchanged.

The STM32 brakes at the saved zero for emptying. For titration it starts braking within nine ADC counts of the target as the plunger advances, allowing for filter delay and coast. The four-count Chamber cutoff still applies if feedback resumes inside that band. Other partial Chamber dispenses brake four counts before the target and other moves brake two counts before it. The controller applies the brake for 120 ms and releases it before checking the settled reading. The acceptance band remains 15 counts. Repeating the same successful target within that band leaves the motor off. A miss is reported without a reverse correction. The reading represents plunger position and does not establish the volume delivered or whether a drop detached from the needle.

In Home Assistant the action is `esphome.<node>_move_to`. Pass `axis` (x, y, tray or syringe), `target` (home, down, vial, rinse, chamber or volume) and a numeric `value`. For tray vial use the slot number, for syringe volume use mL, otherwise use 0. For example, `{axis: tray, target: vial, value: 5}` requests vial 5 and `{axis: y, target: down, value: 0}` requests the lower reference at the current station.

Both boards must negotiate positioning. The ESP requests and checks `HELLO.c = 0x31564f4d` alongside the jog extension. MOVE (0x0C) uses channel 6–9, a = target, b = the same cookie, c = 1 for an empty syringe move only, d = e = 0 except for a taught Y depth or an empty stroke with drain at Rinse. X uses 0–3 in the table order, Y uses 0 for Home and 1 for Down, tray uses 0–12 and syringe uses ADC counts. The MCU reports `0x8e000000 | channel << 20 | result << 16 | target` in d on MOVE, STATUS and STOP. The result codes are defined in [the shared header](../esphome/mastertronic_pi_positions.h). Replies retain the channel bit through braking and settling. A missing marker or stalled drive ends the move and reports the reason. Link loss and leak handling remain active.

The combined [startup drain](recipes.md#salifert-kh-trial) requires bits 11 and 13 together in HELLO reply b. In that session, an empty syringe MOVE at Rinse with Y down can set d and e to the individual B and C runtimes in milliseconds (1–60000). Both pumps start on the same tick and keep their own deadlines during motion, braking and settling. On older boards the ESP sends one PUMPS group with mask 0x0C before the empty stroke.

For the B-only rinse extension the ESP requests `HELLO.e = 0x324E4952`. A capable mainboard replies with that value in c in place of the ordinary positioning cookie. It accepts a B runtime in d with e = 0 during an empty stroke at Rinse. When the mainboard advertises only the earlier extension, B runs separately after the rinse stroke. During hose reversal PUMPS mask 0x33 reverses Sample and A independently.

For filtered recipe strokes the ESP adds bit `0x0400` to HELLO.b and requests positioning, taught depth and B-only rinsing. A reply with `HELLO.c = 0x31525953` confirms all four features. In this session a recipe uses syringe MOVE.b = `0x31525953` for draws and `0x32525953` for dispensing or emptying. The STM32 checks direction against its latest sample. Only an explicit empty stroke can dispense into a vial. An immediate ADC refusal starts no outputs, including any associated drain. A later ADC interruption can indicate partial travel. Manual moves and older boards use the ordinary MOVE cookie.

The ESP additionally requests continuous titration drive with bit `0x0200` in HELLO.b. A reply with `HELLO.c = 0x33525953` confirms all the filtered recipe features and permits `MOVE.b = 0x33525953` for a nonempty push with Y down at Chamber. Without this reply the ESP uses the previous dispense profile. Existing recipe scripts need no edits.

For teaching, `HELLO.d = 0x31504544` requests reply b bit 11. When negotiated, non-HELLO replies use c bits 0–19 for sample pump pulses and bits 20–31 for Y depth (0 at Home, 4095 unknown). Y Down uses d = 1–4094 counted edges and e = confirmed station (1 Vial, 2 Rinse, 3 Chamber). The board validates the station before driving and applies no further trim to a taught value. For the factory route both fields stay zero.

In positioning sessions without the legacy v2.3 elapsed-time extension, reply b bit 5 advertises Down support. Bit 6 holds the lateral interlock, bits 7–8 identify the X station (0 means unknown), bit 9 indicates an indexed tray and bit 10 confirms a completed descent. The five raw inputs are unchanged.

The mainboard reads signed factory corrections from page 63, without writing calibration data. X offsets from home are 1400 + word 0 for Vial, 5 + word 1 for Rinse and −700 + word 1 for Chamber. Word 3 controls the final timed tray alignment. These values follow the station and tray routines in FW01.04.14. Confirm them on the actual machine before relying on them.

### Manual motion at a marker

A jog ends at the first stop. Wait for **Ready** and tap again to move farther. The controller never replays a movement. With both controllers updated, **Last Result** reads `HELLO - OK (positioning + drains + rinse + recipe)` on connection. The STM32 handles each stop locally and keeps motion enabled. In a guided test a marker ends only the current step. Inspect the movement before confirming it. **Abort** cancels the test and disarms the board while keeping the session connected.

- **X sensor changed** or **Y sensor changed** ends the jog when the moving axis enters or leaves its own sensor. This works in both directions, including before direction calibration. Wait for **Ready** and choose the next movement. You do not need to clear a fault or enable motion again.
- **Carousel index** or **Carousel home** means the MCU reported a change on the carousel's own contacts. A brief index pulse can disappear before the next screen update.
- **Syringe empty** uses the saved zero and **Direction 1 → Dispense** on a board advertising v2.2 feedback. The ESP checks position at 10 ms intervals during dispensing and requests a stop within five ADC counts of zero. Pressing Dispense again at or below this threshold leaves the motor off. Save zero at the physical empty mark, then save the known volume at a higher ADC reading. The five-count tolerance applies only to position checks. The card rounds volume for display to at most three decimal places.
- **Syringe at rest** ends a timed jog after 100 ms without significant movement. The board tracks movement in either direction. A rebound at the plunger seal does not trigger a fault. If travel stops before the expected position, inspect the mechanism before the next tap.
- **Syringe stopped** means the motor stopped early after a transient low or high ADC reading. Check the current volume before moving again. Calibration stays intact.
- **Syringe not started** means a rail reading prevented the drive from starting. No motion is queued. A partial ADC filter during recovery can also return **START - Busy**.

After a rail reading survives filtering, **Checking stop** means that the syringe motor is off and the MCU blocks new starts. It waits up to 600 ms for a stable signal within 32–4063. After the first 200 ms of stability, the reading must stay within five counts for another 100 ms. Timed manual jogs do not require net travel in the commanded direction. Explicit position targets still check direction.

MTIO v2.4 uses the same 36-byte frames. The ESP requests `HELLO.b = 0x9400` including the filtered recipe extension, previously `0x9000`. The MCU echoes capability bit `0x1000` in reply `b`. A change on the moving axis's own contact returns reason 2 with the elapsed time and contact mask. Bit `0x4000` of reply `a` marks a stationary syringe check. No automatic CLEAR or ARM is sent with this capability. Older boards retain the acknowledged CLEAR and ARM fallback for matching recoverable stops. **Disable motion** and **Stop** cancel recovery. A pre-existing fault, another axis changing, a leak, an X or Y stall or persistently invalid feedback still requires inspection.

An LCD failure or a rejected start with confirmed idle outputs cancels pending work and retains the command result. An optical read error or a change of sensor invalidates the scan and stops the LED. Failed stop confirmation still interrupts the session.

### Existing installations

The node remains `mastertronic-monitor`. Short display labels are independent of the existing technical object IDs. The four pump factors, stepper frequency, direction settings and references retain their previous storage keys. The old per-channel controls are gone. Review any automations that referenced removed buttons or sliders. Home Assistant can retain user-assigned names and old unavailable entries.

Upgrade an older card by opening its visual editor, choosing the device and saving. The editor stores `device_id`, optional `title`, `initial_tab` (`pumps`, `motion`, `optics`, `setup` or `tests`), and any explicit `node` and `entities` overrides. Older configurations with an explicit `node` and `prefix` remain supported. Device selection takes precedence over prefix lookup. A renamed or ambiguous entity can be reassigned under **Entity mapping**.

### Syringe calibration

1. Empty the syringe, disable motion and press **Save zero**. Only the empty ADC value changes. The measured reference and its volume stay in storage. At or below zero the display reads 0 mL, even before you set a reference.
2. On the first calibration, move to a known mark at least 20 ADC counts above zero. Disable motion, enter the measured volume in mL and press **Save reference**. Repeat this step if the syringe or linkage changes.
3. Above zero, volume is `reference mL × (ADC − zero ADC) / (reference ADC − zero ADC)`. This same line continues beyond the reference. For example, with zero at 140 and 0.11 mL at 711, readings of 139, 140, 711 and 1282 give 0, 0, 0.11 and 0.22 mL respectively. A missing ADC sample stays unknown. Above zero, a missing or unusable reference also leaves the volume unknown.

The read-only native API action `get_syringe_calibration` returns `zero_adc`, `reference_adc` and `microliters`. Saving zero retains the second calibration point.

### Recover a measured syringe reference

If older firmware erased a previously measured mark for the same syringe, the native API action `restore_syringe_reference` accepts the saved `expected_zero` in ADC counts, the recorded `reference_adc` and its `volume_ml`. It only fills a missing second mark when the saved zero matches and the syringe is still at zero with motion disabled. It sends no drive command. If the syringe or linkage changed, measure a fresh mark instead.

### Calibrate one pump

In **Setup**, open **Maintenance** and select **Pump calibration**. The same menu also contains [Syringe calibration](#syringe-calibration) and [Position reference](#teach-a-separate-y-depth-at-each-station).

<img src="images/card-setup-maintenance.jpg" width="360" alt="Setup tab with the Maintenance menu open and Pump calibration selected">

The ESP keeps one completed delivery per pump in memory. In **Pump group**, every forward pump gets its own record as it finishes, even if another pump is still running. This works for mL, timed runs and overlapping starts. The card keeps your selection and the entered volume when another pump finishes. Switching the selection or replacing the selected delivery clears the volume field.

1. Use clean water on a bench, disconnected from the aquarium. Prime the line and start with an empty vessel and measuring cup. Keep the drain hose in the same primed state before and after the transfer.
2. Run **Pump A** forward on its own and let it finish. Run **Pump B** separately to collect the rinse water in the cup. For tank water, use **Sample** and then **Pump C**. **Prime & dose** also works. Only the dose after drainage counts, including all parts of a split dose.
3. Once all outputs stop, open **Setup → Pump calibration**. Select the supply pump, e.g. **Pump A**. Check **Last delivery for selected pump** and enter the actual recovered volume in **Collected · mL**. You can apply the calibration in Ready or Disarmed.
4. Choose **Apply calibration**. Only this pump’s record is consumed. Check the new rate with a second measured delivery. The sample pump uses pulses per mL and pumps A–C use milliseconds per mL. Do not use the transferred volume to calibrate a drain pump that ran dry for part of its run.

For example, at 1050 ms/mL for A and 681 ms/mL for B, a 7 mL group request records **Pump A 7350 ms** and **Pump B 4767 ms**. Each record describes the drive time. The ESP cannot tell how much water reached the measuring cup. If B stops before A finishes, water may remain in the vessel. Transfer all of it before calibrating A. Use separate measurements to calibrate each pump.

Starting a new run replaces only the records for the pumps used. A reverse or manually stopped pump produces no record. Other pumps in the group can still finish normally. Priming, scripted runs and self-tests are excluded. A rejected volume leaves the completed delivery available for correction. Normal disarming keeps completed records. A restart, loss of the controller session or bootloader maintenance clears them. Applied calibration factors persist.

## Mainboard firmware and reset

Use the **Configuration** section on the ESPHome device in Home Assistant, or **Setup → MCU firmware** on the optional card. These controls affect the STM32 only. The ESP32 stays online. See the [power and signal diagram](hardware.md#wiring-at-a-glance) for the five header wires. The original Pi micro-USB plug powers the ESP32. Leave VIN/5V unconnected.

| Former Pi physical header | ESP32 | Signal |
| --- | --- | --- |
| 3 · BCM2 | GPIO26 | BOOT low for application, high for ROM |
| 5 · BCM3 | GPIO27 | RESET, active low, open drain |
| 6 | GND | Common ground |
| 8 · BCM14 | GPIO25 | ESP32 TX to board RX |
| 10 · BCM15 | GPIO35 | ESP32 RX from board TX |

These are the original header positions, not the order of the loose plug seen from the other side. The two control assignments follow the original Pi updater. Verify the cable on your board before use. Power down the unit and disconnect USB before wiring. Leave the Pi disconnected and the flash jumper off. Check 3.3 V levels and make sure no other circuit drives the lines against the ESP32. The five leads connect directly on the reference unit. RESET needs a working board-side pull-up. Verify BOOT defaults low when the ESP32 is unpowered or starting. The ESP32 boot button has no role here.

The original Pi software sequence selects BOOT for 500 ms, pulses RESET low for 500 ms and releases RESET. The controller waits another two seconds before sending any bytes. It uses 115200 8E1 for the ROM and 115200 8N1 for the application. See [STM32F030R8 electrical characteristics](https://www.st.com/resource/en/datasheet/stm32f030r8.pdf), [AN2606 §15](https://www.st.com/resource/en/application_note/an2606-stm32-microcontroller-system-memory-boot-mode-stmicroelectronics.pdf#page=100), [AN3155](https://www.st.com/resource/en/application_note/an3155-how-to-use-usart-protocol-in-bootloader-on-stm32-mcus-stmicroelectronics.pdf) and the [ESP32 pin table](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/peripherals/gpio.html).

### First check before closing the case

Keep loads isolated and the mechanism clear. Resetting the mainboard can start its own initialization. Verify these steps on the real hardware before mounting it.

1. With **Enable Motion** off and the outputs idle, press **Reset MCU** with **Bootloader Enabled** off. Check that the normal mainboard link returns disarmed.
2. Turn **Bootloader Enabled** on. Normal traffic pauses. Wait for **Bootloader ready**. The switch reflects the selected mode. A successful ROM handshake and memory check confirm the mode. **Mainboard** tracks the application link and will show disconnected in ROM.
3. Run the read-only check below. With BOOT on, **Reset MCU** deliberately repeats the ROM startup if needed.
4. Turn **Bootloader Enabled** off. The controller automatically selects normal boot and resets the MCU. Wait for **Disarmed** and check **Mainboard** again. Verify a complete cold start with both supplies before closing the case.

### Local Python tool

Run from the project root using the ESPHome Python environment with `aioesphomeapi` and PyYAML. The tool reads the local API key from `esphome/secrets.yaml`. The ESP node stays `mastertronic-monitor`. Substitute your IP address if local hostnames do not resolve.

```sh
python3 tools/mastertronic_pi_flash.py --device mastertronic-monitor.local --check
```

For an actual update, explicitly supply the new raw STM32F030R8 application binary linked at 0x08000000. Check the target file and confirm the exact prompt. An ESP32 OTA image or a full 64 KiB backup is not an application file.

```sh
python3 tools/mastertronic_pi_flash.py --device mastertronic-monitor.local --write build/mt-io.bin
```

The Python tool checks a matching [two-pass backup](backup.md) under `firmware/backups/` and recognizes earlier images under `build/versions/`. Use `--backup DIR` to point to a different backup folder containing `manifest.json`, `main-flash.bin` and `page63.bin`. Use `--current FILE` for the exact installed application if the local build history is missing. Keep these files private and retain each installed binary for future identification. The ROM product ID alone cannot distinguish every model in this family.

The ESP32 stages the entire application in RAM. It checks the vector table, SHA-256 of the padded image, option bytes and existing flash before erasing. Only pages 0–27 are eligible. It verifies the other bytes before writing the first 256 bytes, then checks the entire 64 KiB and option bytes again. No application image is built into the ESP32 firmware.

**Do not disconnect either supply, reset either board or initiate an ESPHome OTA update during programming.** Reset and mode changes are blocked while writing. Wait for **Firmware verified**, then turn **Bootloader Enabled** off. The ESP32 does not automatically start the new application.

### Interrupted sessions

- If contact is lost, check `python3 tools/mastertronic_pi_flash.py --device mastertronic-monitor.local --status` first. Once committed, the transfer proceeds locally even if the Python client disconnects. An abandoned RAM upload expires after 60 seconds.
- If the ESP32 restarts in maintenance mode it stays quiet until a manual **Reset MCU**. A Wi-Fi reconnect never pulses RESET.
- A failed write leaves a persistent recovery lock. If the ESP32 reports `reset_required` and no write is active, use **Reset MCU** with the bootloader enabled and wait for a fresh scan. If the complete image and preserved area match, the scan releases the lock and reports **Firmware verified** without writing again. Otherwise use the exact same application file for recovery. Never override the lock.
- If you see `check_wiring`, `timeout` or `wrong_id`, stop and verify the pinout, logic levels, jumper and mainboard model. No unprotect command is implemented.

## Optical recovery

The ESP schedules the LED and exposure. The STM32 handles each `LIGHT_READ` for recipes, RGB scans and individual measurements. For the [TSL2591](https://look.ams-osram.com/m/c901de8e97608f8/original/TSL2591-DS000338.pdf#page=14) (ID 0x50 at 0x29), a zero count with the LED active triggers one local recovery. Zero in darkness is expected. Other sensor models retain their original timing.

The board samples ENABLE, CONTROL and STATUS before reinitializing I²C. It confirms the ID, disables the sensor, restores the configured gain and 100 ms integration, then enables it. It checks AVALID after 120 ms and waits up to 200 ms in total for a fresh conversion. It reads the count once more. Persistent zero or failed recovery returns zero under the original ID. A failed initial I²C transfer remains an I/O error. The main loop continues servicing deadlines, the UART, leak detection and KILL. The host still has a 300 ms reply timeout.

Setting request field `a` to `MT_LIGHT_DIAG_COOKIE` enables a reason code in bits 10–13 of reply field `a`. Legacy clients receive zero in those bits. The last retry appears under **Optics** and in the ESPHome command log. **Power-on defaults** means both settings were zero. Possible causes include a sensor reset or a supply interruption. **Sensor disabled** means the oscillator or converter was off. **Valid zero** means the sensor reported a completed conversion with expected settings. None of these readings alone establishes the physical cause.

## Communication and testing

While idle, STATUS runs every 100 ms. At idle only, a delayed loop can process a buffered STATUS reply before declaring a timeout if the request is under 400 ms old and the prior response under 500 ms old. A missing reply still times out at 300 ms. Wi-Fi loss or a UART timeout cancels work and requests KILL. The board independently stops armed outputs after 800 ms without a valid follow-up. A Home Assistant client disconnect alone does not interrupt a local sequence. Recovery starts disarmed.

The original `drive`, `drive_pumps`, `stop_channel` and `run_program` actions remain available. The card submits typed requests over the [ESPHome native API](https://esphome.io/components/api/#user-defined-actions). For example, the following timed group requires an armed board.

```yaml
action: esphome.mastertronic_monitor_pump_group
data:
  unit: ms
  sample: 800
  a: 350
  b: 600
  c: 900
  reverse_sample: false
  reverse_a: false
  pulses: 0
```

See [Build and test](build.md) for the UART, simulated controller and dashboard test commands.
