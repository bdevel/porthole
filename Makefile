# Build and flash SenseCAP Watcher examples from the repo root.
#
#   make                      list targets
#   make flash monitor        flash the default example and watch its logs
#   make build EXAMPLE=knob_rgb
#
# See SETUP.md for first time setup (ESP-IDF and the USB serial driver).

EXAMPLE ?= speech_recognize
BAUD    ?= 460800
IDF_PATH ?= $(HOME)/esp/esp-idf

# The Watcher's USB chip exposes two ports. The one ending in 3 is the ESP32-S3
# and sorts last. The one ending in 1 is the Himax AI chip.
PORT ?= $(lastword $(sort $(wildcard /dev/cu.wchusbserial*)))

# Use the Python environment ESP-IDF was installed with, even when Homebrew has
# since moved python3 to a newer version that export.sh would look for.
IDF_PYTHON_ENV_PATH ?= $(lastword $(sort $(wildcard $(HOME)/.espressif/python_env/idf5.2_py*_env)))

EXAMPLE_DIR := examples/$(EXAMPLE)
BACKUP_DIR  := backups

IDF = cd $(EXAMPLE_DIR) && \
	export IDF_PYTHON_ENV_PATH="$(IDF_PYTHON_ENV_PATH)" && \
	export PATH="$(IDF_PYTHON_ENV_PATH)/bin:$$PATH" && \
	. "$(IDF_PATH)/export.sh" >/dev/null && \
	idf.py
ESPTOOL = "$(IDF_PYTHON_ENV_PATH)/bin/esptool.py" --chip esp32s3

.DEFAULT_GOAL := help
.PHONY: _env help doctor ports build flash monitor menuconfig clean fullclean backup-nvs wifi gemini timezone \
	_need-env _need-example _need-port

help:
	@echo "Targets:"
	@echo "  doctor       check ESP-IDF, Python env, USB driver and serial port"
	@echo "  ports        list serial ports"
	@echo "  build        build the example"
	@echo "  flash        build and flash the example"
	@echo "  monitor      open the serial monitor (Ctrl+] to exit)"
	@echo "  menuconfig   edit the example's sdkconfig"
	@echo "  clean        remove build output (fullclean removes the build folder)"
	@echo "  backup-nvs   save the factory NVS partition to $(BACKUP_DIR)/"
	@echo "  wifi         set the Wi-Fi network and API token (kept out of git)"
	@echo "  gemini       set a Gemini API key, to talk without the Mac (kept out of git)"
	@echo "  timezone     give the Watcher this computer's time zone"
	@echo ""
	@echo "Settings (override with VAR=value):"
	@echo "  EXAMPLE=$(EXAMPLE)"
	@echo "  PORT=$(or $(PORT),<not found>)"
	@echo "  BAUD=$(BAUD)"
	@echo "  IDF_PATH=$(IDF_PATH)"
	@echo "  IDF_PYTHON_ENV_PATH=$(or $(IDF_PYTHON_ENV_PATH),<not found>)"
	@echo ""
	@echo "Examples: $(notdir $(wildcard examples/*))"

doctor:
	@ok=1; \
	if [ -f "$(IDF_PATH)/export.sh" ]; then echo "ok    ESP-IDF $$(git -C "$(IDF_PATH)" describe --tags 2>/dev/null) at $(IDF_PATH)"; \
	else echo "FAIL  ESP-IDF not found at $(IDF_PATH)"; ok=0; fi; \
	if [ -x "$(IDF_PYTHON_ENV_PATH)/bin/python" ]; then echo "ok    Python env $(IDF_PYTHON_ENV_PATH) ($$("$(IDF_PYTHON_ENV_PATH)/bin/python" --version 2>&1))"; \
	else echo "FAIL  no working ESP-IDF Python env in ~/.espressif/python_env (run install.sh in $(IDF_PATH))"; ok=0; fi; \
	if systemextensionsctl list 2>/dev/null | grep -q 'cn.wch.CH34xVCPDriver.*activated enabled'; then echo "ok    WCH CH34x driver enabled"; \
	else echo "FAIL  WCH CH34x driver not enabled (see SETUP.md)"; ok=0; fi; \
	if [ -n "$(PORT)" ]; then echo "ok    ESP32-S3 port $(PORT)"; \
	elif ls /dev/cu.usbmodem* >/dev/null 2>&1; then echo "FAIL  Watcher is on Apple's driver (usbmodem). Unplug and replug it, or restart."; ok=0; \
	else echo "FAIL  Watcher not found. Check that it is plugged in with a data cable."; ok=0; fi; \
	[ $$ok = 1 ] && echo "Ready." || exit 1

ports:
	@ls /dev/cu.* 2>/dev/null | grep -v -E 'Bluetooth|debug-console' || echo "No serial ports found."

build: _need-env _need-example _env
	$(IDF) build

flash: _need-env _need-example _need-port _env
	$(IDF) -p $(PORT) -b $(BAUD) flash

monitor: _need-env _need-example _need-port
	$(IDF) -p $(PORT) monitor

menuconfig: _need-env _need-example
	$(IDF) menuconfig

clean: _need-env _need-example
	$(IDF) clean

fullclean: _need-env _need-example
	$(IDF) fullclean

backup-nvs: _need-env _need-port
	@mkdir -p $(BACKUP_DIR)
	$(ESPTOOL) -p $(PORT) -b $(BAUD) read_flash 0x9000 204800 $(BACKUP_DIR)/nvsfactory-$$(date +%Y%m%d-%H%M%S).bin

wifi: _need-example
	@tools/set-wifi.sh $(EXAMPLE_DIR)
	@tools/set-timezone.sh $(EXAMPLE_DIR)

gemini: _need-example
	@tools/set-gemini.sh $(EXAMPLE_DIR)

timezone: _need-example
	@tools/set-timezone.sh $(EXAMPLE_DIR)

_need-env:
	@[ -f "$(IDF_PATH)/export.sh" ] || { echo "ESP-IDF not found at $(IDF_PATH). Set IDF_PATH or see SETUP.md."; exit 1; }
	@[ -x "$(IDF_PYTHON_ENV_PATH)/bin/python" ] || { echo "No ESP-IDF Python env found. Run $(IDF_PATH)/install.sh esp32s3."; exit 1; }

# Copies settings such as GEMINI_API_KEY from .env into the example's sdkconfig.
_env: _need-example
	@python3 -I tools/apply-env.py $(EXAMPLE_DIR) .env

_need-example:
	@[ -d "$(EXAMPLE_DIR)" ] || { echo "No example named '$(EXAMPLE)'. Run 'make help' to list them."; exit 1; }

_need-port:
	@[ -n "$(PORT)" ] || { echo "Watcher serial port not found. Run 'make doctor'."; exit 1; }
