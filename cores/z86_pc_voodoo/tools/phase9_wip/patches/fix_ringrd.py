p = "/home/flynnsbit/voodoo-stage/phase8_games/batch3_fast/src/voodoo_daemon_live.c"
s = open(p).read()
old = """                    uint32_t first = n - idx;
                    if (first >= cnt) {
                        memcpy(chunk, (const void *)&ring[idx], (size_t)cnt * 8u);
                        idx += cnt;
                        if (idx == n) idx = 0;
                    } else {
                        memcpy(chunk, (const void *)&ring[idx], (size_t)first * 8u);
                        uint32_t rem = cnt - first;
                        memcpy(chunk + first, (const void *)&ring[0], (size_t)rem * 8u);
                        idx = rem;
                    }"""
new = """                    uint32_t first = n - idx;
                    uint32_t c1 = (first >= cnt) ? cnt : first;
                    const volatile uint64_t *src = (const volatile uint64_t *)&ring[idx];
                    uint32_t k = 0;
                    for (; k + 4u <= c1; k += 4u) {
                        uint64_t a0 = src[k], a1 = src[k+1u], a2 = src[k+2u], a3 = src[k+3u];
                        chunk[k] = a0; chunk[k+1u] = a1; chunk[k+2u] = a2; chunk[k+3u] = a3;
                    }
                    for (; k < c1; k++) chunk[k] = src[k];
                    idx += c1;
                    if (idx == n) idx = 0;
                    if (c1 < cnt) {
                        uint32_t rem = cnt - c1;
                        const volatile uint64_t *src2 = (const volatile uint64_t *)&ring[0];
                        uint32_t j = 0;
                        for (; j + 4u <= rem; j += 4u) {
                            uint64_t a0 = src2[j], a1 = src2[j+1u], a2 = src2[j+2u], a3 = src2[j+3u];
                            chunk[c1+j] = a0; chunk[c1+j+1u] = a1; chunk[c1+j+2u] = a2; chunk[c1+j+3u] = a3;
                        }
                        for (; j < rem; j++) chunk[c1+j] = src2[j];
                        idx = rem;
                    }"""
assert old in s
s = s.replace(old, new, 1)
open(p, "w").write(s)
print("FIXED_RINGRD_OK")
