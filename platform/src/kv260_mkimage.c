/*
 * kv260_mkimage.c - Zero-dependency U-Boot legacy script image builder & verifier.
 *
 * Replaces 'mkimage -A arm64 -O linux -T script -C none -n <name> -d <in> <out>'
 * so KV260 Buildroot can safely update boot.scr / boot.scr.uimg with exact
 * 64-byte U-Boot legacy headers and IEEE CRC32 verification.
 *
 * Usage:
 *   kv260-mkimage -n <name> -d <in.cmd> <out.scr>
 *   kv260-mkimage --verify <file.scr>
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define IH_MAGIC       0x27051956u
#define IH_OS_LINUX    5
#define IH_ARCH_ARM64  22
#define IH_TYPE_SCRIPT 6
#define IH_COMP_NONE   0

static uint32_t crc32_ieee(const uint8_t *p, size_t n) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
        }
    }
    return ~crc;
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

static uint32_t get_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static int verify_image(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return 1; }
    uint8_t hdr[64];
    if (fread(hdr, 1, 64, f) != 64) { fclose(f); fprintf(stderr, "short header\n"); return 1; }
    uint32_t magic = get_be32(hdr + 0);
    uint32_t hcrc  = get_be32(hdr + 4);
    uint32_t dsize = get_be32(hdr + 12);
    uint32_t dcrc  = get_be32(hdr + 24);
    if (magic != IH_MAGIC) { fclose(f); fprintf(stderr, "bad magic 0x%08x\n", magic); return 1; }

    uint8_t hchk[64];
    memcpy(hchk, hdr, 64);
    memset(hchk + 4, 0, 4);
    if (crc32_ieee(hchk, 64) != hcrc) { fclose(f); fprintf(stderr, "bad header crc\n"); return 1; }

    if (dsize > 1024u * 1024u) { fclose(f); fprintf(stderr, "oversized data\n"); return 1; }
    uint8_t *data = malloc(dsize ? dsize : 1);
    if (!data || (dsize && fread(data, 1, dsize, f) != dsize)) {
        free(data); fclose(f); fprintf(stderr, "short data\n"); return 1;
    }
    fclose(f);
    uint32_t calc = crc32_ieee(data, dsize);
    free(data);
    if (calc != dcrc) { fprintf(stderr, "bad data crc\n"); return 1; }
    printf("OK: valid U-Boot script image (%u bytes, name='%.32s')\n", dsize, (const char *)(hdr + 32));
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 3 && strcmp(argv[1], "--verify") == 0) {
        return verify_image(argv[2]);
    }
    const char *name = "KV260 MiSTer Boot";
    const char *in_path = NULL;
    const char *out_path = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) name = argv[++i];
        else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) in_path = argv[++i];
        else if (!out_path) out_path = argv[i];
    }
    if (!in_path || !out_path) {
        fprintf(stderr, "Usage: %s -n <name> -d <in.cmd> <out.scr> | --verify <file.scr>\n", argv[0]);
        return 2;
    }

    FILE *in = fopen(in_path, "rb");
    if (!in) { perror(in_path); return 1; }
    fseek(in, 0, SEEK_END);
    long sz = ftell(in);
    fseek(in, 0, SEEK_SET);
    if (sz < 0 || sz > 512 * 1024) { fclose(in); fprintf(stderr, "invalid input size\n"); return 1; }

    /* U-Boot script payload format: 4-byte BE script len + 4-byte BE 0 + script bytes */
    uint32_t psize = (uint32_t)sz + 8u;
    uint8_t *payload = calloc(1, psize);
    if (!payload) { fclose(in); return 1; }
    put_be32(payload + 0, (uint32_t)sz);
    put_be32(payload + 4, 0u);
    if (sz > 0 && fread(payload + 8, 1, (size_t)sz, in) != (size_t)sz) {
        free(payload); fclose(in); return 1;
    }
    fclose(in);

    uint8_t hdr[64];
    memset(hdr, 0, sizeof(hdr));
    put_be32(hdr + 0, IH_MAGIC);
    put_be32(hdr + 8, (uint32_t)time(NULL));
    put_be32(hdr + 12, psize);
    put_be32(hdr + 16, 0);
    put_be32(hdr + 20, 0);
    put_be32(hdr + 24, crc32_ieee(payload, psize));
    hdr[28] = IH_OS_LINUX;
    hdr[29] = IH_ARCH_ARM64;
    hdr[30] = IH_TYPE_SCRIPT;
    hdr[31] = IH_COMP_NONE;
    strncpy((char *)(hdr + 32), name, 32);
    put_be32(hdr + 4, crc32_ieee(hdr, 64));

    FILE *out = fopen(out_path, "wb");
    if (!out) { free(payload); perror(out_path); return 1; }
    int ok = (fwrite(hdr, 1, 64, out) == 64 && fwrite(payload, 1, psize, out) == psize);
    fclose(out);
    free(payload);
    return ok ? 0 : 1;
}
