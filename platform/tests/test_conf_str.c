#include "../src/conf_str.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(void) {
    const char *sample =
        "DIRTFOX;;"
        "F,BIN,Load ROM;"
        "P1,Video & CRT;"
        "P1O[2:1],Scanlines,Off,25%,50%,75%;"
        "P1O[4:3],Shadow Mask,Off,Grille,Slot,Triad;"
        "O[6:5],Audio Mode,Split,Blend,Mute;"
        "O[7],Cab 0 Audio,On,Muted;"
        "T[0],Reset Cabinets;"
        "DIP;"
        "-;";

    conf_str_t cs;
    assert(conf_str_parse(&cs, sample) == 0);
    assert(strcmp(cs.core_name, "DIRTFOX") == 0);
    assert(cs.num_items == 9);
    assert(cs.items[0].kind == CONF_ITEM_FILE && strcmp(cs.items[0].ext, "BIN") == 0);
    assert(cs.items[1].kind == CONF_ITEM_PAGE && cs.items[1].target_page == 1);
    assert(cs.items[2].kind == CONF_ITEM_OPTION && cs.items[2].page == 1 && cs.items[2].bit_lo == 1 && cs.items[2].bit_hi == 2 && cs.items[2].num_opts == 4);
    assert(cs.items[4].kind == CONF_ITEM_OPTION && cs.items[4].bit_lo == 5 && cs.items[4].bit_hi == 6);
    assert(cs.items[6].kind == CONF_ITEM_TOGGLE && cs.items[6].bit_lo == 0);
    assert(cs.items[7].kind == CONF_ITEM_DIP);
    assert(cs.items[8].kind == CONF_ITEM_SEP);

    /* 64-bit status get/set/cycle */
    conf_str_set_opt(&cs, &cs.items[2], 2); /* 50% scanlines -> bits[2:1] = 10 -> 0x4 */
    conf_str_set_opt(&cs, &cs.items[4], 1); /* Blend -> bits[6:5] = 01 -> 0x20 */
    assert(conf_str_get_opt(&cs, &cs.items[2]) == 2);
    assert(conf_str_get_opt(&cs, &cs.items[4]) == 1);
    assert((cs.status & 0x66ULL) == 0x24ULL);

    assert(conf_str_cycle_opt(&cs, &cs.items[2], +1) == 3);
    assert(conf_str_cycle_opt(&cs, &cs.items[2], +1) == 0); /* wrap around */

    conf_str_pulse_toggle(&cs, &cs.items[6], true);
    assert((cs.status & 1ULL) == 1ULL);
    conf_str_pulse_toggle(&cs, &cs.items[6], false);
    assert((cs.status & 1ULL) == 0ULL);

    /* Persistence round-trip */
    const char *cfg = "/tmp/test_dirtfox_conf_str.cfg";
    uint64_t expected = cs.status;
    assert(conf_str_save_cfg(&cs, cfg) == 0);
    cs.status = 0;
    assert(conf_str_load_cfg(&cs, cfg) == 0);
    assert(cs.status == expected);
    unlink(cfg);

    printf("PASS: test_conf_str (MiSTer CONF_STR parse, P1 submenu, 64-bit status, .cfg persistence)\n");
    return 0;
}
