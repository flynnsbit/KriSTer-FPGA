// SPDX-License-Identifier: MIT
#define _GNU_SOURCE
#include "z86-platform.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define CONFIGFS_ROOT   "/sys/kernel/config"
#define OVERLAY_ROOT    "/sys/kernel/config/device-tree/overlays"
#define OVERLAY_APP     "/sys/kernel/config/device-tree/overlays/z86-pc"
#define OVERLAY_PL0     "/sys/kernel/config/device-tree/overlays/z86-pl0"
#define DEBUGFS_ROOT    "/sys/kernel/debug"
#define PL0_RATE_PATH   "/sys/kernel/debug/clk/pl0_ref/clk_rate"
#define DP_DEVICE       "fd4a0000.display"
#define DP_DEVICE_DIR   "/sys/bus/platform/devices/" DP_DEVICE

static int cmp_u32(const void *a, const void *b)
{
	uint32_t ua = *(const uint32_t *)a;
	uint32_t ub = *(const uint32_t *)b;
	return (ua > ub) - (ua < ub);
}

int z86_parse_clock_spec(const char *spec, uint32_t *hz_out, bool *is_mhz_out)
{
	char *end = NULL;
	double val;
	bool is_mhz = false;

	if (!spec || !*spec)
		return -1;
	errno = 0;
	val = strtod(spec, &end);
	if (errno || end == spec || !(val > 0.0))
		return -1;
	while (*end && isspace((unsigned char)*end))
		end++;
	if (*end == '\0') {
		is_mhz = (val <= 1000.0);
	} else if (!strcasecmp(end, "mhz") || !strcasecmp(end, "m")) {
		is_mhz = true;
	} else if (!strcasecmp(end, "hz")) {
		is_mhz = false;
	} else {
		return -1;
	}

	double hz = is_mhz ? (val * 1e6) : val;
	if (hz < 10000000.0 || hz > 250000000.0)
		return -1;
	if (hz_out)
		*hz_out = (uint32_t)llround(hz);
	if (is_mhz_out)
		*is_mhz_out = is_mhz;
	return 0;
}

size_t z86_scan_clock_overlays(const char *overlay_dir, uint32_t *rates,
			       size_t max_rates)
{
	DIR *dir;
	struct dirent *entry;
	size_t count = 0;

	if (!overlay_dir)
		overlay_dir = Z86_DEFAULT_OVERLAY_DIR;
	dir = opendir(overlay_dir);
	if (!dir)
		return 0;
	while ((entry = readdir(dir)) != NULL) {
		unsigned long hz = 0;
		char suffix[16] = {0};
		if (sscanf(entry->d_name, "pl0-%lu%15s", &hz, suffix) != 2)
			continue;
		if (strcmp(suffix, ".dtbo") != 0)
			continue;
		if (hz < 10000000UL || hz > 250000000UL)
			continue;
		if (count < max_rates)
			rates[count++] = (uint32_t)hz;
	}
	closedir(dir);
	if (count > 1)
		qsort(rates, count, sizeof(rates[0]), cmp_u32);
	return count;
}

int z86_pick_clock_overlay(const char *overlay_dir, const char *spec,
			   uint32_t *rate_hz, char *path_out, size_t path_len)
{
	uint32_t want_hz = 0;
	bool is_mhz = false;
	uint32_t rates[64];
	size_t n, i;
	uint32_t best = 0;
	uint64_t best_diff = UINT64_MAX;
	uint64_t max_diff;

	if (!overlay_dir)
		overlay_dir = Z86_DEFAULT_OVERLAY_DIR;
	if (z86_parse_clock_spec(spec, &want_hz, &is_mhz) != 0)
		return -1;
	n = z86_scan_clock_overlays(overlay_dir, rates,
				    sizeof(rates) / sizeof(rates[0]));
	if (n == 0)
		return -1;
	max_diff = is_mhz ? 4500000ULL : 1000ULL;
	for (i = 0; i < n; i++) {
		uint64_t diff = rates[i] > want_hz ?
				(uint64_t)(rates[i] - want_hz) :
				(uint64_t)(want_hz - rates[i]);
		if (diff < best_diff) {
			best_diff = diff;
			best = rates[i];
		}
	}
	if (best_diff > max_diff)
		return -1;
	if (rate_hz)
		*rate_hz = best;
	if (path_out && path_len > 0)
		snprintf(path_out, path_len, "%s/pl0-%u.dtbo",
			 overlay_dir, best);
	return 0;
}

