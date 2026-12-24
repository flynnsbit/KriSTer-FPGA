#define _GNU_SOURCE
#include <stdlib.h>
#include "input_map.h"
#include <assert.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int main(void) {
    char dir[] = "/tmp/test_imap_XXXXXX";
    assert(mkdtemp(dir) != NULL);

    /* 1. Save global map & per-core override, verify precedence */
    input_map_t gmap, cmap, loaded;
    input_map_defaults(&gmap, 0x045e, 0x028e, "Xbox 360 Pad");
    gmap.codes[MAP_A] = BTN_EAST;
    gmap.analog_deadzone = 20;
    gmap.turbo_mask = INPUT_BIT(MAP_A);
    gmap.turbo_hz = 10;

    char gpath[256], cpath[256], used[256];
    input_map_path(gpath, sizeof(gpath), dir, 0x045e, 0x028e);
    assert(input_map_save(&gmap, gpath) == 0);

    /* Global loads when no per-core override exists */
    int rc = input_map_load_for_core(&loaded, dir, "dirtfox", 0x045e, 0x028e, false, NULL, used, sizeof(used));
    assert(rc == 2);
    assert(loaded.codes[MAP_A] == BTN_EAST);
    assert(loaded.analog_deadzone == 20);
    assert(loaded.turbo_mask == INPUT_BIT(MAP_A));
    assert(loaded.turbo_hz == 10);

    /* Per-core override takes priority over global */
    input_map_defaults(&cmap, 0x045e, 0x028e, "Xbox 360 DirtFox");
    cmap.codes[MAP_A] = BTN_TR;
    cmap.codes[MAP_COIN] = BTN_SELECT;
    cmap.reset_combo = INPUT_BIT(MAP_START) | INPUT_BIT(MAP_SELECT);
    input_map_core_path(cpath, sizeof(cpath), dir, "dirtfox", 0x045e, 0x028e);
    assert(input_map_save(&cmap, cpath) == 0);

    rc = input_map_load_for_core(&loaded, dir, "dirtfox", 0x045e, 0x028e, false, NULL, used, sizeof(used));
    assert(rc == 1);
    assert(loaded.codes[MAP_A] == BTN_TR);
    assert(loaded.codes[MAP_COIN] == BTN_SELECT);
    assert(input_map_lookup(&loaded, BTN_TR) == MAP_A);
    assert(input_check_reset_combo(INPUT_BIT(MAP_START) | INPUT_BIT(MAP_SELECT), loaded.reset_combo));
    assert(!input_check_reset_combo(INPUT_BIT(MAP_START), loaded.reset_combo));

    /* 2. Keyboard defaults */
    input_map_t kmap;
    rc = input_map_load_for_core(&kmap, dir, "dirtfox", 0x1234, 0x5678, true, "USB Keyboard", used, sizeof(used));
    assert(rc == 0);
    assert(kmap.is_keyboard);
    assert(input_map_lookup(&kmap, KEY_F12) == MAP_MENU);
    assert(input_map_lookup(&kmap, KEY_5) == MAP_COIN);

    /* 3. Analog normalization & deadzone */
    loaded.analog_min = 0;
    loaded.analog_max = 255;
    loaded.analog_deadzone = 20;
    assert(input_normalize_axis(&loaded, 128) == 0);
    assert(input_normalize_axis(&loaded, 140) == 0); /* inside 20% deadzone */
    assert(input_axis_to_dir(&loaded, 10) == -1);
    assert(input_axis_to_dir(&loaded, 245) == 1);

    /* 4. Turbo oscillation */
    uint32_t m_on  = input_apply_turbo(INPUT_BIT(MAP_A) | INPUT_BIT(MAP_B), INPUT_BIT(MAP_A), 10, 0);
    uint32_t m_off = input_apply_turbo(INPUT_BIT(MAP_A) | INPUT_BIT(MAP_B), INPUT_BIT(MAP_A), 10, 50);
    assert((m_on & INPUT_BIT(MAP_A)) != 0 && (m_on & INPUT_BIT(MAP_B)) != 0);
    assert((m_off & INPUT_BIT(MAP_A)) == 0 && (m_off & INPUT_BIT(MAP_B)) != 0);

    /* 5. Hot-plug inotify watcher */
    input_hotplug_t hp;
    assert(input_hotplug_init(&hp, dir) == 0);
    char evfile[300];
    snprintf(evfile, sizeof(evfile), "%s/event99", dir);
    FILE *f = fopen(evfile, "w");
    assert(f != NULL);
    fclose(f);
    char toast[128] = {0};
    assert(input_hotplug_poll(&hp, toast, sizeof(toast)) >= 1);
    assert(strstr(toast, "event99") != NULL);
    unlink(evfile);
    assert(input_hotplug_poll(&hp, toast, sizeof(toast)) >= 1);
    assert(strstr(toast, "removed") != NULL);
    input_hotplug_close(&hp);

    unlink(gpath);
    unlink(cpath);
    rmdir(dir);
    printf("PASS: test_input_map (precedence, kbd, analog, turbo, reset_combo, hotplug)\n");
    return 0;
}
