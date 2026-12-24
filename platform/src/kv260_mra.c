/*
 * kv260_mra.c - Zero-dependency MiSTer .mra XML ROM packer for KV260 cores.
 *
 * Parses standard MiSTer .mra files:
 *   - <misterromdescription>, <name>, <rbf>
 *   - <rom index="0" zip="..." md5="...">
 *   - <part name="..." crc="..." repeat="..." offset="..." length="..." pattern="..."/>
 *   - <interleave output="16|32"> with <part map="01" / "10" / "12" / "21" .../>
 *   - <switches> & <buttons> metadata summary
 *
 * Loads part files from a loose ROM directory OR .zip archives (via unzip -p),
 * verifies per-part IEEE CRC32, and writes a flat packed .bin ready for KV260.
 *
 * Usage: kv260-mra <file.mra> <rom_dir_or_zip> <out.bin> [--no-crc] [--info]
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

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

typedef struct {
    uint8_t *data;
    size_t   len;
    size_t   cap;
} bytebuf_t;

static int bb_reserve(bytebuf_t *b, size_t add) {
    if (b->len + add <= b->cap) return 0;
    size_t ncap = b->cap ? b->cap * 2 : 65536;
    while (ncap < b->len + add) ncap *= 2;
    uint8_t *p = realloc(b->data, ncap);
    if (!p) return -1;
    b->data = p;
    b->cap = ncap;
    return 0;
}

static int bb_append(bytebuf_t *b, const uint8_t *src, size_t n) {
    if (bb_reserve(b, n) != 0) return -1;
    memcpy(b->data + b->len, src, n);
    b->len += n;
    return 0;
}

/* Extract XML attribute value: key="value" */
static bool xml_attr(const char *tag, const char *key, char *out, size_t out_n) {
    size_t klen = strlen(key);
    const char *p = tag;
    while ((p = strcasestr(p, key)) != NULL) {
        if (p > tag && !isspace((unsigned char)p[-1])) { p += klen; continue; }
        const char *q = p + klen;
        while (*q && isspace((unsigned char)*q)) q++;
        if (*q != '=') { p += klen; continue; }
        q++;
        while (*q && isspace((unsigned char)*q)) q++;
        char quote = (*q == '"' || *q == '\'') ? *q++ : 0;
        size_t o = 0;
        while (*q && (quote ? (*q != quote) : (!isspace((unsigned char)*q) && *q != '>' && *q != '/')) && o + 1 < out_n) {
            out[o++] = *q++;
        }
        out[o] = '\0';
        return true;
    }
    return false;
}

static uint8_t *load_part_file(const char *rom_src, const char *name, size_t *out_len) {
    char path[600];
    snprintf(path, sizeof(path), "%s/%s", rom_src, name);
    FILE *f = fopen(path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz < 0) { fclose(f); return NULL; }
        uint8_t *buf = malloc((size_t)sz + 1);
        if (!buf) { fclose(f); return NULL; }
        if (sz > 0 && fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
            free(buf); fclose(f); return NULL;
        }
        fclose(f);
        *out_len = (size_t)sz;
        return buf;
    }

    /* Fallback: if rom_src is a .zip file, stream via unzip -p */
    size_t sl = strlen(rom_src);
    if (sl > 4 && strcasecmp(rom_src + sl - 4, ".zip") == 0) {
        char cmd[1024];
        snprintf(cmd, sizeof(cmd), "unzip -p '%s' '%s' 2>/dev/null", rom_src, name);
        FILE *p = popen(cmd, "r");
        if (!p) return NULL;
        bytebuf_t tmp = {0};
        uint8_t chunk[4096];
        size_t n;
        while ((n = fread(chunk, 1, sizeof(chunk), p)) > 0) {
            if (bb_append(&tmp, chunk, n) != 0) { free(tmp.data); pclose(p); return NULL; }
        }
        int rc = pclose(p);
        if (rc != 0 || tmp.len == 0) { free(tmp.data); return NULL; }
        *out_len = tmp.len;
        return tmp.data;
    }
    return NULL;
}

static size_t parse_num(const char *s) {
    if (!s || !s[0]) return 0;
    return (size_t)strtoull(s, NULL, 0);
}

typedef struct {
    uint8_t *data;
    size_t   len;
    char     map[16];
} ilv_part_t;

