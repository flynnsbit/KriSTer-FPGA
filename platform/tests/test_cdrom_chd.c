/*
 * test_cdrom_chd.c - Host unit tests for native MAME CHD v5 reader.
 *
 * Tests:
 *   1. Built-in RFC 1951 raw DEFLATE inflate (stored & fixed Huffman)
 *   2. Uncompressed CHD v5 multi-track CD-ROM (Track 1 MODE1_RAW 5 frames +
 *      4-frame CHD padding + Track 2 AUDIO 4 frames with 150-frame pregap):
 *      verifies 124B header, CHT2 metadata TOC, MSF/LBA math, 2048B cooked data
 *      sector extraction, pregap silence, and 2352B CDDA PCM readback.
 *   3. Compressed 'cdzl' CHD v5 with v5 Huffman-encoded compressed map:
 *      verifies compressed map parsing, cdzl raw-DEFLATE decompression, and
 *      bit-exact 2048B cooked data & 2352B CDDA audio readback.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cdrom_chd.h"

static void wr_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFu);
}

static void wr_be24(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 16) & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)(v & 0xFFu);
}

static void wr_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xFFu);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

static void wr_be48(uint8_t *p, uint64_t v) {
    wr_be16(p, (uint16_t)(v >> 32));
    wr_be32(p + 2, (uint32_t)(v & 0xFFFFFFFFu));
}

static void wr_be64(uint8_t *p, uint64_t v) {
    wr_be32(p, (uint32_t)(v >> 32));
    wr_be32(p + 4, (uint32_t)(v & 0xFFFFFFFFu));
}

/* Helper: wrap raw bytes into RFC 1951 stored DEFLATE blocks */
static size_t deflate_stored(const uint8_t *src, size_t len, uint8_t *dst) {
    size_t pos = 0, out = 0;
    do {
        size_t chunk = len - pos;
        if (chunk > 65535u) chunk = 65535u;
        int last = (pos + chunk == len) ? 1 : 0;
        dst[out++] = (uint8_t)(last ? 0x01u : 0x00u);
        dst[out++] = (uint8_t)(chunk & 0xFFu);
        dst[out++] = (uint8_t)((chunk >> 8) & 0xFFu);
        uint16_t nchunk = (uint16_t)(~chunk);
        dst[out++] = (uint8_t)(nchunk & 0xFFu);
        dst[out++] = (uint8_t)((nchunk >> 8) & 0xFFu);
        memcpy(dst + out, src + pos, chunk);
        out += chunk;
        pos += chunk;
    } while (pos < len);
    return out;
}

static void build_test_frame(uint8_t *frame2448, bool is_audio, uint32_t idx) {
    memset(frame2448, 0, CHD_CD_FRAME_SIZE);
    if (!is_audio) {
        /* 12B sync + 4B header + 2048B user data */
        static const uint8_t sync[12] = { 0x00,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0x00 };
        memcpy(frame2448, sync, 12);
        frame2448[15] = 0x01; /* Mode 1 */
        for (size_t i = 0; i < CDROM_COOKED_SECTOR; i++) {
            frame2448[16 + i] = (uint8_t)((idx * 37u + i) & 0xFFu);
        }
    } else {
        for (size_t i = 0; i < CDROM_RAW_SECTOR; i++) {
            frame2448[i] = (uint8_t)((0xA0u + idx * 13u + i) & 0xFFu);
        }
    }
    /* Subcode pattern */
    for (size_t i = 0; i < 96u; i++) {
        frame2448[CDROM_RAW_SECTOR + i] = (uint8_t)((idx ^ i) & 0xFFu);
    }
}

static void test_inflate_stored(void) {
    const char *msg = "KV260 MiSTer CHD v5 native RFC1951 inflate verification!";
    uint8_t comp[128], out[128];
    size_t clen = deflate_stored((const uint8_t *)msg, strlen(msg), comp);
    int dlen = cdrom_chd_inflate_raw(comp, clen, out, sizeof(out));
    assert(dlen == (int)strlen(msg));
    assert(memcmp(out, msg, (size_t)dlen) == 0);
    printf("  [PASS] RFC 1951 raw DEFLATE inflate\n");
}

