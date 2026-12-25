/*
 * cdrom_chd.c - Native MAME CHD v5 CD-ROM reader (zero external dependencies).
 *
 * Implements:
 *   - Exact 124-byte MAME CHD v5 header parser (big-endian)
 *   - Metadata chain walker for CHT2 / CHTR / CHGD track tags -> MiSTer TOC
 *   - CHD v5 uncompressed (4B) & compressed (16B header + Huffman RLE) hunk map parser
 *   - Built-in RFC 1951 raw DEFLATE inflate (stored, fixed, and dynamic Huffman)
 *   - Uncompressed, 'zlib', and 'cdzl' (CD-ROM zlib data + subcode) hunk decoders
 *   - Cooked 2048-byte data sector and 2352-byte CDDA audio frame readback by LBA
 */
#include "cdrom_chd.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* ---------------- Big-Endian Helpers ---------------- */
static uint16_t rd_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t rd_be24(const uint8_t *p) {
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

static uint32_t rd_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static uint64_t rd_be48(const uint8_t *p) {
    return ((uint64_t)rd_be16(p) << 32) | (uint64_t)rd_be32(p + 2);
}

static uint64_t rd_be64(const uint8_t *p) {
    return ((uint64_t)rd_be32(p) << 32) | (uint64_t)rd_be32(p + 4);
}

void cdrom_chd_fourcc_str(uint32_t code, char out[5]) {
    if (code == 0) {
        memcpy(out, "none", 5);
        return;
    }
    out[0] = (char)((code >> 24) & 0xFFu);
    out[1] = (char)((code >> 16) & 0xFFu);
    out[2] = (char)((code >>  8) & 0xFFu);
    out[3] = (char)((code      ) & 0xFFu);
    for (int i = 0; i < 4; i++) {
        if (!isprint((unsigned char)out[i])) out[i] = '?';
    }
    out[4] = '\0';
}

/* ---------------- Built-in RFC 1951 Raw DEFLATE Inflate ---------------- */
typedef struct {
    const uint8_t *src;
    size_t         len;
    size_t         pos;
    uint32_t       bitbuf;
    int            bitcnt;
} inf_bits_t;

static int inf_need(inf_bits_t *b, int n) {
    while (b->bitcnt < n) {
        if (b->pos >= b->len) return -1;
        b->bitbuf |= (uint32_t)b->src[b->pos++] << b->bitcnt;
        b->bitcnt += 8;
    }
    return 0;
}

static int inf_get(inf_bits_t *b, int n) {
    if (n == 0) return 0;
    if (inf_need(b, n) != 0) return -1;
    int v = (int)(b->bitbuf & ((1u << n) - 1u));
    b->bitbuf >>= n;
    b->bitcnt -= n;
    return v;
}

typedef struct {
    int count[16];
    int symbol[288];
} inf_huff_t;

static int inf_build_huff(inf_huff_t *h, const uint8_t *lengths, int n) {
    int offs[16];
    memset(h->count, 0, sizeof(h->count));
    for (int i = 0; i < n; i++) {
        if (lengths[i] > 15) return -1;
        h->count[lengths[i]]++;
    }
    if (h->count[0] == n) return 0;
    int left = 1;
    for (int len = 1; len <= 15; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return -1;
    }
    offs[1] = 0;
    for (int len = 1; len < 15; len++) {
        offs[len + 1] = offs[len] + h->count[len];
    }
    for (int sym = 0; sym < n; sym++) {
        if (lengths[sym] != 0) {
            h->symbol[offs[lengths[sym]]++] = sym;
        }
    }
    return 0;
}

static int inf_decode(inf_bits_t *b, const inf_huff_t *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++) {
        int bit = inf_get(b, 1);
        if (bit < 0) return -1;
        code |= bit;
        int cnt = h->count[len];
        if (code - cnt < first) {
            return h->symbol[index + (code - first)];
        }
        index += cnt;
        first += cnt;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static int inf_codes(inf_bits_t *b, const inf_huff_t *lencode, const inf_huff_t *distcode,
                     uint8_t *dst, size_t dst_cap, size_t *out_pos) {
    static const uint16_t lens[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const uint8_t lext[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const uint16_t dists[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
        8193, 12289, 16385, 24577
    };
    static const uint8_t dext[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };

    for (;;) {
        int sym = inf_decode(b, lencode);
        if (sym < 0) return -1;
        if (sym < 256) {
            if (*out_pos >= dst_cap) return -1;
            dst[(*out_pos)++] = (uint8_t)sym;
        } else if (sym == 256) {
            return 0;
        } else {
            sym -= 257;
            if (sym >= 29) return -1;
            int ex = inf_get(b, lext[sym]);
            if (ex < 0) return -1;
            size_t len = (size_t)lens[sym] + (size_t)ex;
            int dsym = inf_decode(b, distcode);
            if (dsym < 0 || dsym >= 30) return -1;
            int dex = inf_get(b, dext[dsym]);
            if (dex < 0) return -1;
            size_t dist = (size_t)dists[dsym] + (size_t)dex;
            if (dist == 0 || dist > *out_pos || *out_pos + len > dst_cap) return -1;
            for (size_t i = 0; i < len; i++) {
                dst[*out_pos] = dst[*out_pos - dist];
                (*out_pos)++;
            }
        }
    }
}

int cdrom_chd_inflate_raw(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap) {
    inf_bits_t b = { src, src_len, 0, 0, 0 };
    size_t out_pos = 0;
    int last = 0;

    while (!last) {
        last = inf_get(&b, 1);
        int type = inf_get(&b, 2);
        if (last < 0 || type < 0) return -1;

        if (type == 0) {
            /* Stored (uncompressed) block */
            b.bitbuf = 0;
            b.bitcnt = 0;
            if (b.pos + 4 > b.len) return -1;
            uint16_t blen  = (uint16_t)(b.src[b.pos] | ((uint16_t)b.src[b.pos + 1] << 8));
            uint16_t nblen = (uint16_t)(b.src[b.pos + 2] | ((uint16_t)b.src[b.pos + 3] << 8));
            b.pos += 4;
            if ((((unsigned)blen ^ (unsigned)nblen) & 0xFFFFu) != 0xFFFFu) return -1;
            if (b.pos + blen > b.len || out_pos + blen > dst_cap) return -1;
            memcpy(dst + out_pos, b.src + b.pos, blen);
            b.pos += blen;
            out_pos += blen;
        } else if (type == 1) {
            /* Fixed Huffman block */
            uint8_t lengths[288];
            inf_huff_t lencode, distcode;
            int i = 0;
            for (; i < 144; i++) lengths[i] = 8;
            for (; i < 256; i++) lengths[i] = 9;
            for (; i < 280; i++) lengths[i] = 7;
            for (; i < 288; i++) lengths[i] = 8;
            if (inf_build_huff(&lencode, lengths, 288) != 0) return -1;
            for (i = 0; i < 30; i++) lengths[i] = 5;
            if (inf_build_huff(&distcode, lengths, 30) != 0) return -1;
            if (inf_codes(&b, &lencode, &distcode, dst, dst_cap, &out_pos) != 0) return -1;
        } else if (type == 2) {
            /* Dynamic Huffman block */
            static const uint8_t order[19] = {
                16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
            };
            int nlen  = inf_get(&b, 5) + 257;
            int ndist = inf_get(&b, 5) + 1;
            int ncode = inf_get(&b, 4) + 4;
            if (nlen > 286 || ndist > 30 || ncode > 19) return -1;
            uint8_t lengths[320];
            memset(lengths, 0, sizeof(lengths));
            for (int i = 0; i < ncode; i++) {
                int v = inf_get(&b, 3);
                if (v < 0) return -1;
                lengths[order[i]] = (uint8_t)v;
            }
            inf_huff_t codehuff;
            if (inf_build_huff(&codehuff, lengths, 19) != 0) return -1;
            int idx = 0;
            while (idx < nlen + ndist) {
                int sym = inf_decode(&b, &codehuff);
                if (sym < 0) return -1;
                if (sym < 16) {
                    lengths[idx++] = (uint8_t)sym;
                } else {
                    uint8_t val = 0;
                    int rep = 0;
                    if (sym == 16) {
                        if (idx == 0) return -1;
                        val = lengths[idx - 1];
                        rep = inf_get(&b, 2) + 3;
                    } else if (sym == 17) {
                        rep = inf_get(&b, 3) + 3;
                    } else {
                        rep = inf_get(&b, 7) + 11;
                    }
                    if (rep < 0 || idx + rep > nlen + ndist) return -1;
                    while (rep--) lengths[idx++] = val;
                }
            }
            inf_huff_t lencode, distcode;
            if (inf_build_huff(&lencode, lengths, nlen) != 0) return -1;
            if (inf_build_huff(&distcode, lengths + nlen, ndist) != 0) return -1;
            if (inf_codes(&b, &lencode, &distcode, dst, dst_cap, &out_pos) != 0) return -1;
        } else {
            return -1;
        }
    }
    return (int)out_pos;
}

/* ---------------- CHD v5 MSB Bitstream & Huffman Map Decoder ---------------- */
typedef struct {
    const uint8_t *buf;
    size_t         len;
    size_t         byte_pos;
    uint32_t       bitbuf;
    int            bitcnt;
} msb_bits_t;

static uint32_t msb_read(msb_bits_t *bs, int n) {
    if (n == 0) return 0;
    uint32_t out = 0;
    while (n > 0) {
        if (bs->bitcnt == 0) {
            uint8_t v = (bs->byte_pos < bs->len) ? bs->buf[bs->byte_pos++] : 0;
            bs->bitbuf = v;
            bs->bitcnt = 8;
        }
        int take = (n < bs->bitcnt) ? n : bs->bitcnt;
        out = (out << take) | ((bs->bitbuf >> (bs->bitcnt - take)) & ((1u << take) - 1u));
        bs->bitcnt -= take;
        n -= take;
    }
    return out;
}

typedef struct {
    uint8_t  bits[16]; /* bit length per symbol (0..15) */
    uint16_t code[16];
    int      num_syms;
    int      max_bits;
} chd_huff16_t;

static int chd_huff_build(chd_huff16_t *h, int num_syms, int max_bits) {
    h->num_syms = num_syms;
    h->max_bits = max_bits;
    int counts[17];
    memset(counts, 0, sizeof(counts));
    for (int i = 0; i < num_syms; i++) {
        if (h->bits[i] > max_bits) return -1;
        counts[h->bits[i]]++;
    }
    counts[0] = 0; /* unused symbols do not consume Huffman codes */
    uint16_t next_code[17];
    uint16_t c = 0;
    next_code[0] = 0;
    for (int b = 1; b <= max_bits; b++) {
        c = (uint16_t)((c + counts[b - 1]) << 1);
        next_code[b] = c;
    }
    for (int i = 0; i < num_syms; i++) {
        if (h->bits[i] > 0) {
            h->code[i] = next_code[h->bits[i]]++;
        } else {
            h->code[i] = 0;
        }
    }
    return 0;
}

static int chd_huff_import_rle(chd_huff16_t *h, msb_bits_t *bs, int num_syms, int max_bits) {
    memset(h->bits, 0, sizeof(h->bits));
    int cur = 0;
    while (cur < num_syms) {
        uint32_t v = msb_read(bs, 4);
        if (v != 1) {
            h->bits[cur++] = (uint8_t)v;
        } else {
            uint32_t v2 = msb_read(bs, 4);
            if (v2 == 1) {
                h->bits[cur++] = 1;
            } else {
                uint32_t rep = msb_read(bs, 4) + 3;
                while (rep-- && cur < num_syms) {
                    h->bits[cur++] = (uint8_t)v2;
                }
            }
        }
    }
    return chd_huff_build(h, num_syms, max_bits);
}

static int chd_huff_decode(const chd_huff16_t *h, msb_bits_t *bs) {
    uint16_t acc = 0;
    for (int len = 1; len <= h->max_bits; len++) {
        acc = (uint16_t)((acc << 1) | msb_read(bs, 1));
        for (int s = 0; s < h->num_syms; s++) {
            if (h->bits[s] == len && h->code[s] == acc) {
                return s;
            }
        }
    }
    return -1;
}

/* CHD v5 map compression enum (from MAME chd.h) */
enum {
    CHD_MAP_COMP_0      = 0,
    CHD_MAP_COMP_1      = 1,
    CHD_MAP_COMP_2      = 2,
    CHD_MAP_COMP_3      = 3,
    CHD_MAP_COMP_NONE   = 4,
    CHD_MAP_COMP_SELF   = 5,
    CHD_MAP_COMP_PARENT = 6,
    CHD_MAP_COMP_RLE_SM = 7,
    CHD_MAP_COMP_RLE_LG = 8,
    CHD_MAP_COMP_SELF0  = 9,
    CHD_MAP_COMP_SELF1  = 10,
    CHD_MAP_COMP_PAR0   = 11,
    CHD_MAP_COMP_PAR1   = 12,
    CHD_MAP_COMP_MINI   = 13 /* internal normalized tag */
};

static int chd_parse_map(cdrom_chd_t *chd) {
    uint32_t n = chd->hdr.total_hunks;
    if (n == 0 || n > 4000000u) return -1;
    chd->map = (chd_map_entry_t *)calloc(n, sizeof(chd_map_entry_t));
    if (!chd->map) return -1;

    if (fseeko(chd->fp, (off_t)chd->hdr.map_offset, SEEK_SET) != 0) return -1;

    if (chd->hdr.compressors[0] == CHD_CODEC_NONE) {
        /* Uncompressed CHD v5: array of 4-byte big-endian hunk block indices */
        uint8_t *raw = (uint8_t *)malloc((size_t)n * 4u);
        if (!raw) return -1;
        if (fread(raw, 4u, n, chd->fp) != n) { free(raw); return -1; }
        for (uint32_t i = 0; i < n; i++) {
            uint32_t blk = rd_be32(raw + (size_t)i * 4u);
            chd->map[i].comp_type = CHD_MAP_COMP_NONE;
            chd->map[i].comp_len  = chd->hdr.hunk_bytes;
            chd->map[i].offset    = (uint64_t)blk * (uint64_t)chd->hdr.hunk_bytes;
            chd->map[i].crc16     = 0;
        }
        free(raw);
        return 0;
    }

    /* Compressed CHD v5: 16-byte compressed map header */
    uint8_t mhdr[16];
    if (fread(mhdr, 1, 16, chd->fp) != 16) return -1;
    uint32_t mapbytes   = rd_be32(mhdr + 0);
    uint64_t firstoffs  = rd_be48(mhdr + 4);
    uint8_t  lenbits    = mhdr[12];
    uint8_t  selfbits   = mhdr[13];
    uint8_t  parentbits = mhdr[14];
    if (mapbytes == 0 || mapbytes > 64u * 1024u * 1024u) return -1;

    uint8_t *mbuf = (uint8_t *)malloc(mapbytes);
    if (!mbuf) return -1;
    if (fread(mbuf, 1, mapbytes, chd->fp) != mapbytes) { free(mbuf); return -1; }

    msb_bits_t bs = { mbuf, mapbytes, 0, 0, 0 };
    chd_huff16_t huff;
    if (chd_huff_import_rle(&huff, &bs, 16, 8) != 0) { free(mbuf); return -1; }

    /* Pass 1: decode compression type stream (with RLE) */
    uint8_t lastcomp = 0;
    uint32_t repcount = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (repcount > 0) {
            chd->map[i].comp_type = lastcomp;
            repcount--;
            continue;
        }
        int val = chd_huff_decode(&huff, &bs);
        if (val < 0) { free(mbuf); return -1; }
        if (val == CHD_MAP_COMP_RLE_SM) {
            chd->map[i].comp_type = lastcomp;
            repcount = 2u + (uint32_t)chd_huff_decode(&huff, &bs);
        } else if (val == CHD_MAP_COMP_RLE_LG) {
            chd->map[i].comp_type = lastcomp;
            uint32_t hi = (uint32_t)chd_huff_decode(&huff, &bs);
            uint32_t lo = (uint32_t)chd_huff_decode(&huff, &bs);
            repcount = 2u + 16u + (hi << 4) + lo;
        } else {
            chd->map[i].comp_type = (uint8_t)val;
            lastcomp = (uint8_t)val;
        }
    }

    /* Pass 2: decode lengths, offsets, and CRCs */
    uint64_t curoffs = firstoffs;
    uint32_t last_self = 0;
    uint64_t last_parent = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t ct = chd->map[i].comp_type;
        if (ct <= CHD_MAP_COMP_3) {
            uint32_t clen = msb_read(&bs, lenbits);
            chd->map[i].comp_len = clen;
            chd->map[i].offset   = curoffs;
            chd->map[i].crc16    = (uint16_t)msb_read(&bs, 16);
            curoffs += clen;
        } else if (ct == CHD_MAP_COMP_NONE) {
            chd->map[i].comp_len = chd->hdr.hunk_bytes;
            chd->map[i].offset   = curoffs;
            chd->map[i].crc16    = (uint16_t)msb_read(&bs, 16);
            curoffs += chd->hdr.hunk_bytes;
        } else if (ct == CHD_MAP_COMP_SELF) {
            last_self = msb_read(&bs, selfbits);
            chd->map[i].comp_len = 0;
            chd->map[i].offset   = last_self;
        } else if (ct == CHD_MAP_COMP_SELF0) {
            chd->map[i].comp_type = CHD_MAP_COMP_SELF;
            chd->map[i].offset    = last_self;
        } else if (ct == CHD_MAP_COMP_SELF1) {
            chd->map[i].comp_type = CHD_MAP_COMP_SELF;
            chd->map[i].offset    = ++last_self;
        } else if (ct == CHD_MAP_COMP_PARENT) {
            last_parent = msb_read(&bs, parentbits);
            chd->map[i].offset = last_parent;
        } else if (ct == CHD_MAP_COMP_PAR0) {
            chd->map[i].comp_type = CHD_MAP_COMP_PARENT;
            chd->map[i].offset    = last_parent;
        } else if (ct == CHD_MAP_COMP_PAR1) {
            chd->map[i].comp_type = CHD_MAP_COMP_PARENT;
            last_parent += chd->hdr.hunk_bytes / chd->hdr.unit_bytes;
            chd->map[i].offset = last_parent;
        }
    }

    free(mbuf);
    return 0;
}

/* ---------------- Metadata Chain & TOC Parser ---------------- */
static bool parse_kv_uint(const char *s, const char *key, uint32_t *out) {
    const char *p = strstr(s, key);
    if (!p) return false;
    p += strlen(key);
    if (!isdigit((unsigned char)*p)) return false;
    *out = (uint32_t)strtoul(p, NULL, 10);
    return true;
}

static bool parse_kv_str(const char *s, const char *key, char *out, size_t cap) {
    const char *p = strstr(s, key);
    if (!p) return false;
    p += strlen(key);
    size_t i = 0;
    while (p[i] && !isspace((unsigned char)p[i]) && i + 1 < cap) {
        out[i] = p[i];
        i++;
    }
    out[i] = '\0';
    return i > 0;
}

static cdrom_track_type_t map_chd_track_type(const char *tstr, uint16_t *sector_size) {
    if (strcmp(tstr, "AUDIO") == 0) {
        *sector_size = 2352u;
        return CD_TRACK_AUDIO;
    }
    if (strcmp(tstr, "MODE1") == 0) {
        *sector_size = 2048u;
        return CD_TRACK_MODE1_2048;
    }
    if (strcmp(tstr, "MODE1_RAW") == 0) {
        *sector_size = 2352u;
        return CD_TRACK_MODE1_2352;
    }
    /* MODE2 / MODE2_RAW / MODE2_FORM1 / MODE2_FORM_MIX */
    *sector_size = 2352u;
    return CD_TRACK_MODE2_2352;
}

static int chd_parse_metadata(cdrom_chd_t *chd) {
    uint64_t next = chd->hdr.meta_offset;
    uint32_t cur_lba = 0;
    uint32_t cur_chd_frame = 0;
    unsigned safety = 0;

    while (next != 0 && safety++ < 256u) {
        if (fseeko(chd->fp, (off_t)next, SEEK_SET) != 0) return -1;
        uint8_t mhdr[16];
        if (fread(mhdr, 1, 16, chd->fp) != 16) return -1;
        uint32_t tag   = rd_be32(mhdr + 0);
        uint32_t mlen  = rd_be24(mhdr + 5);
        next           = rd_be64(mhdr + 8);

        if ((tag == CHD_META_CHT2 || tag == CHD_META_CHTR || tag == CHD_META_CHGD) &&
            chd->num_tracks < CDROM_MAX_TRACKS && mlen > 0 && mlen < 1024u) {
            char buf[1024];
            if (fread(buf, 1, mlen, chd->fp) != mlen) return -1;
            buf[mlen] = '\0';

            uint32_t trk_no = 0, frames = 0, pregap = 0, postgap = 0;
            char tstr[32] = "MODE1_RAW";
            if (!parse_kv_uint(buf, "TRACK:", &trk_no) ||
                !parse_kv_uint(buf, "FRAMES:", &frames)) {
                continue;
            }
            parse_kv_str(buf, "TYPE:", tstr, sizeof(tstr));
            parse_kv_uint(buf, "PREGAP:", &pregap);
            parse_kv_uint(buf, "POSTGAP:", &postgap);

            chd_track_t *tr = &chd->tracks[chd->num_tracks++];
            memset(tr, 0, sizeof(*tr));
            tr->number          = (uint8_t)trk_no;
            tr->type            = map_chd_track_type(tstr, &tr->sector_size);
            tr->pregap          = pregap;
            tr->postgap         = postgap;
            tr->pregap_lba      = cur_lba;
            tr->start_lba       = cur_lba + pregap;
            tr->length_lba      = frames;
            tr->chd_frame_start = cur_chd_frame;

            cur_lba += pregap + frames + postgap;
            /* MAME pads each track in the CHD frame stream to a 4-frame boundary */
            uint32_t padded = (frames + (CHD_CD_TRACK_PADDING - 1u)) & ~(CHD_CD_TRACK_PADDING - 1u);
            cur_chd_frame += padded;
        }
    }
    chd->leadout_lba = cur_lba;
    return 0;
}

/* ---------------- Hunk Reader & Decompressor ---------------- */
static int chd_read_hunk(cdrom_chd_t *chd, uint32_t hunk_idx) {
    if (hunk_idx >= chd->hdr.total_hunks) return -1;
    if (chd->cache_valid && chd->cached_hunk == hunk_idx) return 0;

    /* Follow SELF redirects (bounded) */
    uint32_t cur = hunk_idx;
    for (int hop = 0; hop < 8; hop++) {
        if (chd->map[cur].comp_type == CHD_MAP_COMP_SELF) {
            cur = (uint32_t)chd->map[cur].offset;
            if (cur >= chd->hdr.total_hunks) return -1;
        } else {
            break;
        }
    }

    const chd_map_entry_t *e = &chd->map[cur];
    uint32_t hbytes = chd->hdr.hunk_bytes;

    if (e->comp_type == CHD_MAP_COMP_NONE) {
        if (e->offset == 0 && chd->hdr.compressors[0] == CHD_CODEC_NONE) {
            memset(chd->hunk_buf, 0, hbytes);
        } else {
            if (fseeko(chd->fp, (off_t)e->offset, SEEK_SET) != 0) return -1;
            if (fread(chd->hunk_buf, 1, hbytes, chd->fp) != hbytes) return -1;
        }
        chd->cached_hunk = hunk_idx;
        chd->cache_valid = true;
        return 0;
    }

    if (e->comp_type <= CHD_MAP_COMP_3) {
        uint32_t codec = chd->hdr.compressors[e->comp_type];
        if (e->comp_len > chd->comp_buf_cap) {
            uint8_t *nb = (uint8_t *)realloc(chd->comp_buf, e->comp_len);
            if (!nb) return -1;
            chd->comp_buf = nb;
            chd->comp_buf_cap = e->comp_len;
        }
        if (fseeko(chd->fp, (off_t)e->offset, SEEK_SET) != 0) return -1;
        if (fread(chd->comp_buf, 1, e->comp_len, chd->fp) != e->comp_len) return -1;

        if (codec == CHD_CODEC_ZLIB) {
            int got = cdrom_chd_inflate_raw(chd->comp_buf, e->comp_len, chd->hunk_buf, hbytes);
            if (got != (int)hbytes) return -1;
            chd->cached_hunk = hunk_idx;
            chd->cache_valid = true;
            return 0;
        }

        if (codec == CHD_CODEC_CDZL) {
            /*
             * MAME cdzl layout:
             *   [ecc_bytes = (frames + 7)/8]
             *   [complen_base = 2 bytes if hbytes < 65536 else 3 bytes]
             *   [base_deflate: complen_base bytes -> frames * 2352]
             *   [sub_deflate: remaining bytes -> frames * 96 (optional if 0)]
             */
            uint32_t frames = hbytes / CHD_CD_FRAME_SIZE;
            if (frames == 0 || frames * CHD_CD_FRAME_SIZE != hbytes) return -1;
            uint32_t ecc_bytes = (frames + 7u) / 8u;
            uint32_t len_bytes = (hbytes < 65536u) ? 2u : 3u;
            if (e->comp_len < ecc_bytes + len_bytes) return -1;

            uint32_t base_clen = (len_bytes == 2u)
                ? rd_be16(chd->comp_buf + ecc_bytes)
                : rd_be24(chd->comp_buf + ecc_bytes);
            uint32_t hdr_sz = ecc_bytes + len_bytes;
            if (hdr_sz + base_clen > e->comp_len) return -1;

            size_t base_raw_sz = (size_t)frames * CDROM_RAW_SECTOR;
            size_t sub_raw_sz  = (size_t)frames * 96u;
            uint8_t *tmp = (uint8_t *)malloc(base_raw_sz + sub_raw_sz);
            if (!tmp) return -1;

            int got_base = cdrom_chd_inflate_raw(chd->comp_buf + hdr_sz, base_clen,
                                                 tmp, base_raw_sz);
            if (got_base != (int)base_raw_sz) { free(tmp); return -1; }

            uint32_t sub_clen = e->comp_len - (hdr_sz + base_clen);
            if (sub_clen > 0) {
                int got_sub = cdrom_chd_inflate_raw(chd->comp_buf + hdr_sz + base_clen,
                                                    sub_clen, tmp + base_raw_sz, sub_raw_sz);
                if (got_sub < 0) memset(tmp + base_raw_sz, 0, sub_raw_sz);
            } else {
                memset(tmp + base_raw_sz, 0, sub_raw_sz);
            }

            /* Re-interleave 2352B frame data + 96B subcode into hunk_buf */
            for (uint32_t f = 0; f < frames; f++) {
                memcpy(chd->hunk_buf + (size_t)f * CHD_CD_FRAME_SIZE,
                       tmp + (size_t)f * CDROM_RAW_SECTOR, CDROM_RAW_SECTOR);
                memcpy(chd->hunk_buf + (size_t)f * CHD_CD_FRAME_SIZE + CDROM_RAW_SECTOR,
                       tmp + base_raw_sz + (size_t)f * 96u, 96u);
            }
            free(tmp);
            chd->cached_hunk = hunk_idx;
            chd->cache_valid = true;
            return 0;
        }
    }

    return -1;
}

/* ---------------- Public API ---------------- */
int cdrom_chd_open(cdrom_chd_t *chd, const char *path) {
    if (!chd || !path) return -1;
    memset(chd, 0, sizeof(*chd));

    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;
    chd->fp = fp;
    snprintf(chd->path, sizeof(chd->path), "%s", path);

    uint8_t raw[CHD_V5_HEADER_SIZE];
    if (fread(raw, 1, CHD_V5_HEADER_SIZE, fp) != CHD_V5_HEADER_SIZE) {
        cdrom_chd_close(chd);
        return -1;
    }
    if (memcmp(raw, "MComprHD", 8) != 0) {
        cdrom_chd_close(chd);
        return -2;
    }

    chd->hdr.header_len    = rd_be32(raw + 8);
    chd->hdr.version       = rd_be32(raw + 12);
    if (chd->hdr.version != CHD_V5_VERSION || chd->hdr.header_len != CHD_V5_HEADER_SIZE) {
        cdrom_chd_close(chd);
        return -3;
    }

    for (int i = 0; i < 4; i++) {
        chd->hdr.compressors[i] = rd_be32(raw + 16 + i * 4);
    }
    chd->hdr.logical_bytes = rd_be64(raw + 32);
    chd->hdr.map_offset    = rd_be64(raw + 40);
    chd->hdr.meta_offset   = rd_be64(raw + 48);
    chd->hdr.hunk_bytes    = rd_be32(raw + 56);
    chd->hdr.unit_bytes    = rd_be32(raw + 60);
    memcpy(chd->hdr.raw_sha1,    raw + 64, 20);
    memcpy(chd->hdr.sha1,        raw + 84, 20);
    memcpy(chd->hdr.parent_sha1, raw + 104, 20);

    if (chd->hdr.hunk_bytes == 0 || chd->hdr.unit_bytes == 0 ||
        (chd->hdr.hunk_bytes % chd->hdr.unit_bytes) != 0 ||
        chd->hdr.hunk_bytes > 1024u * 1024u) {
        cdrom_chd_close(chd);
        return -4;
    }

    chd->hdr.total_hunks = (uint32_t)((chd->hdr.logical_bytes + chd->hdr.hunk_bytes - 1u) /
                                      chd->hdr.hunk_bytes);

    chd->hunk_buf = (uint8_t *)malloc(chd->hdr.hunk_bytes);
    if (!chd->hunk_buf) {
        cdrom_chd_close(chd);
        return -5;
    }

    if (chd_parse_metadata(chd) != 0 || chd_parse_map(chd) != 0) {
        cdrom_chd_close(chd);
        return -6;
    }

    return 0;
}

void cdrom_chd_close(cdrom_chd_t *chd) {
    if (!chd) return;
    if (chd->fp) fclose(chd->fp);
    free(chd->map);
    free(chd->hunk_buf);
    free(chd->comp_buf);
    memset(chd, 0, sizeof(*chd));
}

const chd_track_t *cdrom_chd_find_track(const cdrom_chd_t *chd, uint32_t lba) {
    if (!chd) return NULL;
    for (unsigned i = 0; i < chd->num_tracks; i++) {
        const chd_track_t *tr = &chd->tracks[i];
        uint32_t end_lba = tr->start_lba + tr->length_lba;
        if (lba >= tr->pregap_lba && lba < end_lba) {
            return tr;
        }
    }
    return NULL;
}

static int chd_read_unit_ptr(cdrom_chd_t *chd, const chd_track_t *tr, uint32_t lba,
                             const uint8_t **out_ptr) {
    uint32_t rel_frame = lba - tr->start_lba;
    uint32_t chd_frame = tr->chd_frame_start + rel_frame;
    uint32_t frames_per_hunk = chd->hdr.hunk_bytes / chd->hdr.unit_bytes;
    uint32_t hunk_idx = chd_frame / frames_per_hunk;
    uint32_t in_hunk  = chd_frame % frames_per_hunk;
    if (chd_read_hunk(chd, hunk_idx) != 0) return -1;
    *out_ptr = chd->hunk_buf + (size_t)in_hunk * chd->hdr.unit_bytes;
    return 0;
}

int cdrom_chd_read_data_sector(cdrom_chd_t *chd, uint32_t lba, uint8_t out_2048[CDROM_COOKED_SECTOR]) {
    if (!chd || !out_2048) return -1;
    const chd_track_t *tr = cdrom_chd_find_track(chd, lba);
    if (!tr || tr->type == CD_TRACK_AUDIO) return -1;
    if (lba < tr->start_lba) {
        memset(out_2048, 0, CDROM_COOKED_SECTOR);
        return 0;
    }
    const uint8_t *unit = NULL;
    if (chd_read_unit_ptr(chd, tr, lba, &unit) != 0) return -1;

    if (tr->type == CD_TRACK_MODE1_2048) {
        memcpy(out_2048, unit, CDROM_COOKED_SECTOR);
    } else if (tr->type == CD_TRACK_MODE1_2352) {
        memcpy(out_2048, unit + 16u, CDROM_COOKED_SECTOR);
    } else {
        /* MODE2/2352 Form 1: 12B sync + 4B header + 8B subheader = 24B */
        memcpy(out_2048, unit + 24u, CDROM_COOKED_SECTOR);
    }
    return 0;
}

int cdrom_chd_read_cdda_frame(cdrom_chd_t *chd, uint32_t lba, uint8_t out_2352[CDROM_RAW_SECTOR]) {
    if (!chd || !out_2352) return -1;
    const chd_track_t *tr = cdrom_chd_find_track(chd, lba);
    if (!tr || tr->type != CD_TRACK_AUDIO) return -1;
    if (lba < tr->start_lba) {
        memset(out_2352, 0, CDROM_RAW_SECTOR);
        return 0;
    }
    const uint8_t *unit = NULL;
    if (chd_read_unit_ptr(chd, tr, lba, &unit) != 0) return -1;
    memcpy(out_2352, unit, CDROM_RAW_SECTOR);
    return 0;
}
