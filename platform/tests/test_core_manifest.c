/*
 * test_core_manifest.c - Shift-left unit tests for .kvcore manifest discovery & VHD scan.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../src/core_manifest.h"

static void write_file(const char *path, const char *txt) {
    FILE *f = fopen(path, "w");
    assert(f != NULL);
    fputs(txt, f);
    fclose(f);
}

int main(void) {
    const char *root = "/tmp/test_kv260_manifests";
    assert(system("rm -rf /tmp/test_kv260_manifests") == 0);
    assert(system("mkdir -p /tmp/test_kv260_manifests/media/fat/_Arcade "
                  "/tmp/test_kv260_manifests/media/fat/_Computer "
                  "/tmp/test_kv260_manifests/media/fat/cores "
                  "/tmp/test_kv260_manifests/root/z86-pc") == 0);

    /* Valid Arcade manifest */
    write_file("/tmp/test_kv260_manifests/media/fat/_Arcade/dirtfox.kvcore",
        "id=dirtfox\nname=Dirt Fox Dual\ncategory=Arcade\nlauncher=/opt/dirtfox/loader\nrom=/opt/dirtfox/dirtfox.bin\n");

    /* Valid Computer manifest with auto_vhd_scan */
    write_file("/tmp/test_kv260_manifests/media/fat/cores/z86_pc.kvcore",
        "id=z86_pc\nname=z86_pc\ncategory=Computer\nlauncher=/usr/local/bin/z86-kv260-launch\nvhd_dir=/root/z86-pc\nauto_vhd_scan=1\n");

    /* Disabled manifest (must be skipped) */
    write_file("/tmp/test_kv260_manifests/media/fat/cores/disabled.kvcore",
        "id=old\nname=Old\nlauncher=/bin/true\nenabled=0\n");

    /* Malformed manifest missing launcher (must be skipped cleanly) */
    write_file("/tmp/test_kv260_manifests/media/fat/cores/broken.kvcore",
        "id=broken\nname=Broken Core\n");

    /* Create two fake VHD files with valid conectix footer */
    unsigned char vhd[1024];
    memset(vhd, 0, sizeof(vhd));
    memcpy(vhd + 512, "conectix", 8);
    vhd[512 + 63] = 2; /* fixed VHD */
    FILE *vf = fopen("/tmp/test_kv260_manifests/root/z86-pc/eXoDOS.vhd", "wb");
    assert(vf != NULL); fwrite(vhd, 1, sizeof(vhd), vf); fclose(vf);
    vhd[512 + 63] = 3; /* dynamic VHD */
    vf = fopen("/tmp/test_kv260_manifests/root/z86-pc/DOS_Pack.vhd", "wb");
    assert(vf != NULL); fwrite(vhd, 1, sizeof(vhd), vf); fclose(vf);

    core_catalog_t cat;
    int n = core_catalog_scan(&cat, root, "/media/fat");
    assert(cat.count == 2); /* dirtfox + z86_pc; disabled & broken ignored */
    assert(n == 3);         /* Dirt Fox + DOS_Pack + eXoDOS */

    /* Arcade sorted before Computer; VHDs sorted alphabetically */
    assert(strcmp(cat.entries[0].category, "Arcade") == 0);
    assert(strcmp(cat.entries[0].id, "dirtfox") == 0);
    assert(strcmp(cat.entries[1].category, "Computer") == 0);
    assert(strstr(cat.entries[1].name, "DOS_Pack") != NULL);
    assert(strstr(cat.entries[1].description, "dynamic VHD") != NULL);
    assert(strstr(cat.entries[2].name, "eXoDOS") != NULL);
    assert(strstr(cat.entries[2].description, "fixed VHD") != NULL);

    assert(system("rm -rf /tmp/test_kv260_manifests") == 0);
    printf("PASS: test_core_manifest (count=%d, entries=%d, VHD sorting & resilience verified)\n", cat.count, n);
    return 0;
}
