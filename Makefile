ROOT_DIR  := $(CURDIR)
VIAL_QMK  := $(ROOT_DIR)/vial-qmk
KB_REL    := keyboards/meletrix/zoom65_v2_wireless
KB_SRC    := $(ROOT_DIR)/$(KB_REL)
KB_DST    := $(VIAL_QMK)/$(KB_REL)
QMK_BIN   := $(if $(wildcard $(ROOT_DIR)/.venv/bin/qmk),$(ROOT_DIR)/.venv/bin/qmk,qmk)
PYTHON    := $(if $(wildcard $(ROOT_DIR)/.venv/bin/python3),$(ROOT_DIR)/.venv/bin/python3,python3)
BUILD_OUT := $(ROOT_DIR)/build

UNAME_S   := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
  NCPU     := $(shell sysctl -n hw.ncpu)
  SDK_FLAG := -isysroot $(shell xcrun --show-sdk-path)
else
  NCPU     := $(shell nproc)
  SDK_FLAG :=
endif

.PHONY: all setup upgrade-vial deps-status sync build test verify tools clean

all: test build verify tools

setup:
	chmod +x "$(ROOT_DIR)/tools/setup_deps.sh"
	"$(ROOT_DIR)/tools/setup_deps.sh" setup

upgrade-vial:
	chmod +x "$(ROOT_DIR)/tools/setup_deps.sh"
	"$(ROOT_DIR)/tools/setup_deps.sh" upgrade
	$(MAKE) all

deps-status:
	"$(ROOT_DIR)/tools/setup_deps.sh" status

sync:
	rm -rf "$(KB_DST)"
	mkdir -p "$(dir $(KB_DST))"
	cp -R "$(KB_SRC)" "$(KB_DST)"

build: sync
	mkdir -p "$(BUILD_OUT)"
	cd "$(VIAL_QMK)" && PATH="$(ROOT_DIR)/.toolchain/bin:/opt/homebrew/bin:$$PATH" "$(QMK_BIN)" compile -kb meletrix/zoom65_v2_wireless -km vial -j$(NCPU)
	cp "$(VIAL_QMK)/.build/meletrix_zoom65_v2_wireless_vial.elf" "$(BUILD_OUT)/"
	cp "$(VIAL_QMK)/.build/meletrix_zoom65_v2_wireless_vial.bin" "$(BUILD_OUT)/"
	cp "$(VIAL_QMK)/.build/meletrix_zoom65_v2_wireless_vial.hex" "$(BUILD_OUT)/"
	@MAP_FILE=$$(find "$(VIAL_QMK)/.build" -name "*zoom65_v2_wireless*.map" 2>/dev/null | head -n 1); \
	if [ -n "$$MAP_FILE" ]; then cp "$$MAP_FILE" "$(BUILD_OUT)/meletrix_zoom65_v2_wireless_vial.map"; fi
	ls -lh "$(BUILD_OUT)"

