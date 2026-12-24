# KV260 MiSTer Platform Makefile
CC_HOST    ?= gcc
CC_AARCH64 ?= aarch64-linux-gnu-gcc
CFLAGS     ?= -O2 -Wall -Wextra -Werror -Wno-format-truncation -std=gnu11
LDFLAGS_M  ?= -lm

BUILD_DIR  := build
LIB_SRCS   := src/mister_ini.c src/core_manifest.c src/input_map.c src/fb_ui.c

.PHONY: all host aarch64 test clean

all: host aarch64

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

host: $(BUILD_DIR) $(BUILD_DIR)/kv260-menu-host $(BUILD_DIR)/kv260-tone-host

$(BUILD_DIR)/kv260-menu-host: src/kv260_menu.c $(LIB_SRCS) | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ src/kv260_menu.c $(LIB_SRCS)

$(BUILD_DIR)/kv260-tone-host: src/kv260_tone.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ src/kv260_tone.c $(LDFLAGS_M)

aarch64: $(BUILD_DIR) $(BUILD_DIR)/kv260-menu $(BUILD_DIR)/kv260-tone

$(BUILD_DIR)/kv260-menu: src/kv260_menu.c $(LIB_SRCS) | $(BUILD_DIR)
	$(CC_AARCH64) $(CFLAGS) -static -o $@ src/kv260_menu.c $(LIB_SRCS)

$(BUILD_DIR)/kv260-tone: src/kv260_tone.c | $(BUILD_DIR)
	$(CC_AARCH64) $(CFLAGS) -static -o $@ src/kv260_tone.c $(LDFLAGS_M)

$(BUILD_DIR)/test_mister_ini: tests/test_mister_ini.c src/mister_ini.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ tests/test_mister_ini.c src/mister_ini.c

$(BUILD_DIR)/test_core_manifest: tests/test_core_manifest.c src/core_manifest.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ tests/test_core_manifest.c src/core_manifest.c

$(BUILD_DIR)/test_input_map: tests/test_input_map.c src/input_map.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ tests/test_input_map.c src/input_map.c

test: host $(BUILD_DIR)/test_mister_ini $(BUILD_DIR)/test_core_manifest $(BUILD_DIR)/test_input_map
	./$(BUILD_DIR)/test_mister_ini
	./$(BUILD_DIR)/test_core_manifest
	./$(BUILD_DIR)/test_input_map
	sh ./tests/test_integration.sh

clean:
	rm -rf $(BUILD_DIR)
