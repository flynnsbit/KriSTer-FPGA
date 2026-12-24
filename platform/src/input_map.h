/*
 * input_map.h - MiSTer-compatible evdev controller/keyboard mapping,
 * per-core overrides, analog calibration, turbo, reset combo, mouse/wheel,
 * and inotify USB hot-plug detection.
 */
#ifndef KV260_INPUT_MAP_H
#define KV260_INPUT_MAP_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define INPUT_MAX_DEVICES 16

typedef enum {
    MAP_UP = 0,
    MAP_DOWN,
    MAP_LEFT,
    MAP_RIGHT,
    MAP_A,
    MAP_B,
    MAP_X,
    MAP_Y,
    MAP_L,
    MAP_R,
    MAP_START,
    MAP_SELECT,
    MAP_MENU,
    MAP_COIN,
    MAP_BTN_COUNT
} input_logical_btn_t;

#define INPUT_BIT(b) (1u << (unsigned)(b))
#define INPUT_DEFAULT_RESET_COMBO (INPUT_BIT(MAP_SELECT) | INPUT_BIT(MAP_START) | INPUT_BIT(MAP_L) | INPUT_BIT(MAP_R))

typedef struct {
    uint16_t vendor;
    uint16_t product;
    char name[96];
    bool is_keyboard;
    int codes[MAP_BTN_COUNT]; /* Linux evdev KEY or BTN code, or -1 if unmapped */
    int analog_deadzone;      /* 0..50 percent (default 15) */
    int analog_min;           /* raw axis min (default -32768 or 0) */
    int analog_max;           /* raw axis max (default 32767 or 255) */
    uint32_t turbo_mask;      /* bitmask of MAP_* buttons with turbo enabled */
    int turbo_hz;             /* 1..30 Hz (default 12) */
    bool kbd_as_joy;          /* map keyboard arrows/Z/X/A/S to P1 joy */
    uint32_t reset_combo;     /* bitmask of MAP_* buttons triggering core reset */
} input_map_t;

typedef struct {
    int dx;
    int dy;
    int wheel;
    uint8_t buttons; /* bit0=L, bit1=R, bit2=M */
} input_rel_state_t;

typedef struct {
    char path[128];     /* /dev/input/eventN */
    char name[96];
    uint16_t bustype;   /* BUS_USB=0x03, BUS_BLUETOOTH=0x05, etc. */
    uint16_t vendor;
    uint16_t product;
    bool is_gamepad;
    bool is_keyboard;
    bool is_mouse;
    bool has_map;
    int slot;           /* 0=unassigned, 1=P1, 2=P2 */
} input_device_info_t;

typedef struct {
    input_device_info_t devs[INPUT_MAX_DEVICES];
    int count;
    int p1_idx;         /* index into devs, or -1 */
    int p2_idx;         /* index into devs, or -1 */
} input_inventory_t;

typedef struct {
    int inotify_fd;
    int watch_fd;
    char watch_dir[128];
} input_hotplug_t;

/* Defaults for gamepad or keyboard. */
void input_map_defaults(input_map_t *map, uint16_t vid, uint16_t pid, const char *name);
void input_map_keyboard_defaults(input_map_t *map, uint16_t vid, uint16_t pid, const char *name);

/* Canonical paths: global & per-core override. */
void input_map_path(char *out, size_t n, const char *inputs_dir, uint16_t vid, uint16_t pid);
void input_map_core_path(char *out, size_t n, const char *config_dir, const char *core_name, uint16_t vid, uint16_t pid);

/* Load / save single map file. */
int input_map_load(input_map_t *map, const char *path);
int input_map_save(const input_map_t *map, const char *path);

/* MiSTer resolution order:
 * 1) <config_dir>/<core>_input_<vid>_<pid>.map
 * 2) <config_dir>/inputs/<core>_input_<vid>_<pid>.map
 * 3) <config_dir>/input_<vid>_<pid>.map
 * 4) <config_dir>/inputs/input_<vid>_<pid>.map
 * 5) built-in defaults (gamepad or keyboard)
 * Returns 1 if per-core loaded, 2 if global loaded, 0 if defaults used.
 */
int input_map_load_for_core(input_map_t *map, const char *config_dir, const char *core_name,
                            uint16_t vid, uint16_t pid, bool is_keyboard, const char *name,
                            char *loaded_path, size_t loaded_path_len);

/* Lookup logical button for Linux evdev code. Returns MAP_BTN_COUNT if unmapped. */
input_logical_btn_t input_map_lookup(const input_map_t *map, int ev_code);

/* Analog normalization (-1000..+1000 with deadzone) and axis-to-dpad (-1, 0, +1). */
int input_normalize_axis(const input_map_t *map, int raw_val);
int input_axis_to_dir(const input_map_t *map, int raw_val);

/* Apply turbo mask at timestamp now_ms; returns effective button bitmask. */
uint32_t input_apply_turbo(uint32_t raw_mask, uint32_t turbo_mask, int turbo_hz, uint64_t now_ms);

/* Check if reset_combo is held in mask. */
bool input_check_reset_combo(uint32_t mask, uint32_t reset_combo);

/* Human-readable names. */
const char *input_btn_name(input_logical_btn_t b);
const char *input_bus_name(uint16_t bustype);

/* Scan evdev directory. */
int input_inventory_scan(input_inventory_t *inv, const char *input_dir, const char *inputs_map_dir);
void input_inventory_swap_p1_p2(input_inventory_t *inv);

/* USB hot-plug watcher (inotify on /dev/input or custom dir). */
int input_hotplug_init(input_hotplug_t *hp, const char *input_dir);
/* Returns >0 if device added/removed (writes toast message), 0 if no event, -1 on error. */
int input_hotplug_poll(input_hotplug_t *hp, char *toast_out, size_t toast_len);
void input_hotplug_close(input_hotplug_t *hp);

#endif /* KV260_INPUT_MAP_H */