static bool dir_exists(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool file_exists(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool link_exists(const char *path)
{
	struct stat st;
	return lstat(path, &st) == 0 && S_ISLNK(st.st_mode);
}

static void ensure_fs_mounted(const char *target, const char *fstype,
			      const char *probe)
{
	if (access(probe, F_OK) == 0)
		return;
	(void)mount("none", target, fstype, 0, NULL);
}

int z86_read_pl0_hz(uint32_t *hz_out)
{
	FILE *f;
	unsigned long measured = 0;

	ensure_fs_mounted(DEBUGFS_ROOT, "debugfs", PL0_RATE_PATH);
	f = fopen(PL0_RATE_PATH, "r");
	if (!f)
		return -1;
	if (fscanf(f, "%lu", &measured) != 1 ||
	    measured < 10000000UL || measured > 250000000UL) {
		fclose(f);
		return -1;
	}
	fclose(f);
	if (hz_out)
		*hz_out = (uint32_t)measured;
	return 0;
}

void z86_list_clocks(const char *overlay_dir)
{
	uint32_t rates[64];
	uint32_t cur = 0;
	size_t n, i;

	if (!overlay_dir)
		overlay_dir = Z86_DEFAULT_OVERLAY_DIR;
	if (z86_read_pl0_hz(&cur) == 0)
		printf("Current PL0 clock: %.3f MHz (%u Hz)\n",
		       (double)cur / 1e6, cur);
	else
		printf("Current PL0 clock: unavailable\n");
	n = z86_scan_clock_overlays(overlay_dir, rates,
				    sizeof(rates) / sizeof(rates[0]));
	if (n == 0) {
		printf("Installed PL0 overlays (%s): none\n", overlay_dir);
		return;
	}
	printf("Installed PL0 overlays (%s):\n", overlay_dir);
	for (i = 0; i < n; i++)
		printf("  %6.2f MHz  (%u Hz)  pl0-%u.dtbo\n",
		       (double)rates[i] / 1e6, rates[i], rates[i]);
}

static int write_text_file(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY);
	size_t len = strlen(text);
	ssize_t n;

	if (fd < 0)
		return -1;
	n = write(fd, text, len);
	close(fd);
	return (n == (ssize_t)len) ? 0 : -1;
}

static int read_text_line(const char *path, char *buf, size_t len)
{
	FILE *f = fopen(path, "r");
	size_t n;

	if (!f)
		return -1;
	if (!fgets(buf, (int)len, f)) {
		fclose(f);
		return -1;
	}
	fclose(f);
	n = strlen(buf);
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
		buf[--n] = '\0';
	return 0;
}

static int copy_file_to_path(const char *src_path, const char *dst_path)
{
	int in_fd = open(src_path, O_RDONLY);
	int out_fd = -1;
	uint8_t buf[65536];
	ssize_t n;
	int ret = -1;

	if (in_fd < 0)
		return -1;
	out_fd = open(dst_path, O_WRONLY);
	if (out_fd < 0)
		goto out;
	while ((n = read(in_fd, buf, sizeof(buf))) > 0) {
		ssize_t done = 0;
		while (done < n) {
			ssize_t w = write(out_fd, buf + done, (size_t)(n - done));
			if (w <= 0)
				goto out;
			done += w;
		}
	}
	if (n == 0)
		ret = 0;
out:
	if (out_fd >= 0)
		close(out_fd);
	close(in_fd);
	return ret;
}

static int run_cmd(char *const argv[])
{
	pid_t pid = fork();
	int status = 0;

	if (pid < 0)
		return -1;
	if (pid == 0) {
		execvp(argv[0], argv);
		_exit(127);
	}
	while (waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR)
			return -1;
	}
	return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : -1;
}



