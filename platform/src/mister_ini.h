/*
 * mister_ini.h - MiSTer.ini and per-core .cfg parser/writer for KV260.
 *
 * Supports global [MiSTer] and per-core [<core>] sections, comment/order
 * preservation on save, and key=value .cfg overlays.
 */
#ifndef KV260_MISTER_INI_H
#define KV260_MISTER_INI_H

#include <stddef.h>
#include <stdbool.h>

#define MISTER_INI_MAX_ENTRIES 256
#define MISTER_INI_SEC_LEN     64
#define MISTER_INI_KEY_LEN     64
#define MISTER_INI_VAL_LEN     256

typedef struct {
    char section[MISTER_INI_SEC_LEN]; /* "" for raw comment/blank line */
    char key[MISTER_INI_KEY_LEN];     /* "" for section header / comment / blank */
    char value[MISTER_INI_VAL_LEN];
    char raw[384];                    /* preserved line when key[0] == '\0' */
    bool is_kv;
} mister_ini_entry_t;

typedef struct {
    mister_ini_entry_t entries[MISTER_INI_MAX_ENTRIES];
    int count;
} mister_ini_t;

/* Initialize an empty INI structure. */
void mister_ini_init(mister_ini_t *ini);

/* Load INI file from path. Returns 0 on success, -1 on open error (ini is still initialized). */
int mister_ini_load(mister_ini_t *ini, const char *path);

/* Load a flat key=value .cfg file into a given section (overlaying existing keys). */
int mister_ini_load_cfg(mister_ini_t *ini, const char *section, const char *path);

/* Save INI file atomically (via temp file + rename). Returns 0 on success, -1 on error. */
int mister_ini_save(const mister_ini_t *ini, const char *path);

/* Save a single section as a flat key=value .cfg file. Returns 0 on success, -1 on error. */
int mister_ini_save_cfg(const mister_ini_t *ini, const char *section, const char *path);

/* Lookup key in section (case-insensitive section & key). Returns def if not found. */
/* Per-core override lookup: checks [core_section] first, then falls back to [MiSTer]. */
const char *mister_ini_get_core(const mister_ini_t *ini, const char *core_section,
                                const char *key, const char *default_val);
/* Build path for profile 0 (MiSTer.ini) or 1..3 (MiSTer_alt_1..3.ini). */
void mister_ini_profile_path(char *out, size_t out_sz, const char *fat_root, int profile);

const char *mister_ini_get(const mister_ini_t *ini, const char *section,
                           const char *key, const char *def);

/* Lookup key in core_section first, falling back to [MiSTer], then def. */
const char *mister_ini_get_resolved(const mister_ini_t *ini, const char *core_section,
                                    const char *key, const char *def);

int mister_ini_get_int(const mister_ini_t *ini, const char *section,
                       const char *key, int def);

bool mister_ini_get_bool(const mister_ini_t *ini, const char *section,
                         const char *key, bool def);

/* Set or update key in section. Returns 0 on success, -1 if table full. */
int mister_ini_set(mister_ini_t *ini, const char *section,
                   const char *key, const char *value);

int mister_ini_set_int(mister_ini_t *ini, const char *section,
                       const char *key, int value);

#endif /* KV260_MISTER_INI_H */
