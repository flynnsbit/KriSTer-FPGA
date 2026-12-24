#include "../src/savestate.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

int main(void) {
    char root[] = "/tmp/kss_test_XXXXXX";
    assert(mkdtemp(root) != NULL);

    char path[512];
    kss_slot_path(path, sizeof(path), root, "dirtfox", 2);

    uint8_t payload[64];
    for (int i = 0; i < 64; i++) payload[i] = (uint8_t)(i * 7 + 3);

    assert(kss_save(path, "dirtfox", 2, payload, sizeof(payload)) == 0);

    uint8_t out[64];
    uint32_t out_len = 0;
    kss_header_t hdr;
    assert(kss_load(path, "dirtfox", out, sizeof(out), &out_len, &hdr) == 0);
    assert(out_len == sizeof(payload));
    assert(memcmp(payload, out, sizeof(payload)) == 0);
    assert(hdr.slot == 2);
    assert(hdr.version == KSS_VERSION);

    /* Core ID mismatch must fail */
    assert(kss_load(path, "pacman", out, sizeof(out), &out_len, NULL) != 0);

    /* Slot listing */
    kss_slot_info_t slots[KSS_MAX_SLOTS];
    kss_list_slots(root, "dirtfox", slots);
    assert(!slots[0].valid && !slots[1].valid && slots[2].valid && !slots[3].valid);

    /* Corrupt 1 byte of payload -> CRC32 must reject */
    FILE *f = fopen(path, "r+b");
    assert(f != NULL);
    assert(fseek(f, (long)sizeof(kss_header_t) + 10, SEEK_SET) == 0);
    uint8_t bad = 0xFF;
    assert(fwrite(&bad, 1, 1, f) == 1);
    fclose(f);

    assert(kss_load(path, "dirtfox", out, sizeof(out), &out_len, NULL) != 0);
    kss_list_slots(root, "dirtfox", slots);
    assert(!slots[2].valid);

    unlink(path);
    printf("PASS: test_savestate (round-trip, slot list, core mismatch, CRC32 corruption)\n");
    return 0;
}
