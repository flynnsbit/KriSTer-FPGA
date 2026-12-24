#define _GNU_SOURCE
#include "input_map.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *BTN_NAMES[MAP_BTN_COUNT] = {
    "UP", "DOWN", "LEFT", "RIGHT",
    "A", "B", "X", "Y",
    "L", "R", "START", "SELECT", "MENU", "COIN"
};

const char *input_btn_name(input_logical_btn_t b) {
    if ((int)b < 0 || b >= MAP_BTN_COUNT) return "UNKNOWN";
    return BTN_NAMES[b];
}

const char *input_bus_name(uint16_t bustype) {
    switch (bustype) {
        case BUS_USB:       return "USB";
        case BUS_BLUETOOTH: return "Bluetooth";
        case BUS_HOST:
        case BUS_VIRTUAL:   return "Virtual";
        case BUS_I8042:     return "PS/2";
        default:            return "Other";
    }
}

static void init_common_fields(input_map_t *map, uint16_t vid, uint16_t pid, const char *name) {
    memset(map, 0, sizeof(*map));
    map->vendor = vid;
    map->product = pid;
    if (name && name[0]) snprintf(map->name, sizeof(map->name), "%s", name);
    else snprintf(map->name, sizeof(map->name), "Generic Controller");
    map->analog_deadzone = 15;
    map->analog_min = -32768;
    map->analog_max = 32767;
    map->turbo_mask = 0;
    map->turbo_hz = 12;
    map->kbd_as_joy = true;
    map->reset_combo = INPUT_DEFAULT_RESET_COMBO;
}

void input_map_defaults(input_map_t *map, uint16_t vid, uint16_t pid, const char *name) {
    if (!map) return;
    init_common_fields(map, vid, pid, name);
    map->is_keyboard = false;
    map->codes[MAP_UP]     = BTN_DPAD_UP;
    map->codes[MAP_DOWN]   = BTN_DPAD_DOWN;
    map->codes[MAP_LEFT]   = BTN_DPAD_LEFT;
    map->codes[MAP_RIGHT]  = BTN_DPAD_RIGHT;
    map->codes[MAP_A]      = BTN_SOUTH;
    map->codes[MAP_B]      = BTN_EAST;
    map->codes[MAP_X]      = BTN_WEST;
    map->codes[MAP_Y]      = BTN_NORTH;
    map->codes[MAP_L]      = BTN_TL;
    map->codes[MAP_R]      = BTN_TR;
    map->codes[MAP_START]  = BTN_START;
    map->codes[MAP_SELECT] = BTN_SELECT;
    map->codes[MAP_MENU]   = BTN_MODE;
    map->codes[MAP_COIN]   = BTN_THUMBL;
}

void input_map_keyboard_defaults(input_map_t *map, uint16_t vid, uint16_t pid, const char *name) {
    if (!map) return;
    init_common_fields(map, vid, pid, name && name[0] ? name : "Keyboard");
    map->is_keyboard = true;
    map->codes[MAP_UP]     = KEY_UP;
    map->codes[MAP_DOWN]   = KEY_DOWN;
    map->codes[MAP_LEFT]   = KEY_LEFT;
    map->codes[MAP_RIGHT]  = KEY_RIGHT;
    map->codes[MAP_A]      = KEY_Z;
    map->codes[MAP_B]      = KEY_X;
    map->codes[MAP_X]      = KEY_A;
    map->codes[MAP_Y]      = KEY_S;
    map->codes[MAP_L]      = KEY_Q;
    map->codes[MAP_R]      = KEY_W;
    map->codes[MAP_START]  = KEY_1;
    map->codes[MAP_SELECT] = KEY_RIGHTSHIFT;
    map->codes[MAP_MENU]   = KEY_F12;
    map->codes[MAP_COIN]   = KEY_5;
}

void input_map_path(char *out, size_t n, const char *inputs_dir, uint16_t vid, uint16_t pid) {
    snprintf(out, n, "%s/input_%04x_%04x.map",
             (inputs_dir && inputs_dir[0]) ? inputs_dir : "/media/fat/config/inputs",
             (unsigned)vid, (unsigned)pid);
}

void input_map_core_path(char *out, size_t n, const char *config_dir, const char *core_name, uint16_t vid, uint16_t pid) {
    char safe[64];
    size_t j = 0;
    if (core_name) {
        for (size_t i = 0; core_name[i] && j + 1 < sizeof(safe); i++) {
            char c = core_name[i];
            if (isalnum((unsigned char)c) || c == '_' || c == '-') safe[j++] = c;
        }
    }
    safe[j] = '\0';
    if (!safe[0]) snprintf(safe, sizeof(safe), "core");
    snprintf(out, n, "%s/%s_input_%04x_%04x.map",
             (config_dir && config_dir[0]) ? config_dir : "/media/fat/config",
             safe, (unsigned)vid, (unsigned)pid);
}

