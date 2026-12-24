/*
 * rewind_ring.c - KV260 DDR4 Ring-Buffer Instant Rewind Engine.
 */
#include "rewind_ring.h"

#include <stdlib.h>
#include <string.h>

uint32_t rewind_crc32(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
    }
    return ~crc;
}

/*
 * Fast zero-run RLE:
 *   token >= 0x80: (token & 0x7F) + 1 zero bytes (1..128)
 *   token <  0x80: (token & 0x7F) + 1 literal bytes (1..128), followed by raw bytes
 */
static size_t rle_encode(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap) {
    size_t i = 0, o = 0;
    while (i < in_len) {
        if (in[i] == 0) {
            size_t run = 0;
            while (i + run < in_len && in[i + run] == 0 && run < 128) run++;
            if (o >= out_cap) return 0;
            out[o++] = (uint8_t)(0x80u | (uint8_t)(run - 1u));
            i += run;
        } else {
            size_t start = i;
            size_t run = 0;
            while (i + run < in_len && run < 128) {
                /* Break literal run if at least 3 consecutive zeros appear */
                if (in[i + run] == 0 &&
                    i + run + 2 < in_len &&
                    in[i + run + 1] == 0 &&
                    in[i + run + 2] == 0) {
                    break;
                }
                run++;
            }
            if (o + 1 + run > out_cap) return 0;
            out[o++] = (uint8_t)(run - 1u);
            memcpy(out + o, in + start, run);
            o += run;
            i += run;
        }
    }
    return o;
}

static int rle_decode(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len, bool xor_mode) {
    size_t i = 0, o = 0;
    while (i < in_len) {
        uint8_t tok = in[i++];
        size_t run = (size_t)(tok & 0x7Fu) + 1u;
        if (o + run > out_len) return REWIND_ERR_CORRUPT;
        if (tok & 0x80u) {
            if (!xor_mode) memset(out + o, 0, run);
            o += run;
        } else {
            if (i + run > in_len) return REWIND_ERR_CORRUPT;
            if (xor_mode) {
                for (size_t k = 0; k < run; k++) out[o + k] ^= in[i + k];
            } else {
                memcpy(out + o, in + i, run);
            }
            i += run;
            o += run;
        }
    }
    return (o == out_len) ? REWIND_OK : REWIND_ERR_CORRUPT;
}

static size_t entry_slot(const rewind_ring_t *r, size_t logical_idx) {
    return (r->head + logical_idx) % r->max_entries;
}

static bool ranges_overlap(size_t a_start, size_t a_len, size_t b_start, size_t b_len) {
    size_t a_end = a_start + a_len;
    size_t b_end = b_start + b_len;
    return (a_start < b_end) && (b_start < a_end);
}

static void evict_oldest(rewind_ring_t *r) {
    if (r->count == 0) return;
    r->head = (r->head + 1u) % r->max_entries;
    r->count--;
}

static void trim_orphan_deltas(rewind_ring_t *r) {
    while (r->count > 0 && !r->entries[r->head].is_keyframe) {
        evict_oldest(r);
    }
}

