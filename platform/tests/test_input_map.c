/*
 * test_input_map.c - Shift-left unit tests for MiSTer-style input_<vid>_<pid>.map.
 */
#include <assert.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "../src/input_map.h"

int main(void) {
    char p[256];
    input_map_path(p, sizeof(p), "/tmp", 0x045e, 0x028e);
    assert(strcmp(p, "/tmp/input_045e_028e.map") == 0);

    input_map_t m;
    input_map_defaults(&m, 0x045e, 0x028e, "Xbox 360 Controller");
    m.codes[MAP_A] = BTN_EAST;
    m.codes[MAP_MENU] = KEY_F12;
    assert(input_map_save(&m, p) == 0);

    input_map_t m2;
    input_map_defaults(&m2, 0, 0, "Empty");
    assert(input_map_load(&m2, p) == 0);
    assert(m2.vendor == 0x045e);
    assert(m2.product == 0x028e);
    assert(strcmp(m2.name, "Xbox 360 Controller") == 0);
    assert(input_map_lookup(&m2, BTN_EAST) == MAP_A);
    assert(input_map_lookup(&m2, KEY_F12) == MAP_MENU);
    assert(input_map_lookup(&m2, 9999) == MAP_BTN_COUNT);

    /* Test P1/P2 slot swap */
    input_inventory_t inv;
    memset(&inv, 0, sizeof(inv));
    inv.count = 2;
    inv.p1_idx = 0; inv.devs[0].slot = 1;
    inv.p2_idx = 1; inv.devs[1].slot = 2;
    input_inventory_swap_p1_p2(&inv);
    assert(inv.p1_idx == 1 && inv.devs[1].slot == 1);
    assert(inv.p2_idx == 0 && inv.devs[0].slot == 2);

    unlink(p);
    printf("PASS: test_input_map (VID/PID path, save/load, lookup, P1/P2 swap verified)\n");
    return 0;
}