int input_map_load(input_map_t *map, const char *path) {
    if (!map || !path) return -1;
    FILE *f = fopen(path, "r");
    if (!f) return -1;

    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p == '\0' || *p == '#' || *p == ';') continue;
        char *eq = strchr(p, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = p;
        char *val = eq + 1;
        char *ke = key + strlen(key);
        while (ke > key && isspace((unsigned char)ke[-1])) *--ke = '\0';
        while (*val && isspace((unsigned char)*val)) val++;
        char *ve = val + strlen(val);
        while (ve > val && isspace((unsigned char)ve[-1])) *--ve = '\0';

        if (strcasecmp(key, "name") == 0) {
            snprintf(map->name, sizeof(map->name), "%s", val);
        } else if (strcasecmp(key, "vendor") == 0) {
            map->vendor = (uint16_t)strtoul(val, NULL, 16);
        } else if (strcasecmp(key, "product") == 0) {
            map->product = (uint16_t)strtoul(val, NULL, 16);
        } else if (strcasecmp(key, "is_keyboard") == 0) {
            map->is_keyboard = (atoi(val) != 0);
        } else if (strcasecmp(key, "analog_deadzone") == 0) {
            int dz = atoi(val);
            if (dz < 0) dz = 0;
            if (dz > 50) dz = 50;
            map->analog_deadzone = dz;
        } else if (strcasecmp(key, "analog_min") == 0) {
            map->analog_min = atoi(val);
        } else if (strcasecmp(key, "analog_max") == 0) {
            map->analog_max = atoi(val);
        } else if (strcasecmp(key, "turbo_mask") == 0) {
            map->turbo_mask = (uint32_t)strtoul(val, NULL, 0);
        } else if (strcasecmp(key, "turbo_hz") == 0) {
            int hz = atoi(val);
            if (hz < 1) hz = 1;
            if (hz > 30) hz = 30;
            map->turbo_hz = hz;
        } else if (strcasecmp(key, "kbd_as_joy") == 0) {
            map->kbd_as_joy = (atoi(val) != 0);
        } else if (strcasecmp(key, "reset_combo") == 0) {
            map->reset_combo = (uint32_t)strtoul(val, NULL, 0);
        } else {
            for (int b = 0; b < MAP_BTN_COUNT; b++) {
                if (strcasecmp(key, BTN_NAMES[b]) == 0) {
                    map->codes[b] = (int)strtol(val, NULL, 0);
                    break;
                }
            }
        }
    }
    fclose(f);
    return 0;
}

int input_map_load_for_core(input_map_t *map, const char *config_dir, const char *core_name,
                            uint16_t vid, uint16_t pid, bool is_keyboard, const char *name,
                            char *loaded_path, size_t loaded_path_len) {
    if (!map) return 0;
    if (is_keyboard) input_map_keyboard_defaults(map, vid, pid, name);
    else input_map_defaults(map, vid, pid, name);
    if (loaded_path && loaded_path_len) loaded_path[0] = '\0';

    const char *base = (config_dir && config_dir[0]) ? config_dir : "/media/fat/config";
    char cand[512];

    if (core_name && core_name[0]) {
        input_map_core_path(cand, sizeof(cand), base, core_name, vid, pid);
        if (access(cand, R_OK) == 0 && input_map_load(map, cand) == 0) {
            if (loaded_path && loaded_path_len) snprintf(loaded_path, loaded_path_len, "%s", cand);
            return 1;
        }
        char sub[512];
        snprintf(sub, sizeof(sub), "%s/inputs", base);
        input_map_core_path(cand, sizeof(cand), sub, core_name, vid, pid);
        if (access(cand, R_OK) == 0 && input_map_load(map, cand) == 0) {
            if (loaded_path && loaded_path_len) snprintf(loaded_path, loaded_path_len, "%s", cand);
            return 1;
        }
    }

    input_map_path(cand, sizeof(cand), base, vid, pid);
    if (access(cand, R_OK) == 0 && input_map_load(map, cand) == 0) {
        if (loaded_path && loaded_path_len) snprintf(loaded_path, loaded_path_len, "%s", cand);
        return 2;
    }

    char sub[512];
    snprintf(sub, sizeof(sub), "%s/inputs", base);
    input_map_path(cand, sizeof(cand), sub, vid, pid);
    if (access(cand, R_OK) == 0 && input_map_load(map, cand) == 0) {
        if (loaded_path && loaded_path_len) snprintf(loaded_path, loaded_path_len, "%s", cand);
        return 2;
    }
    return 0;
}