int rewind_ring_init(rewind_ring_t *r, size_t state_size,
                     size_t capacity_bytes, uint32_t keyframe_interval, double fps) {
    if (!r || state_size == 0) return REWIND_ERR_ARG;
    memset(r, 0, sizeof(*r));

    if (capacity_bytes == 0) capacity_bytes = REWIND_DEFAULT_CAPACITY_BYTES;
    if (capacity_bytes > REWIND_MAX_CAPACITY_BYTES) return REWIND_ERR_ARG;
    /* Worst-case RLE expansion: 1 header byte per 128 bytes + 2 */
    size_t worst_comp = state_size + (state_size / 128u) + 16u;
    if (capacity_bytes < worst_comp) return REWIND_ERR_ARG;

    if (keyframe_interval == 0) keyframe_interval = REWIND_DEFAULT_KEYFRAME_INT;
    if (fps <= 0.0) fps = 60.0;

    size_t max_entries = capacity_bytes / 128u;
    if (max_entries < 256u) max_entries = 256u;
    if (max_entries > 65536u) max_entries = 65536u;

    r->buf        = (uint8_t *)malloc(capacity_bytes);
    r->entries    = (rewind_entry_t *)calloc(max_entries, sizeof(rewind_entry_t));
    r->last_state = (uint8_t *)malloc(state_size);
    r->scratch    = (uint8_t *)malloc(state_size);
    r->comp_tmp   = (uint8_t *)malloc(worst_comp);

    if (!r->buf || !r->entries || !r->last_state || !r->scratch || !r->comp_tmp) {
        rewind_ring_free(r);
        return REWIND_ERR_NOMEM;
    }

    r->capacity_bytes    = capacity_bytes;
    r->max_entries       = max_entries;
    r->state_size        = state_size;
    r->keyframe_interval = keyframe_interval;
    r->fps               = fps;
    r->comp_tmp_cap      = worst_comp;
    return REWIND_OK;
}

void rewind_ring_free(rewind_ring_t *r) {
    if (!r) return;
    free(r->buf);
    free(r->entries);
    free(r->last_state);
    free(r->scratch);
    free(r->comp_tmp);
    memset(r, 0, sizeof(*r));
}

void rewind_ring_reset(rewind_ring_t *r) {
    if (!r) return;
    r->write_pos = 0;
    r->head      = 0;
    r->count     = 0;
    r->next_seq  = 0;
    r->has_last  = false;
}

int rewind_ring_push(rewind_ring_t *r, const void *state, size_t state_size) {
    if (!r || !r->buf || !state || state_size != r->state_size) return REWIND_ERR_ARG;

    const uint8_t *s = (const uint8_t *)state;
    bool make_kf = (!r->has_last || r->count == 0 || (r->next_seq % r->keyframe_interval) == 0);

    size_t comp_len = 0;
    if (make_kf) {
        comp_len = rle_encode(s, state_size, r->comp_tmp, r->comp_tmp_cap);
    } else {
        for (size_t i = 0; i < state_size; i++) r->scratch[i] = (uint8_t)(s[i] ^ r->last_state[i]);
        comp_len = rle_encode(r->scratch, state_size, r->comp_tmp, r->comp_tmp_cap);
    }
    if (comp_len == 0 || comp_len > r->capacity_bytes) return REWIND_ERR_NOMEM;

    /* Choose contiguous offset in ring buffer (wrap to 0 if tail too small) */
    size_t off = r->write_pos;
    if (off + comp_len > r->capacity_bytes) off = 0;

    /* Evict oldest entries if metadata ring is full */
    if (r->count == r->max_entries) {
        evict_oldest(r);
        trim_orphan_deltas(r);
    }

    /* Evict oldest entries whose storage overlaps [off, off + comp_len) */
    while (r->count > 0) {
        const rewind_entry_t *oldest = &r->entries[r->head];
        if (ranges_overlap(off, comp_len, oldest->offset, oldest->comp_len)) {
            evict_oldest(r);
        } else {
            break;
        }
    }
    trim_orphan_deltas(r);

    /* If trimming evicted everything and we encoded a delta, re-encode as keyframe */
    if (r->count == 0 && !make_kf) {
        make_kf = true;
        comp_len = rle_encode(s, state_size, r->comp_tmp, r->comp_tmp_cap);
        if (comp_len == 0 || comp_len > r->capacity_bytes) return REWIND_ERR_NOMEM;
        off = 0;
    }

    memcpy(r->buf + off, r->comp_tmp, comp_len);
    r->write_pos = (off + comp_len) % r->capacity_bytes;

    size_t dst = entry_slot(r, r->count);
    r->entries[dst].seq         = r->next_seq++;
    r->entries[dst].offset      = off;
    r->entries[dst].comp_len    = (uint32_t)comp_len;
    r->entries[dst].state_crc32 = rewind_crc32(s, state_size);
    r->entries[dst].comp_crc32  = rewind_crc32(r->buf + off, comp_len);
    r->entries[dst].is_keyframe = make_kf ? 1u : 0u;
    r->count++;

    memcpy(r->last_state, s, state_size);
    r->has_last = true;
    return REWIND_OK;
}