/* Tier 2: program CRL_APB PL0_REF_CTRL directly. Kernel 6.18 pl0-*.dtbo does not
 * change the hardware divider, and debugfs pl0_ref is a stale CCF cache. */
#define Z86_CRL_PL0_PHYS   0xFF5E00C0UL
#define Z86_PL0_SRC_HZ     1499985000ULL
#define Z86_AUDIO_WIZ_PHYS 0xA0050000UL
#define Z86_AUDIO_TARGET   24576000ULL

static int z86_map_phys(unsigned long phys, size_t len, volatile uint32_t **out, void **map_out, int *fd_out)
{
	long ps = sysconf(_SC_PAGESIZE);
	unsigned long base = phys & ~((unsigned long)ps - 1);
	unsigned long off = phys - base;
	int fd = open("/dev/mem", O_RDWR | O_SYNC);
	void *m;
	if (fd < 0)
		return -1;
	m = mmap(NULL, off + len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)base);
	if (m == MAP_FAILED) {
		close(fd);
		return -1;
	}
	*map_out = m;
	*fd_out = fd;
	*out = (volatile uint32_t *)((char *)m + off);
	return 0;
}

static void z86_unmap_phys(void *m, size_t len, int fd)
{
	munmap(m, len);
	close(fd);
}

static int z86_iomem_reserved_ok(void)
{
	FILE *f = fopen("/proc/iomem", "r");
	char line[256];
	int ok = 0;
	if (!f)
		return -1;
	while (fgets(line, sizeof(line), f)) {
		if (strstr(line, "40000000-5fffffff") && strstr(line, "reserved"))
			ok = 1;
	}
	fclose(f);
	return ok ? 0 : -1;
}

int z86_set_pl0_mmio(uint32_t target_hz)
{
	volatile uint32_t *reg;
	void *map;
	int fd;
	uint32_t before, after, div0, div1, best_d0 = 0, best_d1 = 0;
	uint64_t best_err = ~0ULL;
	size_t maplen = 4096;

	if (z86_iomem_reserved_ok() != 0)
		fprintf(stderr, "warning: /proc/iomem does not show 40000000-5fffffff reserved\n");

	for (div1 = 1; div1 <= 8; div1++) {
		for (div0 = 1; div0 <= 63; div0++) {
			uint64_t hz = Z86_PL0_SRC_HZ / ((uint64_t)div0 * div1);
			uint64_t err = hz > target_hz ? hz - target_hz : target_hz - hz;
			if (err < best_err) {
				best_err = err;
				best_d0 = div0;
				best_d1 = div1;
			}
		}
	}
	if (best_err > (uint64_t)target_hz / 500ULL) {
		fprintf(stderr, "PL0 %u Hz is not reachable with integer CRL dividers (best error %llu Hz)\n",
			target_hz, (unsigned long long)best_err);
		return -1;
	}
	if (z86_map_phys(Z86_CRL_PL0_PHYS, 4, &reg, &map, &fd) != 0) {
		perror("map PL0_REF_CTRL");
		return -1;
	}
	before = *reg;
	after = before;
	after &= ~((0x3fu << 8) | (0x3fu << 16));
	after |= (best_d0 & 0x3fu) << 8;
	after |= (best_d1 & 0x3fu) << 16;
	after |= (1u << 24); /* CLKACT */
	*reg = after;
	after = *reg;
	z86_unmap_phys(map, maplen, fd);
	printf("PL0_REF_CTRL 0x%08x -> 0x%08x (div0=%u div1=%u) for %u Hz\n",
	       before, after, best_d0, best_d1, target_hz);
	if (((after >> 8) & 0x3f) != best_d0 || ((after >> 16) & 0x3f) != best_d1) {
		fprintf(stderr, "PL0_REF_CTRL readback mismatch\n");
		return -1;
	}
	return 0;
}

