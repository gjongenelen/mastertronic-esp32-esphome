# Quick start

For a Raspberry Pi Mastertronic with a stock **STM32F030R8** mainboard. Flash the ESP32 twice, first as a backup reader, then as the controller.

- [Install the build tools and configure secrets](build.md). Run `make esp32 stm32 test` from the repository root.
- [Power down and prepare the unit](hardware.md#1-prepare-the-unit). Disconnect the aquarium and Pi, remove reagents and isolate the motors, mixer and pumps.

## 1. Back up the original STM32

Connect the ESP32 to your computer by USB with the harness disconnected.

```sh
esphome upload esphome/mastertronic-backup.yaml
```

Unplug USB. With power off, connect only [physical Pi pins](hardware.md#wiring-at-a-glance) **6 → GND, 8 → GPIO25, 10 → GPIO35**. Fit the [mainboard flash jumper](hardware.md#2-back-up-the-original-mainboard), connect the Pi’s micro-USB power lead to the ESP32 and power up.

```sh
python3 tools/backup_mcu.py --device mastertronic-backup.local
```

Type `READ`. **Proceed only after two matching 64 KiB reads and confirmed RDP level 0.** Keep the folder in `firmware/backups/` and a second private copy elsewhere.

## 2. Flash the ESP32 controller

Power down, **remove the jumper** and unplug the harness and power lead. Connect the ESP32 to your computer by USB.

```sh
esphome upload esphome/mastertronic-pi.yaml
```

## 3. Connect the ESP32 and Home Assistant

Unplug USB. With power off, reconnect the three wires and add **Pi 3 → GPIO26 (BOOT)** and **Pi 5 → GPIO27 (RESET)**. [Check the wiring](hardware.md#3-install-the-permanent-controller). Leave the jumper off. Reconnect the original micro-USB lead and power up.

Add `mastertronic-monitor` to Home Assistant via ESPHome with your API key. Leave **Enable Motion** off.

## 4. Flash the STM32 mainboard

Turn **Bootloader Enabled** on in Home Assistant. Wait for **Bootloader ready**.

```sh
python3 tools/mastertronic_pi_flash.py --device mastertronic-monitor.local --check
```

Continue only if the check reports `Current image: original backup`.

```sh
python3 tools/mastertronic_pi_flash.py --device mastertronic-monitor.local --write build/mt-io.bin
```

Confirm the write and keep power connected. After [verification](hardware.md#4-check-the-connection-and-install-the-stm32-application), turn **Bootloader Enabled** off. Expect **Mainboard connected**, **Disarmed** and **Active Outputs off**.

## 5. Calibrate and run a test

- [Check startup](hardware.md#5-before-closing-the-case). Power down before reconnecting each load. Install the [Home Assistant card](mastertronic-pi.md#optional-home-assistant-card).
- With clean water, set [Y depths](mastertronic-pi.md#teach-a-separate-y-depth-at-each-station), [syringe calibration](mastertronic-pi.md#syringe-calibration), [line timing](recipes.md#set-up-the-lines) and [pump rates](mastertronic-pi.md#calibrate-one-pump).
- [Map the vials](recipes.md#map-the-carousel). Run **Tests → Check only**, then [supervise the first test](recipes.md#run-a-supervised-test). Compare the result with a reference before scheduling tests.
