# KV260 MiSTer Platform Makefile
CC_HOST    ?= gcc
CC_AARCH64 ?= aarch64-linux-gnu-gcc
CFLAGS     ?= -O2 -Wall -Wextra -Werror -Wno-format-truncation -std=gnu11 -Isrc
LDFLAGS_M  ?= -lm

BUILD_DIR  := build-host
AARCH_DIR  := build-aarch64
MENU_SRCS  := src/mister_ini.c src/core_manifest.c src/input_map.c src/hw_telemetry.c src/png_writer.c src/fb_ui.c src/cheats.c
WEBUI_SRCS := src/mister_ini.c src/core_manifest.c src/input_map.c src/hw_telemetry.c src/png_writer.c src/hps_io_host.c src/cdrom_cue.c src/cdrom_chd.c src/cheats.c src/savestate.c src/rewind_ring.c
DAEMON_SRCS := src/hps_io_host.c src/cdrom_cue.c src/cdrom_chd.c src/pcecd_host.c src/input_map.c src/mister_ini.c

.PHONY: all host aarch64 test clean

all: host aarch64

$(BUILD_DIR) $(AARCH_DIR):
	mkdir -p $@

host: $(BUILD_DIR) $(BUILD_DIR)/kv260-menu $(BUILD_DIR)/kv260-tone $(BUILD_DIR)/kv260-webui $(BUILD_DIR)/kv260-lanlink $(BUILD_DIR)/kv260-hps-daemon

$(BUILD_DIR)/kv260-menu: src/kv260_menu.c $(MENU_SRCS) | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ src/kv260_menu.c $(MENU_SRCS)

$(BUILD_DIR)/kv260-tone: src/kv260_tone.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ src/kv260_tone.c $(LDFLAGS_M)

$(BUILD_DIR)/kv260-webui: src/kv260_webui.c $(WEBUI_SRCS) | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ src/kv260_webui.c $(WEBUI_SRCS)

$(BUILD_DIR)/kv260-lanlink: src/kv260_lanlink.c src/lanlink.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ src/kv260_lanlink.c src/lanlink.c

$(BUILD_DIR)/kv260-hps-daemon: src/kv260_hps_daemon.c $(DAEMON_SRCS) | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ src/kv260_hps_daemon.c $(DAEMON_SRCS) -lpthread

aarch64: $(AARCH_DIR) $(AARCH_DIR)/kv260-menu $(AARCH_DIR)/kv260-tone $(AARCH_DIR)/kv260-webui $(AARCH_DIR)/kv260-lanlink $(AARCH_DIR)/kv260-hps-daemon

$(AARCH_DIR)/kv260-menu: src/kv260_menu.c $(MENU_SRCS) | $(AARCH_DIR)
	$(CC_AARCH64) $(CFLAGS) -static -o $@ src/kv260_menu.c $(MENU_SRCS)

$(AARCH_DIR)/kv260-tone: src/kv260_tone.c | $(AARCH_DIR)
	$(CC_AARCH64) $(CFLAGS) -static -o $@ src/kv260_tone.c $(LDFLAGS_M)

$(AARCH_DIR)/kv260-webui: src/kv260_webui.c $(WEBUI_SRCS) | $(AARCH_DIR)
	$(CC_AARCH64) $(CFLAGS) -static -o $@ src/kv260_webui.c $(WEBUI_SRCS)

$(AARCH_DIR)/kv260-lanlink: src/kv260_lanlink.c src/lanlink.c | $(AARCH_DIR)
	$(CC_AARCH64) $(CFLAGS) -static -o $@ src/kv260_lanlink.c src/lanlink.c

$(AARCH_DIR)/kv260-hps-daemon: src/kv260_hps_daemon.c $(DAEMON_SRCS) | $(AARCH_DIR)
	$(CC_AARCH64) $(CFLAGS) -static -o $@ src/kv260_hps_daemon.c $(DAEMON_SRCS) -lpthread

