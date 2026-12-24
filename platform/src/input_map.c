/*
 * input_map.c - MiSTer-compatible evdev controller enumeration & .map loader/saver.
 */
#define _GNU_SOURCE
#include "input_map.h"

#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <unistd.h>

static const char *btn_names[MAP_BTN_COUNT] = {
    "UP", "DOWN", "LEFT", "RIGHT",
    "A", "B", "X", "Y", "L", "R",
    "START", "SELECT", "MENU"
};

const char *input_btn_name(input_logical_btn_t b) {
    if (b >= 0 && b < MAP_BTN_COUNT) return btn_names[b];
    return "UNKNOWN";
}

const char *input_bus_name(uint16_t bustype) {
    switch (bustype) {
    case BUS_USB:       return "USB";
    case BUS_BLUETOOTH: return "Bluetooth";
    case BUS_HOST:      return "Platform";
    case BUS_VIRTUAL:   return "Virtual";
    default:            return "Other";
    }
}

void input_map_defaults(input_map_t *map, uint16_t vid, uint16_t pid, const char *name) {
    if (!map) return;
    memset(map, 0, sizeof(*map));
    map->vendor = vid;
    map->product = pid;
    snprintf(map->name, sizeof(map->name), "%s", name ? name : "Generic Gamepad");
    map->codes[MAP_UP]     = BTN_DPAD_UP;
    map->codes[MAP_DOWN]   = BTN_DPAD_DOWN;
    map->codes[MAP_LEFT]   = BTN_DPAD_LEFT;
    map->codes[MAP_RIGHT]  = BTN_DPAD_RIGHT;
    map->codes[MAP_A]      = BTN_SOUTH;
    map->codes[MAP_B]      = BTN_EAST;
    map->codes[MAP_X]      = BTN_NORTH;
    map->codes[MAP_Y]      = BTN_WEST;
    map->codes[MAP_L]      = BTN_TL;
    map->codes[MAP_R]      = BTN_TR;
    map->codes[MAP_START]  = BTN_START;
    map->codes[MAP_SELECT] = BTN_SELECT;
    map->codes[MAP_MENU]   = BTN_MODE;
}

void input_map_path(char *out, size_t n, const char *inputs_dir, uint16_t vid, uint16_t pid) {
    snprintf(out, n, "%s/input_%04x_%04x.map", inputs_dir, (unsigned)vid, (unsigned)pid);
}

static void trim(char *s) {
    char *p = s;
    while (*p && isspace((unsigned char)*p)) p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
}

int input_map_load(input_map_t *map, const char *path) {
    if (!map || !path) return -1;
    FILE *f = fopen(path, "r");
    if (!f) return -1;

    char line[256];
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
        trim(line);
        if (!line[0] || line[0] == '#' || line[0] == ';') continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char k[64], v[128];
        snprintf(k, sizeof(k), "%s", line);
        snprintf(v, sizeof(v), "%s", eq + 1);
        trim(k);
        trim(v);

        if (strcasecmp(k, "name") == 0) {
            snprintf(map->name, sizeof(map->name), "%s", v);
        } else if (strcasecmp(k, "vendor") == 0) {
            map->vendor = (uint16_t)strtoul(v, NULL, 16);
        } else if (strcasecmp(k, "product") == 0) {
            map->product = (uint16_t)strtoul(v, NULL, 16);
        } else {
            for (int b = 0; b < MAP_BTN_COUNT; b++) {
                if (strcasecmp(k, btn_names[b]) == 0) {
                    map->codes[b] = (int)strtol(v, NULL, 0);
                    break;
                }
            }
        }
    }
    fclose(f);
    return 0;
}

