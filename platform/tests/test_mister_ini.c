/*
 * test_mister_ini.c - Shift-left unit tests for mister_ini parser/writer.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../src/mister_ini.h"

int main(void) {
    const char *path = "/tmp/test_mister_ini.ini";
    const char *cfg_path = "/tmp/test_dirtfox.cfg";

    FILE *f = fopen(path, "w");
    assert(f != NULL);
    fprintf(f,
        "# Top comment\n"
        "[MiSTer]\n"
        "bootcore=dirtfox ; inline comment\n"
        "bootcore_timeout=5\n"
        "audio_mode=split\n"
        "smb_enabled=true\n"
        "menu_theme=\"amber\"\n"
        "\n"
        "[dirtfox]\n"
        "audio_mode=blend\n"
        "lan_port=15101\n"
    );
    fclose(f);

    mister_ini_t ini;
    assert(mister_ini_load(&ini, path) == 0);

    /* Global & per-core lookups */
    assert(strcmp(mister_ini_get(&ini, "MiSTer", "bootcore", ""), "dirtfox") == 0);
    assert(mister_ini_get_int(&ini, "MiSTer", "bootcore_timeout", 0) == 5);
    assert(mister_ini_get_bool(&ini, "MiSTer", "smb_enabled", false) == true);
    assert(strcmp(mister_ini_get(&ini, "MiSTer", "menu_theme", ""), "amber") == 0);
    assert(strcmp(mister_ini_get(&ini, "MiSTer", "missing", "fallback"), "fallback") == 0);

    /* Case-insensitive + resolved lookup */
    assert(strcmp(mister_ini_get_resolved(&ini, "DIRTFOX", "AUDIO_MODE", "x"), "blend") == 0);
    assert(strcmp(mister_ini_get_resolved(&ini, "z86_pc", "audio_mode", "x"), "split") == 0);
    assert(mister_ini_get_int(&ini, "dirtfox", "lan_port", 0) == 15101);

    /* Mutate existing & add new section, round-trip save/load */
    assert(mister_ini_set(&ini, "MiSTer", "menu_theme", "mister") == 0);
    assert(mister_ini_set_int(&ini, "z86_pc", "ram_mb", 64) == 0);
    assert(mister_ini_save(&ini, path) == 0);

    mister_ini_t ini2;
    assert(mister_ini_load(&ini2, path) == 0);
    assert(strcmp(mister_ini_get(&ini2, "MiSTer", "menu_theme", ""), "mister") == 0);
    assert(mister_ini_get_int(&ini2, "z86_pc", "ram_mb", 0) == 64);
    assert(strcmp(mister_ini_get(&ini2, "dirtfox", "audio_mode", ""), "blend") == 0);

    /* Per-core .cfg save & overlay load */
    assert(mister_ini_save_cfg(&ini2, "dirtfox", cfg_path) == 0);
    mister_ini_t ini3;
    mister_ini_init(&ini3);
    assert(mister_ini_load_cfg(&ini3, "dirtfox", cfg_path) == 0);
    assert(strcmp(mister_ini_get(&ini3, "dirtfox", "audio_mode", ""), "blend") == 0);
    assert(mister_ini_get_int(&ini3, "dirtfox", "lan_port", 0) == 15101);

    unlink(path);
    unlink(cfg_path);
    mister_ini_set(&ini, "dirtfox", "scanlines", "75");
    assert(strcmp(mister_ini_get_core(&ini, "dirtfox", "scanlines", "0"), "75") == 0);
    assert(strcmp(mister_ini_get_core(&ini, "z86_pc", "scanlines", "0"), "0") == 0);
    char altp[128];
    mister_ini_profile_path(altp, sizeof(altp), "/tmp", 2);
    assert(strcmp(altp, "/tmp/media/fat/MiSTer_alt_2.ini") == 0);
    printf("PASS: test_mister_ini (all assertions passed)\n");
    return 0;
}
