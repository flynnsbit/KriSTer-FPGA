/*
 * cdrom_chd.h - Native MAME CHD v5 (Compressed Hunks of Data) CD-ROM reader
 * for KV260 MiSTer Platform.
 *
 * Zero external dependencies (built-in RFC 1951 DEFLATE inflate + CHD v5
 * uncompressed & compressed hunk map parser + CHT2/CHTR/CHGD TOC parser).
 * Compiles cleanly with aarch64-linux-gnu-gcc -static.
 */
#ifndef KV260_CDROM_CHD_H
#define KV260_CDROM_CHD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include "cdrom_cue.h"

#define CHD_V5_HEADER_SIZE   124u
#define CHD_V5_VERSION       5u
#define CHD_CD_FRAME_SIZE    2448u /* 2352 raw + 96 subcode */
#define CHD_CD_TRACK_PADDING 4u    /* MAME pads each CD track to 4-frame boundary */

/* FourCC compressor IDs */
#define CHD_CODEC_NONE       0x00000000u
#define CHD_CODEC_ZLIB       0x7A6C6962u /* 'zlib' */
#define CHD_CODEC_CDZL       0x63647A6Cu /* 'cdzl' */
#define CHD_CODEC_CDLZ       0x63646C7Au /* 'cdlz' */
#define CHD_CODEC_CDFL       0x6364666Cu /* 'cdfl' */
#define CHD_CODEC_LZMA       0x6C7A6D61u /* 'lzma' */
#define CHD_CODEC_HUFF       0x68756666u /* 'huff' */

/* Metadata tags */
#define CHD_META_CHT2        0x43485432u /* 'CHT2' */
#define CHD_META_CHTR        0x43485452u /* 'CHTR' */
#define CHD_META_CHGD        0x43484744u /* 'CHGD' */

typedef struct {
    uint32_t version;
    uint32_t header_len;
    uint32_t compressors[4];
    uint64_t logical_bytes;
    uint64_t map_offset;
    uint64_t meta_offset;
    uint32_t hunk_bytes;
    uint32_t unit_bytes;
    uint32_t total_hunks;
    uint8_t  raw_sha1[20];
    uint8_t  sha1[20];
    uint8_t  parent_sha1[20];
} chd_v5_header_t;

typedef struct {
    uint8_t            number;          /* 1..99 */
    cdrom_track_type_t type;
    uint16_t           sector_size;     /* 2048 or 2352 */
    uint32_t           start_lba;       /* disc LBA of track start (after pregap) */
    uint32_t           pregap_lba;      /* disc LBA including pregap */
    uint32_t           length_lba;      /* track frames */
    uint32_t           pregap;          /* pregap frames */
    uint32_t           postgap;         /* postgap frames */
    uint32_t           chd_frame_start; /* starting frame index in CHD hunk stream */
} chd_track_t;

/* Decoded v5 hunk map entry */
typedef struct {
    uint8_t  comp_type; /* 0..3 = codec[0..3], 4 = NONE, 5 = SELF, 6 = PARENT, 7 = MINI */
    uint32_t comp_len;
    uint64_t offset;    /* byte offset in file, or self hunk index, or mini value */
    uint16_t crc16;
} chd_map_entry_t;

typedef struct {
    FILE            *fp;
    char             path[512];
    chd_v5_header_t  hdr;
    chd_track_t      tracks[CDROM_MAX_TRACKS];
    unsigned         num_tracks;
    uint32_t         leadout_lba;
    chd_map_entry_t *map;
    /* Single-hunk decompression cache */
    uint32_t         cached_hunk;
    bool             cache_valid;
    uint8_t         *hunk_buf;
    uint8_t         *comp_buf;
    size_t           comp_buf_cap;
} cdrom_chd_t;

/* Open & parse a MAME CHD v5 file. Returns 0 on success, negative on error. */
int  cdrom_chd_open(cdrom_chd_t *chd, const char *path);
void cdrom_chd_close(cdrom_chd_t *chd);

/* Format 4-char compressor FourCC into a 5-byte NUL-terminated string. */
void cdrom_chd_fourcc_str(uint32_t code, char out[5]);

/* Find track covering a disc LBA. Returns NULL if out of range. */
const chd_track_t *cdrom_chd_find_track(const cdrom_chd_t *chd, uint32_t lba);

/* Read a 2048-byte cooked data sector by disc LBA. Returns 0 on success. */
int  cdrom_chd_read_data_sector(cdrom_chd_t *chd, uint32_t lba, uint8_t out_2048[CDROM_COOKED_SECTOR]);

/* Read a 2352-byte raw CDDA audio frame by disc LBA. Returns 0 on success. */
int  cdrom_chd_read_cdda_frame(cdrom_chd_t *chd, uint32_t lba, uint8_t out_2352[CDROM_RAW_SECTOR]);

/* Built-in RFC 1951 raw DEFLATE inflate (exposed for unit tests). Returns output len or -1. */
int  cdrom_chd_inflate_raw(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap);

#endif /* KV260_CDROM_CHD_H */