test:
	mkdir -p "$(ROOT_DIR)/tests/bin"
	CFLAGS="-std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined $(SDK_FLAG)"; \
	clang $$CFLAGS -I"$(KB_SRC)" \
		"$(ROOT_DIR)/tests/test_bt_protocol.c" "$(KB_SRC)/bt_protocol.c" \
		-o "$(ROOT_DIR)/tests/bin/test_bt_protocol" && \
	"$(ROOT_DIR)/tests/bin/test_bt_protocol" && \
	clang $$CFLAGS -I"$(KB_SRC)" \
		"$(ROOT_DIR)/tests/test_my9373.c" "$(KB_SRC)/my9373_protocol.c" \
		-o "$(ROOT_DIR)/tests/bin/test_my9373" && \
	"$(ROOT_DIR)/tests/bin/test_my9373" && \
	clang $$CFLAGS -I"$(KB_SRC)" -DZOOM65_HOST_TEST \
		"$(ROOT_DIR)/tests/test_battery.c" "$(KB_SRC)/battery.c" \
		-o "$(ROOT_DIR)/tests/bin/test_battery" && \
	"$(ROOT_DIR)/tests/bin/test_battery" && \
	clang $$CFLAGS -I"$(ROOT_DIR)/tests/mocks" -I"$(KB_SRC)" -DBLACKBOX_HOST_TEST \
		"$(ROOT_DIR)/tests/test_blackbox.c" "$(KB_SRC)/blackbox.c" "$(ROOT_DIR)/tests/mocks/mock_env.c" \
		-o "$(ROOT_DIR)/tests/bin/test_blackbox" && \
	"$(ROOT_DIR)/tests/bin/test_blackbox" && \
	clang $$CFLAGS -I"$(ROOT_DIR)/tests/mocks" -I"$(KB_SRC)" -DBLACKBOX_HOST_TEST \
		"$(ROOT_DIR)/tests/test_bt_uart.c" "$(KB_SRC)/bt_uart.c" "$(KB_SRC)/bt_protocol.c" "$(KB_SRC)/blackbox.c" "$(ROOT_DIR)/tests/mocks/mock_env.c" \
		-o "$(ROOT_DIR)/tests/bin/test_bt_uart" && \
	"$(ROOT_DIR)/tests/bin/test_bt_uart" && \
	clang $$CFLAGS -I"$(ROOT_DIR)/tests/mocks" -I"$(KB_SRC)" -DBLACKBOX_HOST_TEST -include "$(KB_SRC)/config.h" \
		"$(ROOT_DIR)/tests/test_battery_runtime.c" "$(KB_SRC)/battery.c" "$(KB_SRC)/blackbox.c" "$(ROOT_DIR)/tests/mocks/mock_env.c" \
		-o "$(ROOT_DIR)/tests/bin/test_battery_runtime" && \
	"$(ROOT_DIR)/tests/bin/test_battery_runtime" && \
	clang $$CFLAGS -I"$(ROOT_DIR)/tests/mocks" -I"$(KB_SRC)" \
		"$(ROOT_DIR)/tests/test_my9373_rgb.c" "$(KB_SRC)/my9373_rgb.c" "$(KB_SRC)/my9373_protocol.c" "$(ROOT_DIR)/tests/mocks/mock_env.c" \
		-o "$(ROOT_DIR)/tests/bin/test_my9373_rgb" && \
	"$(ROOT_DIR)/tests/bin/test_my9373_rgb" && \
	clang $$CFLAGS -DRGB_MATRIX_ENABLE -DBLACKBOX_HOST_TEST -I"$(ROOT_DIR)/tests/mocks" -I"$(KB_SRC)" -include "$(KB_SRC)/config.h" \
		"$(ROOT_DIR)/tests/test_zoom65_logic.c" "$(KB_SRC)/zoom65_v2_wireless.c" "$(KB_SRC)/blackbox.c" "$(KB_SRC)/bt_uart.c" "$(KB_SRC)/bt_protocol.c" \
		"$(KB_SRC)/battery.c" "$(KB_SRC)/my9373_rgb.c" "$(KB_SRC)/my9373_protocol.c" "$(ROOT_DIR)/tests/mocks/mock_env.c" \
		-o "$(ROOT_DIR)/tests/bin/test_zoom65_logic" && \
	"$(ROOT_DIR)/tests/bin/test_zoom65_logic" && \
	"$(PYTHON)" "$(ROOT_DIR)/tests/test_tools.py"

tools:
ifeq ($(UNAME_S),Darwin)
	clang -std=c11 -O2 -Wall -Wextra -Werror $(SDK_FLAG) \
		"$(ROOT_DIR)/tools/zoom65_blackbox_hid.c" \
		-framework IOKit -framework CoreFoundation \
		-o "$(ROOT_DIR)/tools/zoom65_blackbox_hid"
endif
	chmod +x "$(ROOT_DIR)/tools/decode_blackbox.py" "$(ROOT_DIR)/tools/load_vial_profile.py" "$(ROOT_DIR)/tools/setup_deps.sh" "$(ROOT_DIR)/tools/flash_and_backup.sh" "$(ROOT_DIR)/tools/update_keyboard.sh"

verify:
	@MAP_ARG=""; \
	if [ -f "$(BUILD_OUT)/meletrix_zoom65_v2_wireless_vial.map" ]; then MAP_ARG="--map $(BUILD_OUT)/meletrix_zoom65_v2_wireless_vial.map"; fi; \
	PATH="$(ROOT_DIR)/.toolchain/bin:/opt/homebrew/bin:$$PATH" "$(PYTHON)" "$(ROOT_DIR)/tests/verify_binary.py" \
		--elf "$(BUILD_OUT)/meletrix_zoom65_v2_wireless_vial.elf" \
		--bin "$(BUILD_OUT)/meletrix_zoom65_v2_wireless_vial.bin" \
		$$MAP_ARG \
		--vial-json "$(KB_SRC)/keymaps/vial/vial.json" \
		--keyboard-json "$(KB_SRC)/keyboard.json"

clean:
	rm -rf "$(BUILD_OUT)" "$(ROOT_DIR)/tests/bin" "$(VIAL_QMK)/.build" "$(KB_DST)"