int rewind_ring_seek(const rewind_ring_t *r, size_t steps_back, void *out_state, size_t state_size) {
    if (!r || !r->buf || !out_state || state_size != r->state_size) return REWIND_ERR_ARG;
    if (r->count == 0) return REWIND_ERR_EMPTY;
    if (steps_back >= r->count) return REWIND_ERR_RANGE;

    size_t target = r->count - 1u - steps_back;
    size_t kf = target;
    while (kf > 0 && !r->entries[entry_slot(r, kf)].is_keyframe) kf--;

    const rewind_entry_t *ke = &r->entries[entry_slot(r, kf)];
    if (!ke->is_keyframe) return REWIND_ERR_CORRUPT;
    if (rewind_crc32(r->buf + ke->offset, ke->comp_len) != ke->comp_crc32) return REWIND_ERR_CORRUPT;

    uint8_t *out = (uint8_t *)out_state;
    int rc = rle_decode(r->buf + ke->offset, ke->comp_len, out, state_size, false);
    if (rc != REWIND_OK) return rc;

    for (size_t idx = kf + 1u; idx <= target; idx++) {
        const rewind_entry_t *de = &r->entries[entry_slot(r, idx)];
        if (rewind_crc32(r->buf + de->offset, de->comp_len) != de->comp_crc32) return REWIND_ERR_CORRUPT;
        rc = rle_decode(r->buf + de->offset, de->comp_len, out, state_size, true);
        if (rc != REWIND_OK) return rc;
    }

    const rewind_entry_t *te = &r->entries[entry_slot(r, target)];
    if (rewind_crc32(out, state_size) != te->state_crc32) return REWIND_ERR_CORRUPT;
    return REWIND_OK;
}

int rewind_ring_pop(rewind_ring_t *r, void *out_state, size_t state_size) {
    if (!r || !out_state || state_size != r->state_size) return REWIND_ERR_ARG;
    if (r->count == 0) return REWIND_ERR_EMPTY;

    int rc = rewind_ring_seek(r, 0, out_state, state_size);
    if (rc != REWIND_OK) return rc;

    r->count--;
    if (r->count > 0) {
        const rewind_entry_t *newest = &r->entries[entry_slot(r, r->count - 1u)];
        r->write_pos = (newest->offset + newest->comp_len) % r->capacity_bytes;
        /* Refresh last_state so subsequent pushes compute deltas against new head */
        int rc2 = rewind_ring_seek(r, 0, r->last_state, state_size);
        if (rc2 != REWIND_OK) {
            r->has_last = false;
            return rc2;
        }
        r->has_last = true;
    } else {
        r->write_pos = 0;
        r->has_last  = false;
    }
    return REWIND_OK;
}

void rewind_ring_stats(const rewind_ring_t *r, rewind_stats_t *out) {
    if (!r || !out) return;
    memset(out, 0, sizeof(*out));
    out->frames_buffered = r->count;
    out->bytes_capacity  = r->capacity_bytes;
    size_t used = 0, kfs = 0;
    for (size_t i = 0; i < r->count; i++) {
        const rewind_entry_t *e = &r->entries[entry_slot(r, i)];
        used += e->comp_len;
        if (e->is_keyframe) kfs++;
    }
    out->keyframes_buffered = kfs;
    out->bytes_used         = used;
    out->raw_bytes_equiv    = (uint64_t)r->count * (uint64_t)r->state_size;
    out->compression_ratio  = (used > 0) ? ((double)out->raw_bytes_equiv / (double)used) : 0.0;
    out->rewind_seconds     = (r->fps > 0.0) ? ((double)r->count / r->fps) : 0.0;
}