int input_map_save(const input_map_t *map, const char *path) {
    if (!map || !path) return -1;
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;

    fprintf(f, "# KV260 MiSTer controller map\n");
    fprintf(f, "name=%s\n", map->name);
    fprintf(f, "vendor=%04x\n", (unsigned)map->vendor);
    fprintf(f, "product=%04x\n", (unsigned)map->product);
    for (int b = 0; b < MAP_BTN_COUNT; b++) {
        fprintf(f, "%s=%d\n", btn_names[b], map->codes[b]);
    }
    if (fflush(f) != 0 || fclose(f) != 0) {
        unlink(tmp);
        return -1;
    }
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

input_logical_btn_t input_map_lookup(const input_map_t *map, int ev_code) {
    if (!map) return MAP_BTN_COUNT;
    for (int b = 0; b < MAP_BTN_COUNT; b++) {
        if (map->codes[b] == ev_code) return (input_logical_btn_t)b;
    }
    return MAP_BTN_COUNT;
}

#define BIT_IS_SET(arr, bit) (((arr)[(bit) / 8] >> ((bit) % 8)) & 1)

int input_inventory_scan(input_inventory_t *inv, const char *input_dir, const char *inputs_map_dir) {
    if (!inv) return -1;
    memset(inv, 0, sizeof(*inv));
    inv->p1_idx = -1;
    inv->p2_idx = -1;

    const char *dir = (input_dir && input_dir[0]) ? input_dir : "/dev/input";
    DIR *d = opendir(dir);
    if (!d) return 0;

    struct dirent *e;
    while ((e = readdir(d)) && inv->count < INPUT_MAX_DEVICES) {
        if (strncmp(e->d_name, "event", 5) != 0) continue;
        char full[256];
        snprintf(full, sizeof(full), "%s/%s", dir, e->d_name);
        int fd = open(full, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;

        input_device_info_t info;
        memset(&info, 0, sizeof(info));
        snprintf(info.path, sizeof(info.path), "%s", full);
        if (ioctl(fd, EVIOCGNAME(sizeof(info.name)), info.name) < 0) {
            snprintf(info.name, sizeof(info.name), "%s", e->d_name);
        }
        struct input_id id;
        if (ioctl(fd, EVIOCGID, &id) == 0) {
            info.bustype = id.bustype;
            info.vendor  = id.vendor;
            info.product = id.product;
        }
        unsigned char keybits[(KEY_MAX + 7) / 8];
        memset(keybits, 0, sizeof(keybits));
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits) >= 0) {
            if (BIT_IS_SET(keybits, BTN_GAMEPAD) || BIT_IS_SET(keybits, BTN_JOYSTICK) ||
                BIT_IS_SET(keybits, BTN_SOUTH)   || BIT_IS_SET(keybits, BTN_TRIGGER)) {
                info.is_gamepad = true;
            }
            if (BIT_IS_SET(keybits, KEY_ENTER) && BIT_IS_SET(keybits, KEY_A)) {
                info.is_keyboard = true;
            }
        }
        close(fd);

        if (inputs_map_dir && inputs_map_dir[0] && (info.vendor || info.product)) {
            char mp[300];
            input_map_path(mp, sizeof(mp), inputs_map_dir, info.vendor, info.product);
            info.has_map = (access(mp, R_OK) == 0);
        }

        int idx = inv->count++;
        inv->devs[idx] = info;
        if (info.is_gamepad) {
            if (inv->p1_idx < 0) { inv->p1_idx = idx; inv->devs[idx].slot = 1; }
            else if (inv->p2_idx < 0) { inv->p2_idx = idx; inv->devs[idx].slot = 2; }
        }
    }
    closedir(d);

    /* If no gamepads found, assign first keyboard as P1 for display clarity */
    if (inv->p1_idx < 0) {
        for (int i = 0; i < inv->count; i++) {
            if (inv->devs[i].is_keyboard) {
                inv->p1_idx = i;
                inv->devs[i].slot = 1;
                break;
            }
        }
    }
    return inv->count;
}

void input_inventory_swap_p1_p2(input_inventory_t *inv) {
    if (!inv) return;
    int old1 = inv->p1_idx;
    int old2 = inv->p2_idx;
    if (old1 >= 0 && old1 < inv->count) inv->devs[old1].slot = (old2 >= 0) ? 2 : 1;
    if (old2 >= 0 && old2 < inv->count) inv->devs[old2].slot = 1;
    if (old2 >= 0) {
        inv->p1_idx = old2;
        inv->p2_idx = old1;
    }
}
