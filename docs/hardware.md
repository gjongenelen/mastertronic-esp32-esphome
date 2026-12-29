# Hardware installation

This guide covers the Raspberry Pi version of the Mastertronic with an **STM32F030R8** mainboard. The ESP32 takes the place of the Pi. The original mainboard still controls the motors, pumps, sensors and display. The permanent installation uses **five wires** from the original Pi header and a separate **micro-USB power cable**.

**Power the ESP32 with the same micro-USB plug that powered the Raspberry Pi.** Leave the ESP32 VIN/5V and 3V3 pins unconnected. Pi header pins 1, 2 and 4 are unused throughout the conversion.

**Converting a stock unit?** Start with [preparation](#1-prepare-the-unit). Back up the STM32 before changing its application. **Already running this project's STM32 firmware?** Keep the original backup and use the [permanent wiring](#3-install-the-permanent-controller) with the matching ESP32 build.

| Stage | ESP32 configuration | Former Pi contacts | Mainboard flash jumper |
| --- | --- | --- | --- |
| First backup | [mastertronic-backup.yaml](../esphome/mastertronic-backup.yaml) | 6, 8, 10 | Fitted for the cold start on the reference unit |
| Permanent installation | [mastertronic-pi.yaml](../esphome/mastertronic-pi.yaml) | 3, 5, 6, 8, 10 | Removed, including during remote updates |

## Wiring at a glance

![Permanent wiring with five leads from the original Pi header and the original micro-USB power plug.](images/wiring.png)

[Full-size diagram (PNG)](images/wiring.png) · [Vector diagram (SVG)](images/wiring.svg)

**Use physical Raspberry Pi header numbers** when identifying the cable. The diagram looks down onto the pins, with pin 1 at the top left. The loose connector can look mirrored. Mark pin 1 before unplugging it. On the ESP32, use the GPIO labels. The right side of the diagram lists connections by function. It does not show the physical order of pins on the ESP32 board.

| Pi pin | Original Pi function | ESP32 connection | Purpose |
| --- | --- | --- | --- |
| **3** | BCM2 | **GPIO26** | Mainboard BOOT selection, low for the application and high for the ROM loader |
| **5** | BCM3 | **GPIO27** | Mainboard RESET, active low, open drain |
| **6** | GND | **GND** | Common signal ground, also required with micro-USB power |
| **8** | BCM14 · Pi TX | **GPIO25** · TX | ESP32 sends to mainboard RX (STM32 PA10) |
| **10** | BCM15 · Pi RX | **GPIO35** · RX | Mainboard TX (STM32 PA9) sends to the ESP32 |

**Connect ESP32 TX to the old Pi TX contact.** The ESP32 replaces the Pi at the same end of the cable. The harness already routes pin 8 to the receiving end on the mainboard. Swapping pins 8 and 10 again would connect two transmitters.

The [Raspberry Pi header reference](https://www.raspberrypi.com/documentation/computers/raspberry-pi.html#gpio) shows the original pin numbering. Insulate unused contacts and keep the power plug separate from the signal harness.

GPIO35 is input-only on this ESP32. The UART pins are set in the [reader](../esphome/mastertronic-backup.yaml) and [controller](../esphome/mastertronic-pi.yaml) configurations. The [boot controller](../esphome/mastertronic_pi_boot.h) sets the other two GPIOs. See the [ESP32 GPIO reference](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/peripherals/gpio.html).

## 1. Prepare the unit

### Parts and tools

- A classic ESP32 development board with GPIOs 25, 26, 27 and 35 exposed. **We recommend a micro-USB model** so you can reuse the original Raspberry Pi power cable without an adapter. The firmware targets `esp32dev`. Check the [DevKitC pin table](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32/esp32-devkitc/user_guide.html#header-blocks) against your own board.
- A USB **data** cable for programming, the original Pi micro-USB power lead, the original Pi signal harness, insulated adapter leads, a matching jumper for the identified flash header and a multimeter.
- Insulating standoffs or a non-conductive mount, heat shrink, strain relief and labels.

### Before disconnecting the Pi

1. Follow [Build and test](build.md) with your own Wi-Fi credentials, OTA password and API key in the local `esphome/secrets.yaml`. Build both ESP32 configurations and the STM32 application. Run the commands below from the repository root in the same Python environment.
2. Disable schedules, disconnect the aquarium and remove reagents. Unplug the Mastertronic supply and USB. Keep the unit dry and accessible. See [Focustronic's disassembly guide](https://focustronic.ladesk.com/853695-Mastertronic-Quick-Guide-to-Disassembly) for case access.
3. Photograph the connectors, ribbon orientation and flash jumper. Read the actual chip marking. Stop if the mainboard differs or the marking is unclear. The ROM family ID alone cannot confirm the part. See the [STM32F030R8 datasheet](https://www.st.com/resource/en/datasheet/stm32f030r8.pdf).
4. Label and isolate the pump, mixer and motor connections for the first power-up. The factory software can move the mechanism at startup. Keep the needle clear. Disconnect the Pi completely and store it with its SD card.
5. With all power removed, use continuity mode to identify the signal harness contacts. Check for shorts. Keep the original micro-USB power lead for the ESP32.

> **Changing cables** — With the Mastertronic powered off, disconnect its signal harness and micro-USB power lead before connecting the ESP32 to a computer. After programming, unplug the computer cable and reconnect the original micro-USB plug with the unit still off. Keep VIN/5V and 3V3 unused. The GPIO signals use 3.3 V logic. See [Espressif’s power options](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32/esp32-devkitc/user_guide.html#power-supply-options).

## 2. Back up the original mainboard

The reference unit entered the STM32 ROM loader with the **mainboard flash jumper fitted and a power cycle**. Jumper locations and shipping positions vary. Identify the correct jumper on your revision using the [manufacturer's jumper guide](https://focustronic.ladesk.com/869267-Mastertronic-Quick-Guide-Auto-Firmware-update-Procedure). Leave unidentified headers alone.

1. With the ESP32 isolated from the harness, connect it to the computer by USB. Upload the temporary reader. Select the local serial port if prompted.

   ```sh
   esphome upload esphome/mastertronic-backup.yaml
   ```

2. Unplug the computer cable. With the mainboard unpowered, connect **only GND, TX and RX** from pins 6, 8 and 10. Leave GPIO26 and GPIO27 disconnected. Fit the mainboard flash jumper and plug the original Pi micro-USB power lead into the ESP32.
3. Power up the unit with the jumper fitted. The temporary firmware leaves BOOT and RESET alone. The ESP32's own BOOT button selects the ESP32 boot mode. It cannot select the mainboard bootloader.
4. Run the reader. If local hostnames do not resolve, substitute the temporary ESP32 node's IP address. Confirm with `READ` when prompted.

   ```sh
   python3 tools/backup_mcu.py --device mastertronic-backup.local
   ```

5. Check for two matching 64 KiB reads and confirmed RDP level 0. Keep the complete folder under `firmware/backups/` and copy it to a second private location. Check that it contains `main-flash.bin`, `page63.bin` and `manifest.json`. See [backup requirements](backup.md). Keep your Pi and SD card, too. Reconnecting the Pi after the conversion would also require restoring a compatible mainboard application.
6. Power down. **Remove and store the flash jumper before connecting GPIO26 and GPIO27.** The controller will take over boot selection and reset.

If the reader reports a refused read, a mismatch or missing option bytes, stop before programming. Do not erase the device or change its protection settings. The Pi SD card cannot restore the board's calibration page.

## 3. Install the permanent controller

1. With the unit off, disconnect the signal harness and original micro-USB power lead from the ESP32. Connect the computer’s USB data cable and upload the regular controller.

   ```sh
   esphome upload esphome/mastertronic-pi.yaml
   ```

2. Unplug the computer cable. With the mainboard off and the flash jumper removed, reconnect the three wires from the backup stage. Add **GPIO26 → Pi pin 3** and **GPIO27 → Pi pin 5**. Plug the original Pi micro-USB power lead into the ESP32. Keep the Pi disconnected.
3. Verify the mainboard has a defined low level on BOOT during ESP32 startup and a pull-up on RESET when released. Removing the Pi also removes its pull-ups on BCM2 and BCM3. GPIO27 only pulls RESET low. Never tie RESET directly to 3.3 V or 5 V. If the lines float or another circuit drives them, verify the board circuitry before proceeding.
4. Secure the ESP32 on an insulated mount. Leave the antenna clear of metal and separate the leads from moving parts, pump tubing and the mixer wiring. Check the full carriage path and leave the cover open for the checks below.
5. With loads still isolated, power the unit from its normal supply. Add the `mastertronic-monitor` node to Home Assistant using the ESPHome integration and the API key from your local secrets file. Leave **Enable Motion** off. A stock STM32 cannot establish the new application link yet.

## 4. Check the connection and install the STM32 application

The firmware change in this section replaces the STM32 application. The earlier ESP32 uploads alone leave the original application in place.

1. In Home Assistant open the ESPHome device's **Configuration** section. Turn **Bootloader Enabled** on and wait for **Bootloader ready**. **Mainboard** shows disconnected while the STM32 is in ROM mode. The ESP32 stays online.
2. Check the board and backup without writing.

   ```sh
   python3 tools/mastertronic_pi_flash.py --device mastertronic-monitor.local --check
   ```

   On the first conversion, expect `Matching backup and preserved area. Current image: original backup`. If it reports an unrecognized image or a mismatch, resolve that before writing. A successful ROM handshake alone does not establish that the backup belongs to this unit.

3. When ready to replace the application, verify the target file and use the exact confirmation phrase printed by the tool. Keep power stable. Do not reset either board, change the boot switch or start an OTA update during programming.

   ```sh
   python3 tools/mastertronic_pi_flash.py --device mastertronic-monitor.local --write build/mt-io.bin
   ```

4. Wait for **Firmware verified** or confirmation that the requested application is already present. Turn **Bootloader Enabled** off. The ESP32 selects normal boot and pulses RESET. Expect **Mainboard** connected, **Status** disarmed and **Active Outputs** off. If programming is interrupted, keep the unit powered and follow [interrupted sessions](mastertronic-pi.md#interrupted-sessions).

For future updates leave the jumper off. The [boot controller](../esphome/mastertronic_pi_boot.h) sets BOOT for 500 ms, pulls RESET low for 500 ms, releases it and waits another 2 seconds. It uses 115200 baud with 8E1 for the ROM and 8N1 for the application. **Reset MCU** repeats a reset in the selected mode. [ST AN2606 §15](https://www.st.com/resource/en/application_note/an2606-stm32-microcontroller-system-memory-boot-mode-stmicroelectronics.pdf#page=100) describes boot selection and USART1. [ST AN3155](https://www.st.com/resource/en/application_note/an3155-how-to-use-usart-protocol-in-bootloader-on-stm32-mcus-stmicroelectronics.pdf#page=5) describes the serial handshake.

## 5. Before closing the case

- [ ] With loads isolated, confirm a cold start returns to **Disarmed**. Test **Reset MCU** with **Bootloader Enabled** off. Confirm the application link returns.
- [ ] Check that no bare conductors can touch the frame, the five leads are secure, the original micro-USB plug is seated, VIN is unused and the jumper is stored separately.
- [ ] Power down before reconnecting each load. Confirm the leak sensor and actuator behavior under supervision. Keep a direct power cutoff within reach.
- [ ] With clean water and separate waste containers, verify [station depths](mastertronic-pi.md#teach-a-separate-y-depth-at-each-station), [syringe calibration](mastertronic-pi.md#syringe-calibration), [pump delivery](mastertronic-pi.md#calibrate-one-pump) and [line timing](recipes.md#set-up-the-lines). Watch both chambers during priming.
- [ ] Close the case without pinching cables. Check a supervised run and compare the result with a reference before enabling any [schedule](recipes.md#schedule-stirring-and-tests).

## Troubleshooting

| Symptom | First check |
| --- | --- |
| ESP32 stays offline | Verify the supply and polarity, Wi-Fi credentials and which ESP32 configuration is loaded. Each configuration has its own hostname. |
| Backup times out | Confirm the identified flash jumper was fitted before power-up. Trace pins 6, 8 and 10 again. LCD blocks alone cannot confirm ROM mode. |
| Bootloader reports `check_wiring` | With power off, verify the jumper is removed and check the pin 3 and 5 mapping. Verify RESET can return high when released. |
| ESP32 is online but the board stays disconnected | Check whether the board is in ROM mode, still running the factory application or has TX and RX swapped. |
| ESP32 works on a computer but resets in the unit | With power off, check that the original Pi micro-USB plug is fully seated and the cable is undamaged. Check the common ground on pin 6. |