static int z86_audio_wiz_present(void)
{
	return access("/proc/device-tree/fpga-full/audio_clk_wiz_0", F_OK) == 0 ||
	       access("/sys/firmware/devicetree/base/fpga-full/audio_clk_wiz_0", F_OK) == 0 ||
	       access("/sys/kernel/debug/clk/audio_clk_wiz_0_clk_out1", F_OK) == 0;
}

int z86_reconfig_audio_clk(uint32_t pl0_hz)
{
	volatile uint32_t *r;
	void *map;
	int fd;
	uint64_t best = ~0ULL;
	unsigned m8, d, o8, bm = 0, bd = 0, bo = 0, bmf = 0, bof = 0;
	uint32_t reg0, reg2, st;
	int i;

	if (!z86_audio_wiz_present()) {
		printf("audio_clk_wiz dynamic node not present; leaving audio clock dividers unchanged\n");
		return 0;
	}
	/* Search fractional M/O in 1/8 steps. */
	for (d = 1; d <= 20; d++) {
		for (m8 = 2 * 8; m8 <= 128 * 8; m8++) {
			uint64_t vco = ((uint64_t)pl0_hz * m8) / (8ULL * d);
			if (vco < 800000000ULL || vco > 1600000000ULL)
				continue;
			for (o8 = 2 * 8; o8 <= 128 * 8; o8++) {
				uint64_t out = (vco * 8ULL) / o8;
				uint64_t err = out > Z86_AUDIO_TARGET ? out - Z86_AUDIO_TARGET : Z86_AUDIO_TARGET - out;
				if (err < best) {
					best = err;
					bm = m8 / 8;
					bmf = (m8 % 8) * 125;
					bd = d;
					bo = o8 / 8;
					bof = (o8 % 8) * 125;
					if (!err)
						goto found;
				}
			}
		}
	}
found:
	if (best > Z86_AUDIO_TARGET / 1000ULL) {
		fprintf(stderr, "no audio MMCM setting within 1000 ppm (best err %llu)\n", (unsigned long long)best);
		return -1;
	}
	if (z86_map_phys(Z86_AUDIO_WIZ_PHYS, 0x1000, &r, &map, &fd) != 0) {
		perror("map audio_clk_wiz");
		return -1;
	}
	reg2 = (bo & 0xffu) | ((bof & 0x3ffu) << 8);
	reg0 = (bd & 0xffu) | ((bm & 0xffu) << 8) | ((bmf & 0x3ffu) << 16);
	r[0x208 / 4] = reg2;
	r[0x200 / 4] = reg0;
	r[0x20C / 4] = 0;
	st = r[0x04 / 4];
	for (i = 0; i < 1000 && !(st & 1u); i++) {
		usleep(10);
		st = r[0x04 / 4];
	}
	r[0x25C / 4] = 0x03;
	for (i = 0; i < 1000; i++) {
		usleep(10);
		st = r[0x04 / 4];
		if (st & 1u)
			break;
	}
	z86_unmap_phys(map, 0x1000, fd);
	printf("audio_clk_wiz: in %u Hz M=%u.%03u D=%u O=%u.%03u err=%llu Hz locked=%u\n",
	       pl0_hz, bm, bmf, bd, bo, bof, (unsigned long long)best, (st & 1u) ? 1u : 0u);
	return (st & 1u) ? 0 : -1;
}

