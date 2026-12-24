/*
 * rewind_ring.h - KV260 DDR4 Ring-Buffer Instant Rewind Engine.
 * Zero-allocation circular ring buffer storing XOR-delta + RLE compressed
 * savestate frames with IEEE CRC32 integrity verification.
 */
#ifndef KV260_REWIND_RING_H
#define KV260_REWIND_RING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define REWIND_DEFAULT_CAPACITY_BYTES (64u * 1024u * 1024u)
#define REWIND_MAX_CAPACITY_BYTES     (512u * 1024u * 1024u)
#define REWIND_DEFAULT_KEYFRAME_INT   30u

#define REWIND_OK            0
#define REWIND_ERR_ARG      -1
#define REWIND_ERR_CORRUPT  -2
#define REWIND_ERR_EMPTY    -3
#define REWIND_ERR_RANGE    -4
#define REWIND_ERR_NOMEM    -5

typedef struct {
    uint64_t seq;
    size_t   offset;
    uint32_t comp_len;
    uint32_t state_crc32;
    uint32_t comp_crc32;
    uint8_t  is_keyframe;
} rewind_entry_t;

typedef struct {
    uint8_t        *buf;
    size_t          capacity_bytes;
    size_t          write_pos;

    rewind_entry_t *entries;
    size_t          max_entries;
    size_t          head;        /* oldest valid entry index */
    size_t          count;       /* number of valid entries */
    uint64_t        next_seq;

    size_t          state_size;
    uint32_t        keyframe_interval;
    double          fps;

    uint8_t        *last_state;  /* pre-allocated [state_size] */
    uint8_t        *scratch;     /* pre-allocated [state_size] */
    uint8_t        *comp_tmp;    /* pre-allocated worst-case RLE buffer */
    size_t          comp_tmp_cap;
    bool            has_last;
} rewind_ring_t;

typedef struct {
    size_t   frames_buffered;
    size_t   keyframes_buffered;
    size_t   bytes_used;
    size_t   bytes_capacity;
    uint64_t raw_bytes_equiv;
    double   compression_ratio;
    double   rewind_seconds;
} rewind_stats_t;

int  rewind_ring_init(rewind_ring_t *r, size_t state_size,
                      size_t capacity_bytes, uint32_t keyframe_interval, double fps);
void rewind_ring_free(rewind_ring_t *r);
void rewind_ring_reset(rewind_ring_t *r);

int  rewind_ring_push(rewind_ring_t *r, const void *state, size_t state_size);
int  rewind_ring_seek(const rewind_ring_t *r, size_t steps_back, void *out_state, size_t state_size);
int  rewind_ring_pop(rewind_ring_t *r, void *out_state, size_t state_size);
void rewind_ring_stats(const rewind_ring_t *r, rewind_stats_t *out);

uint32_t rewind_crc32(const void *data, size_t len);

#endif /* KV260_REWIND_RING_H */
