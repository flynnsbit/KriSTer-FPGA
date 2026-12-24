/*
 * hw_telemetry.c - Live KV260 Linux sysfs telemetry reader.
 *
 * Reads:
 *   - /sys/class/hwmon/hwmon* (ina260: power1_input uW, in1_input mV, curr1_input mA; temp1_input mC)
 *   - /sys/bus/iio/devices/iio:device* (ZynqMP AMS/SYSMON in_temp0_raw/offset/scale)
 *   - /sys/class/thermal/thermal_zone* (temp mC)
 *   - /proc/loadavg, /proc/meminfo, /proc/uptime
 *   - IPv4 address via getifaddrs()
 */
#define _GNU_SOURCE
#include "hw_telemetry.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool read_double_file(const char *path, double *out) {
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char buf[64];
    bool ok = (fgets(buf, sizeof(buf), f) != NULL);
    fclose(f);
    if (!ok) return false;
    *out = strtod(buf, NULL);
    return true;
}

static bool read_str_file(const char *path, char *out, size_t osz) {
    FILE *f = fopen(path, "r");
    if (!f) return false;
    bool ok = (fgets(out, (int)osz, f) != NULL);
    fclose(f);
    if (!ok) return false;
    size_t n = strlen(out);
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' ')) out[--n] = '\0';
    return true;
}

static void get_primary_ip(char *out, size_t osz) {
    snprintf(out, osz, "no-net");
    struct ifaddrs *ifaddr = NULL;
    if (getifaddrs(&ifaddr) != 0) return;
    for (struct ifaddrs *ifa = ifaddr; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        if (strcmp(ifa->ifa_name, "lo") == 0) continue;
        struct sockaddr_in *sin = (struct sockaddr_in *)ifa->ifa_addr;
        char tmp[INET_ADDRSTRLEN];
        if (inet_ntop(AF_INET, &sin->sin_addr, tmp, sizeof(tmp))) {
            snprintf(out, osz, "%s", tmp);
            break;
        }
    }
    freeifaddrs(ifaddr);
}

