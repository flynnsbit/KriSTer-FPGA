/*
 * input_map.h - MiSTer-compatible evdev controller enumeration & .map loader/saver.
 *
 * Map file convention: /media/fat/config/inputs/input_<vid>_<pid>.map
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
    MAP_BTN_COUNT
} input_logical_btn_t;

typedef struct {
    uint16_t vendor;
    uint16_t product;
    char name[96];
    int codes[MAP_BTN_COUNT]; /* Linux evdev KEY or BTN code, or -1 if unmapped */
} input_map_t;

typedef struct {
    char path[128];     /* /dev/input/eventN */
    char name[96];
    uint16_t bustype;   /* BUS_USB=0x03, BUS_BLUETOOTH=0x05, etc. */
    uint16_t vendor;
    uint16_t product;
    bool is_gamepad;
    bool is_keyboard;
    bool has_map;
    int slot;           /* 0=unassigned, 1=P1, 2=P2 */
} input_device_info_t;

typedef struct {
    input_device_info_t devs[INPUT_MAX_DEVICES];
    int count;
    int p1_idx;         /* index into devs, or -1 */
    int p2_idx;         /* index into devs, or -1 */
} input_inventory_t;

/* Initialize map with sensible MiSTer/Linux gamepad defaults. */
void input_map_defaults(input_map_t *map, uint16_t vid, uint16_t pid, const char *name);

/* Build canonical path: <dir>/input_<vid>_<pid>.map (lowercase 4-hex VID/PID). */
void input_map_path(char *out, size_t n, const char *inputs_dir, uint16_t vid, uint16_t pid);

/* Load map from path. Returns 0 on success, -1 on error (defaults still populated). */
int input_map_load(input_map_t *map, const char *path);

/* Save map to path atomically. Returns 0 on success, -1 on error. */
int input_map_save(const input_map_t *map, const char *path);

/* Lookup logical button for a Linux evdev key/button code. Returns MAP_BTN_COUNT if none. */
input_logical_btn_t input_map_lookup(const input_map_t *map, int ev_code);

/* Human-readable logical button name (e.g. "UP", "A", "MENU"). */
const char *input_btn_name(input_logical_btn_t b);

/* Human-readable bus name ("USB", "Bluetooth", "Platform", "Other"). */
const char *input_bus_name(uint16_t bustype);

/* Scan input_dir (default /dev/input) for evdev devices, assign P1/P2 slots, check saved maps. */
int input_inventory_scan(input_inventory_t *inv, const char *input_dir, const char *inputs_map_dir);

/* Swap P1 and P2 assignments in inventory. */
void input_inventory_swap_p1_p2(input_inventory_t *inv);

#endif /* KV260_INPUT_MAP_H */