int input_map_save(const input_map_t *map, const char *path) {
    if (!map || !path) return -1;
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;

    fprintf(f, "# KV260 MiSTer controller/keyboard mapping\n");
    fprintf(f, "name=%s\n", map->name);
    fprintf(f, "vendor=%04x\n", (unsigned)map->vendor);
    fprintf(f, "product=%04x\n", (unsigned)map->product);
    fprintf(f, "is_keyboard=%d\n", map->is_keyboard ? 1 : 0);
    fprintf(f, "analog_deadzone=%d\n", map->analog_deadzone);
    fprintf(f, "analog_min=%d\n", map->analog_min);
    fprintf(f, "analog_max=%d\n", map->analog_max);
    fprintf(f, "turbo_mask=0x%x\n", map->turbo_mask);
    fprintf(f, "turbo_hz=%d\n", map->turbo_hz);
    fprintf(f, "kbd_as_joy=%d\n", map->kbd_as_joy ? 1 : 0);
    fprintf(f, "reset_combo=0x%x\n", map->reset_combo);
    for (int b = 0; b < MAP_BTN_COUNT; b++) {
        fprintf(f, "%s=%d\n", BTN_NAMES[b], map->codes[b]);
    }
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

input_logical_btn_t input_map_lookup(const input_map_t *map, int ev_code) {
    if (!map || ev_code < 0) return MAP_BTN_COUNT;
    for (int b = 0; b < MAP_BTN_COUNT; b++) {
        if (map->codes[b] == ev_code) return (input_logical_btn_t)b;
    }
    return MAP_BTN_COUNT;
}

int input_normalize_axis(const input_map_t *map, int raw_val) {
    if (!map || map->analog_max <= map->analog_min) return 0;
    long mid = ((long)map->analog_min + (long)map->analog_max) / 2;
    long half = ((long)map->analog_max - (long)map->analog_min) / 2;
    if (half <= 0) return 0;
    long centered = (long)raw_val - mid;
    long scaled = (centered * 1000L) / half;
    if (scaled < -1000) scaled = -1000;
    if (scaled > 1000) scaled = 1000;
    int dz = map->analog_deadzone * 10; /* 0..50% -> 0..500 */
    if (scaled > -dz && scaled < dz) return 0;
    return (int)scaled;
}

int input_axis_to_dir(const input_map_t *map, int raw_val) {
    int n = input_normalize_axis(map, raw_val);
    if (n <= -400) return -1;
    if (n >= 400) return 1;
    return 0;
}

uint32_t input_apply_turbo(uint32_t raw_mask, uint32_t turbo_mask, int turbo_hz, uint64_t now_ms) {
    if (!turbo_mask) return raw_mask;
    if (turbo_hz < 1) turbo_hz = 1;
    if (turbo_hz > 30) turbo_hz = 30;
    uint64_t half_period_ms = (uint64_t)(500 / turbo_hz);
    if (half_period_ms == 0) half_period_ms = 1;
    bool phase_on = ((now_ms / half_period_ms) & 1ULL) == 0ULL;
    if (phase_on) return raw_mask;
    return raw_mask & ~turbo_mask;
}

bool input_check_reset_combo(uint32_t mask, uint32_t reset_combo) {
    if (!reset_combo) return false;
    return (mask & reset_combo) == reset_combo;
}

static bool test_bit(const unsigned long *bits, int bit) {
    return (bits[bit / (8 * sizeof(unsigned long))] >> (bit % (8 * sizeof(unsigned long)))) & 1UL;
}

int input_inventory_scan(input_inventory_t *inv, const char *input_dir, const char *inputs_map_dir) {
    if (!inv) return -1;
    memset(inv, 0, sizeof(*inv));
    inv->p1_idx = -1;
    inv->p2_idx = -1;

    const char *dirp = (input_dir && input_dir[0]) ? input_dir : "/dev/input";
    DIR *d = opendir(dirp);
    if (!d) return -1;

    struct dirent *de;
    while ((de = readdir(d)) != NULL && inv->count < INPUT_MAX_DEVICES) {
        if (strncmp(de->d_name, "event", 5) != 0) continue;
        char path[128];
        snprintf(path, sizeof(path), "%s/%s", dirp, de->d_name);

        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;

        input_device_info_t info;
        memset(&info, 0, sizeof(info));
        snprintf(info.path, sizeof(info.path), "%s", path);

        struct input_id id;
        memset(&id, 0, sizeof(id));
        if (ioctl(fd, EVIOCGID, &id) == 0) {
            info.bustype = id.bustype;
            info.vendor = id.vendor;
            info.product = id.product;
        }
        if (ioctl(fd, EVIOCGNAME(sizeof(info.name)), info.name) < 0) {
            snprintf(info.name, sizeof(info.name), "%s", de->d_name);
        }

        unsigned long keybits[(KEY_MAX / (8 * sizeof(unsigned long))) + 1];
        unsigned long relbits[(REL_MAX / (8 * sizeof(unsigned long))) + 1];
        memset(keybits, 0, sizeof(keybits));
        memset(relbits, 0, sizeof(relbits));
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits) >= 0) {
            info.is_gamepad = test_bit(keybits, BTN_GAMEPAD) || test_bit(keybits, BTN_JOYSTICK) ||
                              test_bit(keybits, BTN_SOUTH) || test_bit(keybits, BTN_TRIGGER);
            info.is_keyboard = test_bit(keybits, KEY_A) && test_bit(keybits, KEY_ENTER);
        }
        if (ioctl(fd, EVIOCGBIT(EV_REL, sizeof(relbits)), relbits) >= 0) {
            info.is_mouse = test_bit(relbits, REL_X) && test_bit(relbits, REL_Y);
        }
        close(fd);

        if (!info.is_gamepad && !info.is_keyboard && !info.is_mouse) continue;

        char mpath[256];
        input_map_path(mpath, sizeof(mpath), inputs_map_dir, info.vendor, info.product);
        info.has_map = (access(mpath, R_OK) == 0);

        inv->devs[inv->count++] = info;
    }
    closedir(d);

    for (int i = 0; i < inv->count; i++) {
        if (!inv->devs[i].is_gamepad) continue;
        if (inv->p1_idx < 0) { inv->p1_idx = i; inv->devs[i].slot = 1; }
        else if (inv->p2_idx < 0) { inv->p2_idx = i; inv->devs[i].slot = 2; }
    }
    if (inv->p1_idx < 0) {
        for (int i = 0; i < inv->count; i++) {
            if (inv->devs[i].is_keyboard) { inv->p1_idx = i; inv->devs[i].slot = 1; break; }
        }
    }
    return inv->count;
}