int hw_telemetry_read(hw_telemetry_t *t, const char *sysfs_root) {
    if (!t) return -1;
    memset(t, 0, sizeof(*t));
    const char *root = (sysfs_root && sysfs_root[0]) ? sysfs_root : "";
    char p[512];

    /* 1. Scan /sys/class/hwmon for ina260 (power/V/A) and any temp1_input */
    snprintf(p, sizeof(p), "%s/sys/class/hwmon", root);
    DIR *d = opendir(p);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (e->d_name[0] == '.') continue;
            char name[64] = "";
            char np[1024];
            snprintf(np, sizeof(np), "%s/%s/name", p, e->d_name);
            read_str_file(np, name, sizeof(name));

            if (strstr(name, "ina260") || strstr(name, "ina2")) {
                double uw = 0, mv = 0, ma = 0;
                snprintf(np, sizeof(np), "%s/%s/power1_input", p, e->d_name);
                if (read_double_file(np, &uw)) { t->power_w = uw / 1000000.0; t->has_power = true; }
                snprintf(np, sizeof(np), "%s/%s/in1_input", p, e->d_name);
                if (read_double_file(np, &mv)) t->voltage_v = mv / 1000.0;
                snprintf(np, sizeof(np), "%s/%s/curr1_input", p, e->d_name);
                if (read_double_file(np, &ma)) t->current_a = ma / 1000.0;
            }
            if (!t->has_temp) {
                double mc = 0;
                snprintf(np, sizeof(np), "%s/%s/temp1_input", p, e->d_name);
                if (read_double_file(np, &mc) && mc > -40000.0 && mc < 150000.0) {
                    t->die_temp_c = mc / 1000.0;
                    t->has_temp = true;
                }
            }
        }
        closedir(d);
    }

    /* 2. Scan /sys/bus/iio/devices for ZynqMP AMS/SYSMON temperature */
    if (!t->has_temp) {
        snprintf(p, sizeof(p), "%s/sys/bus/iio/devices", root);
        d = opendir(p);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL && !t->has_temp) {
                if (strncmp(e->d_name, "iio:device", 10) != 0) continue;
                double raw = 0, off = 0, scale = 0;
                char fp[1024];
                snprintf(fp, sizeof(fp), "%s/%s/in_temp0_ps_temp_raw", p, e->d_name);
                if (!read_double_file(fp, &raw)) {
                    snprintf(fp, sizeof(fp), "%s/%s/in_temp0_raw", p, e->d_name);
                    if (!read_double_file(fp, &raw)) continue;
                }
                snprintf(fp, sizeof(fp), "%s/%s/in_temp0_ps_temp_offset", p, e->d_name);
                if (!read_double_file(fp, &off)) {
                    snprintf(fp, sizeof(fp), "%s/%s/in_temp0_offset", p, e->d_name);
                    read_double_file(fp, &off);
                }
                snprintf(fp, sizeof(fp), "%s/%s/in_temp0_ps_temp_scale", p, e->d_name);
                if (!read_double_file(fp, &scale)) {
                    snprintf(fp, sizeof(fp), "%s/%s/in_temp0_scale", p, e->d_name);
                    read_double_file(fp, &scale);
                }
                if (scale > 0.0) {
                    t->die_temp_c = (raw + off) * scale / 1000.0;
                    t->has_temp = true;
                }
            }
            closedir(d);
        }
    }

    /* 3. Fallback: /sys/class/thermal/thermal_zone0/temp */
    if (!t->has_temp) {
        double mc = 0;
        snprintf(p, sizeof(p), "%s/sys/class/thermal/thermal_zone0/temp", root);
        if (read_double_file(p, &mc) && mc > -40000.0 && mc < 150000.0) {
            t->die_temp_c = mc / 1000.0;
            t->has_temp = true;
        }
    }

    /* 4. /proc/loadavg, /proc/uptime, /proc/meminfo */
    snprintf(p, sizeof(p), "%s/proc/loadavg", root);
    read_double_file(p, &t->load1);

    double up = 0;
    snprintf(p, sizeof(p), "%s/proc/uptime", root);
    if (read_double_file(p, &up)) t->uptime_sec = (uint64_t)up;

    snprintf(p, sizeof(p), "%s/proc/meminfo", root);
    FILE *mf = fopen(p, "r");
    if (mf) {
        char line[128];
        while (fgets(line, sizeof(line), mf)) {
            unsigned long kb = 0;
            if (sscanf(line, "MemTotal: %lu kB", &kb) == 1) t->mem_total_mb = (uint32_t)(kb / 1024UL);
            else if (sscanf(line, "MemAvailable: %lu kB", &kb) == 1) t->mem_avail_mb = (uint32_t)(kb / 1024UL);
        }
        fclose(mf);
    }

    if (root[0] == '\0') get_primary_ip(t->ip_addr, sizeof(t->ip_addr));
    else snprintf(t->ip_addr, sizeof(t->ip_addr), "mock-lan");
    return 0;
}

void hw_telemetry_format_bar(const hw_telemetry_t *t, char *buf, size_t bsz) {
    if (!t || !buf || bsz == 0) return;
    char pwr[32] = "Pwr:N/A";
    char tmp[24] = "";
    if (t->has_power) snprintf(pwr, sizeof(pwr), "%.2fW %.2fV", t->power_w, t->voltage_v);
    if (t->has_temp)  snprintf(tmp, sizeof(tmp), " %.1fC |", t->die_temp_c);
    uint32_t used = (t->mem_total_mb >= t->mem_avail_mb) ? (t->mem_total_mb - t->mem_avail_mb) : 0;
    snprintf(buf, bsz, "%s%s %u/%uMB | %s", pwr, tmp, used, t->mem_total_mb, t->ip_addr);
}
