/*
 * hw_telemetry.h - Live KV260 hardware telemetry (INA260 power/V/A, SYSMON die temp, CPU/RAM/IP).
 */
#ifndef KV260_HW_TELEMETRY_H
#define KV260_HW_TELEMETRY_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef struct {
    bool     has_temp;
    double   die_temp_c;
    bool     has_power;
    double   power_w;
    double   voltage_v;
    double   current_a;
    double   load1;
    uint32_t mem_total_mb;
    uint32_t mem_avail_mb;
    uint64_t uptime_sec;
    char     ip_addr[48];
} hw_telemetry_t;

/* sysfs_root: NULL or "" for real "/" root; pass a temp dir for mock-sysfs unit tests. */
int  hw_telemetry_read(hw_telemetry_t *t, const char *sysfs_root);
void hw_telemetry_format_bar(const hw_telemetry_t *t, char *buf, size_t bsz);

#endif /* KV260_HW_TELEMETRY_H */
