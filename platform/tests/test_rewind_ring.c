/* test_rewind_ring.c - Unit tests for KV260 DDR4 Ring-Buffer Instant Rewind Engine */
#include "../src/rewind_ring.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void make_frame(uint8_t *buf, size_t sz, uint32_t frame_id) {
    /* Deterministic simulated arcade RAM: mostly stable background + ~2% changing sprites/timers */
    if (frame_id == 0) {
        memset(buf, 0, sz);
        for (size_t i = 0; i < sz; i += 32) buf[i] = (uint8_t)((i * 7u) & 0xFFu);
    }
    /* Mutate ~128 bytes per frame out of 8192 bytes (~1.5% RAM churn) */
    for (uint32_t k = 0; k < 128; k++) {
        size_t pos = ((frame_id * 131u + k * 53u) % sz);
        buf[pos] = (uint8_t)((frame_id * 17u + k * 3u) & 0xFFu);
    }
}

int main(void) {
    const size_t STATE_SZ = 8192;
    const uint32_t NFRAMES = 240;

    /* Keep ground-truth copies for bit-exact verification */
    uint8_t *truth = (uint8_t *)malloc(STATE_SZ * NFRAMES);
    uint8_t *cur   = (uint8_t *)malloc(STATE_SZ);
    uint8_t *out   = (uint8_t *)malloc(STATE_SZ);
    assert(truth && cur && out);

    /* 1. Full 240-frame push, compression ratio > 5x, bit-exact seek across all frames */
    rewind_ring_t ring;
    assert(rewind_ring_init(&ring, STATE_SZ, 2u * 1024u * 1024u, 30, 60.0) == REWIND_OK);

    for (uint32_t f = 0; f < NFRAMES; f++) {
        make_frame(cur, STATE_SZ, f);
        memcpy(truth + (size_t)f * STATE_SZ, cur, STATE_SZ);
        assert(rewind_ring_push(&ring, cur, STATE_SZ) == REWIND_OK);
    }

    rewind_stats_t st;
    rewind_ring_stats(&ring, &st);
    printf("PASS 1: 240 frames pushed: raw=%llu B, comp=%zu B, ratio=%.2fx, kfs=%zu, sec=%.2fs\n",
           (unsigned long long)st.raw_bytes_equiv, st.bytes_used,
           st.compression_ratio, st.keyframes_buffered, st.rewind_seconds);
    assert(st.frames_buffered == NFRAMES);
    assert(st.compression_ratio > 5.0);

    for (uint32_t f = 0; f < NFRAMES; f++) {
        size_t steps_back = (size_t)(NFRAMES - 1u - f);
        assert(rewind_ring_seek(&ring, steps_back, out, STATE_SZ) == REWIND_OK);
        assert(memcmp(out, truth + (size_t)f * STATE_SZ, STATE_SZ) == 0);
    }
    printf("PASS 2: bit-exact seek verified across all 240/240 frames\n");

    /* 2. Pop 15 frames and verify step-back + re-push continuity */
    for (uint32_t k = 0; k < 15; k++) {
        uint32_t expect_f = NFRAMES - 1u - k;
        assert(rewind_ring_pop(&ring, out, STATE_SZ) == REWIND_OK);
        assert(memcmp(out, truth + (size_t)expect_f * STATE_SZ, STATE_SZ) == 0);
    }
    assert(ring.count == NFRAMES - 15u);
    /* Push a brand new branched frame and verify it reconstructs bit-exact */
    memcpy(cur, truth + (size_t)(NFRAMES - 16u) * STATE_SZ, STATE_SZ);
    cur[42] ^= 0xA5u;
    cur[4095] ^= 0x5Au;
    assert(rewind_ring_push(&ring, cur, STATE_SZ) == REWIND_OK);
    assert(rewind_ring_seek(&ring, 0, out, STATE_SZ) == REWIND_OK);
    assert(memcmp(out, cur, STATE_SZ) == 0);
    printf("PASS 3: pop step-back + branched re-push bit-exact\n");

    /* 3. CRC32 corruption detection */
    size_t last_slot = (ring.head + ring.count - 1u) % ring.max_entries;
    size_t corrupt_off = ring.entries[last_slot].offset;
    ring.buf[corrupt_off] ^= 0xFFu;
    assert(rewind_ring_seek(&ring, 0, out, STATE_SZ) == REWIND_ERR_CORRUPT);
    ring.buf[corrupt_off] ^= 0xFFu;
    assert(rewind_ring_seek(&ring, 0, out, STATE_SZ) == REWIND_OK);
    printf("PASS 4: CRC32 corruption detection caught & recovered\n");
    rewind_ring_free(&ring);

    /* 4. Tight ring wrap-around overwrite stability (64 KiB ring with 240 frames) */
    rewind_ring_t tight;
    assert(rewind_ring_init(&tight, STATE_SZ, 64u * 1024u, 20, 60.0) == REWIND_OK);
    for (uint32_t f = 0; f < NFRAMES; f++) {
        assert(rewind_ring_push(&tight, truth + (size_t)f * STATE_SZ, STATE_SZ) == REWIND_OK);
    }
    rewind_ring_stats(&tight, &st);
    assert(st.frames_buffered > 20 && st.frames_buffered < NFRAMES);
    assert(tight.entries[tight.head].is_keyframe == 1u);
    for (size_t s = 0; s < st.frames_buffered; s++) {
        uint32_t expect_f = NFRAMES - 1u - (uint32_t)s;
        assert(rewind_ring_seek(&tight, s, out, STATE_SZ) == REWIND_OK);
        assert(memcmp(out, truth + (size_t)expect_f * STATE_SZ, STATE_SZ) == 0);
    }
    printf("PASS 5: tight 64 KiB wrap-around stable (%zu surviving frames all bit-exact)\n",
           st.frames_buffered);
    rewind_ring_free(&tight);

    free(truth); free(cur); free(out);
    printf("ALL 5/5 test_rewind_ring TESTS PASSED!\n");
    return 0;
}
