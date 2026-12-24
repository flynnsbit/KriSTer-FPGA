/*
 * cheats.h - MiSTer-compatible .cht cheat loader, toggle, state persistence,
 * and kv260_hps_io cheat packet serializer.
 */
#ifndef KV260_CHEATS_H
#define KV260_CHEATS_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define CHEATS_MAX 64

typedef struct {
    char name[64];
    uint32_t addr;
    uint32_t value;
    uint32_t compare;
    uint32_t mask;
    bool has_compare;
    bool enabled;
} cheat_entry_t;

typedef struct {
    cheat_entry_t items[CHEATS_MAX];
    int count;
    char source_path[256];
} cheat_list_t;

/* Load MiSTer .cht file (INI or raw "name=addr:val[:cmp[:mask]]" lines). */
int cheats_load_file(cheat_list_t *list, const char *path);

/* Toggle cheat index; returns new enabled state or -1 on invalid index. */
int cheats_toggle(cheat_list_t *list, int idx);

/* Save / load enabled bitmask state to <path>.state. */
int cheats_save_state(const cheat_list_t *list, const char *state_path);
int cheats_load_state(cheat_list_t *list, const char *state_path);

/* Serialize enabled cheats into 16-byte MiSTer-style packets:
 * [addr_le32, value_le32, compare_le32, flags_le32 (bit0=enabled, bit1=has_compare, [15:8]=mask_lo8)]
 * Returns bytes written, or -1 if buffer too small.
 */
int cheats_serialize_packets(const cheat_list_t *list, uint8_t *out, size_t max_bytes);

#endif /* KV260_CHEATS_H */