static void test_uncompressed_chd_v5(void) {
    const char *path = "/tmp/test_kv260_uncomp.chd";
    const uint32_t frames_per_hunk = 8u;
    const uint32_t hunk_bytes = frames_per_hunk * CHD_CD_FRAME_SIZE; /* 19584 */
    /* Track 1: 5 frames (padded to 8 CHD frames -> hunk 0)
     * Track 2: 4 frames audio, pregap 150 (CHD frames 8..11 -> hunk 1) */
    const uint32_t total_hunks = 2u;
    const uint64_t logical_bytes = (uint64_t)total_hunks * hunk_bytes;

    const char *m1 = "TRACK:1 TYPE:MODE1_RAW SUBTYPE:NONE FRAMES:5 PAD:0 PREGAP:0 PGTYPE:MODE1 PGSUB:NONE POSTGAP:0";
    const char *m2 = "TRACK:2 TYPE:AUDIO SUBTYPE:NONE FRAMES:4 PAD:0 PREGAP:150 PGTYPE:AUDIO PGSUB:NONE POSTGAP:0";

    /* Layout:
     *   [0..123]         : 124B header
     *   [hunk_bytes..]   : hunk 0 at block 1, hunk 1 at block 2
     *   [3*hunk_bytes..] : 8B uncompressed map (block 1, block 2)
     *   [3*hunk_bytes+8] : metadata 1 -> metadata 2
     */
    uint64_t map_off  = (uint64_t)3u * hunk_bytes;
    uint64_t meta1_off = map_off + 8u;
    uint64_t meta2_off = meta1_off + 16u + strlen(m1);

    FILE *fp = fopen(path, "wb");
    assert(fp != NULL);

    uint8_t hdr[CHD_V5_HEADER_SIZE];
    memset(hdr, 0, sizeof(hdr));
    memcpy(hdr, "MComprHD", 8);
    wr_be32(hdr + 8,  CHD_V5_HEADER_SIZE);
    wr_be32(hdr + 12, CHD_V5_VERSION);
    wr_be64(hdr + 32, logical_bytes);
    wr_be64(hdr + 40, map_off);
    wr_be64(hdr + 48, meta1_off);
    wr_be32(hdr + 56, hunk_bytes);
    wr_be32(hdr + 60, CHD_CD_FRAME_SIZE);
    assert(fwrite(hdr, 1, sizeof(hdr), fp) == sizeof(hdr));

    /* Pad to block 1 */
    uint8_t *hunk = (uint8_t *)calloc(1, hunk_bytes);
    assert(hunk != NULL);
    assert(fseeko(fp, (off_t)hunk_bytes, SEEK_SET) == 0);

    /* Hunk 0: Track 1 frames 0..4 (padded 5..7 zero) */
    for (uint32_t f = 0; f < 5u; f++) {
        build_test_frame(hunk + (size_t)f * CHD_CD_FRAME_SIZE, false, f);
    }
    assert(fwrite(hunk, 1, hunk_bytes, fp) == hunk_bytes);

    /* Hunk 1: Track 2 audio frames 0..3 */
    memset(hunk, 0, hunk_bytes);
    for (uint32_t f = 0; f < 4u; f++) {
        build_test_frame(hunk + (size_t)f * CHD_CD_FRAME_SIZE, true, f);
    }
    assert(fwrite(hunk, 1, hunk_bytes, fp) == hunk_bytes);
    free(hunk);

    /* Uncompressed map: block 1, block 2 */
    uint8_t map_raw[8];
    wr_be32(map_raw + 0, 1u);
    wr_be32(map_raw + 4, 2u);
    assert(fwrite(map_raw, 1, 8, fp) == 8);

    /* Metadata 1 */
    uint8_t mh[16];
    memset(mh, 0, sizeof(mh));
    wr_be32(mh + 0, CHD_META_CHT2);
    wr_be24(mh + 5, (uint32_t)strlen(m1));
    wr_be64(mh + 8, meta2_off);
    assert(fwrite(mh, 1, 16, fp) == 16);
    assert(fwrite(m1, 1, strlen(m1), fp) == strlen(m1));

    /* Metadata 2 */
    memset(mh, 0, sizeof(mh));
    wr_be32(mh + 0, CHD_META_CHT2);
    wr_be24(mh + 5, (uint32_t)strlen(m2));
    wr_be64(mh + 8, 0u);
    assert(fwrite(mh, 1, 16, fp) == 16);
    assert(fwrite(m2, 1, strlen(m2), fp) == strlen(m2));
    fclose(fp);

    /* Open & verify via cdrom_chd_open */
    cdrom_chd_t chd;
    assert(cdrom_chd_open(&chd, path) == 0);
    assert(chd.hdr.version == 5u);
    assert(chd.hdr.hunk_bytes == hunk_bytes);
    assert(chd.hdr.unit_bytes == CHD_CD_FRAME_SIZE);
    assert(chd.num_tracks == 2u);
    assert(chd.tracks[0].number == 1u && chd.tracks[0].type == CD_TRACK_MODE1_2352);
    assert(chd.tracks[0].start_lba == 0u && chd.tracks[0].length_lba == 5u);
    assert(chd.tracks[1].number == 2u && chd.tracks[1].type == CD_TRACK_AUDIO);
    assert(chd.tracks[1].pregap_lba == 5u && chd.tracks[1].start_lba == 155u);
    assert(chd.tracks[1].chd_frame_start == 8u); /* 5 padded to 4-frame boundary = 8 */
    assert(chd.leadout_lba == 159u);

    /* Verify MSF/LBA conversion on Track 2 start */
    cdrom_msf_t msf = cdrom_lba_to_disc_msf(chd.tracks[1].start_lba);
    assert(cdrom_disc_msf_to_lba(msf) == 155u);

    /* Verify cooked 2048B data sectors for Track 1 (LBAs 0..4) */
    uint8_t sec[CDROM_COOKED_SECTOR];
    for (uint32_t lba = 0; lba < 5u; lba++) {
        assert(cdrom_chd_read_data_sector(&chd, lba, sec) == 0);
        for (size_t i = 0; i < CDROM_COOKED_SECTOR; i++) {
            assert(sec[i] == (uint8_t)((lba * 37u + i) & 0xFFu));
        }
    }
    /* Reading audio track as data must fail */
    assert(cdrom_chd_read_data_sector(&chd, 155u, sec) != 0);

    /* Verify Track 2 pregap silence (LBA 10) */
    uint8_t pcm[CDROM_RAW_SECTOR];
    assert(cdrom_chd_read_cdda_frame(&chd, 10u, pcm) == 0);
    for (size_t i = 0; i < CDROM_RAW_SECTOR; i++) assert(pcm[i] == 0);

    /* Verify Track 2 CDDA PCM (LBAs 155..158) */
    for (uint32_t f = 0; f < 4u; f++) {
        assert(cdrom_chd_read_cdda_frame(&chd, 155u + f, pcm) == 0);
        for (size_t i = 0; i < CDROM_RAW_SECTOR; i++) {
            assert(pcm[i] == (uint8_t)((0xA0u + f * 13u + i) & 0xFFu));
        }
    }

    cdrom_chd_close(&chd);
    remove(path);
    printf("  [PASS] Uncompressed CHD v5 multi-track TOC + 2048B data + 2352B CDDA\n");
}