int z86_set_pl0_overlay(const char *overlay_dir, uint32_t target_hz)
{
	/* Kernel 6.18 pl0-*.dtbo does not update CRL_APB PL0_REF_CTRL.
	 * Program the divider directly and then retune audio_clk_wiz if present. */
	(void)overlay_dir;
	if (z86_set_pl0_mmio(target_hz) != 0)
		return -1;
	if (z86_reconfig_audio_clk(target_hz) != 0)
		return -1;
	return 0;
}

static int unbind_dp(void)
{
	char link_path[PATH_MAX];
	char driver_path[PATH_MAX];
	char unbind_path[PATH_MAX + 16];

	snprintf(link_path, sizeof(link_path), "%s/driver", DP_DEVICE_DIR);
	if (!link_exists(link_path))
		return 0;
	if (!realpath(link_path, driver_path))
		return -1;
	snprintf(unbind_path, sizeof(unbind_path), "%s/unbind", driver_path);
	return write_text_file(unbind_path, DP_DEVICE);
}

static int bind_dp(void)
{
	static const char *const drivers[] = {
		"/sys/bus/platform/drivers/zynqmp-dpsub",
		"/sys/bus/platform/drivers/zynqmp-display",
	};
	char link_path[PATH_MAX];
	char bind_path[PATH_MAX];
	size_t i;

	snprintf(link_path, sizeof(link_path), "%s/driver", DP_DEVICE_DIR);
	if (link_exists(link_path))
		return 0;
	for (i = 0; i < sizeof(drivers) / sizeof(drivers[0]); i++) {
		if (!dir_exists(drivers[i]))
			continue;
		snprintf(bind_path, sizeof(bind_path), "%s/bind", drivers[i]);
		return write_text_file(bind_path, DP_DEVICE);
	}
	fprintf(stderr, "Cannot find the ZynqMP DisplayPort driver.\n");
	return -1;
}

static void restore_console(void)
{
	const char *blank = "/sys/class/graphics/fb0/blank";
	int i;

	for (i = 0; i < 50; i++) {
		if (access(blank, W_OK) == 0)
			break;
		usleep(100000);
	}
	if (access(blank, W_OK) == 0)
		(void)write_text_file(blank, "0");
}

int z86_find_uio(char *dev_out, size_t dev_len, int *idx_out)
{
	DIR *dir = opendir("/sys/class/uio");
	struct dirent *entry;

	if (!dir)
		return -1;
	while ((entry = readdir(dir)) != NULL) {
		char path[PATH_MAX], name[64];
		int idx = -1;
		char extra = '\0';
		if (sscanf(entry->d_name, "uio%d%c", &idx, &extra) != 1 || idx < 0)
			continue;
		snprintf(path, sizeof(path), "/sys/class/uio/uio%d/name", idx);
		if (read_text_line(path, name, sizeof(name)) == 0 &&
		    strcmp(name, "z86") == 0) {
			if (dev_out && dev_len > 0)
				snprintf(dev_out, dev_len, "/dev/uio%d", idx);
			if (idx_out)
				*idx_out = idx;
			closedir(dir);
			return 0;
		}
	}
	closedir(dir);
	errno = ENODEV;
	return -1;
}

static bool use_configfs_backend(void)
{
	return file_exists(Z86_DEFAULT_APP_DIR "/z86_pc.bit.bin") &&
	       file_exists(Z86_DEFAULT_APP_DIR "/z86_pc.dtbo");
}

static bool wait_for_uio(void)
{
	int i;

	for (i = 0; i < 20; i++) {
		if (z86_find_uio(NULL, 0, NULL) == 0)
			return true;
		usleep(250000);
	}
	return z86_find_uio(NULL, 0, NULL) == 0;
}

