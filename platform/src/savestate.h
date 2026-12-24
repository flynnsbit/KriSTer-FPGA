/*
 * savestate.h - Versioned .kss savestate container with CRC32 integrity for KV260 cores.
 *
 * File path convention: /media/fat/savestates/<core>/slot<0..3>.kss
 */
#ifndef KV260_SAVESTATE_H
#define KV260_SAVESTATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KSS_MAGIC      "KSS1"
#define KSS_VERSION    1u
#define KSS_MAX_SLOTS  4
#define KSS_CORE_LEN   32

typedef struct __attribute__((packed)) {
    char     magic[4];              /* "KSS1" */
    uint32_t version;               /* KSS_VERSION */
    char     core_id[KSS_CORE_LEN]; /* NUL-padded core id, e.g. "dirtfox" */
    uint32_t slot;                  /* 0..3 */
    uint64_t timestamp;             /* epoch seconds */
    uint32_t payload_len;           /* payload byte count */
    uint32_t payload_crc32;         /* IEEE 802.3 CRC32 of payload */
} kss_header_t;

typedef struct {
    bool     exists;
    bool     valid;
    uint32_t slot;
    uint64_t timestamp;
    uint32_t payload_len;
} kss_slot_info_t;

/* Compute standard IEEE 802.3 CRC32. */
uint32_t kss_crc32(const void *data, size_t len);

/* Build canonical slot path: <root_prefix>/media/fat/savestates/<core_id>/slot<slot>.kss */
void kss_slot_path(char *out, size_t n, const char *root_prefix, const char *core_id, uint32_t slot);

/* Save payload atomically (.tmp + rename) with header & CRC32. Returns 0 on success. */
int kss_save(const char *path, const char *core_id, uint32_t slot,
             const void *payload, uint32_t payload_len);

/* Load and verify payload. Sets *out_len on success. Returns 0 on success, -1 on error/CRC fail. */
int kss_load(const char *path, const char *expected_core_id,
             void *payload_buf, uint32_t buf_cap, uint32_t *out_len, kss_header_t *out_hdr);

/* Inspect slots 0..3 for a core. */
void kss_list_slots(const char *root_prefix, const char *core_id, kss_slot_info_t out[KSS_MAX_SLOTS]);

#endif /* KV260_SAVESTATE_H */