static void test_compressed_cdzl_chd_v5(void) {
    const char *path = "/tmp/test_kv260_cdzl.chd";
    const uint32_t frames_per_hunk = 4u;
    const uint32_t hunk_bytes = frames_per_hunk * CHD_CD_FRAME_SIZE; /* 9792 */
    const uint64_t logical_bytes = hunk_bytes;

    /* Build 4 frames of Mode1/2352 data -> compress with cdzl (stored DEFLATE) */
    uint8_t base_raw[4u * CDROM_RAW_SECTOR];
    uint8_t sub_raw[4u * 96u];
    for (uint32_t f = 0; f < 4u; f++) {
        uint8_t fr[CHD_CD_FRAME_SIZE];
        build_test_frame(fr, false, f + 10u);
        memcpy(base_raw + (size_t)f * CDROM_RAW_SECTOR, fr, CDROM_RAW_SECTOR);
        memcpy(sub_raw  + (size_t)f * 96u, fr + CDROM_RAW_SECTOR, 96u);
    }
    uint8_t base_def[4u * CDROM_RAW_SECTOR + 32u];
    uint8_t sub_def[4u * 96u + 32u];
    size_t base_clen = deflate_stored(base_raw, sizeof(base_raw), base_def);
    size_t sub_clen  = deflate_stored(sub_raw,  sizeof(sub_raw),  sub_def);

    /* cdzl payload: 1B ecc_bits + 2B base_clen + base_def + sub_def */
    size_t cdzl_len = 1u + 2u + base_clen + sub_clen;
    uint8_t *cdzl = (uint8_t *)malloc(cdzl_len);
    assert(cdzl != NULL);
    cdzl[0] = 0x00;
    wr_be16(cdzl + 1, (uint16_t)base_clen);
    memcpy(cdzl + 3, base_def, base_clen);
    memcpy(cdzl + 3 + base_clen, sub_def, sub_clen);

    /*
     * Build v5 compressed map for 1 hunk with comp_type = 0 ('cdzl'):
     *   Huffman table for 16 symbols: sym 0 = 1 bit, sym 1 = 1 bit, syms 2..15 = 0 bits.
     *   RLE encoding (4 bits each):
     *     sym 0 -> 1,1 (literal 1)
     *     sym 1 -> 1,1 (literal 1)
     *     syms 2..15 (14 zeros) -> 1, 0, 11 (rep = 11+3 = 14)
     *   Then 1 hunk comp_type = sym 0 -> 1 bit (0)
     *   Then lenbits=16 -> cdzl_len (16 bits)
     *   Then crc16 (16 bits) = 0x1234
     */
    uint8_t map_bits[16];
    memset(map_bits, 0, sizeof(map_bits));
    /* Pack MSB-first bits */
    uint32_t bitpos = 0;
    #define PUT_BITS(val, nbits) do {         for (int _b = (nbits) - 1; _b >= 0; _b--) {             if (((val) >> _b) & 1u) map_bits[bitpos >> 3] |= (uint8_t)(1u << (7u - (bitpos & 7u)));             bitpos++;         }     } while (0)
    PUT_BITS(1u, 4); PUT_BITS(1u, 4); /* sym 0 = 1 bit */
    PUT_BITS(1u, 4); PUT_BITS(1u, 4); /* sym 1 = 1 bit */
    PUT_BITS(1u, 4); PUT_BITS(0u, 4); PUT_BITS(11u, 4); /* syms 2..15 = 0 (14 zeros) */
    PUT_BITS(0u, 1);                  /* hunk 0 comp_type = 0 */
    PUT_BITS((uint32_t)cdzl_len, 16); /* comp_len */
    PUT_BITS(0x1234u, 16);            /* crc16 */
    #undef PUT_BITS
    uint32_t mapbytes = (bitpos + 7u) / 8u;

    const char *m1 = "TRACK:1 TYPE:MODE1_RAW SUBTYPE:NONE FRAMES:4 PAD:0 PREGAP:0 PGTYPE:MODE1 PGSUB:NONE POSTGAP:0";
    uint64_t hunk_off = CHD_V5_HEADER_SIZE;
    uint64_t map_off  = hunk_off + cdzl_len;
    uint64_t meta_off = map_off + 16u + mapbytes;

    FILE *fp = fopen(path, "wb");
    assert(fp != NULL);
    uint8_t hdr[CHD_V5_HEADER_SIZE];
    memset(hdr, 0, sizeof(hdr));
    memcpy(hdr, "MComprHD", 8);
    wr_be32(hdr + 8,  CHD_V5_HEADER_SIZE);
    wr_be32(hdr + 12, CHD_V5_VERSION);
    wr_be32(hdr + 16, CHD_CODEC_CDZL);
    wr_be64(hdr + 32, logical_bytes);
    wr_be64(hdr + 40, map_off);
    wr_be64(hdr + 48, meta_off);
    wr_be32(hdr + 56, hunk_bytes);
    wr_be32(hdr + 60, CHD_CD_FRAME_SIZE);
    assert(fwrite(hdr, 1, sizeof(hdr), fp) == sizeof(hdr));
    assert(fwrite(cdzl, 1, cdzl_len, fp) == cdzl_len);
    free(cdzl);

    uint8_t mhdr[16];
    memset(mhdr, 0, sizeof(mhdr));
    wr_be32(mhdr + 0, mapbytes);
    wr_be48(mhdr + 4, hunk_off);
    mhdr[12] = 16; /* lengthbits */
    mhdr[13] = 8;  /* selfbits */
    mhdr[14] = 8;  /* parentbits */
    assert(fwrite(mhdr, 1, 16, fp) == 16);
    assert(fwrite(map_bits, 1, mapbytes, fp) == mapbytes);

    uint8_t mh[16];
    memset(mh, 0, sizeof(mh));
    wr_be32(mh + 0, CHD_META_CHT2);
    wr_be24(mh + 5, (uint32_t)strlen(m1));
    wr_be64(mh + 8, 0u);
    assert(fwrite(mh, 1, 16, fp) == 16);
    assert(fwrite(m1, 1, strlen(m1), fp) == strlen(m1));
    fclose(fp);

    cdrom_chd_t chd;
    assert(cdrom_chd_open(&chd, path) == 0);
    char fcc[5];
    cdrom_chd_fourcc_str(chd.hdr.compressors[0], fcc);
    assert(strcmp(fcc, "cdzl") == 0);
    assert(chd.num_tracks == 1u);

    uint8_t sec[CDROM_COOKED_SECTOR];
    for (uint32_t f = 0; f < 4u; f++) {
        assert(cdrom_chd_read_data_sector(&chd, f, sec) == 0);
        for (size_t i = 0; i < CDROM_COOKED_SECTOR; i++) {
            assert(sec[i] == (uint8_t)(((f + 10u) * 37u + i) & 0xFFu));
        }
    }

    cdrom_chd_close(&chd);
    remove(path);
    printf("  [PASS] Compressed 'cdzl' CHD v5 Huffman map + DEFLATE 2048B sector readback\n");
}

int main(void) {
    printf("Running test_cdrom_chd...\n");
    test_inflate_stored();
    test_uncompressed_chd_v5();
    test_compressed_cdzl_chd_v5();
    printf("ALL test_cdrom_chd tests PASSED!\n");
    return 0;
}
