ROOT_DIR := $(CURDIR)
VIAL_QMK := $(ROOT_DIR)/vial-qmk
KB_REL   := keyboards/meletrix/zoom65_v2_wireless
KB_SRC   := $(ROOT_DIR)/$(KB_REL)
KB_DST   := $(VIAL_QMK)/$(KB_REL)
QMK_BIN  := $(ROOT_DIR)/.venv/bin/qmk
PYTHON   := $(ROOT_DIR)/.venv/bin/python3
BUILD_OUT := $(ROOT_DIR)/build

.PHONY: all sync build test verify clean

all: test build verify

sync:
	rm -rf "$(KB_DST)"
	mkdir -p "$(dir $(KB_DST))"
	cp -R "$(KB_SRC)" "$(KB_DST)"

build: sync
	mkdir -p "$(BUILD_OUT)"
	cd "$(VIAL_QMK)" && PATH="$(ROOT_DIR)/.toolchain/bin:/opt/homebrew/bin:$$PATH" "$(QMK_BIN)" compile -kb meletrix/zoom65_v2_wireless -km vial -j$$(sysctl -n hw.ncpu)
	cp "$(VIAL_QMK)/.build/meletrix_zoom65_v2_wireless_vial.elf" "$(BUILD_OUT)/"
	cp "$(VIAL_QMK)/.build/meletrix_zoom65_v2_wireless_vial.bin" "$(BUILD_OUT)/"
	cp "$(VIAL_QMK)/.build/meletrix_zoom65_v2_wireless_vial.hex" "$(BUILD_OUT)/"
	@MAP_FILE=$$(find "$(VIAL_QMK)/.build" -name "*zoom65_v2_wireless*.map" 2>/dev/null | head -n 1); \
	if [ -n "$$MAP_FILE" ]; then cp "$$MAP_FILE" "$(BUILD_OUT)/meletrix_zoom65_v2_wireless_vial.map"; fi
	ls -lh "$(BUILD_OUT)"

test:
	mkdir -p "$(ROOT_DIR)/tests/bin"
	SDK=$$(xcrun --show-sdk-path); \
	clang -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -isysroot "$$SDK" \
		-I"$(KB_SRC)" \
		"$(ROOT_DIR)/tests/test_bt_protocol.c" "$(KB_SRC)/bt_protocol.c" \
		-o "$(ROOT_DIR)/tests/bin/test_bt_protocol" && \
	"$(ROOT_DIR)/tests/bin/test_bt_protocol" && \
	clang -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -isysroot "$$SDK" \
		-I"$(KB_SRC)" \
		"$(ROOT_DIR)/tests/test_my9373.c" "$(KB_SRC)/my9373_protocol.c" \
		-o "$(ROOT_DIR)/tests/bin/test_my9373" && \
	"$(ROOT_DIR)/tests/bin/test_my9373" && \
	clang -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -isysroot "$$SDK" \
		-I"$(KB_SRC)" -DZOOM65_HOST_TEST \
		"$(ROOT_DIR)/tests/test_battery.c" "$(KB_SRC)/battery.c" \
		-o "$(ROOT_DIR)/tests/bin/test_battery" && \
	"$(ROOT_DIR)/tests/bin/test_battery"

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
