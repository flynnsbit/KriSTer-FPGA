#include "cheats.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(void) {
    const char *cht_path = "/tmp/test_dirtfox.cht";
    const char *st_path  = "/tmp/test_dirtfox.cht.state";
    FILE *f = fopen(cht_path, "w");
    assert(f != NULL);
    fprintf(f, "# Dirt Fox cheats\n");
    fprintf(f, "Infinite Time=0010A4:99\n");
    fprintf(f, "Max Turbo=0010B0:FF:00:FF\n");
    fclose(f);

    cheat_list_t cl;
    assert(cheats_load_file(&cl, cht_path) == 2);
    assert(cl.items[0].addr == 0x10A4 && cl.items[0].value == 0x99 && !cl.items[0].has_compare);
    assert(cl.items[1].addr == 0x10B0 && cl.items[1].value == 0xFF && cl.items[1].has_compare);

    assert(cheats_toggle(&cl, 0) == 1);
    assert(cheats_save_state(&cl, st_path) == 0);

    cheat_list_t cl2;
    assert(cheats_load_file(&cl2, cht_path) == 2);
    assert(!cl2.items[0].enabled);
    assert(cheats_load_state(&cl2, st_path) == 0);
    assert(cl2.items[0].enabled && !cl2.items[1].enabled);

    uint8_t pkt[64];
    int n = cheats_serialize_packets(&cl2, pkt, sizeof(pkt));
    assert(n == 16);
    assert(pkt[0] == 0xA4 && pkt[1] == 0x10 && pkt[4] == 0x99 && (pkt[12] & 1u) == 1u);

    unlink(cht_path);
    unlink(st_path);
    printf("PASS: test_cheats (parse, toggle, state round-trip, hps_io packet)\n");
    return 0;
}