int z86_fpga_load(uint32_t target_clock_hz, const char *overlay_dir)
{
	char *modprobe_argv[] = { "modprobe", "z86_uio", NULL };

	if (!overlay_dir)
		overlay_dir = Z86_DEFAULT_OVERLAY_DIR;
	ensure_fs_mounted(CONFIGFS_ROOT, "configfs", OVERLAY_ROOT);

	if (use_configfs_backend()) {
		bool loaded = dir_exists(OVERLAY_APP);
		if (loaded) {
			if (target_clock_hz != 0 &&
			    z86_set_pl0_overlay(overlay_dir, target_clock_hz) != 0)
				return -1;
			(void)bind_dp();
			return wait_for_uio() ? 0 : -1;
		}
		(void)run_cmd(modprobe_argv);
		(void)unlink("/lib/firmware/z86_pc.bit.bin");
		if (symlink("z86-pc/z86_pc.bit.bin",
			    "/lib/firmware/z86_pc.bit.bin") != 0) {
			perror("symlink /lib/firmware/z86_pc.bit.bin");
			return -1;
		}
		if (unbind_dp() != 0)
			return -1;
		if (target_clock_hz != 0 &&
		    z86_set_pl0_overlay(overlay_dir, target_clock_hz) != 0) {
			(void)bind_dp();
			restore_console();
			return -1;
		}
		if (mkdir(OVERLAY_APP, 0755) != 0) {
			perror("mkdir " OVERLAY_APP);
			(void)bind_dp();
			restore_console();
			return -1;
		}
		if (copy_file_to_path(Z86_DEFAULT_APP_DIR "/z86_pc.dtbo",
				      OVERLAY_APP "/dtbo") != 0) {
			perror("apply " Z86_DEFAULT_APP_DIR "/z86_pc.dtbo");
			(void)rmdir(OVERLAY_APP);
			(void)bind_dp();
			restore_console();
			return -1;
		}
		char status_buf[64] = {0};
		(void)read_text_line(OVERLAY_APP "/status", status_buf,
				     sizeof(status_buf));
		if (strcmp(status_buf, "applied") != 0) {
			fprintf(stderr, "z86 FPGA overlay did not apply (%s)\n",
				status_buf);
			(void)rmdir(OVERLAY_APP);
			(void)bind_dp();
			restore_console();
			return -1;
		}
		if (bind_dp() != 0)
			return -1;
		if (!wait_for_uio()) {
			fprintf(stderr, "z86 UIO device did not appear after load\n");
			return -1;
		}
		return 0;
	}

	fprintf(stderr, "No z86 FPGA app found in %s.\n", Z86_DEFAULT_APP_DIR);
	return -1;
}

static void restore_default_pl0(const char *overlay_dir)
{
	uint32_t hz = 0;

	if (z86_pick_clock_overlay(overlay_dir, "100", &hz, NULL, 0) == 0)
		(void)z86_set_pl0_overlay(overlay_dir, hz);
}

int z86_fpga_unload(const char *overlay_dir)
{
	if (!overlay_dir)
		overlay_dir = Z86_DEFAULT_OVERLAY_DIR;
	ensure_fs_mounted(CONFIGFS_ROOT, "configfs", OVERLAY_ROOT);

	if (dir_exists(OVERLAY_APP)) {
		if (unbind_dp() != 0)
			return -1;
		if (rmdir(OVERLAY_APP) != 0) {
			perror("rmdir " OVERLAY_APP);
			(void)bind_dp();
			restore_console();
			return -1;
		}
		restore_default_pl0(overlay_dir);
		(void)bind_dp();
		restore_console();
		return 0;
	}

	(void)bind_dp();
	restore_console();
	return 0;
}