void input_inventory_swap_p1_p2(input_inventory_t *inv) {
    if (!inv) return;
    int a = inv->p1_idx;
    int b = inv->p2_idx;
    inv->p1_idx = b;
    inv->p2_idx = a;
    if (inv->p1_idx >= 0 && inv->p1_idx < inv->count) inv->devs[inv->p1_idx].slot = 1;
    if (inv->p2_idx >= 0 && inv->p2_idx < inv->count) inv->devs[inv->p2_idx].slot = 2;
}

int input_hotplug_init(input_hotplug_t *hp, const char *input_dir) {
    if (!hp) return -1;
    memset(hp, 0, sizeof(*hp));
    hp->inotify_fd = -1;
    hp->watch_fd = -1;
    snprintf(hp->watch_dir, sizeof(hp->watch_dir), "%s",
             (input_dir && input_dir[0]) ? input_dir : "/dev/input");
    hp->inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (hp->inotify_fd < 0) return -1;
    hp->watch_fd = inotify_add_watch(hp->inotify_fd, hp->watch_dir, IN_CREATE | IN_DELETE);
    if (hp->watch_fd < 0) {
        close(hp->inotify_fd);
        hp->inotify_fd = -1;
        return -1;
    }
    return 0;
}

int input_hotplug_poll(input_hotplug_t *hp, char *toast_out, size_t toast_len) {
    if (!hp || hp->inotify_fd < 0) return -1;
    char buf[1024] __attribute__((aligned(__alignof__(struct inotify_event))));
    ssize_t n = read(hp->inotify_fd, buf, sizeof(buf));
    if (n <= 0) {
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
        return (n == 0) ? 0 : -1;
    }
    int events = 0;
    for (char *p = buf; p < buf + n; ) {
        const struct inotify_event *ev = (const struct inotify_event *)p;
        if (ev->len > 0 && strncmp(ev->name, "event", 5) == 0) {
            events++;
            if (toast_out && toast_len) {
                if (ev->mask & IN_CREATE)
                    snprintf(toast_out, toast_len, "Controller connected: %s", ev->name);
                else if (ev->mask & IN_DELETE)
                    snprintf(toast_out, toast_len, "Controller removed: %s", ev->name);
            }
        }
        p += sizeof(struct inotify_event) + ev->len;
    }
    return events;
}

void input_hotplug_close(input_hotplug_t *hp) {
    if (!hp) return;
    if (hp->inotify_fd >= 0) {
        if (hp->watch_fd >= 0) inotify_rm_watch(hp->inotify_fd, hp->watch_fd);
        close(hp->inotify_fd);
    }
    hp->inotify_fd = -1;
    hp->watch_fd = -1;
}
