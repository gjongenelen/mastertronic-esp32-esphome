# Build and test

Run commands in the repository root. The Make targets compile or simulate code locally. None uploads firmware or sends commands to a device. For the physical conversion, see [Hardware installation](hardware.md).

## ESP32

The tested configuration uses ESPHome 2025.12.5, ESP-IDF and the `esp32dev` board. Start with a Python 3.13 environment and GNU Make. The first compilation downloads the ESPHome platform and libraries.

```sh
python3.13 -m venv .venv
. .venv/bin/activate
python -m pip install esphome==2025.12.5
cp -n esphome/secrets.yaml.example esphome/secrets.yaml
```

Edit the local copy. For a compile-only check, use dummy Wi-Fi values. Generate a separate OTA password with `openssl rand -hex 24` and an API encryption key with `openssl rand -base64 32`. Put the outputs in the matching fields. Keep this file and the firmware images private.

```sh
esphome config esphome/mastertronic-pi.yaml
esphome config esphome/mastertronic-backup.yaml
make esp32
```

The main configuration is [mastertronic-pi.yaml](../esphome/mastertronic-pi.yaml). The second configuration builds a separate [read-only backup client](backup.md). Keep the default `esphome/.esphome/build/` path. The [PlatformIO hook](../tools/bundle_pi_recipes.py) uses the directory layout to find the recipes and generate the built-in library before compilation.

## STM32

Install Clang with ARM support, LLD and curl. When `ld.lld` is unavailable the builder looks for the linker included with Rust. Run the following to compile the application.

```sh
make stm32
```

The [builder](../tools/build_mastertronic_pi_mcu.py) downloads the six required CMSIS headers into `build/cmsis/` and checks their pinned SHA-256 digests. It verifies the load region and reset vector, writes `build/mt-io.bin` and retains a copy under `build/versions/`. The application targets the first 28 KiB of an STM32F030R8. Building requires no original firmware files.

## Local simulations

| Command | Coverage |
| --- | --- |
| `make test` | ESP32 controller with the STM32 command engine, UART framing, all five recipes, recipe uploads, backup and simulated firmware transfer |
| `make test-arm` | Compiled STM32 application running with simulated peripherals in Unicorn |
| `make test-card` | Dashboard with synthetic Home Assistant states, including mobile layout, action routing and the recipe editor |

### Controller and recipe tests

Use Clang, a C++17 standard library, Python, pkg-config and OpenSSL development files. The tests use ArduinoJson 7.4.2 from the ESPHome build. Alternatively, point `ARDUINOJSON` at an existing installation's `src` directory to run the suite without ESPHome or credentials.

```sh
make test
# Alternatively, with a separate copy of ArduinoJson
make test ARDUINOJSON=/path/to/ArduinoJson/src
```

### ARM emulator

```sh
python -m pip install unicorn==2.1.4
make test-arm PYTHON=python
```

### Home Assistant card

Use Node.js, Playwright Core and a local Chromium executable. The test runs headlessly, blocks network requests from the page and saves screenshots under `build/mastertronic-pi/`.

```sh
npm install --prefix build/browser --no-save --no-package-lock playwright-core@1.66.1
NODE_PATH="$PWD/build/browser/node_modules" CHROMIUM_PATH=/path/to/chromium make test-card
```

The simulations check software behavior with synthetic feedback. Verify actual flow, needle clearance and optical response separately on the machine.