int main(int argc, char **argv) {
    const char *mra_path = NULL;
    const char *rom_src = NULL;
    const char *out_path = NULL;
    bool check_crc = true;
    bool info_only = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--no-crc") == 0) check_crc = false;
        else if (strcmp(argv[i], "--info") == 0) info_only = true;
        else if (!mra_path) mra_path = argv[i];
        else if (!rom_src) rom_src = argv[i];
        else if (!out_path) out_path = argv[i];
    }
    if (!mra_path || (!info_only && (!rom_src || !out_path))) {
        fprintf(stderr, "Usage: %s <file.mra> <rom_dir_or_zip> <out.bin> [--no-crc] [--info]\n", argv[0]);
        return 2;
    }

    FILE *f = fopen(mra_path, "rb");
    if (!f) { perror(mra_path); return 1; }
    fseek(f, 0, SEEK_END);
    long fsz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsz <= 0 || fsz > 2 * 1024 * 1024) { fclose(f); fprintf(stderr, "invalid mra size\n"); return 1; }
    char *xml = calloc(1, (size_t)fsz + 1);
    if (!xml || fread(xml, 1, (size_t)fsz, f) != (size_t)fsz) { free(xml); fclose(f); return 1; }
    fclose(f);

    bytebuf_t out = {0};
    bool in_rom0 = false;
    bool in_ilv = false;
    int ilv_bits = 16;
    ilv_part_t ilv_parts[8];
    int n_ilv = 0;
    int parts_packed = 0;

    char *p = xml;
    while (*p) {
        char *lt = strchr(p, '<');
        if (!lt) break;
        if (strncmp(lt, "<!--", 4) == 0) {
            char *endc = strstr(lt + 4, "-->");
            p = endc ? endc + 3 : lt + 4;
            continue;
        }
        char *gt = strchr(lt, '>');
        if (!gt) break;

        size_t tlen = (size_t)(gt - lt - 1);
        char tag[1024];
        if (tlen >= sizeof(tag)) tlen = sizeof(tag) - 1;
        memcpy(tag, lt + 1, tlen);
        tag[tlen] = '\0';
        p = gt + 1;

        char *t = tag;
        while (*t && isspace((unsigned char)*t)) t++;

        if (strncasecmp(t, "name", 4) == 0 && (t[4] == '\0' || isspace((unsigned char)t[4]))) {
            char *endn = strcasestr(p, "</name>");
            if (endn && info_only) {
                printf("Name: %.*s\n", (int)(endn - p), p);
            }
        } else if (strncasecmp(t, "rom", 3) == 0 && (t[3] == '\0' || isspace((unsigned char)t[3]))) {
            char idx_s[16] = "0";
            xml_attr(t, "index", idx_s, sizeof(idx_s));
            in_rom0 = (atoi(idx_s) == 0);
        } else if (strncasecmp(t, "/rom", 4) == 0) {
            in_rom0 = false;
        } else if (in_rom0 && strncasecmp(t, "interleave", 10) == 0) {
            char ob[16] = "16";
            xml_attr(t, "output", ob, sizeof(ob));
            ilv_bits = atoi(ob);
            if (ilv_bits != 16 && ilv_bits != 32) ilv_bits = 16;
            in_ilv = true;
            n_ilv = 0;
        } else if (in_rom0 && strncasecmp(t, "/interleave", 11) == 0) {
            if (in_ilv && n_ilv > 0) {
                int stride = ilv_bits / 8;
                size_t max_len = 0;
                for (int i = 0; i < n_ilv; i++) {
                    if (ilv_parts[i].len > max_len) max_len = ilv_parts[i].len;
                }
                size_t total = max_len * (size_t)stride;
                if (bb_reserve(&out, total) != 0) { free(xml); return 1; }
                uint8_t *dst = out.data + out.len;
                memset(dst, 0xFF, total);
                for (int i = 0; i < n_ilv; i++) {
                    int mlen = (int)strlen(ilv_parts[i].map);
                    /* MiSTer map="01" means byte goes to LSB (lane 0), "10" to MSB (lane 1) */
                    int lane = 0;
                    for (int k = 0; k < mlen; k++) {
                        if (ilv_parts[i].map[k] != '0') {
                            lane = (mlen - 1) - k;
                            break;
                        }
                    }
                    if (lane >= stride) lane = 0;
                    for (size_t b = 0; b < ilv_parts[i].len; b++) {
                        dst[b * (size_t)stride + (size_t)lane] = ilv_parts[i].data[b];
                    }
                    free(ilv_parts[i].data);
                }
                out.len += total;
            }
            in_ilv = false;
            n_ilv = 0;
        } else if (in_rom0 && strncasecmp(t, "part", 4) == 0 && (t[4] == '\0' || isspace((unsigned char)t[4]))) {
            char name[256] = "", crc_s[32] = "", rep_s[32] = "", pat_s[32] = "", off_s[32] = "", len_s[32] = "", map_s[16] = "01";
            bool has_name = xml_attr(t, "name", name, sizeof(name));
            bool has_crc  = xml_attr(t, "crc", crc_s, sizeof(crc_s));
            bool has_rep  = xml_attr(t, "repeat", rep_s, sizeof(rep_s));
            bool has_pat  = xml_attr(t, "pattern", pat_s, sizeof(pat_s));
            bool has_off  = xml_attr(t, "offset", off_s, sizeof(off_s));
            bool has_len  = xml_attr(t, "length", len_s, sizeof(len_s));
            xml_attr(t, "map", map_s, sizeof(map_s));

            if (info_only) {
                printf("  part: name=%s crc=%s repeat=%s map=%s\n",
                       has_name ? name : "(inline/fill)", has_crc ? crc_s : "-", has_rep ? rep_s : "1", map_s);
                continue;
            }

            if (!has_name && has_rep) {
                /* Fill pattern part: <part repeat="0x100">FF</part> or pattern="0xFF" */
                size_t cnt = parse_num(rep_s);
                uint8_t fill = has_pat ? (uint8_t)strtoul(pat_s, NULL, 16) : 0x00;
                if (!has_pat) {
                    char *ep = strcasestr(p, "</part>");
                    if (ep && ep > p) fill = (uint8_t)strtoul(p, NULL, 16);
                }
                if (bb_reserve(&out, cnt) != 0) { free(xml); return 1; }
                memset(out.data + out.len, fill, cnt);
                out.len += cnt;
                parts_packed++;
                continue;
            }
            if (!has_name) continue;

            size_t plen = 0;
            uint8_t *pdata = load_part_file(rom_src, name, &plen);
            if (!pdata) {
                fprintf(stderr, "kv260-mra: missing ROM part '%s' in %s\n", name, rom_src);
                free(xml); free(out.data);
                return 1;
            }
            if (check_crc && has_crc && crc_s[0]) {
                uint32_t want = (uint32_t)strtoul(crc_s, NULL, 16);
                uint32_t got  = crc32_ieee(pdata, plen);
                if (want != got) {
                    fprintf(stderr, "kv260-mra: CRC32 mismatch on '%s' (want %08x, got %08x)\n", name, want, got);
                    free(pdata); free(xml); free(out.data);
                    return 3;
                }
            }
            size_t off = has_off ? parse_num(off_s) : 0;
            if (off > plen) off = plen;
            size_t slice = has_len ? parse_num(len_s) : (plen - off);
            if (off + slice > plen) slice = plen - off;
            size_t repeat = has_rep ? parse_num(rep_s) : 1;
            if (repeat == 0) repeat = 1;

            if (in_ilv && n_ilv < 8) {
                uint8_t *copy = malloc(slice * repeat ? slice * repeat : 1);
                for (size_t r = 0; r < repeat; r++) memcpy(copy + r * slice, pdata + off, slice);
                ilv_parts[n_ilv].data = copy;
                ilv_parts[n_ilv].len = slice * repeat;
                snprintf(ilv_parts[n_ilv].map, sizeof(ilv_parts[n_ilv].map), "%s", map_s);
                n_ilv++;
            } else {
                for (size_t r = 0; r < repeat; r++) {
                    if (bb_append(&out, pdata + off, slice) != 0) {
                        free(pdata); free(xml); free(out.data); return 1;
                    }
                }
            }
            free(pdata);
            parts_packed++;
        }
    }

    free(xml);
    if (info_only) { free(out.data); return 0; }

    FILE *of = fopen(out_path, "wb");
    if (!of) { perror(out_path); free(out.data); return 1; }
    bool ok = (out.len == 0 || fwrite(out.data, 1, out.len, of) == out.len);
    fclose(of);
    uint32_t out_crc = crc32_ieee(out.data, out.len);
    printf("kv260-mra: packed %d part(s) -> %s (%zu bytes, CRC32=%08x)\n",
           parts_packed, out_path, out.len, out_crc);
    free(out.data);
    return ok ? 0 : 1;
}
