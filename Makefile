# All targets build or simulate locally. None contact the controller.
PYTHON ?= python3
CC := clang
CXX := clang++
OUT := build/mastertronic-pi
ARDUINOJSON ?= esphome/.esphome/build/mastertronic-monitor/.piolibdeps/mastertronic-monitor/ArduinoJson/src
WARN := -Wall -Wextra -Werror
CXXFLAGS := -std=c++17 $(WARN) -I$(OUT) -isystem "$(ARDUINOJSON)"
CRYPTO = $(shell pkg-config --cflags --libs libcrypto)

.PHONY: test esp32 stm32 test-arm test-card
test:
	@test -f "$(ARDUINOJSON)/ArduinoJson.h" || { echo "Run make esp32 first or set ARDUINOJSON to the ArduinoJson src directory."; exit 1; }
	@pkg-config --exists libcrypto || { echo "Install pkg-config and the OpenSSL development files."; exit 1; }
	$(PYTHON) tools/bundle_pi_recipes.py
	$(CC) -std=gnu11 $(WARN) -Iesphome -c stm32/io.c -o $(OUT)/io.o
	$(CXX) $(CXXFLAGS) tests/mastertronic_pi.cpp $(OUT)/io.o -o $(OUT)/test-controller
	$(OUT)/test-controller
	$(CXX) $(CXXFLAGS) tests/mastertronic_pi_uart.cpp -o $(OUT)/test-uart
	$(OUT)/test-uart
	$(CXX) $(CXXFLAGS) tests/mastertronic_pi_recipes.cpp -o $(OUT)/test-recipes
	$(OUT)/test-recipes
	$(CXX) $(CXXFLAGS) tests/mastertronic_pi_library.cpp -o $(OUT)/test-library
	$(OUT)/test-library
	$(CXX) $(CXXFLAGS) tests/mastertronic_pi_flash.cpp -o $(OUT)/test-flash $(CRYPTO)
	$(OUT)/test-flash
	$(PYTHON) -I tests/mastertronic_pi_flash.py
	$(CXX) $(CXXFLAGS) tests/backup.cpp -o build/backup-test
	$(PYTHON) -I tests/backup_host.py

esp32:
	esphome compile esphome/mastertronic-pi.yaml
	esphome compile esphome/mastertronic-backup.yaml

stm32:
	$(PYTHON) tools/build_mastertronic_pi_mcu.py

test-arm: stm32
	$(PYTHON) tests/io_arm.py

test-card:
	node tests/mastertronic_pi_card.cjs