void z86_fpga_status(const char *overlay_dir)
{
	char buf[256] = {0};
	char uio_dev[64] = {0};
	uint32_t pl0_hz = 0;

	if (!overlay_dir)
		overlay_dir = Z86_DEFAULT_OVERLAY_DIR;
	if (read_text_line("/proc/device-tree/model", buf, sizeof(buf)) == 0)
		printf("Board: %s\n", buf);
	ensure_fs_mounted(CONFIGFS_ROOT, "configfs", OVERLAY_ROOT);
	if (dir_exists(OVERLAY_APP) &&
	    read_text_line(OVERLAY_APP "/status", buf, sizeof(buf)) == 0) {
		printf("FPGA overlay: %s (configfs)\n", buf);
	} else if (z86_find_uio(NULL, 0, NULL) == 0) {
		printf("FPGA overlay: active\n");
	} else {
		printf("FPGA overlay: none\n");
	}
	if (z86_read_pl0_hz(&pl0_hz) == 0)
		printf("PL0 clock: %.3f MHz (%u Hz)\n",
		       (double)pl0_hz / 1e6, pl0_hz);
	else
		printf("PL0 clock: unavailable\n");
	if (z86_find_uio(uio_dev, sizeof(uio_dev), NULL) == 0) {
		printf("z86 controller: %s\n", uio_dev);
	} else {
		printf("z86 controller: unavailable\n");
	}
	FILE *mem = fopen("/proc/meminfo", "r");
	if (mem) {
		char line[128];
		while (fgets(line, sizeof(line), mem)) {
			unsigned long cma = 0;
			if (sscanf(line, "CmaFree: %lu kB", &cma) == 1) {
				printf("CMA free: %lu KiB\n", cma);
				break;
			}
		}
		fclose(mem);
	}
	char link_path[PATH_MAX], drv_path[PATH_MAX];
	snprintf(link_path, sizeof(link_path), "%s/driver", DP_DEVICE_DIR);
	if (link_exists(link_path) && realpath(link_path, drv_path)) {
		const char *base = strrchr(drv_path, '/');
		printf("DPSUB driver: %s\n", base ? base + 1 : drv_path);
	} else {
		printf("DPSUB driver: unbound\n");
	}
	z86_list_clocks(overlay_dir);
}

static bool test_bit(const unsigned long *bits, unsigned bit)
{
	const unsigned w = sizeof(unsigned long) * 8U;
	return (bits[bit / w] & (1UL << (bit % w))) != 0;
}

void z86_detect_input(char *kbd_out, size_t kbd_len,
		      char *mouse_out, size_t mouse_len)
{
	unsigned i;
	bool want_kbd = (kbd_out && kbd_len > 0 && kbd_out[0] == '\0');
	bool want_mouse = (mouse_out && mouse_len > 0 && mouse_out[0] == '\0');

	for (i = 0; i < 64 && (want_kbd || want_mouse); i++) {
		char path[64];
		unsigned long ev_bits[(EV_MAX + 63) / 64] = {0};
		unsigned long key_bits[(KEY_MAX + 63) / 64] = {0};
		unsigned long rel_bits[(REL_MAX + 63) / 64] = {0};
		int fd;

		snprintf(path, sizeof(path), "/dev/input/event%u", i);
		fd = open(path, O_RDONLY | O_NONBLOCK);
		if (fd < 0)
			continue;
		if (ioctl(fd, EVIOCGBIT(0, sizeof(ev_bits)), ev_bits) < 0) {
			close(fd);
			continue;
		}
		if (test_bit(ev_bits, EV_KEY))
			(void)ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)),
				    key_bits);
		if (test_bit(ev_bits, EV_REL))
			(void)ioctl(fd, EVIOCGBIT(EV_REL, sizeof(rel_bits)),
				    rel_bits);
		close(fd);

		if (want_mouse && test_bit(ev_bits, EV_REL) &&
		    test_bit(rel_bits, REL_X) && test_bit(rel_bits, REL_Y) &&
		    test_bit(key_bits, BTN_LEFT)) {
			snprintf(mouse_out, mouse_len, "%s", path);
			want_mouse = false;
			continue;
		}
		if (want_kbd && test_bit(ev_bits, EV_KEY) &&
		    test_bit(key_bits, KEY_ESC) &&
		    test_bit(key_bits, KEY_ENTER) &&
		    test_bit(key_bits, KEY_A)) {
			snprintf(kbd_out, kbd_len, "%s", path);
			want_kbd = false;
		}
	}
}
