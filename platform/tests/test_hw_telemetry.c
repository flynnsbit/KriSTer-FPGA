#include "../src/hw_telemetry.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void wr(const char *p, const char *s) {
    FILE *f = fopen(p, "w"); assert(f); fputs(s, f); fclose(f);
}

int main(void) {
    char root[] = "/tmp/hw_telem_XXXXXX";
    assert(mkdtemp(root) != NULL);
    char cmd[512];
    snprintf(cmd, sizeof(cmd), "mkdir -p %s/sys/class/hwmon/hwmon1 %s/sys/bus/iio/devices/iio:device0 %s/proc", root, root, root);
    assert(system(cmd) == 0);

    char p[512];
    snprintf(p, sizeof(p), "%s/sys/class/hwmon/hwmon1/name", root); wr(p, "ina260\n");
    snprintf(p, sizeof(p), "%s/sys/class/hwmon/hwmon1/power1_input", root); wr(p, "4250000\n");
    snprintf(p, sizeof(p), "%s/sys/class/hwmon/hwmon1/in1_input", root); wr(p, "5050\n");
    snprintf(p, sizeof(p), "%s/sys/class/hwmon/hwmon1/curr1_input", root); wr(p, "840\n");

    snprintf(p, sizeof(p), "%s/sys/bus/iio/devices/iio:device0/in_temp0_ps_temp_raw", root); wr(p, "40000\n");
    snprintf(p, sizeof(p), "%s/sys/bus/iio/devices/iio:device0/in_temp0_ps_temp_offset", root); wr(p, "-35000\n");
    snprintf(p, sizeof(p), "%s/sys/bus/iio/devices/iio:device0/in_temp0_ps_temp_scale", root); wr(p, "10.0\n");

    snprintf(p, sizeof(p), "%s/proc/loadavg", root); wr(p, "0.42 0.30 0.25 1/90 123\n");
    snprintf(p, sizeof(p), "%s/proc/uptime", root); wr(p, "3600.5 12000.0\n");
    snprintf(p, sizeof(p), "%s/proc/meminfo", root); wr(p, "MemTotal: 4096000 kB\nMemAvailable: 3072000 kB\n");

    hw_telemetry_t t;
    assert(hw_telemetry_read(&t, root) == 0);
    assert(t.has_power && fabs(t.power_w - 4.25) < 0.01);
    assert(fabs(t.voltage_v - 5.05) < 0.01);
    assert(t.has_temp && fabs(t.die_temp_c - 50.0) < 0.1);
    assert(t.mem_total_mb == 4000 && t.mem_avail_mb == 3000);
    assert(t.uptime_sec == 3600);

    char bar[128];
    hw_telemetry_format_bar(&t, bar, sizeof(bar));
    assert(strstr(bar, "4.25W") != NULL);
    assert(strstr(bar, "50.0C") != NULL);

    snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
    assert(system(cmd) == 0);
    printf("PASS: test_hw_telemetry (%s)\n", bar);
    return 0;
}