$(BUILD_DIR)/test_mister_ini: tests/test_mister_ini.c src/mister_ini.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ tests/test_mister_ini.c src/mister_ini.c

$(BUILD_DIR)/test_core_manifest: tests/test_core_manifest.c src/core_manifest.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ tests/test_core_manifest.c src/core_manifest.c

$(BUILD_DIR)/test_input_map: tests/test_input_map.c src/input_map.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ tests/test_input_map.c src/input_map.c

$(BUILD_DIR)/test_cheats: tests/test_cheats.c src/cheats.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ tests/test_cheats.c src/cheats.c

$(BUILD_DIR)/test_conf_str: tests/test_conf_str.c src/conf_str.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ tests/test_conf_str.c src/conf_str.c

$(BUILD_DIR)/test_hw_telemetry: tests/test_hw_telemetry.c src/hw_telemetry.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ tests/test_hw_telemetry.c src/hw_telemetry.c

$(BUILD_DIR)/test_savestate: tests/test_savestate.c src/savestate.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ tests/test_savestate.c src/savestate.c

$(BUILD_DIR)/test_rewind_ring: tests/test_rewind_ring.c src/rewind_ring.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ tests/test_rewind_ring.c src/rewind_ring.c

$(BUILD_DIR)/test_lanlink: tests/test_lanlink.c src/lanlink.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ tests/test_lanlink.c src/lanlink.c

$(BUILD_DIR)/test_hps_io_host: tests/test_hps_io_host.c src/hps_io_host.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ tests/test_hps_io_host.c src/hps_io_host.c

$(BUILD_DIR)/test_cdrom_cue: tests/test_cdrom_cue.c src/cdrom_cue.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ tests/test_cdrom_cue.c src/cdrom_cue.c

$(BUILD_DIR)/test_cdrom_chd: tests/test_cdrom_chd.c src/cdrom_chd.c src/cdrom_cue.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ tests/test_cdrom_chd.c src/cdrom_chd.c src/cdrom_cue.c

$(BUILD_DIR)/test_pcecd_host: tests/test_pcecd_host.c src/pcecd_host.c src/hps_io_host.c src/cdrom_cue.c src/cdrom_chd.c | $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS) -o $@ tests/test_pcecd_host.c src/pcecd_host.c src/hps_io_host.c src/cdrom_cue.c src/cdrom_chd.c

test: host $(BUILD_DIR)/test_mister_ini $(BUILD_DIR)/test_core_manifest $(BUILD_DIR)/test_input_map $(BUILD_DIR)/test_cheats $(BUILD_DIR)/test_conf_str $(BUILD_DIR)/test_hw_telemetry $(BUILD_DIR)/test_savestate $(BUILD_DIR)/test_rewind_ring $(BUILD_DIR)/test_lanlink $(BUILD_DIR)/test_hps_io_host $(BUILD_DIR)/test_cdrom_cue $(BUILD_DIR)/test_cdrom_chd $(BUILD_DIR)/test_pcecd_host
	./$(BUILD_DIR)/test_mister_ini
	./$(BUILD_DIR)/test_core_manifest
	./$(BUILD_DIR)/test_input_map
	./$(BUILD_DIR)/test_cheats
	./$(BUILD_DIR)/test_conf_str
	./$(BUILD_DIR)/test_hw_telemetry
	./$(BUILD_DIR)/test_savestate
	./$(BUILD_DIR)/test_rewind_ring
	./$(BUILD_DIR)/test_lanlink
	./$(BUILD_DIR)/test_hps_io_host
	./$(BUILD_DIR)/test_cdrom_cue
	./$(BUILD_DIR)/test_cdrom_chd
	./$(BUILD_DIR)/test_pcecd_host
	sh ./tests/test_webui.sh
	./$(BUILD_DIR)/kv260-hps-daemon --dry-run --once --core template

clean:
	rm -rf $(BUILD_DIR) $(AARCH_DIR)
