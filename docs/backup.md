# STM32 backup and update tools

These notes describe the data used by the tools. For wiring, jumper position and the initial read, follow [Back up the original mainboard](hardware.md#2-back-up-the-original-mainboard). Keep the original hardware intact until you have identified the board and planned a recovery path.

## Read-only backup

[mastertronic-backup.yaml](../esphome/mastertronic-backup.yaml) builds a temporary ESP32 reader. [The UART client](../esphome/mastertronic_backup.h) supports synchronization, Get ID and Read Memory. It cannot erase or program flash. The [Python client](../tools/backup_mcu.py) uses the encrypted ESPHome API and reads the key from the local `esphome/secrets.yaml`. The client expects the temporary node name `mastertronic-backup`.

The reader checks the STM32 family ID. Several chips share ID `0x0440`, so confirm the STM32F030R8 marking separately. Two complete reads of main flash must agree. The tool then tries to verify the option bytes in two further reads. If access is refused, stop. The project does not attempt to remove readout protection.

Each successful two-pass read creates a private directory under `firmware/backups/`.

| File | Contents |
| --- | --- |
| `main-flash.bin` | All 65,536 bytes of the board's main flash |
| `page63.bin` | The last 1,024 bytes, including board-specific calibration data |
| `manifest.json` | Digests, chip family, vector checks and the outcome of the option-byte reads |

Keep an additional private copy outside the checkout. The backup covers the STM32 main flash only. A matching pair of reads establishes consistency. A complete restore has not been tested.

## Application updates

The [updater](../tools/mastertronic_pi_flash.py) uses the regular `mastertronic-monitor` node and the [ESP32 flash service](../esphome/mastertronic_pi_flash.h). The updater requires a matching two-pass backup, including the expected option bytes and preserved flash area. A backup with unavailable option bytes can be useful for inspection but cannot satisfy this check.

The update accepts a raw application image up to 28 KiB. It leaves the remaining pages in place. A full board backup is unsuitable as an application update. For an already converted controller, see the [maintenance reference](mastertronic-pi.md#mainboard-firmware-and-reset).

## Offline checks

[The native tests](build.md#controller-and-recipe-tests) exercise the reader and updater against synthetic data. They require no device credentials or manufacturer files.
