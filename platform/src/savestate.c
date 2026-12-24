/*
 * savestate.c - Versioned .kss savestate container with CRC32 integrity for KV260 cores.
 */
#define _GNU_SOURCE
#include "savestate.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

uint32_t kss_crc32(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
        }
    }
    return ~crc;
}

static void mkdir_p_parent(const char *path) {
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
}

void kss_slot_path(char *out, size_t n, const char *root_prefix, const char *core_id, uint32_t slot) {
    const char *rp = root_prefix ? root_prefix : "";
    snprintf(out, n, "%s/media/fat/savestates/%s/slot%u.kss", rp, core_id, slot % KSS_MAX_SLOTS);
}

int kss_save(const char *path, const char *core_id, uint32_t slot,
             const void *payload, uint32_t payload_len) {
    if (!path || !core_id || (!payload && payload_len > 0)) return -1;
    mkdir_p_parent(path);

    kss_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    memcpy(hdr.magic, KSS_MAGIC, 4);
    hdr.version = KSS_VERSION;
    snprintf(hdr.core_id, sizeof(hdr.core_id), "%s", core_id);
    hdr.slot = slot;
    hdr.timestamp = (uint64_t)time(NULL);
    hdr.payload_len = payload_len;
    hdr.payload_crc32 = kss_crc32(payload, payload_len);

    char tmp[640];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;

    bool ok = (fwrite(&hdr, 1, sizeof(hdr), f) == sizeof(hdr));
    if (ok && payload_len > 0) {
        ok = (fwrite(payload, 1, payload_len, f) == payload_len);
    }
    if (ok) ok = (fflush(f) == 0);
    if (fclose(f) != 0) ok = false;
    if (!ok) {
        unlink(tmp);
        return -1;
    }
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

int kss_load(const char *path, const char *expected_core_id,
             void *payload_buf, uint32_t buf_cap, uint32_t *out_len, kss_header_t *out_hdr) {
    if (!path) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;

    kss_header_t hdr;
    if (fread(&hdr, 1, sizeof(hdr), f) != sizeof(hdr)) {
        fclose(f);
        return -1;
    }
    if (memcmp(hdr.magic, KSS_MAGIC, 4) != 0 || hdr.version != KSS_VERSION) {
        fclose(f);
        return -1;
    }
    if (expected_core_id && expected_core_id[0] &&
        strncmp(hdr.core_id, expected_core_id, KSS_CORE_LEN) != 0) {
        fclose(f);
        return -1;
    }
    if (hdr.payload_len > buf_cap) {
        fclose(f);
        return -1;
    }
    if (hdr.payload_len > 0) {
        if (!payload_buf || fread(payload_buf, 1, hdr.payload_len, f) != hdr.payload_len) {
            fclose(f);
            return -1;
        }
    }
    fclose(f);

    uint32_t calc = kss_crc32(payload_buf, hdr.payload_len);
    if (calc != hdr.payload_crc32) return -1;

    if (out_len) *out_len = hdr.payload_len;
    if (out_hdr) *out_hdr = hdr;
    return 0;
}

void kss_list_slots(const char *root_prefix, const char *core_id, kss_slot_info_t out[KSS_MAX_SLOTS]) {
    for (uint32_t s = 0; s < KSS_MAX_SLOTS; s++) {
        memset(&out[s], 0, sizeof(out[s]));
        out[s].slot = s;
        char p[600];
        kss_slot_path(p, sizeof(p), root_prefix, core_id, s);
        FILE *f = fopen(p, "rb");
        if (!f) continue;
        out[s].exists = true;
        kss_header_t hdr;
        if (fread(&hdr, 1, sizeof(hdr), f) == sizeof(hdr) &&
            memcmp(hdr.magic, KSS_MAGIC, 4) == 0 &&
            hdr.version == KSS_VERSION &&
            hdr.payload_len <= (1024u * 1024u)) {
            uint8_t *buf = hdr.payload_len ? malloc(hdr.payload_len) : NULL;
            if (!hdr.payload_len || (buf && fread(buf, 1, hdr.payload_len, f) == hdr.payload_len)) {
                if (kss_crc32(buf, hdr.payload_len) == hdr.payload_crc32) {
                    out[s].valid = true;
                    out[s].timestamp = hdr.timestamp;
                    out[s].payload_len = hdr.payload_len;
                }
            }
            free(buf);
        }
        fclose(f);
    }
}
