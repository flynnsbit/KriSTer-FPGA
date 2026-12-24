/*
 * core_manifest.h - Drop-in .kvcore manifest scanner for KV260 MiSTer platform.
 *
 * Scans /media/fat/cores/ and /media/fat/{_Arcade,_Computer,_Console,_Utility}/
 * so adding any new KV260 FPGA core requires zero menu code changes.
 */
#ifndef KV260_CORE_MANIFEST_H
#define KV260_CORE_MANIFEST_H

#include <stdbool.h>
#include <stddef.h>

#define CORE_MAX_MANIFESTS 64
#define CORE_MAX_ENTRIES   128

typedef struct {
    char id[64];
    char name[96];
    char category[32];     /* Arcade, Computer, Console, Utility */
    char description[160];
    char bitstream[256];
    char dtbo[256];
    char overlay[64];
    char launcher[256];
    char args[256];
    char rom[256];
    char vhd_dir[256];
    char nvram_dir[256];
    char config_section[64];
    char manifest_path[300];
    bool auto_vhd_scan;
    bool enabled;
} core_manifest_t;

/* Menu-ready expanded entry (either a standalone core or a core+VHD pair). */
typedef struct {
    char id[96];
    char name[128];
    char category[32];
    char description[192];
    char disk[300];         /* optional VHD/ROM image path */
    int  manifest_idx;      /* index into core_manifest_list_t.items */
} core_menu_entry_t;

typedef struct {
    core_manifest_t items[CORE_MAX_MANIFESTS];
    int count;
    core_menu_entry_t entries[CORE_MAX_ENTRIES];
    int entry_count;
} core_catalog_t;

/* Parse a single .kvcore manifest file. Returns 0 on valid manifest, -1 on invalid/malformed. */
int core_manifest_parse(const char *path, const char *default_category, core_manifest_t *out);

/* Scan fat_root (/media/fat) for .kvcore manifests and expand VHD entries.
 * root_prefix may be "" or a test sandbox prefix (e.g. /tmp/testroot). */
int core_catalog_scan(core_catalog_t *cat, const char *root_prefix, const char *fat_rel);

/* Inspect a VHD file footer (conectix) for human-readable description. */
void core_vhd_kind(const char *path, char *out, size_t n);

#endif /* KV260_CORE_MANIFEST_H */
