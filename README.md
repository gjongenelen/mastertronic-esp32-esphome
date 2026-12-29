# Mastertronic on ESP32 & ESPHome

Run a Focustronic Mastertronic locally with an ESP32 and Home Assistant. The ESP32 replaces the Raspberry Pi and its SD card. The original mainboard, pumps, syringe, carousel, optics and display stay in the machine.

**[PolyForm Noncommercial 1.0.0](LICENSE)** · Free for noncommercial use

| ✅ Permissions | ❌ Limitations | ⚠️ Conditions when sharing |
| --- | --- | --- |
| Hobby and other noncommercial use | Commercial use¹ | Include the license or its URL |
| Modification | No warranty | Pass on all [required notices](#license) |
| Distribution | Limited liability | |

¹ Commercial use outside PolyForm’s permitted purposes requires a [separate paid license](#license) in advance.

**[Quick start in five steps](docs/quick-start.md)** · [Wiring diagram](docs/images/wiring.png) · [Full installation guide](docs/hardware.md)

**Project status · Experimental source release.** This project uses custom firmware on **both** the ESP32 and the STM32F030R8 mainboard. The stock mainboard firmware speaks a different protocol.

> **Start with the simulator.** The controller can move a needle and pump reagents. Keep an independent backup of the original board, including its calibration data. Verify hardware compatibility, travel, drainage and metering on the bench before connecting an aquarium. Check results against a reference before using them to make dosing decisions.

## Hardware requirements

- A Raspberry Pi version of the Mastertronic with an STM32F030R8 mainboard.
- A classic ESP32 development board with GPIOs 25, 26, 27 and 35 exposed. **A model with micro-USB is the easiest choice** because the original Raspberry Pi power cable plugs straight in without an adapter.

See the [full parts and tools list](docs/hardware.md#parts-and-tools).

## How it works

| Component | Responsibility |
| --- | --- |
| [Home Assistant](home-assistant/) | Select a device, run and monitor tests, configure vials, calibrate the machine and graph measurements. An optional [automation](home-assistant/mastertronic-pi-schedule.yaml) schedules tests and vial stirring. |
| [ESP32 with ESPHome](esphome/mastertronic-pi.yaml) | Store and execute recipes, manage supply lines and cleanup, estimate reagent stock and calculate results. |
| [STM32 mainboard](stm32/) | Drive the motors, count pulses, track positions and read the optical sensor. The boards communicate over a 115200 baud UART link. |

Once a test starts, you can close the dashboard. The ESP32 runs the sequence locally. Losing Wi-Fi cancels the run. The STM32 also stops armed outputs if the ESP32 stops communicating.

## Water tests

| Measurement | Recipe | Graph unit |
| --- | --- | --- |
| Alkalinity | [Salifert KH](recipes/salifert-kh.mt) | dKH |
| Calcium | [API Ca](recipes/api-ca.mt) | mg/L |
| Magnesium | [Red Sea Mg](recipes/red-sea-mg.mt) | mg/L |
| Nitrate | [API NO₃ Marine](recipes/api-no3-marine.mt) | mg/L |
| Phosphate | [Red Sea PO₄ Pro](recipes/red-sea-po4.mt) | mg/L |

Each test is a text file. For example, the [KH recipe](recipes/salifert-kh.mt) uses these steps to prepare the chamber and take the first optical reading.

```text
call prepare
call rinse_needle
x chamber
pump sample 7.8
read blank red 15000
```

The [shared blocks](recipes/common.mt) keep needle rinsing consistent across tests. The ESP32 primes the supply lines before the recipe and reverses the pumps at the end. You can upload an edited recipe from the dashboard without reflashing either board. Restoring a built-in recipe removes the local override.

## Explore the source

- [Hardware installation](docs/hardware.md) — [wiring diagram](docs/images/wiring.png), power, jumper settings and first start.
- [Build and test](docs/build.md) — compile both targets and run simulations without connecting any hardware.
- [Controller reference](docs/mastertronic-pi.md) — dashboard, calibration, position control and mainboard maintenance.
- [Recipe reference](docs/recipes.md) — commands, timings, inventory, scheduling and measurement calculations.
- [Backup format and tools](docs/backup.md) — how the read-only backup and application updater work together.

The repository contains source code and examples. Keep your Wi-Fi credentials, API keys, compiled images and device backups private. The original Raspberry Pi image and manufacturer firmware are excluded.

## License

The [PolyForm Noncommercial License 1.0.0](LICENSE) covers this project. You can build and modify it for your own hobby aquarium and share it with other hobbyists. PolyForm also permits use by the organizations it lists, including educational institutions, charities and government institutions, regardless of funding.

**Commercial licensing.** For commercial activities outside those permissions, such as selling preconfigured devices, offering paid conversions or running a water testing business, [request a paid license](https://github.com/gjongenelen/mastertronic-esp32-esphome/issues/new?title=Commercial%20license%20request) from [@gjongenelen](https://github.com/gjongenelen) before you start.

When sharing any part of the project, include the [license text](LICENSE) or its [official URL](https://polyformproject.org/licenses/noncommercial/1.0.0) and pass on the following notice.

Required Notice: Copyright (c) 2026 gjongenelen

Third-party components retain their own licenses. This independent project is unaffiliated with Focustronic or the test kit manufacturers.
