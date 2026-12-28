// SPDX-License-Identifier: MIT
#define _GNU_SOURCE
#include "z86-atapi.h"
#include "z86_regs.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define IDE1_BASE UINT16_C(0xf100)

/* Match ide.v status / mgmt_address=5 bit assignments */
#define ATA_RDY UINT8_C(0x40)
#define ATA_DSC UINT8_C(0x10)
#define ATA_DRQ UINT8_C(0x08)
#define ATA_IRQ UINT8_C(0x04)
#define ATA_END UINT8_C(0x02)
#define ATA_ERR UINT8_C(0x01)

/* ATAPI Interrupt Reason (0x172 / sector_count) */
#define ATAPI_IR_COD UINT8_C(0x01) /* 1=Command/Status, 0=Data */
#define ATAPI_IR_IO  UINT8_C(0x02) /* 1=Device->Host, 0=Host->Device */

/* Cap single DRQ chunk to 8 KiB (4096 words), safely within ide.v's 8192-word dpram */
#define ATAPI_MAX_CHUNK_BYTES 8192U
#define ATAPI_MAX_TRACKS      99U

/* TCP CD server protocol (cd_server.py) */
#define ZCD_MAGIC        "ZCD1"
#define ZCD_OP_MOUNT      1U
#define ZCD_OP_READ2048   2U
#define ZCD_OP_READ2352   3U
#define ZCD_OP_EJECT      4U
#define ZCD_OP_INFO       5U
#define ZCD_OP_READ_AUDIO 6U
#define ZCD_OP_INFO_EX    7U

#define ZCD_STATUS_OK        0U
#define ZCD_STATUS_STALE_GEN 3U

#define ZCD_SOCK_TIMEOUT_SEC   3
#define ZCD_CONNECT_TIMEOUT_MS 3000ULL

/* CD-DA Redbook constants: 44,100 Hz -> 48,000 Hz exact 147:160 ratio */
#define CDDA_SECTOR_BYTES     2352U
#define CDDA_IN_FRAMES_SEC    588U  /* 2352 / 4 */
#define CDDA_OUT_FRAMES_SEC   640U  /* 588 * 160 / 147 exact */
#define CDDA_PREFETCH_SECS    16U   /* 213 ms per fetch */
#define CDDA_OUT_BUF_FRAMES   (CDDA_PREFETCH_SECS * CDDA_OUT_FRAMES_SEC)
#define CDDA_HW_TARGET_LEVEL  3072U /* 64 ms target fill inside 4096-frame PL FIFO */
#define CDDA_HW_PUSH_BATCH    512U
#define CDDA_FADE_FRAMES      64U   /* 1.33 ms anti-pop ramp */

enum cd_track_mode {
	CD_MODE_AUDIO  = 0,
	CD_MODE_1_2048 = 1,
	CD_MODE_1_2352 = 2,
	CD_MODE_2_2352 = 3,
};

struct cd_track {
	uint8_t track_no;
	uint8_t ctrl_adr;
	uint16_t mode;
	uint32_t start_lba; /* INDEX 01 logical disc LBA */
	uint32_t idx0_lba;  /* INDEX 00 / PREGAP logical disc LBA */
	uint32_t pregap;    /* virtual PREGAP silence sectors before start_lba */
	uint32_t length;    /* backing-file sectors from start_lba onward */
	uint32_t sec_size;
	uint32_t data_off;
	uint64_t file_offset;
	int fd;
};

enum atapi_phase {
	ATAPI_IDLE = 0,
	ATAPI_PACKET_WAIT,
	ATAPI_DATA_IN,
	ATAPI_DATA_OUT,
	ATAPI_IMGSET_WRITE,
};

struct mmio_sink_ctx {
	volatile uint32_t *regs;
	uint32_t depth;
	bool enabled;
};

struct z86_atapi {
	bool debug;
	bool media_loaded;
	bool unit_attention;
	bool tray_locked;

	/* Local root dir and/or remote cd_server host:port */
	char cd_root[PATH_MAX];
	char server_host[256];
	char server_port[32];
	int sock_fd;       /* Control / data-read TCP connection */
	int audio_sock_fd; /* Dedicated CD-DA audio prefetch TCP connection */
	pthread_mutex_t audio_sock_lock; /* Leaf lock for safe audio_sock_fd shutdown() */
	uint32_t mount_gen; /* Protected by media_lock */
	char mounted_path[512];

	/* Backing files for local .cue / .iso / .bin / .img */
	int open_fds[ATAPI_MAX_TRACKS];
	unsigned n_open_fds;

	/* Disc geometry & TOC (protected by media_lock for cross-thread safety) */
	pthread_rwlock_t media_lock;
	struct cd_track tracks[ATAPI_MAX_TRACKS];
	unsigned n_tracks;
	uint32_t total_sectors;

	/* Sense data */
	uint8_t sense_key;
	uint8_t asc;
	uint8_t ascq;

	/*
	 * CD-DA Redbook playback state & worker thread.
	 * Strict lock hierarchy (never invert):
	 *   1. sink_lock  (serializes sink callbacks, has_sink, mmio_ctx, wav_fp)
	 *   2. audio_lock (serializes audio_* state & audio_cmd_gen; audio_cond)
	 * Independent leaf locks (never held across sink_lock/audio_lock):
	 *   - media_lock, audio_sock_lock
	 */
	pthread_mutex_t audio_lock;
	pthread_cond_t audio_cond;
	pthread_mutex_t sink_lock;
	pthread_t cdda_thread;
	bool cdda_thread_started;
	bool cdda_stop;
	atomic_bool cdda_stopping;

	uint8_t audio_status; /* 0x11=play, 0x12=pause, 0x13=done, 0x15=idle */
	uint32_t audio_cmd_gen;
	uint32_t audio_start_lba;
	uint32_t audio_end_lba;
	uint32_t audio_cur_lba;
	uint64_t audio_ref_ms;
	uint32_t audio_ref_lba;

	/* ATAPI Mode Page 0x0E audio channel routing & volume */
	uint8_t audio_port0_sel;
	uint8_t audio_port0_vol;
	uint8_t audio_port1_sel;
	uint8_t audio_port1_vol;

	/* Pluggable PCM output sink (PL MMIO FIFO or test callback) + optional WAV tee */
	bool has_sink;
	bool hw_fifo_present;
	struct z86_cdda_sink sink;
	struct mmio_sink_ctx mmio_ctx;
	FILE *wav_fp;
	uint64_t wav_data_bytes;

	/* CD-DA telemetry */
	uint64_t audio_frames_out;
	uint32_t audio_underruns;

	/* IDE1 protocol state */
	enum atapi_phase phase;
	uint8_t drive;
	uint16_t host_byte_limit;
	uint16_t identify[256];

	/* Data-in / data-out transfer state */
	bool xfer_streaming;
	bool xfer_raw2352;
	uint32_t xfer_lba;
	uint32_t xfer_rem_sectors;
	uint8_t xfer_buf[ATAPI_MAX_CHUNK_BYTES];
	uint32_t xfer_total;
	uint32_t xfer_offset;
	uint8_t data_out_op;
	uint32_t data_out_len;

	uint64_t read_sectors;
};

/* ---------------- 4-tap Catmull-Rom 147:160 resampler LUT ---------------- */

static int16_t g_cr_lut[160][4];
static pthread_once_t g_cr_once = PTHREAD_ONCE_INIT;

static void init_cr_lut(void)
{
	for (unsigned p = 0; p < 160U; p++) {
		double t = (double)p / 160.0;
		double t2 = t * t;
		double t3 = t2 * t;
		double f0 = -0.5 * t + t2 - 0.5 * t3;
		double f2 =  0.5 * t + 2.0 * t2 - 1.5 * t3;
		double f3 = -0.5 * t2 + 0.5 * t3;
		int c0 = (int)(f0 * 16384.0 + (f0 >= 0.0 ? 0.5 : -0.5));
		int c2 = (int)(f2 * 16384.0 + (f2 >= 0.0 ? 0.5 : -0.5));
		int c3 = (int)(f3 * 16384.0 + (f3 >= 0.0 ? 0.5 : -0.5));
		int c1 = 16384 - (c0 + c2 + c3);
		g_cr_lut[p][0] = (int16_t)c0;
		g_cr_lut[p][1] = (int16_t)c1;
		g_cr_lut[p][2] = (int16_t)c2;
		g_cr_lut[p][3] = (int16_t)c3;
	}
}

struct cdda_resampler {
	int16_t hist_l[4];
	int16_t hist_r[4];
	uint32_t phase_num;
	uint8_t have; /* 0..3 priming count */
};

static void resampler_reset(struct cdda_resampler *rs)
{
	memset(rs, 0, sizeof(*rs));
}

static inline int16_t clamp_s16(int32_t v)
{
	if (v > 32767)
		return 32767;
	if (v < -32768)
		return -32768;
	return (int16_t)v;
}

static uint64_t now_ms(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static uint64_t now_us(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

static uint16_t get_be16(const uint8_t *p)
{
	return ((uint16_t)p[0] << 8) | p[1];
}

static uint32_t get_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | p[3];
}

static void put_be16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

static void put_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static uint32_t get_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t get_le16(const uint8_t *p)
{
	return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static void put_le16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void put_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static void lba_to_msf(uint32_t lba, uint8_t out[4])
{
	uint32_t frame = lba + 150U;

	out[0] = 0;
	out[1] = (uint8_t)(frame / (60U * 75U));
	frame %= (60U * 75U);
	out[2] = (uint8_t)(frame / 75U);
	out[3] = (uint8_t)(frame % 75U);
}

static uint32_t msf_to_lba_rel(uint8_t m, uint8_t s, uint8_t f)
{
	uint32_t frame = ((uint32_t)m * 60U + s) * 75U + f;
	return frame >= 150U ? (frame - 150U) : 0U;
}

static uint8_t to_bcd(uint8_t v)
{
	return (uint8_t)(((v / 10U) << 4) | (v % 10U));
}

static void set_ident_str(uint16_t *id, unsigned base, unsigned words,
			  const char *s)
{
	unsigned i;

	for (i = 0; i < words; i++) {
		unsigned off = i * 2U;
		uint8_t a = s[off] ? (uint8_t)s[off] : ' ';
		uint8_t b = (s[off] && s[off + 1]) ? (uint8_t)s[off + 1] : ' ';

		id[base + i] = ((uint16_t)a << 8) | b;
		if (!s[off]) {
			for (i++; i < words; i++)
				id[base + i] = 0x2020U;
			break;
		}
	}
}

static void init_atapi_identify(struct z86_atapi *cd)
{
	memset(cd->identify, 0, sizeof(cd->identify));
	/*
	 * Word 0 = 0x8580:
	 *   bits 15:14 = 10b (ATAPI), bits 12:8 = 05h (CD-ROM),
	 *   bit 7 = 1 (removable), bits 6:5 = 00b (DRQ within 3ms / polling),
	 *   bits 1:0 = 00b (12-byte packet).
	 * Satisfies XCDROM.SYS check: (word[0] & 0xDF03) == 0x8500!
	 */
	cd->identify[0] = 0x8580U;
	set_ident_str(cd->identify, 10, 10, "Z86CD00001");
	set_ident_str(cd->identify, 23, 4, "1.1");
	set_ident_str(cd->identify, 27, 20, "Z86 ATAPI CD-ROM");
	cd->identify[49] = 0x0200U; /* LBA supported, PIO only (no DMA bit) */
	cd->identify[51] = 0x0200U; /* PIO timing */
	cd->identify[53] = 0x0000U; /* Bit 2 = 0 -> no UDMA (XCDROM selects PIO) */
	cd->identify[64] = 0x0003U; /* PIO modes 3 & 4 */
	cd->identify[65] = 120U;
	cd->identify[66] = 120U;
	cd->identify[67] = 120U;
	cd->identify[68] = 120U;
	cd->identify[80] = 0x003EU; /* ATA/ATAPI-5 */
	cd->identify[82] = 0x0214U; /* PACKET, removable, DEVICE RESET */
	cd->identify[83] = 0x4000U;
	cd->identify[84] = 0x4000U;
	cd->identify[85] = 0x0214U;
	cd->identify[86] = 0x4000U;
	cd->identify[87] = 0x4000U;
	cd->identify[93] = 0x6001U;
}

/* ---------------- Low-level mgmt bus helpers ---------------- */

static int bus_read(const struct z86_mgmt_bus *bus, uint16_t addr, uint16_t *v)
{
	return bus->read(bus->context, addr, v);
}

static int bus_write(const struct z86_mgmt_bus *bus, uint16_t addr, uint16_t v)
{
	return bus->write(bus->context, addr, v);
}

static int reset_mgmt_cnt(const struct z86_mgmt_bus *bus)
{
	uint16_t dummy = 0;
	/* Any non-0xFF access resets mgmt_cnt <= 0 in ide.v:255-258. */
	return bus_read(bus, IDE1_BASE + 0, &dummy);
}

static int send_words_n(const struct z86_mgmt_bus *bus, const uint16_t *words,
			unsigned nwords)
{
	unsigned i;

	if (reset_mgmt_cnt(bus))
		return -1;
	for (i = 0; i < nwords; i++)
		if (bus_write(bus, IDE1_BASE + 0xff, words[i]))
			return -1;
	return 0;
}

static int send_bytes_n(const struct z86_mgmt_bus *bus, const uint8_t *bytes,
			unsigned nbytes)
{
	unsigned nwords = (nbytes + 1U) / 2U;
	unsigned i;

	if (reset_mgmt_cnt(bus))
		return -1;
	for (i = 0; i < nwords; i++) {
		uint8_t lo = bytes[i * 2U];
		uint8_t hi = (i * 2U + 1U < nbytes) ? bytes[i * 2U + 1U] : 0;
		uint16_t w = (uint16_t)lo | ((uint16_t)hi << 8);
		if (bus_write(bus, IDE1_BASE + 0xff, w))
			return -1;
	}
	return 0;
}

static int recv_words_n(const struct z86_mgmt_bus *bus, uint16_t *words,
			unsigned nwords)
{
	unsigned i;

	if (reset_mgmt_cnt(bus))
		return -1;
	for (i = 0; i < nwords; i++)
		if (bus_read(bus, IDE1_BASE + 0xff, &words[i]))
			return -1;
	return 0;
}

static int send_ide1_regs(const struct z86_mgmt_bus *bus, uint8_t error,
			  uint8_t io_size, uint16_t blk_words,
			  uint8_t sector_count, uint8_t sector,
			  uint16_t cylinder, uint8_t drv_addr, uint8_t status)
{
	uint16_t v[6];
	unsigned i;

	v[0] = ((uint16_t)error << 8) | io_size;
	v[1] = ((uint16_t)sector << 8) | sector_count;
	v[2] = cylinder;
	v[3] = 0;
	v[4] = (io_size & 0x80U) ? blk_words : 0U;
	v[5] = ((uint16_t)status << 8) | drv_addr;
	for (i = 0; i < 6; i++)
		if (bus_write(bus, IDE1_BASE + i, v[i]))
			return -1;
	return 0;
}

static int read_ide1_taskfile(const struct z86_mgmt_bus *bus, uint8_t *cmd,
			      uint8_t *drive, uint16_t *cylinder,
			      uint8_t *features)
{
	uint16_t v[6];
	unsigned i;

	for (i = 0; i < 6; i++)
		if (bus_read(bus, IDE1_BASE + i, &v[i]))
			return -1;
	if (features)
		*features = (uint8_t)(v[0] >> 8);
	if (cylinder)
		*cylinder = v[2];
	if (drive)
		*drive = (uint8_t)((v[5] >> 4) & 1U);
	if (cmd)
		*cmd = (uint8_t)(v[5] >> 8);
	return 0;
}

/* ---------------- Built-in PL MMIO CD-DA FIFO sink ---------------- */

static void mmio_sink_set_enable(void *ctx, bool enable)
{
	struct mmio_sink_ctx *m = ctx;
	if (!m || !m->regs)
		return;
	m->enabled = enable;
	reg_write(m->regs, REG_CDDA_CTRL, enable ? CDDA_CTRL_ENABLE : 0U);
}

static void mmio_sink_flush(void *ctx)
{
	struct mmio_sink_ctx *m = ctx;
	if (!m || !m->regs)
		return;
	reg_write(m->regs, REG_CDDA_CTRL,
		  (m->enabled ? CDDA_CTRL_ENABLE : 0U) | CDDA_CTRL_FLUSH);
	/* Wait up to 5 ms for audio_clk rapid-drain handshake to finish (<170 us typical). */
	for (unsigned i = 0; i < 250U; i++) {
		uint32_t st = reg_read(m->regs, REG_CDDA_STATUS);
		if (!(st & CDDA_STATUS_FLUSHING))
			break;
		usleep(20);
	}
}

static bool mmio_sink_query_fifo(void *ctx, uint32_t *free_frames,
				 uint32_t *level_frames, uint32_t *underruns)
{
	struct mmio_sink_ctx *m = ctx;
	if (!m || !m->regs)
		return false;
	uint32_t st = reg_read(m->regs, REG_CDDA_STATUS);
	uint32_t ctrl = reg_read(m->regs, REG_CDDA_CTRL);
	if (free_frames)
		*free_frames = (st >> CDDA_STATUS_FREE_SHIFT) & CDDA_STATUS_FREE_MASK;
	if (level_frames)
		*level_frames = st & CDDA_STATUS_LEVEL_MASK;
	if (underruns)
		*underruns = ctrl >> 16;
	return true;
}

static uint32_t mmio_sink_write_frames(void *ctx, const uint32_t *frames,
				       uint32_t nframes)
{
	struct mmio_sink_ctx *m = ctx;
	uint32_t i;

	if (!m || !m->regs || !frames || nframes == 0)
		return 0;
	for (i = 0; i < nframes; i++)
		reg_write(m->regs, REG_CDDA_DATA, frames[i]);
	return nframes;
}

/* ---------------- Optional WAV file tee (48 kHz 16-bit stereo) ---------------- */

static void wav_write_header(FILE *fp, uint32_t data_bytes)
{
	uint8_t hdr[44];
	uint32_t riff_size = 36U + data_bytes;

	memcpy(hdr + 0,  "RIFF", 4);
	put_le32(hdr + 4, riff_size);
	memcpy(hdr + 8,  "WAVE", 4);
	memcpy(hdr + 12, "fmt ", 4);
	put_le32(hdr + 16, 16U);       /* PCM fmt chunk size */
	put_le16(hdr + 20, 1U);        /* PCM */
	put_le16(hdr + 22, 2U);        /* Stereo */
	put_le32(hdr + 24, 48000U);    /* 48 kHz */
	put_le32(hdr + 28, 48000U * 4U);
	put_le16(hdr + 32, 4U);        /* Block align */
	put_le16(hdr + 34, 16U);       /* Bits per sample */
	memcpy(hdr + 36, "data", 4);
	put_le32(hdr + 40, data_bytes);
	fseek(fp, 0, SEEK_SET);
	(void)fwrite(hdr, 1, sizeof(hdr), fp);
}

static void wav_close_locked(struct z86_atapi *cd)
{
	if (!cd->wav_fp)
		return;
	uint32_t sz = cd->wav_data_bytes > UINT32_MAX - 36U ?
		(UINT32_MAX - 36U) : (uint32_t)cd->wav_data_bytes;
	wav_write_header(cd->wav_fp, sz);
	fclose(cd->wav_fp);
	cd->wav_fp = NULL;
	cd->wav_data_bytes = 0;
}

static void wav_append_locked(struct z86_atapi *cd, const uint32_t *frames,
			      uint32_t nframes)
{
	if (!cd->wav_fp || nframes == 0)
		return;
	/* Frames are little-endian packed {R16, L16} -> memory bytes [L_lo, L_hi, R_lo, R_hi] */
	uint8_t raw[CDDA_HW_PUSH_BATCH * 4U];
	uint32_t off = 0;
	while (off < nframes) {
		uint32_t chunk = nframes - off;
		if (chunk > CDDA_HW_PUSH_BATCH)
			chunk = CDDA_HW_PUSH_BATCH;
		for (uint32_t i = 0; i < chunk; i++) {
			uint32_t f = frames[off + i];
			raw[i * 4U + 0] = (uint8_t)(f & 0xffU);
			raw[i * 4U + 1] = (uint8_t)((f >> 8) & 0xffU);
			raw[i * 4U + 2] = (uint8_t)((f >> 16) & 0xffU);
			raw[i * 4U + 3] = (uint8_t)((f >> 24) & 0xffU);
		}
		size_t w = fwrite(raw, 1, (size_t)chunk * 4U, cd->wav_fp);
		cd->wav_data_bytes += w;
		off += chunk;
	}
}

/* ---------------- Local file helpers & CUE/ISO loader ---------------- */

static void close_local_files(struct z86_atapi *cd)
{
	unsigned i;

	for (i = 0; i < cd->n_open_fds; i++) {
		if (cd->open_fds[i] >= 0)
			close(cd->open_fds[i]);
	}
	cd->n_open_fds = 0;
}

static int open_local_fd(struct z86_atapi *cd, const char *path)
{
	int fd;

	if (cd->n_open_fds >= ATAPI_MAX_TRACKS)
		return -1;
	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	cd->open_fds[cd->n_open_fds++] = fd;
	return fd;
}

static int pread_exact(int fd, uint8_t *buf, size_t len, uint64_t off)
{
	size_t done = 0;

	while (done < len) {
		ssize_t n = pread(fd, buf + done, len - done, (off_t)(off + done));
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (n == 0) {
			memset(buf + done, 0, len - done);
			return 0;
		}
		done += (size_t)n;
	}
	return 0;
}

static bool resolve_ci_component(const char *dir, const char *name,
				 char *out, size_t out_len)
{
	struct stat st;
	DIR *d;
	struct dirent *de;

	if (snprintf(out, out_len, "%s/%s", dir, name) >= (int)out_len)
		return false;
	if (stat(out, &st) == 0)
		return true;
	d = opendir(dir);
	if (!d)
		return false;
	while ((de = readdir(d)) != NULL) {
		if (strcasecmp(de->d_name, name) == 0) {
			bool ok = snprintf(out, out_len, "%s/%s", dir, de->d_name) < (int)out_len;
			closedir(d);
			return ok;
		}
	}
	closedir(d);
	return false;
}

static bool resolve_local_cd_path(const char *root, const char *req,
				  char *out, size_t out_len)
{
	char work[512];
	char cur[PATH_MAX];
	char next[PATH_MAX];
	struct stat st;
	size_t i, len;
	char *p, *saveptr = NULL, *tok;
	static const char *const exts[] = { ".cue", ".iso", ".img", ".bin" };

	if (!req || !*req)
		return false;
	if (stat(req, &st) == 0 && S_ISREG(st.st_mode)) {
		return snprintf(out, out_len, "%s", req) < (int)out_len;
	}
	if (!root || !*root)
		return false;

	snprintf(work, sizeof(work), "%s", req);
	len = strlen(work);
	while (len > 0 && (work[len - 1] == '\r' || work[len - 1] == '\n' ||
			   work[len - 1] == ' ' || work[len - 1] == '"'))
		work[--len] = '\0';
	p = work;
	while (*p == ' ' || *p == '"')
		p++;
	for (i = 0; p[i]; i++)
		if (p[i] == '\\')
			p[i] = '/';
	while (*p == '/')
		p++;
	if (strncasecmp(p, "cd/", 3) == 0)
		p += 3;

	snprintf(cur, sizeof(cur), "%s", root);
	char copy1[512];
	snprintf(copy1, sizeof(copy1), "%s", p);
	for (tok = strtok_r(copy1, "/", &saveptr); tok;
	     tok = strtok_r(NULL, "/", &saveptr)) {
		if (!strcmp(tok, "."))
			continue;
		if (!strcmp(tok, ".."))
			return false;
		if (!resolve_ci_component(cur, tok, next, sizeof(next))) {
			char *next_tok = strtok_r(NULL, "/", &saveptr);
			size_t tlen = strlen(tok);
			if (!next_tok && tlen > 4 &&
			    strcasecmp(tok + tlen - 4, ".chd") == 0) {
				char alt[256];
				unsigned e;
				for (e = 0; e < 4; e++) {
					snprintf(alt, sizeof(alt), "%.*s%s",
						 (int)(tlen - 4), tok, exts[e]);
					if (resolve_ci_component(cur, alt, next, sizeof(next)) &&
					    stat(next, &st) == 0 && S_ISREG(st.st_mode)) {
						return snprintf(out, out_len, "%s", next) < (int)out_len;
					}
				}
			}
			return false;
		}
		snprintf(cur, sizeof(cur), "%s", next);
	}
	if (stat(cur, &st) == 0 && S_ISREG(st.st_mode))
		return snprintf(out, out_len, "%s", cur) < (int)out_len;
	return false;
}

static int load_local_raw(struct z86_atapi *cd, const char *path)
{
	static const uint8_t sync_hdr[12] = {
		0x00, 0xff, 0xff, 0xff, 0xff, 0xff,
		0xff, 0xff, 0xff, 0xff, 0xff, 0x00
	};
	struct stat st;
	uint8_t head[32] = {0};
	uint32_t sec_size = 2048, data_off = 0;
	uint16_t mode = CD_MODE_1_2048;
	int fd = open_local_fd(cd, path);

	if (fd < 0 || fstat(fd, &st) != 0 || st.st_size <= 0)
		return -1;
	(void)pread_exact(fd, head, sizeof(head), 0);
	if (memcmp(head, sync_hdr, 12) == 0) {
		sec_size = 2352;
		if (head[15] == 2) {
			mode = CD_MODE_2_2352;
			data_off = 24;
		} else {
			mode = CD_MODE_1_2352;
			data_off = 16;
		}
	} else if ((st.st_size % 2352) == 0 && (st.st_size % 2048) != 0) {
		sec_size = 2352;
		mode = CD_MODE_1_2352;
		data_off = 16;
	}
	cd->n_tracks = 1;
	memset(&cd->tracks[0], 0, sizeof(cd->tracks[0]));
	cd->tracks[0].track_no = 1;
	cd->tracks[0].ctrl_adr = 0x14;
	cd->tracks[0].mode = mode;
	cd->tracks[0].start_lba = 0;
	cd->tracks[0].idx0_lba = 0;
	cd->tracks[0].pregap = 0;
	cd->tracks[0].length = (uint32_t)((uint64_t)st.st_size / sec_size);
	cd->tracks[0].sec_size = sec_size;
	cd->tracks[0].data_off = data_off;
	cd->tracks[0].file_offset = 0;
	cd->tracks[0].fd = fd;
	cd->total_sectors = cd->tracks[0].length;
	return 0;
}

static void finalize_cue_file_tracks(struct z86_atapi *cd,
				     unsigned file_first_idx,
				     uint64_t cur_fsize,
				     uint32_t *disc_lba)
{
	unsigned k;

	for (k = file_first_idx; k + 1 < cd->n_tracks; k++) {
		struct cd_track *cur = &cd->tracks[k];
		struct cd_track *nxt = &cd->tracks[k + 1];
		uint32_t end_lba = (nxt->start_lba > nxt->pregap) ?
			(nxt->start_lba - nxt->pregap) : nxt->start_lba;
		cur->length = end_lba > cur->start_lba ?
			(end_lba - cur->start_lba) : 0U;
	}
	struct cd_track *last = &cd->tracks[cd->n_tracks - 1];
	uint64_t rem = cur_fsize > last->file_offset ?
		(cur_fsize - last->file_offset) : 0;
	last->length = (uint32_t)(rem / last->sec_size);
	*disc_lba = last->start_lba + last->length;
}

static int load_local_cue(struct z86_atapi *cd, const char *cue_path)
{
	FILE *f = fopen(cue_path, "r");
	char cue_dir[PATH_MAX];
	char line[512];
	const char *slash;
	int cur_fd = -1;
	uint64_t cur_fsize = 0;
	unsigned file_first_idx = 0;
	uint32_t file_lba_base = 0;
	uint32_t file_pregap_sum = 0;
	uint64_t file_byte_pos = 0;
	uint32_t prev_idx_lba = 0;
	uint32_t disc_lba = 0;
	bool in_file = false;
	bool cur_has_idx0 = false;
	bool cur_has_idx1 = false;
	uint32_t cur_idx0_pos = 0;
	uint32_t cur_pregap = 0;

	if (!f)
		return -1;
	slash = strrchr(cue_path, '/');
	if (slash) {
		size_t dlen = (size_t)(slash - cue_path);
		if (dlen >= sizeof(cue_dir))
			dlen = sizeof(cue_dir) - 1;
		memcpy(cue_dir, cue_path, dlen);
		cue_dir[dlen] = '\0';
	} else {
		snprintf(cue_dir, sizeof(cue_dir), ".");
	}

	cd->n_tracks = 0;
	while (fgets(line, sizeof(line), f)) {
		char *p = line;
		while (*p && isspace((unsigned char)*p))
			p++;
		if (!*p || strncasecmp(p, "REM", 3) == 0)
			continue;
		if (strncasecmp(p, "FILE ", 5) == 0) {
			if (in_file && cd->n_tracks > file_first_idx)
				finalize_cue_file_tracks(cd, file_first_idx, cur_fsize, &disc_lba);
			char fname[256] = {0};
			char *q = p + 5;
			while (*q && isspace((unsigned char)*q))
				q++;
			if (*q == '"') {
				q++;
				char *end = strchr(q, '"');
				if (!end)
					continue;
				size_t n = (size_t)(end - q);
				if (n >= sizeof(fname))
					n = sizeof(fname) - 1;
				memcpy(fname, q, n);
				fname[n] = '\0';
			} else {
				if (sscanf(q, "%255s", fname) != 1)
					continue;
			}
			const char *bn = strrchr(fname, '/');
			const char *bn2 = strrchr(fname, '\\');
			if (bn2 && (!bn || bn2 > bn))
				bn = bn2;
			bn = bn ? bn + 1 : fname;
			char resolved[PATH_MAX];
			struct stat st;
			if (!resolve_ci_component(cue_dir, bn, resolved, sizeof(resolved)) ||
			    stat(resolved, &st) != 0) {
				fclose(f);
				return -1;
			}
			cur_fd = open_local_fd(cd, resolved);
			if (cur_fd < 0) {
				fclose(f);
				return -1;
			}
			cur_fsize = (uint64_t)st.st_size;
			file_first_idx = cd->n_tracks;
			file_lba_base = disc_lba;
			file_pregap_sum = 0;
			file_byte_pos = 0;
			prev_idx_lba = 0;
			in_file = true;
			continue;
		}
		if (strncasecmp(p, "TRACK ", 6) == 0 && in_file &&
		    cd->n_tracks < ATAPI_MAX_TRACKS) {
			unsigned tno = 0;
			char tmode[64] = {0};
			if (sscanf(p + 6, "%u %63s", &tno, tmode) == 2) {
				struct cd_track *tr = &cd->tracks[cd->n_tracks++];
				memset(tr, 0, sizeof(*tr));
				tr->track_no = (uint8_t)tno;
				tr->fd = cur_fd;
				if (strcasecmp(tmode, "MODE1/2048") == 0) {
					tr->mode = CD_MODE_1_2048;
					tr->sec_size = 2048;
					tr->data_off = 0;
					tr->ctrl_adr = 0x14;
				} else if (strcasecmp(tmode, "MODE1/2352") == 0) {
					tr->mode = CD_MODE_1_2352;
					tr->sec_size = 2352;
					tr->data_off = 16;
					tr->ctrl_adr = 0x14;
				} else if (strcasecmp(tmode, "MODE2/2352") == 0) {
					tr->mode = CD_MODE_2_2352;
					tr->sec_size = 2352;
					tr->data_off = 24;
					tr->ctrl_adr = 0x14;
				} else if (strcasecmp(tmode, "MODE2/2336") == 0) {
					tr->mode = CD_MODE_2_2352;
					tr->sec_size = 2336;
					tr->data_off = 8;
					tr->ctrl_adr = 0x14;
				} else if (strcasecmp(tmode, "AUDIO") == 0) {
					tr->mode = CD_MODE_AUDIO;
					tr->sec_size = 2352;
					tr->data_off = 0;
					tr->ctrl_adr = 0x10;
				} else {
					tr->mode = CD_MODE_1_2352;
					tr->sec_size = 2352;
					tr->data_off = 16;
					tr->ctrl_adr = 0x14;
				}
				cur_has_idx0 = false;
				cur_has_idx1 = false;
				cur_idx0_pos = 0;
				cur_pregap = 0;
			}
			continue;
		}
		if (strncasecmp(p, "FLAGS ", 6) == 0 && cd->n_tracks > file_first_idx) {
			struct cd_track *tr = &cd->tracks[cd->n_tracks - 1];
			if (tr->mode == CD_MODE_AUDIO) {
				char *savep = NULL;
				char fcopy[128];
				snprintf(fcopy, sizeof(fcopy), "%s", p + 6);
				for (char *tok = strtok_r(fcopy, " \t\r\n", &savep); tok;
				     tok = strtok_r(NULL, " \t\r\n", &savep)) {
					if (strcasecmp(tok, "PRE") == 0)
						tr->ctrl_adr |= 0x01U;
					else if (strcasecmp(tok, "DCP") == 0)
						tr->ctrl_adr |= 0x02U;
					else if (strcasecmp(tok, "4CH") == 0)
						tr->ctrl_adr |= 0x08U;
				}
			}
			continue;
		}
		if (strncasecmp(p, "PREGAP ", 7) == 0 && cd->n_tracks > file_first_idx) {
			unsigned m = 0, s = 0, fr = 0;
			if (sscanf(p + 7, "%u:%u:%u", &m, &s, &fr) == 3)
				cur_pregap = (m * 60U + s) * 75U + fr;
			continue;
		}
		if (strncasecmp(p, "INDEX ", 6) == 0 && cd->n_tracks > file_first_idx) {
			unsigned ino = 0, m = 0, s = 0, fr = 0;
			if (sscanf(p + 6, "%u %u:%u:%u", &ino, &m, &s, &fr) == 4) {
				uint32_t pos = (m * 60U + s) * 75U + fr;
				if (ino == 0) {
					cur_idx0_pos = pos;
					cur_has_idx0 = true;
				} else if (ino == 1 && !cur_has_idx1) {
					unsigned idx = cd->n_tracks - 1;
					struct cd_track *tr = &cd->tracks[idx];
					file_pregap_sum += cur_pregap;
					tr->pregap = cur_pregap;
					if (idx == file_first_idx) {
						file_byte_pos = (uint64_t)pos * tr->sec_size;
						tr->file_offset = file_byte_pos;
						tr->start_lba = file_lba_base + file_pregap_sum + pos;
					} else {
						struct cd_track *prev = &cd->tracks[idx - 1];
						uint32_t delta = pos > prev_idx_lba ? pos - prev_idx_lba : 0;
						file_byte_pos += (uint64_t)delta * prev->sec_size;
						tr->file_offset = file_byte_pos;
						tr->start_lba = file_lba_base + file_pregap_sum + pos;
					}
					if (cur_pregap > 0)
						tr->idx0_lba = tr->start_lba >= cur_pregap ?
							(tr->start_lba - cur_pregap) : 0U;
					else if (cur_has_idx0)
						tr->idx0_lba = file_lba_base + file_pregap_sum + cur_idx0_pos;
					else
						tr->idx0_lba = tr->start_lba;
					prev_idx_lba = pos;
					cur_has_idx1 = true;
				}
			}
			continue;
		}
	}
	fclose(f);

	if (in_file && cd->n_tracks > file_first_idx)
		finalize_cue_file_tracks(cd, file_first_idx, cur_fsize, &disc_lba);
	if (cd->n_tracks == 0)
		return -1;
	cd->total_sectors = disc_lba;
	return 0;
}

/* ---------------- Remote TCP CD server client ---------------- */

static int tcp_send_all(int fd, const void *buf, size_t len)
{
	const uint8_t *p = buf;
	size_t done = 0;

	while (done < len) {
		ssize_t n = send(fd, p + done, len - done, MSG_NOSIGNAL);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (n == 0)
			return -1;
		done += (size_t)n;
	}
	return 0;
}

static int tcp_recv_all(int fd, void *buf, size_t len)
{
	uint8_t *p = buf;
	size_t done = 0;

	while (done < len) {
		ssize_t n = recv(fd, p + done, len - done, 0);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (n == 0)
			return -1;
		done += (size_t)n;
	}
	return 0;
}

static void close_fd_slot_locked(int *fd_slot, pthread_mutex_t *slot_lock)
{
	if (slot_lock)
		pthread_mutex_lock(slot_lock);
	if (*fd_slot >= 0) {
		close(*fd_slot);
		*fd_slot = -1;
	}
	if (slot_lock)
		pthread_mutex_unlock(slot_lock);
}

static int server_connect_fd(const struct z86_atapi *cd, int *fd_slot,
			     pthread_mutex_t *slot_lock,
			     const atomic_bool *abort_flag)
{
	struct addrinfo hints, *res = NULL, *ai;
	int fd = -1;
	int existing;

	if (slot_lock) {
		pthread_mutex_lock(slot_lock);
		existing = *fd_slot;
		pthread_mutex_unlock(slot_lock);
	} else {
		existing = *fd_slot;
	}
	if (existing >= 0)
		return 0;
	if (abort_flag && atomic_load(abort_flag))
		return -1;
	if (!cd->server_host[0])
		return -1;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(cd->server_host, cd->server_port, &hints, &res) != 0)
		return -1;
	for (ai = res; ai; ai = ai->ai_next) {
		if (abort_flag && atomic_load(abort_flag))
			break;
		fd = socket(ai->ai_family,
			    ai->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK,
			    ai->ai_protocol);
		if (fd < 0)
			continue;
		int crc = connect(fd, ai->ai_addr, ai->ai_addrlen);
		bool connected = (crc == 0);
		if (!connected && errno == EINPROGRESS) {
			uint64_t deadline = now_ms() + ZCD_CONNECT_TIMEOUT_MS;
			for (;;) {
				if (abort_flag && atomic_load(abort_flag))
					break;
				uint64_t now = now_ms();
				if (now >= deadline)
					break;
				int wait_ms = (deadline - now > 200ULL) ?
					200 : (int)(deadline - now);
				struct pollfd pfd = { .fd = fd, .events = POLLOUT };
				int prc = poll(&pfd, 1, wait_ms);
				if (prc < 0) {
					if (errno == EINTR)
						continue;
					break;
				}
				if (prc > 0) {
					int so_err = 0;
					socklen_t slen = sizeof(so_err);
					if (getsockopt(fd, SOL_SOCKET, SO_ERROR,
						       &so_err, &slen) == 0 &&
					    so_err == 0)
						connected = true;
					break;
				}
			}
		}
		if (connected) {
			int fl = fcntl(fd, F_GETFL, 0);
			if (fl >= 0 && fcntl(fd, F_SETFL, fl & ~O_NONBLOCK) == 0) {
				int one = 1;
				struct timeval tv = {
					.tv_sec = ZCD_SOCK_TIMEOUT_SEC,
					.tv_usec = 0,
				};
				(void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY,
						 &one, sizeof(one));
				(void)setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE,
						 &one, sizeof(one));
				(void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO,
						 &tv, sizeof(tv));
				(void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO,
						 &tv, sizeof(tv));
				break;
			}
		}
		close(fd);
		fd = -1;
	}
	freeaddrinfo(res);
	if (fd < 0)
		return -1;

	if (slot_lock) {
		pthread_mutex_lock(slot_lock);
		if (abort_flag && atomic_load(abort_flag)) {
			pthread_mutex_unlock(slot_lock);
			close(fd);
			return -1;
		}
		*fd_slot = fd;
		pthread_mutex_unlock(slot_lock);
	} else {
		*fd_slot = fd;
	}
	return 0;
}

static int server_rpc_fd(const struct z86_atapi *cd, int *fd_slot,
			 pthread_mutex_t *slot_lock,
			 const atomic_bool *abort_flag,
			 uint32_t op, uint32_t arg0, uint32_t arg1,
			 const void *tx, size_t tx_len,
			 uint32_t *status_out, uint32_t *total_out,
			 uint32_t *count_out, uint8_t *rx, size_t rx_cap,
			 size_t *rx_len_out)
{
	uint8_t req[16];
	uint8_t rsp[20];
	int attempt;

	for (attempt = 0; attempt < 2; attempt++) {
		if (abort_flag && atomic_load(abort_flag))
			return -1;
		if (server_connect_fd(cd, fd_slot, slot_lock, abort_flag) != 0)
			return -1;
		int fd = *fd_slot;
		memcpy(req, ZCD_MAGIC, 4);
		put_le32(req + 4, op);
		put_le32(req + 8, arg0);
		put_le32(req + 12, arg1);
		if (tcp_send_all(fd, req, sizeof(req)) != 0 ||
		    (tx_len && tcp_send_all(fd, tx, tx_len) != 0) ||
		    tcp_recv_all(fd, rsp, sizeof(rsp)) != 0 ||
		    memcmp(rsp, ZCD_MAGIC, 4) != 0) {
			close_fd_slot_locked(fd_slot, slot_lock);
			if (abort_flag && atomic_load(abort_flag))
				return -1;
			continue;
		}
		uint32_t st = get_le32(rsp + 4);
		uint32_t tot = get_le32(rsp + 8);
		uint32_t cnt = get_le32(rsp + 12);
		uint32_t plen = get_le32(rsp + 16);
		if (plen > rx_cap) {
			close_fd_slot_locked(fd_slot, slot_lock);
			return -1;
		}
		if (plen && tcp_recv_all(fd, rx, plen) != 0) {
			close_fd_slot_locked(fd_slot, slot_lock);
			if (abort_flag && atomic_load(abort_flag))
				return -1;
			continue;
		}
		if (status_out)
			*status_out = st;
		if (total_out)
			*total_out = tot;
		if (count_out)
			*count_out = cnt;
		if (rx_len_out)
			*rx_len_out = plen;
		return 0;
	}
	return -1;
}

static int server_rpc(struct z86_atapi *cd, uint32_t op, uint32_t arg0,
		      uint32_t arg1, const void *tx, size_t tx_len,
		      uint32_t *status_out, uint32_t *total_out,
		      uint32_t *count_out, uint8_t *rx, size_t rx_cap,
		      size_t *rx_len_out)
{
	return server_rpc_fd(cd, &cd->sock_fd, NULL, NULL,
			     op, arg0, arg1, tx, tx_len,
			     status_out, total_out, count_out, rx, rx_cap,
			     rx_len_out);
}

static void parse_server_toc(struct z86_atapi *cd, uint32_t total_sectors,
			     uint32_t n_tracks, const uint8_t *buf, size_t len)
{
	unsigned i;

	if (n_tracks > ATAPI_MAX_TRACKS)
		n_tracks = ATAPI_MAX_TRACKS;
	if ((size_t)n_tracks * 8U > len)
		n_tracks = (uint32_t)(len / 8U);
	cd->n_tracks = n_tracks;
	cd->total_sectors = total_sectors;
	for (i = 0; i < n_tracks; i++) {
		const uint8_t *e = buf + i * 8U;
		memset(&cd->tracks[i], 0, sizeof(cd->tracks[i]));
		cd->tracks[i].track_no = e[0];
		cd->tracks[i].ctrl_adr = e[1];
		cd->tracks[i].mode = get_le16(e + 2);
		cd->tracks[i].start_lba = get_le32(e + 4);
		cd->tracks[i].idx0_lba = cd->tracks[i].start_lba;
		cd->tracks[i].fd = -1;
	}
	for (i = 0; i < n_tracks; i++) {
		uint32_t end = (i + 1 < n_tracks) ? cd->tracks[i + 1].start_lba : total_sectors;
		cd->tracks[i].length = end > cd->tracks[i].start_lba ?
			end - cd->tracks[i].start_lba : 0;
	}
}

static bool parse_server_toc_ex(struct z86_atapi *cd, uint32_t total_sectors,
				uint32_t n_tracks, const uint8_t *buf, size_t len)
{
	unsigned i;

	if (len < 4U)
		return false;
	cd->mount_gen = get_le32(buf);
	buf += 4;
	len -= 4;
	if (n_tracks > ATAPI_MAX_TRACKS)
		n_tracks = ATAPI_MAX_TRACKS;
	if ((size_t)n_tracks * 16U > len)
		n_tracks = (uint32_t)(len / 16U);
	cd->n_tracks = n_tracks;
	cd->total_sectors = total_sectors;
	for (i = 0; i < n_tracks; i++) {
		const uint8_t *e = buf + i * 16U;
		memset(&cd->tracks[i], 0, sizeof(cd->tracks[i]));
		cd->tracks[i].track_no = e[0];
		cd->tracks[i].ctrl_adr = e[1];
		cd->tracks[i].mode = get_le16(e + 2);
		cd->tracks[i].start_lba = get_le32(e + 4);
		cd->tracks[i].idx0_lba = get_le32(e + 8);
		cd->tracks[i].length = get_le32(e + 12);
		cd->tracks[i].pregap = (cd->tracks[i].start_lba > cd->tracks[i].idx0_lba) ?
			(cd->tracks[i].start_lba - cd->tracks[i].idx0_lba) : 0U;
		cd->tracks[i].fd = -1;
	}
	return true;
}

/* ---------------- CD-DA audio control helpers ---------------- */

static void audio_stop_internal(struct z86_atapi *cd, uint8_t new_status)
{
	pthread_mutex_lock(&cd->sink_lock);
	pthread_mutex_lock(&cd->audio_lock);
	cd->audio_status = new_status;
	cd->audio_cmd_gen++;
	pthread_cond_broadcast(&cd->audio_cond);
	pthread_mutex_unlock(&cd->audio_lock);

	if (cd->has_sink) {
		if (cd->sink.set_enable)
			cd->sink.set_enable(cd->sink.context, false);
		if (cd->sink.flush)
			cd->sink.flush(cd->sink.context);
	}
	pthread_mutex_unlock(&cd->sink_lock);
}

static void audio_start_internal(struct z86_atapi *cd, uint32_t start_lba,
				 uint32_t end_lba)
{
	pthread_mutex_lock(&cd->sink_lock);
	pthread_mutex_lock(&cd->audio_lock);
	cd->audio_start_lba = start_lba;
	cd->audio_end_lba = end_lba;
	cd->audio_cur_lba = start_lba;
	cd->audio_ref_lba = start_lba;
	cd->audio_ref_ms = now_ms();
	cd->audio_status = 0x11;
	cd->audio_cmd_gen++;
	pthread_cond_broadcast(&cd->audio_cond);
	pthread_mutex_unlock(&cd->audio_lock);

	if (cd->has_sink) {
		if (cd->sink.set_enable)
			cd->sink.set_enable(cd->sink.context, false);
		if (cd->sink.flush)
			cd->sink.flush(cd->sink.context);
	}
	pthread_mutex_unlock(&cd->sink_lock);

	if (cd->debug)
		fprintf(stderr, "IDE1 CD-DA: PLAY lba=%" PRIu32 "..%" PRIu32 " (%.2fs)\n",
			start_lba, end_lba, (double)(end_lba - start_lba) / 75.0);
}

static void audio_pause_internal(struct z86_atapi *cd)
{
	bool was_playing = false;
	uint32_t cur_lba = 0;

	pthread_mutex_lock(&cd->sink_lock);
	pthread_mutex_lock(&cd->audio_lock);
	if (cd->audio_status == 0x11) {
		was_playing = true;
		cur_lba = cd->audio_cur_lba;
		cd->audio_status = 0x12;
		cd->audio_cmd_gen++;
		pthread_cond_broadcast(&cd->audio_cond);
	}
	pthread_mutex_unlock(&cd->audio_lock);

	if (was_playing && cd->has_sink) {
		if (cd->sink.set_enable)
			cd->sink.set_enable(cd->sink.context, false);
		if (cd->sink.flush)
			cd->sink.flush(cd->sink.context);
	}
	pthread_mutex_unlock(&cd->sink_lock);

	if (was_playing && cd->debug)
		fprintf(stderr, "IDE1 CD-DA: PAUSE at lba=%" PRIu32 "\n",
			cur_lba);
}

static void audio_resume_internal(struct z86_atapi *cd)
{
	pthread_mutex_lock(&cd->audio_lock);
	if (cd->audio_status == 0x12) {
		cd->audio_ref_lba = cd->audio_cur_lba;
		cd->audio_ref_ms = now_ms();
		cd->audio_status = 0x11;
		cd->audio_cmd_gen++;
		pthread_cond_broadcast(&cd->audio_cond);
		if (cd->debug)
			fprintf(stderr, "IDE1 CD-DA: RESUME from lba=%" PRIu32 "..%" PRIu32 "\n",
				cd->audio_cur_lba, cd->audio_end_lba);
	}
	pthread_mutex_unlock(&cd->audio_lock);
}

/* ---------------- Track lookup & sector reads ---------------- */

static const struct cd_track *find_track_for_lba_locked(const struct z86_atapi *cd,
							uint32_t lba)
{
	const struct cd_track *chosen = NULL;
	unsigned i;

	for (i = 0; i < cd->n_tracks; i++) {
		if (cd->tracks[i].start_lba <= lba)
			chosen = &cd->tracks[i];
		else
			break;
	}
	if (chosen && lba < chosen->start_lba + chosen->length)
		return chosen;
	return NULL;
}

/* Sub-channel Q lookup: distinguishes INDEX 00 pregap vs INDEX 01 track body */
static void find_subq_pos_locked(const struct z86_atapi *cd, uint32_t lba,
				 uint8_t *ctrl_adr_out, uint8_t *track_out,
				 uint8_t *index_out, uint32_t *rel_lba_out)
{
	unsigned i;

	for (i = 0; i < cd->n_tracks; i++) {
		const struct cd_track *tr = &cd->tracks[i];
		if (tr->idx0_lba < tr->start_lba &&
		    lba >= tr->idx0_lba && lba < tr->start_lba) {
			*ctrl_adr_out = tr->ctrl_adr;
			*track_out = tr->track_no;
			*index_out = 0x00;
			*rel_lba_out = tr->start_lba - lba;
			return;
		}
	}

	const struct cd_track *chosen = NULL;
	for (i = 0; i < cd->n_tracks; i++) {
		if (cd->tracks[i].start_lba <= lba)
			chosen = &cd->tracks[i];
		else
			break;
	}
	if (chosen) {
		*ctrl_adr_out = chosen->ctrl_adr;
		*track_out = chosen->track_no;
		*index_out = 0x01;
		*rel_lba_out = lba - chosen->start_lba;
	} else {
		*ctrl_adr_out = 0x10;
		*track_out = 1;
		*index_out = 0x01;
		*rel_lba_out = 0;
	}
}

static int fetch_audio_sectors(struct z86_atapi *cd, uint32_t lba,
			       uint32_t count, uint32_t expect_gen,
			       uint8_t *out)
{
	if (count == 0)
		return 0;

	if (cd->server_host[0]) {
		uint32_t st = 1, tot = 0, cnt = 0;
		size_t plen = 0;
		uint32_t arg1 = ((expect_gen & 0xffffU) << 16) | (count & 0xffffU);
		int rc = server_rpc_fd(cd, &cd->audio_sock_fd,
				       &cd->audio_sock_lock, &cd->cdda_stopping,
				       ZCD_OP_READ_AUDIO,
				       lba, arg1, NULL, 0,
				       &st, &tot, &cnt,
				       out, (size_t)count * CDDA_SECTOR_BYTES,
				       &plen);
		if (rc == 0 && st == ZCD_STATUS_OK &&
		    plen == (size_t)count * CDDA_SECTOR_BYTES)
			return 0;
		if (rc == 0 && st == ZCD_STATUS_STALE_GEN)
			return -2;
		/* Fallback for older cd_server.py lacking OP_READ_AUDIO (op=6): use OP_READ2352 */
		if (rc == 0 && st == 1U) {
			uint32_t done = 0;
			while (done < count) {
				uint32_t c = count - done;
				if (c > 32U)
					c = 32U;
				if (server_rpc_fd(cd, &cd->audio_sock_fd,
						  &cd->audio_sock_lock,
						  &cd->cdda_stopping,
						  ZCD_OP_READ2352,
						  lba + done, c, NULL, 0,
						  &st, &tot, &cnt,
						  out + (size_t)done * CDDA_SECTOR_BYTES,
						  (size_t)c * CDDA_SECTOR_BYTES,
						  &plen) != 0 ||
				    st != 0 || plen != (size_t)c * CDDA_SECTOR_BYTES) {
					memset(out, 0, (size_t)count * CDDA_SECTOR_BYTES);
					return -1;
				}
				/* Mute any non-AUDIO sectors client-side */
				pthread_rwlock_rdlock(&cd->media_lock);
				for (uint32_t j = 0; j < c; j++) {
					const struct cd_track *tr =
						find_track_for_lba_locked(cd, lba + done + j);
					if (!tr || tr->mode != CD_MODE_AUDIO)
						memset(out + (size_t)(done + j) * CDDA_SECTOR_BYTES,
						       0, CDDA_SECTOR_BYTES);
				}
				pthread_rwlock_unlock(&cd->media_lock);
				done += c;
			}
			return 0;
		}
		memset(out, 0, (size_t)count * CDDA_SECTOR_BYTES);
		return -1;
	}

	/* Local file read under media_lock (read lock allows concurrent READ(10)) */
	pthread_rwlock_rdlock(&cd->media_lock);
	if (!cd->media_loaded || (expect_gen && expect_gen != cd->mount_gen)) {
		pthread_rwlock_unlock(&cd->media_lock);
		memset(out, 0, (size_t)count * CDDA_SECTOR_BYTES);
		return -2;
	}
	uint32_t done = 0;
	while (done < count) {
		uint32_t cur = lba + done;
		const struct cd_track *tr = find_track_for_lba_locked(cd, cur);
		if (!tr || tr->mode != CD_MODE_AUDIO || tr->fd < 0) {
			memset(out + (size_t)done * CDDA_SECTOR_BYTES, 0, CDDA_SECTOR_BYTES);
			done++;
			continue;
		}
		uint32_t avail = (tr->start_lba + tr->length) - cur;
		uint32_t run = count - done;
		if (run > avail)
			run = avail;
		uint64_t off = tr->file_offset + (uint64_t)(cur - tr->start_lba) * CDDA_SECTOR_BYTES;
		if (pread_exact(tr->fd, out + (size_t)done * CDDA_SECTOR_BYTES,
				(size_t)run * CDDA_SECTOR_BYTES, off) != 0) {
			pthread_rwlock_unlock(&cd->media_lock);
			memset(out, 0, (size_t)count * CDDA_SECTOR_BYTES);
			return -1;
		}
		done += run;
	}
	pthread_rwlock_unlock(&cd->media_lock);
	return 0;
}

/* ---------------- 44.1 -> 48 kHz CD-DA worker thread ---------------- */

static void resampler_push_sample(struct cdda_resampler *rs,
				  int16_t in_l, int16_t in_r,
				  uint8_t port0_sel, uint8_t port0_vol,
				  uint8_t port1_sel, uint8_t port1_vol,
				  uint64_t *run_out_idx,
				  uint64_t run_total_out_frames,
				  uint32_t *out_frames, uint32_t *n_out)
{
	if (rs->have == 0) {
		rs->hist_l[0] = in_l;
		rs->hist_l[1] = in_l;
		rs->hist_r[0] = in_r;
		rs->hist_r[1] = in_r;
		rs->have = 2;
		return;
	}
	if (rs->have == 2) {
		rs->hist_l[2] = in_l;
		rs->hist_r[2] = in_r;
		rs->have = 3;
		return;
	}
	/* rs->have == 3: place lookahead sample in hist[3], emit all phases in [0,160), shift */
	rs->hist_l[3] = in_l;
	rs->hist_r[3] = in_r;

	while (rs->phase_num < 160U) {
		const int16_t *c = g_cr_lut[rs->phase_num];
		int32_t il = ((int32_t)c[0] * rs->hist_l[0] +
			      (int32_t)c[1] * rs->hist_l[1] +
			      (int32_t)c[2] * rs->hist_l[2] +
			      (int32_t)c[3] * rs->hist_l[3] + 8192) >> 14;
		int32_t ir = ((int32_t)c[0] * rs->hist_r[0] +
			      (int32_t)c[1] * rs->hist_r[1] +
			      (int32_t)c[2] * rs->hist_r[2] +
			      (int32_t)c[3] * rs->hist_r[3] + 8192) >> 14;
		int16_t sl = clamp_s16(il);
		int16_t sr = clamp_s16(ir);

		/* ATAPI Mode Page 0x0E output port routing */
		int32_t ol = 0, or_ = 0;
		if ((port0_sel & 3U) == 3U)
			ol = ((int32_t)sl + (int32_t)sr) >> 1;
		else if (port0_sel & 1U)
			ol = sl;
		else if (port0_sel & 2U)
			ol = sr;

		if ((port1_sel & 3U) == 3U)
			or_ = ((int32_t)sl + (int32_t)sr) >> 1;
		else if (port1_sel & 2U)
			or_ = sr;
		else if (port1_sel & 1U)
			or_ = sl;

		/* ATAPI Mode Page 0x0E 0..255 digital volume */
		if (port0_vol != 0xffU)
			ol = (ol * (int32_t)port0_vol + (ol >= 0 ? 127 : -127)) / 255;
		if (port1_vol != 0xffU)
			or_ = (or_ * (int32_t)port1_vol + (or_ >= 0 ? 127 : -127)) / 255;

		/* 64-frame (1.33 ms) anti-pop fade-in & end-of-play fade-out */
		uint64_t fidx = *run_out_idx;
		if (fidx < CDDA_FADE_FRAMES) {
			int32_t g = (int32_t)(fidx + 1U);
			ol = (ol * g) / (int32_t)CDDA_FADE_FRAMES;
			or_ = (or_ * g) / (int32_t)CDDA_FADE_FRAMES;
		}
		if (run_total_out_frames > CDDA_FADE_FRAMES &&
		    fidx + CDDA_FADE_FRAMES >= run_total_out_frames) {
			int32_t rem_f = (int32_t)(run_total_out_frames - 1U - fidx);
			if (rem_f < 0)
				rem_f = 0;
			ol = (ol * rem_f) / (int32_t)CDDA_FADE_FRAMES;
			or_ = (or_ * rem_f) / (int32_t)CDDA_FADE_FRAMES;
		}

		int16_t fl = clamp_s16(ol);
		int16_t fr = clamp_s16(or_);
		out_frames[(*n_out)++] = ((uint32_t)(uint16_t)fr << 16) | (uint16_t)fl;
		(*run_out_idx)++;
		rs->phase_num += 147U;
	}
	rs->phase_num -= 160U;

	rs->hist_l[0] = rs->hist_l[1];
	rs->hist_l[1] = rs->hist_l[2];
	rs->hist_l[2] = rs->hist_l[3];
	rs->hist_r[0] = rs->hist_r[1];
	rs->hist_r[1] = rs->hist_r[2];
	rs->hist_r[2] = rs->hist_r[3];
}

static uint32_t resample_sectors_44k1_to_48k(struct cdda_resampler *rs,
					     const uint8_t *raw_pcm,
					     uint32_t n_sectors,
					     bool is_final_chunk,
					     uint8_t port0_sel, uint8_t port0_vol,
					     uint8_t port1_sel, uint8_t port1_vol,
					     uint64_t *run_out_idx,
					     uint64_t run_total_out_frames,
					     uint32_t *out_frames)
{
	const uint32_t n_in = n_sectors * CDDA_IN_FRAMES_SEC;
	uint32_t n_out = 0;

	for (uint32_t i = 0; i < n_in; i++) {
		int16_t sl = (int16_t)get_le16(raw_pcm + (size_t)i * 4U);
		int16_t sr = (int16_t)get_le16(raw_pcm + (size_t)i * 4U + 2U);
		resampler_push_sample(rs, sl, sr, port0_sel, port0_vol,
				      port1_sel, port1_vol, run_out_idx,
				      run_total_out_frames, out_frames, &n_out);
	}
	if (is_final_chunk && rs->have >= 2) {
		/* Flush the 2-sample lookahead delay so total output == 640 * total_sectors exact */
		resampler_push_sample(rs, 0, 0, port0_sel, port0_vol,
				      port1_sel, port1_vol, run_out_idx,
				      run_total_out_frames, out_frames, &n_out);
		resampler_push_sample(rs, 0, 0, port0_sel, port0_vol,
				      port1_sel, port1_vol, run_out_idx,
				      run_total_out_frames, out_frames, &n_out);
	}
	return n_out;
}

static void cond_sleep_us_locked(struct z86_atapi *cd, unsigned us)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	ts.tv_sec += (time_t)(us / 1000000U);
	ts.tv_nsec += (long)(us % 1000000U) * 1000L;
	while (ts.tv_nsec >= 1000000000L) {
		ts.tv_sec++;
		ts.tv_nsec -= 1000000000L;
	}
	(void)pthread_cond_timedwait(&cd->audio_cond, &cd->audio_lock, &ts);
}

static void cond_sleep_ms_locked(struct z86_atapi *cd, unsigned ms)
{
	cond_sleep_us_locked(cd, ms * 1000U);
}

static void *cdda_worker_main(void *arg)
{
	struct z86_atapi *cd = arg;
	uint8_t raw_buf[CDDA_PREFETCH_SECS * CDDA_SECTOR_BYTES];
	uint32_t out_buf[CDDA_OUT_BUF_FRAMES + 16U];
	struct cdda_resampler rs;
	sigset_t mask;

	sigemptyset(&mask);
	sigaddset(&mask, SIGINT);
	sigaddset(&mask, SIGTERM);
	sigaddset(&mask, SIGHUP);
	pthread_sigmask(SIG_BLOCK, &mask, NULL);

	resampler_reset(&rs);

	for (;;) {
		uint32_t gen = 0, run_start_lba = 0, end_lba = 0, stream_lba = 0;
		uint32_t expect_mount_gen = 0;

		pthread_mutex_lock(&cd->audio_lock);
		while (!cd->cdda_stop && cd->audio_status != 0x11)
			pthread_cond_wait(&cd->audio_cond, &cd->audio_lock);
		if (cd->cdda_stop) {
			pthread_mutex_unlock(&cd->audio_lock);
			break;
		}
		gen = cd->audio_cmd_gen;
		run_start_lba = cd->audio_cur_lba;
		end_lba = cd->audio_end_lba;
		stream_lba = run_start_lba;
		pthread_mutex_unlock(&cd->audio_lock);

		pthread_rwlock_rdlock(&cd->media_lock);
		expect_mount_gen = cd->mount_gen;
		pthread_rwlock_unlock(&cd->media_lock);

		if (run_start_lba >= end_lba) {
			pthread_mutex_lock(&cd->audio_lock);
			if (cd->audio_cmd_gen == gen && cd->audio_status == 0x11) {
				cd->audio_cur_lba = end_lba;
				cd->audio_status = 0x13;
			}
			pthread_mutex_unlock(&cd->audio_lock);
			continue;
		}

		resampler_reset(&rs);
		uint64_t run_total_out_frames =
			(uint64_t)(end_lba - run_start_lba) * CDDA_OUT_FRAMES_SEC;
		uint64_t run_out_idx = 0;
		uint64_t run_pushed_frames = 0;
		uint64_t run_start_us = now_us();
		uint64_t last_hw_progress_ms = now_ms();
		bool hw_enabled_for_run = false;
		bool hw_stalled = false;
		bool aborted = false;

		/* Enable hardware sink once first frames are staged (avoids startup underrun!) */
		while (stream_lba < end_lba) {
			/* Check for pause/stop/seek/exit before fetching */
			pthread_mutex_lock(&cd->audio_lock);
			bool still_valid = !cd->cdda_stop && cd->audio_status == 0x11 &&
					   cd->audio_cmd_gen == gen;
			uint8_t p0_sel = cd->audio_port0_sel;
			uint8_t p0_vol = cd->audio_port0_vol;
			uint8_t p1_sel = cd->audio_port1_sel;
			uint8_t p1_vol = cd->audio_port1_vol;
			pthread_mutex_unlock(&cd->audio_lock);
			if (!still_valid) {
				aborted = true;
				break;
			}

			uint32_t chunk_secs = end_lba - stream_lba;
			if (chunk_secs > CDDA_PREFETCH_SECS)
				chunk_secs = CDDA_PREFETCH_SECS;

			int frc = fetch_audio_sectors(cd, stream_lba, chunk_secs,
						      expect_mount_gen, raw_buf);
			if (frc == -2) {
				/*
				 * Disc generation changed (e.g. server-side swap/eject or
				 * mount_gen desync): stop this playback run and disable/flush
				 * the sink so we never spin in a zero-delay loop while
				 * audio_status == 0x11.
				 */
				bool stopped_run = false;
				pthread_mutex_lock(&cd->sink_lock);
				pthread_mutex_lock(&cd->audio_lock);
				if (cd->audio_cmd_gen == gen && cd->audio_status == 0x11) {
					cd->audio_status = 0x15;
					cd->audio_cmd_gen++;
					stopped_run = true;
				}
				pthread_mutex_unlock(&cd->audio_lock);
				if (stopped_run && cd->has_sink) {
					if (cd->sink.set_enable)
						cd->sink.set_enable(cd->sink.context, false);
					if (cd->sink.flush)
						cd->sink.flush(cd->sink.context);
				}
				pthread_mutex_unlock(&cd->sink_lock);
				if (stopped_run && cd->debug)
					fprintf(stderr,
						"IDE1 CD-DA: stopped playback due to stale mount generation\n");
				aborted = true;
				break;
			}
			if (frc != 0)
				memset(raw_buf, 0, (size_t)chunk_secs * CDDA_SECTOR_BYTES);

			stream_lba += chunk_secs;
			uint32_t out_len = resample_sectors_44k1_to_48k(
				&rs, raw_buf, chunk_secs, stream_lba >= end_lba,
				p0_sel, p0_vol, p1_sel, p1_vol,
				&run_out_idx, run_total_out_frames, out_buf);
			uint32_t out_pos = 0;

			while (out_pos < out_len) {
				uint32_t free_f = 0, level_f = 0, ur = 0;
				bool have_sink = false, hw_paced = false, have_wav = false;

				/* Strict lock order: sink_lock -> audio_lock.
				 * Holding sink_lock across the validity check and sink
				 * operations eliminates TOCTOU races with PLAY/STOP/PAUSE. */
				pthread_mutex_lock(&cd->sink_lock);
				pthread_mutex_lock(&cd->audio_lock);
				still_valid = !cd->cdda_stop && cd->audio_status == 0x11 &&
					      cd->audio_cmd_gen == gen;
				pthread_mutex_unlock(&cd->audio_lock);
				if (!still_valid) {
					pthread_mutex_unlock(&cd->sink_lock);
					aborted = true;
					break;
				}

				have_sink = cd->has_sink;
				have_wav = (cd->wav_fp != NULL);
				if (have_sink && cd->sink.query_fifo)
					hw_paced = cd->sink.query_fifo(cd->sink.context,
								       &free_f, &level_f, &ur);

				if (have_sink && hw_paced) {
					uint32_t want = out_len - out_pos;
					uint32_t headroom = (level_f < CDDA_HW_TARGET_LEVEL) ?
						(CDDA_HW_TARGET_LEVEL - level_f) : 0U;
					if (headroom > free_f)
						headroom = free_f;
					if (want > headroom)
						want = headroom;
					if (want > CDDA_HW_PUSH_BATCH)
						want = CDDA_HW_PUSH_BATCH;

					if (want > 0) {
						uint32_t pushed = cd->sink.write_frames ?
							cd->sink.write_frames(cd->sink.context,
									      out_buf + out_pos,
									      want) : want;
						if (pushed > 0) {
							if (have_wav)
								wav_append_locked(cd, out_buf + out_pos, pushed);
							out_pos += pushed;
							run_pushed_frames += pushed;
							last_hw_progress_ms = now_ms();
							hw_stalled = false;
							/* Pre-fill at least 1024 frames before enabling PL playback */
							if (!hw_enabled_for_run &&
							    (run_pushed_frames >= 1024U || out_pos >= out_len)) {
								if (cd->sink.set_enable)
									cd->sink.set_enable(cd->sink.context, true);
								hw_enabled_for_run = true;
							}
							uint64_t eff_level = level_f + pushed;
							uint64_t played = run_pushed_frames > eff_level ?
								(run_pushed_frames - eff_level) : 0ULL;
							uint32_t cur_lba = run_start_lba +
								(uint32_t)(played / CDDA_OUT_FRAMES_SEC);
							if (cur_lba > end_lba)
								cur_lba = end_lba;

							pthread_mutex_lock(&cd->audio_lock);
							if (cd->audio_cmd_gen == gen && cd->audio_status == 0x11) {
								cd->audio_cur_lba = cur_lba;
								cd->audio_frames_out += pushed;
								cd->audio_underruns = ur;
							}
							pthread_mutex_unlock(&cd->audio_lock);
							pthread_mutex_unlock(&cd->sink_lock);
							continue;
						}
					} else if (!hw_enabled_for_run && cd->sink.set_enable) {
						cd->sink.set_enable(cd->sink.context, true);
						hw_enabled_for_run = true;
					}
					/* Check for stalled DP TX (e.g. headless without monitor) */
					uint64_t nowm = now_ms();
					if (hw_enabled_for_run && level_f > 0 &&
					    nowm - last_hw_progress_ms > 200ULL) {
						if (!hw_stalled) {
							hw_stalled = true;
							run_start_us = now_us() -
								(run_pushed_frames * 1000000ULL) / 48000ULL;
						}
						uint64_t target_f = ((now_us() - run_start_us) * 48000ULL) / 1000000ULL;
						if (target_f > run_pushed_frames) {
							uint64_t diff = target_f - run_pushed_frames;
							uint32_t step = (diff > (out_len - out_pos)) ?
								(out_len - out_pos) : (uint32_t)diff;
							if (have_wav)
								wav_append_locked(cd, out_buf + out_pos, step);
							out_pos += step;
							run_pushed_frames += step;
							uint32_t cur_lba = run_start_lba +
								(uint32_t)(run_pushed_frames / CDDA_OUT_FRAMES_SEC);
							if (cur_lba > end_lba)
								cur_lba = end_lba;

							pthread_mutex_lock(&cd->audio_lock);
							if (cd->audio_cmd_gen == gen && cd->audio_status == 0x11) {
								cd->audio_cur_lba = cur_lba;
								cd->audio_frames_out += step;
							}
							pthread_mutex_unlock(&cd->audio_lock);
							pthread_mutex_unlock(&cd->sink_lock);
							continue;
						}
					}
					pthread_mutex_unlock(&cd->sink_lock);

					pthread_mutex_lock(&cd->audio_lock);
					if (!cd->cdda_stop && cd->audio_status == 0x11 &&
					    cd->audio_cmd_gen == gen)
						cond_sleep_ms_locked(cd, 4);
					pthread_mutex_unlock(&cd->audio_lock);
				} else {
					/* Software/unbounded sink or legacy ABI wall-clock pacing */
					uint64_t elapsed_us = now_us() - run_start_us;
					uint64_t target_f = (elapsed_us * 48000ULL) / 1000000ULL;
					if (target_f > run_pushed_frames) {
						uint64_t diff = target_f - run_pushed_frames;
						uint32_t want = (diff > (out_len - out_pos)) ?
							(out_len - out_pos) : (uint32_t)diff;
						if (want > CDDA_HW_PUSH_BATCH)
							want = CDDA_HW_PUSH_BATCH;
						if (!hw_enabled_for_run && have_sink && cd->sink.set_enable) {
							cd->sink.set_enable(cd->sink.context, true);
							hw_enabled_for_run = true;
						}
						uint32_t pushed = (have_sink && cd->sink.write_frames) ?
							cd->sink.write_frames(cd->sink.context,
									      out_buf + out_pos,
									      want) : want;
						if (pushed > 0) {
							if (have_wav)
								wav_append_locked(cd, out_buf + out_pos, pushed);
							out_pos += pushed;
							run_pushed_frames += pushed;
							uint32_t cur_lba = run_start_lba +
								(uint32_t)(run_pushed_frames / CDDA_OUT_FRAMES_SEC);
							if (cur_lba > end_lba)
								cur_lba = end_lba;

							pthread_mutex_lock(&cd->audio_lock);
							if (cd->audio_cmd_gen == gen && cd->audio_status == 0x11) {
								cd->audio_cur_lba = cur_lba;
								cd->audio_frames_out += pushed;
							}
							pthread_mutex_unlock(&cd->audio_lock);
							pthread_mutex_unlock(&cd->sink_lock);
							continue;
						}
					}
					pthread_mutex_unlock(&cd->sink_lock);

					pthread_mutex_lock(&cd->audio_lock);
					if (!cd->cdda_stop && cd->audio_status == 0x11 &&
					    cd->audio_cmd_gen == gen)
						cond_sleep_ms_locked(cd, 4);
					pthread_mutex_unlock(&cd->audio_lock);
				}
			}
			if (aborted)
				break;
		}

		if (aborted)
			continue;

		/* All sectors pushed; wait for hardware FIFO to drain before reporting 0x13.
		 * Adaptive polling disables right as the final faded tail (<= 8 frames,
		 * 0.17 ms) finishes, avoiding false end-of-track underruns while holding
		 * sink_lock -> audio_lock atomically across completion. */
		uint64_t drain_start_ms = now_ms();
		for (;;) {
			uint32_t free_f = 0, level_f = 0, ur = 0;
			bool hw_paced = false;
			bool still_valid = false;

			pthread_mutex_lock(&cd->sink_lock);
			pthread_mutex_lock(&cd->audio_lock);
			still_valid = !cd->cdda_stop && cd->audio_status == 0x11 &&
				      cd->audio_cmd_gen == gen;
			pthread_mutex_unlock(&cd->audio_lock);
			if (!still_valid) {
				pthread_mutex_unlock(&cd->sink_lock);
				aborted = true;
				break;
			}
			if (cd->has_sink && cd->sink.query_fifo)
				hw_paced = cd->sink.query_fifo(cd->sink.context,
							       &free_f, &level_f, &ur);
			if (!hw_paced || level_f <= 8U || hw_stalled ||
			    (now_ms() - drain_start_ms) > 250ULL) {
				if (cd->has_sink) {
					if (cd->sink.set_enable)
						cd->sink.set_enable(cd->sink.context, false);
					if (hw_paced && level_f > 0U && cd->sink.flush)
						cd->sink.flush(cd->sink.context);
				}
				pthread_mutex_lock(&cd->audio_lock);
				if (cd->audio_cmd_gen == gen && cd->audio_status == 0x11) {
					cd->audio_cur_lba = end_lba;
					cd->audio_status = 0x13; /* Play completed */
					if (hw_paced)
						cd->audio_underruns = ur;
				}
				pthread_mutex_unlock(&cd->audio_lock);
				pthread_mutex_unlock(&cd->sink_lock);
				if (cd->debug)
					fprintf(stderr, "IDE1 CD-DA: COMPLETED at lba=%" PRIu32 "\n",
						end_lba);
				break;
			}
			uint64_t played = run_pushed_frames > level_f ?
				(run_pushed_frames - level_f) : 0ULL;
			uint32_t cur_lba = run_start_lba +
				(uint32_t)(played / CDDA_OUT_FRAMES_SEC);
			if (cur_lba > end_lba)
				cur_lba = end_lba;
			pthread_mutex_lock(&cd->audio_lock);
			if (cd->audio_cmd_gen == gen && cd->audio_status == 0x11) {
				cd->audio_cur_lba = cur_lba;
				cd->audio_underruns = ur;
			}
			pthread_mutex_unlock(&cd->audio_lock);
			pthread_mutex_unlock(&cd->sink_lock);

			unsigned sleep_us = (level_f > 384U) ? 4000U :
					    (level_f > 96U)  ? 1000U :
					    (level_f > 48U)  ?  500U : 100U;
			pthread_mutex_lock(&cd->audio_lock);
			if (!cd->cdda_stop && cd->audio_status == 0x11 &&
			    cd->audio_cmd_gen == gen)
				cond_sleep_us_locked(cd, sleep_us);
			pthread_mutex_unlock(&cd->audio_lock);
		}
	}
	return NULL;
}

/* ---------------- Media mount & data sector reads ---------------- */

int z86_atapi_mount(struct z86_atapi *cd, const char *path, bool signal_change)
{
	if (!cd)
		return -1;

	/* Stop any active CD-DA playback before changing media */
	audio_stop_internal(cd, 0x15);

	pthread_rwlock_wrlock(&cd->media_lock);
	close_local_files(cd);
	cd->media_loaded = false;
	cd->n_tracks = 0;
	cd->total_sectors = 0;
	cd->mounted_path[0] = '\0';
	cd->mount_gen++;
	if (cd->mount_gen == 0)
		cd->mount_gen = 1;

	if (!path || !*path) {
		pthread_rwlock_unlock(&cd->media_lock);
		if (cd->server_host[0]) {
			uint32_t st = 0;
			(void)server_rpc(cd, ZCD_OP_EJECT, 0, 0, NULL, 0,
					 &st, NULL, NULL, NULL, 0, NULL);
		}
		if (signal_change)
			cd->unit_attention = true;
		return 0;
	}

	if (cd->server_host[0]) {
		uint8_t toc_buf[ATAPI_MAX_TRACKS * 16U + 4U];
		uint32_t st = 1, tot = 0, cnt = 0;
		size_t plen = 0;
		size_t path_len = strlen(path);

		if (server_rpc(cd, ZCD_OP_MOUNT, (uint32_t)path_len, 0,
			       path, path_len, &st, &tot, &cnt,
			       toc_buf, sizeof(toc_buf), &plen) != 0 ||
		    st != 0) {
			pthread_rwlock_unlock(&cd->media_lock);
			fprintf(stderr, "IDE1 ATAPI: remote mount failed for '%s'\n", path);
			if (signal_change)
				cd->unit_attention = true;
			return -1;
		}
		/* Upgrade TOC with extended INDEX 00 / length / mount_gen metadata when supported */
		uint32_t st_ex = 1, tot_ex = 0, cnt_ex = 0;
		size_t plen_ex = 0;
		if (server_rpc(cd, ZCD_OP_INFO_EX, 0, 0, NULL, 0,
			       &st_ex, &tot_ex, &cnt_ex,
			       toc_buf, sizeof(toc_buf), &plen_ex) == 0 &&
		    st_ex == 0 && parse_server_toc_ex(cd, tot_ex, cnt_ex, toc_buf, plen_ex)) {
			/* Extended TOC parsed cleanly */
		} else {
			parse_server_toc(cd, tot, cnt, toc_buf, plen);
		}
		cd->media_loaded = true;
		snprintf(cd->mounted_path, sizeof(cd->mounted_path), "%s", path);
		unsigned n_aud = 0;
		for (unsigned i = 0; i < cd->n_tracks; i++)
			if (cd->tracks[i].mode == CD_MODE_AUDIO)
				n_aud++;
		uint32_t tot_sec = cd->total_sectors;
		unsigned n_tr = cd->n_tracks;
		pthread_rwlock_unlock(&cd->media_lock);

		if (signal_change)
			cd->unit_attention = true;
		fprintf(stderr, "IDE1 ATAPI: mounted '%s' via %s:%s (%" PRIu32 " sectors, %u tracks, %u audio)\n",
			path, cd->server_host, cd->server_port,
			tot_sec, n_tr, n_aud);
		return 0;
	}

	char resolved[PATH_MAX];
	if (!resolve_local_cd_path(cd->cd_root, path, resolved, sizeof(resolved))) {
		pthread_rwlock_unlock(&cd->media_lock);
		fprintf(stderr, "IDE1 ATAPI: image not found '%s' (root=%s)\n",
			path, cd->cd_root[0] ? cd->cd_root : "(none)");
		if (signal_change)
			cd->unit_attention = true;
		return -1;
	}
	size_t rlen = strlen(resolved);
	int rc;
	if (rlen > 4 && strcasecmp(resolved + rlen - 4, ".cue") == 0)
		rc = load_local_cue(cd, resolved);
	else
		rc = load_local_raw(cd, resolved);
	if (rc != 0) {
		close_local_files(cd);
		pthread_rwlock_unlock(&cd->media_lock);
		fprintf(stderr, "IDE1 ATAPI: failed to parse '%s'\n", resolved);
		return -1;
	}
	cd->media_loaded = true;
	snprintf(cd->mounted_path, sizeof(cd->mounted_path), "%s", resolved);
	unsigned n_aud = 0;
	for (unsigned i = 0; i < cd->n_tracks; i++)
		if (cd->tracks[i].mode == CD_MODE_AUDIO)
			n_aud++;
	uint32_t tot_sec = cd->total_sectors;
	unsigned n_tr = cd->n_tracks;
	pthread_rwlock_unlock(&cd->media_lock);

	if (signal_change)
		cd->unit_attention = true;
	fprintf(stderr, "IDE1 ATAPI: mounted local '%s' (%" PRIu32 " sectors, %u tracks, %u audio)\n",
		resolved, tot_sec, n_tr, n_aud);
	return 0;
}

static int read_cd_sectors(struct z86_atapi *cd, uint32_t lba, uint32_t count,
			   bool raw2352, uint8_t *out)
{
	uint32_t sec_bytes = raw2352 ? 2352U : 2048U;

	if (!cd->media_loaded)
		return -1;
	if (cd->server_host[0]) {
		uint32_t st = 1, tot = 0, cnt = 0;
		size_t plen = 0;
		if (server_rpc(cd, raw2352 ? ZCD_OP_READ2352 : ZCD_OP_READ2048,
			       lba, count, NULL, 0, &st, &tot, &cnt,
			       out, (size_t)count * sec_bytes, &plen) != 0 ||
		    st != 0 || plen != (size_t)count * sec_bytes) {
			memset(out, 0, (size_t)count * sec_bytes);
			return -1;
		}
		return 0;
	}

	pthread_rwlock_rdlock(&cd->media_lock);
	uint32_t i;
	for (i = 0; i < count; i++) {
		uint8_t *dst = out + (size_t)i * sec_bytes;
		const struct cd_track *tr = find_track_for_lba_locked(cd, lba + i);
		if (!tr || tr->fd < 0) {
			memset(dst, 0, sec_bytes);
			continue;
		}
		if (!raw2352) {
			if (tr->mode == CD_MODE_AUDIO) {
				memset(dst, 0, 2048);
				continue;
			}
			uint64_t off = tr->file_offset +
				(uint64_t)(lba + i - tr->start_lba) * tr->sec_size +
				tr->data_off;
			if (pread_exact(tr->fd, dst, 2048, off) != 0) {
				pthread_rwlock_unlock(&cd->media_lock);
				return -1;
			}
		} else if (tr->sec_size == 2352) {
			uint64_t off = tr->file_offset +
				(uint64_t)(lba + i - tr->start_lba) * 2352U;
			if (pread_exact(tr->fd, dst, 2352, off) != 0) {
				pthread_rwlock_unlock(&cd->media_lock);
				return -1;
			}
		} else {
			static const uint8_t sync_hdr[12] = {
				0x00, 0xff, 0xff, 0xff, 0xff, 0xff,
				0xff, 0xff, 0xff, 0xff, 0xff, 0x00
			};
			uint8_t msf[4];
			memset(dst, 0, 2352);
			memcpy(dst, sync_hdr, 12);
			lba_to_msf(lba + i, msf);
			dst[12] = to_bcd(msf[1]);
			dst[13] = to_bcd(msf[2]);
			dst[14] = to_bcd(msf[3]);
			dst[15] = 0x01;
			uint64_t off = tr->file_offset +
				(uint64_t)(lba + i - tr->start_lba) * tr->sec_size +
				tr->data_off;
			if (pread_exact(tr->fd, dst + 16, 2048, off) != 0) {
				pthread_rwlock_unlock(&cd->media_lock);
				return -1;
			}
		}
	}
	pthread_rwlock_unlock(&cd->media_lock);
	return 0;
}

/* ---------------- ATAPI Protocol Execution ---------------- */

static int atapi_complete_ok(struct z86_atapi *cd,
			     const struct z86_mgmt_bus *bus)
{
	cd->phase = ATAPI_IDLE;
	cd->xfer_streaming = false;
	return send_ide1_regs(bus, 0, 0, 0,
			      ATAPI_IR_IO | ATAPI_IR_COD, 0, 0,
			      0xa0, ATA_RDY | ATA_DSC | ATA_IRQ);
}

static int atapi_check_condition(struct z86_atapi *cd,
				 const struct z86_mgmt_bus *bus,
				 uint8_t sense_key, uint8_t asc, uint8_t ascq)
{
	uint8_t err = (uint8_t)((sense_key << 4) | (sense_key == 5 ? 0x04U : 0U));

	cd->sense_key = sense_key;
	cd->asc = asc;
	cd->ascq = ascq;
	cd->phase = ATAPI_IDLE;
	cd->xfer_streaming = false;
	if (cd->debug)
		fprintf(stderr, "IDE1 ATAPI: CHECK CONDITION sk=%u asc=%02x ascq=%02x err=%02x\n",
			sense_key, asc, ascq, err);
	return send_ide1_regs(bus, err, 0, 0,
			      ATAPI_IR_IO | ATAPI_IR_COD, 0, 0,
			      0xa0, ATA_RDY | ATA_DSC | ATA_ERR | ATA_IRQ);
}

static int atapi_send_data_chunk(struct z86_atapi *cd,
				 const struct z86_mgmt_bus *bus,
				 const uint8_t *data, uint32_t nbytes)
{
	uint16_t nwords = (uint16_t)((nbytes + 1U) / 2U);

	if (nbytes == 0)
		return atapi_complete_ok(cd, bus);
	if (send_bytes_n(bus, data, nbytes))
		return -1;
	cd->phase = ATAPI_DATA_IN;
	return send_ide1_regs(bus, 0, 0x80, nwords,
			      ATAPI_IR_IO, 0, (uint16_t)nbytes,
			      0xa0, ATA_RDY | ATA_DSC | ATA_DRQ | ATA_IRQ);
}

static int atapi_start_buffer_in(struct z86_atapi *cd,
				 const struct z86_mgmt_bus *bus,
				 const uint8_t *data, uint32_t nbytes)
{
	if (nbytes == 0)
		return atapi_complete_ok(cd, bus);
	if (nbytes > sizeof(cd->xfer_buf))
		nbytes = sizeof(cd->xfer_buf);
	memcpy(cd->xfer_buf, data, nbytes);
	cd->xfer_streaming = false;
	cd->xfer_total = nbytes;
	cd->xfer_offset = 0;

	uint32_t chunk = nbytes;
	if (chunk > cd->host_byte_limit)
		chunk = cd->host_byte_limit;
	cd->xfer_offset = chunk;
	return atapi_send_data_chunk(cd, bus, cd->xfer_buf, chunk);
}

static int atapi_start_data_out(struct z86_atapi *cd,
				const struct z86_mgmt_bus *bus,
				uint8_t op, uint32_t nbytes)
{
	uint16_t nwords = (uint16_t)((nbytes + 1U) / 2U);

	if (nbytes == 0)
		return atapi_complete_ok(cd, bus);
	if (nbytes > sizeof(cd->xfer_buf))
		return atapi_check_condition(cd, bus, 5, 0x24, 0x00);
	cd->phase = ATAPI_DATA_OUT;
	cd->data_out_op = op;
	cd->data_out_len = nbytes;
	/* CoD=0, IO=0 -> Host writes parameter bytes to 0x170 */
	return send_ide1_regs(bus, 0, 0x80, nwords,
			      0x00, 0, (uint16_t)nbytes,
			      0xa0, ATA_RDY | ATA_DSC | ATA_DRQ | ATA_IRQ);
}

static int handle_atapi_data_out(struct z86_atapi *cd,
				 const struct z86_mgmt_bus *bus)
{
	uint32_t nbytes = cd->data_out_len;
	uint16_t nwords = (uint16_t)((nbytes + 1U) / 2U);
	uint16_t words[ATAPI_MAX_CHUNK_BYTES / 2U];

	if (nwords > (sizeof(words) / sizeof(words[0])))
		return atapi_check_condition(cd, bus, 5, 0x24, 0x00);
	if (recv_words_n(bus, words, nwords))
		return -1;
	for (uint32_t i = 0; i < nwords; i++) {
		if (i * 2U < nbytes)
			cd->xfer_buf[i * 2U] = (uint8_t)(words[i] & 0xffU);
		if (i * 2U + 1U < nbytes)
			cd->xfer_buf[i * 2U + 1U] = (uint8_t)(words[i] >> 8);
	}

	if (cd->data_out_op == 0x55 || cd->data_out_op == 0x15) {
		/* MODE SELECT (10)/(6): parse Mode Page 0x0E (CD-ROM Audio Control) */
		uint32_t hdr_len = (cd->data_out_op == 0x55) ? 8U : 4U;
		if (nbytes >= hdr_len) {
			uint32_t bd_len = (cd->data_out_op == 0x55) ?
				get_be16(cd->xfer_buf + 6) : cd->xfer_buf[3];
			uint32_t pos = hdr_len + bd_len;
			while (pos + 2U <= nbytes) {
				uint8_t pcode = cd->xfer_buf[pos] & 0x3fU;
				uint8_t plen = cd->xfer_buf[pos + 1U];
				if (pos + 2U + plen > nbytes)
					break;
				if (pcode == 0x0e && plen >= 10U) {
					const uint8_t *p = cd->xfer_buf + pos;
					pthread_mutex_lock(&cd->audio_lock);
					cd->audio_port0_sel = p[8] & 0x0fU;
					cd->audio_port0_vol = p[9];
					cd->audio_port1_sel = p[10] & 0x0fU;
					cd->audio_port1_vol = p[11];
					pthread_mutex_unlock(&cd->audio_lock);
					if (cd->debug)
						fprintf(stderr,
							"IDE1 ATAPI: MODE SELECT 0x0E p0=(sel=%u vol=%u) p1=(sel=%u vol=%u)\n",
							p[8] & 0x0fU, p[9], p[10] & 0x0fU, p[11]);
				}
				pos += 2U + plen;
			}
		}
		return atapi_complete_ok(cd, bus);
	}
	return atapi_complete_ok(cd, bus);
}

static int atapi_stream_next(struct z86_atapi *cd,
			     const struct z86_mgmt_bus *bus)
{
	uint32_t sec_bytes = cd->xfer_raw2352 ? 2352U : 2048U;
	uint32_t max_bytes = cd->host_byte_limit;
	if (max_bytes > ATAPI_MAX_CHUNK_BYTES)
		max_bytes = ATAPI_MAX_CHUNK_BYTES;
	uint32_t max_secs = max_bytes / sec_bytes;
	if (max_secs == 0)
		max_secs = 1;
	uint32_t n = cd->xfer_rem_sectors;
	if (n > max_secs)
		n = max_secs;
	if (n == 0)
		return atapi_complete_ok(cd, bus);

	if (read_cd_sectors(cd, cd->xfer_lba, n, cd->xfer_raw2352, cd->xfer_buf) != 0)
		return atapi_check_condition(cd, bus, 3, 0x11, 0x00);

	cd->xfer_lba += n;
	cd->xfer_rem_sectors -= n;
	cd->read_sectors += n;
	return atapi_send_data_chunk(cd, bus, cd->xfer_buf, n * sec_bytes);
}

static int handle_atapi_packet(struct z86_atapi *cd,
			       const struct z86_mgmt_bus *bus)
{
	uint16_t pkt_words[6];
	uint8_t cdb[12];
	unsigned i;

	if (recv_words_n(bus, pkt_words, 6))
		return -1;
	for (i = 0; i < 6; i++) {
		cdb[i * 2] = (uint8_t)pkt_words[i];
		cdb[i * 2 + 1] = (uint8_t)(pkt_words[i] >> 8);
	}
	uint8_t op = cdb[0];

	if (cd->debug)
		fprintf(stderr, "IDE1 ATAPI pkt op=%02x [%02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x]\n",
			op, cdb[1], cdb[2], cdb[3], cdb[4], cdb[5], cdb[6],
			cdb[7], cdb[8], cdb[9], cdb[10], cdb[11]);

	/* INQUIRY and REQUEST SENSE never clear/trigger Unit Attention */
	if (op == 0x12) { /* INQUIRY */
		uint8_t inq[36];
		uint32_t alloc = cdb[4];
		memset(inq, 0, sizeof(inq));
		inq[0] = 0x05; /* CD-ROM */
		inq[1] = 0x80; /* Removable */
		inq[2] = 0x02; /* SCSI-2 */
		inq[3] = 0x02; /* Response data format 2 */
		inq[4] = 31;   /* Additional length */
		memcpy(inq + 8,  "Z86     ", 8);
		memcpy(inq + 16, "ATAPI CD-ROM    ", 16);
		memcpy(inq + 32, "1.1 ", 4);
		if (alloc > sizeof(inq))
			alloc = sizeof(inq);
		return atapi_start_buffer_in(cd, bus, inq, alloc);
	}

	if (op == 0x03) { /* REQUEST SENSE */
		uint8_t sense[18];
		uint32_t alloc = cdb[4];
		memset(sense, 0, sizeof(sense));
		sense[0] = 0x70;
		sense[2] = cd->sense_key;
		sense[7] = 10;
		sense[12] = cd->asc;
		sense[13] = cd->ascq;
		cd->sense_key = 0;
		cd->asc = 0;
		cd->ascq = 0;
		if (alloc > sizeof(sense))
			alloc = sizeof(sense);
		return atapi_start_buffer_in(cd, bus, sense, alloc);
	}

	/* Report Unit Attention once after dynamic IMGSET media change */
	if (cd->unit_attention && op != 0x5a && op != 0x1a) {
		cd->unit_attention = false;
		return atapi_check_condition(cd, bus, 6, 0x28, 0x00);
	}

	/* Commands allowed even without media loaded */
	switch (op) {
	case 0x1b: /* START/STOP UNIT */
		if ((cdb[4] & 0x01U) == 0)
			audio_stop_internal(cd, 0x15);
		return atapi_complete_ok(cd, bus);
	case 0x1e: /* PREVENT/ALLOW MEDIUM REMOVAL */
		cd->tray_locked = (cdb[4] & 1U) != 0;
		return atapi_complete_ok(cd, bus);
	case 0x55: /* MODE SELECT (10) */
	case 0x15: /* MODE SELECT (6) */
	{
		uint32_t plen = (op == 0x55) ? get_be16(cdb + 7) : cdb[4];
		return atapi_start_data_out(cd, bus, op, plen);
	}
	case 0x5a: /* MODE SENSE (10) */
	case 0x1a: /* MODE SENSE (6) */
	{
		uint8_t page = cdb[2] & 0x3fU;
		uint32_t alloc = (op == 0x5a) ? get_be16(cdb + 7) : cdb[4];
		uint8_t buf[64];
		unsigned pos = (op == 0x5a) ? 8U : 4U;
		bool has_audio = false;

		memset(buf, 0, sizeof(buf));
		pthread_rwlock_rdlock(&cd->media_lock);
		for (i = 0; i < cd->n_tracks; i++)
			if (cd->tracks[i].mode == CD_MODE_AUDIO)
				has_audio = true;
		uint8_t mtype = !cd->media_loaded ? 0x70U : (has_audio ? 0x03U : 0x01U);
		pthread_rwlock_unlock(&cd->media_lock);

		if (op == 0x5a)
			buf[2] = mtype;
		else
			buf[1] = mtype;

		if (page == 0x2a || page == 0x3f) {
			uint8_t *p = buf + pos;
			p[0] = 0x2a;
			p[1] = 0x12; /* 18 bytes follow */
			p[2] = 0x01; /* Read CD-R */
			p[4] = 0x01; /* Audio play supported */
			p[5] = 0x03; /* CD-DA commands supported + stream accurate */
			p[6] = (uint8_t)(0x29U | (cd->tray_locked ? 0x02U : 0U));
			p[7] = 0x03; /* Separate volume & mute per channel */
			p[8] = 0x02; p[9] = 0xc2;   /* 4x max speed */
			p[10] = 0x01; p[11] = 0x00; /* 256 volume levels */
			p[12] = 0x02; p[13] = 0x00; /* 512 KiB buffer */
			p[14] = 0x02; p[15] = 0xc2; /* 4x cur speed */
			pos += 20;
		}
		if (page == 0x0e || page == 0x3f) {
			uint8_t *p = buf + pos;
			pthread_mutex_lock(&cd->audio_lock);
			uint8_t s0 = cd->audio_port0_sel, v0 = cd->audio_port0_vol;
			uint8_t s1 = cd->audio_port1_sel, v1 = cd->audio_port1_vol;
			pthread_mutex_unlock(&cd->audio_lock);
			p[0] = 0x0e;
			p[1] = 0x0e;
			p[2] = 0x04; /* Immed=1 */
			p[8] = s0; p[9] = v0;
			p[10] = s1; p[11] = v1;
			pos += 16;
		}
		if (op == 0x5a)
			put_be16(buf, (uint16_t)(pos - 2U));
		else
			buf[0] = (uint8_t)(pos - 1U);
		if (alloc > pos)
			alloc = pos;
		return atapi_start_buffer_in(cd, bus, buf, alloc);
	}
	default:
		break;
	}

	/* All remaining commands require media loaded */
	if (!cd->media_loaded)
		return atapi_check_condition(cd, bus, 2, 0x3a, 0x00);

	switch (op) {
	case 0x00: /* TEST UNIT READY */
		return atapi_complete_ok(cd, bus);

	case 0x2b: /* SEEK (10) */
	{
		uint32_t lba = get_be32(cdb + 2);
		if (lba >= cd->total_sectors)
			return atapi_check_condition(cd, bus, 5, 0x21, 0x00);
		pthread_mutex_lock(&cd->audio_lock);
		if (cd->audio_status != 0x11)
			cd->audio_cur_lba = lba;
		pthread_mutex_unlock(&cd->audio_lock);
		return atapi_complete_ok(cd, bus);
	}

	case 0x25: /* READ CAPACITY (10) */
	{
		uint8_t cap[8];
		uint32_t last_lba = cd->total_sectors ? (cd->total_sectors - 1U) : 0U;
		put_be32(cap, last_lba);
		put_be32(cap + 4, 2048U);
		return atapi_start_buffer_in(cd, bus, cap, 8);
	}

	case 0x28: /* READ (10) */
	case 0xa8: /* READ (12) */
	{
		uint32_t lba = get_be32(cdb + 2);
		uint32_t cnt = (op == 0x28) ? get_be16(cdb + 7) : get_be32(cdb + 6);
		if (cnt == 0)
			return atapi_complete_ok(cd, bus);
		if (lba >= cd->total_sectors)
			return atapi_check_condition(cd, bus, 5, 0x21, 0x00);
		cd->xfer_streaming = true;
		cd->xfer_raw2352 = false;
		cd->xfer_lba = lba;
		cd->xfer_rem_sectors = cnt;
		return atapi_stream_next(cd, bus);
	}

	case 0xbe: /* READ CD (raw 2352-byte sectors) */
	{
		uint32_t lba = get_be32(cdb + 2);
		uint32_t cnt = ((uint32_t)cdb[6] << 16) |
			       ((uint32_t)cdb[7] << 8) | cdb[8];
		if (cnt == 0)
			return atapi_complete_ok(cd, bus);
		if (lba >= cd->total_sectors)
			return atapi_check_condition(cd, bus, 5, 0x21, 0x00);
		cd->xfer_streaming = true;
		cd->xfer_raw2352 = true;
		cd->xfer_lba = lba;
		cd->xfer_rem_sectors = cnt;
		return atapi_stream_next(cd, bus);
	}

	case 0x43: /* READ TOC / PMA / ATIP */
	{
		bool msf = (cdb[1] & 0x02U) != 0;
		uint8_t fmt = cdb[2] & 0x0fU;
		if (fmt == 0 && (cdb[9] & 0xc0U))
			fmt = (uint8_t)(cdb[9] >> 6);
		uint8_t start_tr = cdb[6];
		uint32_t alloc = get_be16(cdb + 7);
		uint8_t buf[1024];
		unsigned pos = 4;

		pthread_rwlock_rdlock(&cd->media_lock);
		uint8_t first_tr = cd->n_tracks ? cd->tracks[0].track_no : 1;
		uint8_t last_tr = cd->n_tracks ? cd->tracks[cd->n_tracks - 1].track_no : 1;
		uint8_t leadout_ctrl = cd->n_tracks ? cd->tracks[cd->n_tracks - 1].ctrl_adr : 0x14;

		memset(buf, 0, sizeof(buf));
		if (fmt == 1) {
			/* Multi-session information (single session, first track = 1) */
			buf[2] = 1;
			buf[3] = 1;
			buf[4] = 0;
			buf[5] = cd->n_tracks ? cd->tracks[0].ctrl_adr : 0x14;
			buf[6] = first_tr;
			buf[7] = 0;
			if (msf)
				lba_to_msf(cd->n_tracks ? cd->tracks[0].start_lba : 0, buf + 8);
			else
				put_be32(buf + 8, cd->n_tracks ? cd->tracks[0].start_lba : 0);
			pos = 12;
		} else if (fmt == 2) {
			/* Full TOC (11-byte descriptors: A0, A1, A2, tracks 1..N) */
			uint8_t msf_lo[4];
			buf[2] = 1;
			buf[3] = 1;
			/* A0: First track number */
			buf[pos + 0] = 1;
			buf[pos + 1] = cd->n_tracks ? cd->tracks[0].ctrl_adr : 0x14;
			buf[pos + 3] = 0xa0;
			buf[pos + 8] = first_tr;
			buf[pos + 9] = 0x00;
			pos += 11;
			/* A1: Last track number */
			buf[pos + 0] = 1;
			buf[pos + 1] = leadout_ctrl;
			buf[pos + 3] = 0xa1;
			buf[pos + 8] = last_tr;
			pos += 11;
			/* A2: Lead-out MSF */
			lba_to_msf(cd->total_sectors, msf_lo);
			buf[pos + 0] = 1;
			buf[pos + 1] = leadout_ctrl;
			buf[pos + 3] = 0xa2;
			buf[pos + 8] = msf_lo[1];
			buf[pos + 9] = msf_lo[2];
			buf[pos + 10] = msf_lo[3];
			pos += 11;
			for (i = 0; i < cd->n_tracks && pos + 11 <= sizeof(buf); i++) {
				uint8_t msf_t[4];
				lba_to_msf(cd->tracks[i].start_lba, msf_t);
				buf[pos + 0] = 1;
				buf[pos + 1] = cd->tracks[i].ctrl_adr;
				buf[pos + 3] = cd->tracks[i].track_no;
				buf[pos + 8] = msf_t[1];
				buf[pos + 9] = msf_t[2];
				buf[pos + 10] = msf_t[3];
				pos += 11;
			}
		} else {
			/* Format 0: Formatted TOC */
			if (start_tr != 0 && start_tr != 0xaa && start_tr > last_tr) {
				pthread_rwlock_unlock(&cd->media_lock);
				return atapi_check_condition(cd, bus, 5, 0x24, 0x00);
			}
			buf[2] = first_tr;
			buf[3] = last_tr;
			if (start_tr != 0xaa) {
				for (i = 0; i < cd->n_tracks && pos + 8 <= sizeof(buf) - 8; i++) {
					if (cd->tracks[i].track_no < start_tr)
						continue;
					buf[pos + 0] = 0;
					buf[pos + 1] = cd->tracks[i].ctrl_adr;
					buf[pos + 2] = cd->tracks[i].track_no;
					buf[pos + 3] = 0;
					if (msf)
						lba_to_msf(cd->tracks[i].start_lba, buf + pos + 4);
					else
						put_be32(buf + pos + 4, cd->tracks[i].start_lba);
					pos += 8;
				}
			}
			/* Always append Lead-Out (0xAA) descriptor */
			buf[pos + 0] = 0;
			buf[pos + 1] = leadout_ctrl;
			buf[pos + 2] = 0xaa;
			buf[pos + 3] = 0;
			if (msf)
				lba_to_msf(cd->total_sectors, buf + pos + 4);
			else
				put_be32(buf + pos + 4, cd->total_sectors);
			pos += 8;
		}
		pthread_rwlock_unlock(&cd->media_lock);
		put_be16(buf, (uint16_t)(pos - 2U));
		if (alloc > pos)
			alloc = pos;
		return atapi_start_buffer_in(cd, bus, buf, alloc);
	}

	case 0x42: /* READ SUB-CHANNEL */
	{
		bool msf = (cdb[1] & 0x02U) != 0;
		bool subq = (cdb[2] & 0x40U) != 0;
		uint8_t fmt = cdb[3];
		uint32_t alloc = get_be16(cdb + 7);
		uint8_t buf[24];
		unsigned len = 4U;

		pthread_mutex_lock(&cd->audio_lock);
		uint8_t ast = cd->audio_status;
		uint32_t cur_lba = cd->audio_cur_lba;
		pthread_mutex_unlock(&cd->audio_lock);

		memset(buf, 0, sizeof(buf));
		buf[1] = ast;
		if (subq) {
			if (fmt == 0x02 || fmt == 0x03) {
				/* Media Catalog Number (0x02) or Track ISRC (0x03): not present */
				len = 24U;
				buf[3] = 20;
				buf[4] = fmt;
				if (fmt == 0x03)
					buf[6] = cdb[6];
			} else {
				uint8_t ctrl_adr = 0x10, tno = 1, ino = 1;
				uint32_t rel = 0;
				len = 16U;
				pthread_rwlock_rdlock(&cd->media_lock);
				find_subq_pos_locked(cd, cur_lba, &ctrl_adr, &tno, &ino, &rel);
				pthread_rwlock_unlock(&cd->media_lock);

				buf[3] = 12;
				buf[4] = 0x01; /* Current position */
				buf[5] = ctrl_adr;
				buf[6] = tno;
				buf[7] = ino;
				if (msf) {
					lba_to_msf(cur_lba, buf + 8);
					/* Relative MSF has no 150-frame pregap offset */
					buf[12] = 0;
					buf[13] = (uint8_t)(rel / (60U * 75U));
					buf[14] = (uint8_t)((rel % (60U * 75U)) / 75U);
					buf[15] = (uint8_t)(rel % 75U);
				} else {
					put_be32(buf + 8, cur_lba);
					put_be32(buf + 12, rel);
				}
			}
		}
		if (alloc > len)
			alloc = len;
		return atapi_start_buffer_in(cd, bus, buf, alloc);
	}

	case 0x45: /* PLAY AUDIO (10) */
	case 0xa5: /* PLAY AUDIO (12) */
	{
		uint32_t lba = get_be32(cdb + 2);
		uint32_t len = (op == 0x45) ? get_be16(cdb + 7) : get_be32(cdb + 6);
		if (len == 0)
			return atapi_complete_ok(cd, bus);
		if (lba >= cd->total_sectors)
			return atapi_check_condition(cd, bus, 5, 0x21, 0x00);
		uint32_t end = (len > cd->total_sectors - lba) ?
			cd->total_sectors : (lba + len);
		audio_start_internal(cd, lba, end);
		return atapi_complete_ok(cd, bus);
	}

	case 0x47: /* PLAY AUDIO MSF */
	{
		uint32_t s, e;
		if (cdb[3] == 0xffU && cdb[4] == 0xffU && cdb[5] == 0xffU) {
			pthread_mutex_lock(&cd->audio_lock);
			s = cd->audio_cur_lba;
			pthread_mutex_unlock(&cd->audio_lock);
		} else {
			if (cdb[4] >= 60U || cdb[5] >= 75U)
				return atapi_check_condition(cd, bus, 5, 0x24, 0x00);
			s = msf_to_lba_rel(cdb[3], cdb[4], cdb[5]);
		}
		if (cdb[7] >= 60U || cdb[8] >= 75U)
			return atapi_check_condition(cd, bus, 5, 0x24, 0x00);
		e = msf_to_lba_rel(cdb[6], cdb[7], cdb[8]);
		if (s >= cd->total_sectors)
			return atapi_check_condition(cd, bus, 5, 0x21, 0x00);
		if (e < s)
			return atapi_check_condition(cd, bus, 5, 0x24, 0x00);
		if (e == s)
			return atapi_complete_ok(cd, bus);
		if (e > cd->total_sectors)
			e = cd->total_sectors;
		audio_start_internal(cd, s, e);
		return atapi_complete_ok(cd, bus);
	}

	case 0x48: /* PLAY AUDIO TRACK INDEX */
	{
		uint8_t s_tr = cdb[4];
		uint8_t e_tr = cdb[7];
		uint32_t s_lba = 0, e_lba = 0;
		bool found_s = false, found_e = false;

		if (e_tr < s_tr)
			return atapi_check_condition(cd, bus, 5, 0x24, 0x00);
		pthread_rwlock_rdlock(&cd->media_lock);
		for (i = 0; i < cd->n_tracks; i++) {
			if (cd->tracks[i].track_no == s_tr) {
				s_lba = cd->tracks[i].start_lba;
				found_s = true;
			}
			if (cd->tracks[i].track_no == e_tr) {
				e_lba = cd->tracks[i].start_lba + cd->tracks[i].length;
				found_e = true;
			}
		}
		pthread_rwlock_unlock(&cd->media_lock);
		if (!found_s || !found_e || e_lba <= s_lba)
			return atapi_check_condition(cd, bus, 5, 0x24, 0x00);
		if (e_lba > cd->total_sectors)
			e_lba = cd->total_sectors;
		audio_start_internal(cd, s_lba, e_lba);
		return atapi_complete_ok(cd, bus);
	}

	case 0x4b: /* PAUSE / RESUME */
		if (cdb[8] & 1U)
			audio_resume_internal(cd);
		else
			audio_pause_internal(cd);
		return atapi_complete_ok(cd, bus);

	case 0x4e: /* STOP PLAY / SCAN */
		audio_stop_internal(cd, 0x15);
		return atapi_complete_ok(cd, bus);

	default:
		return atapi_check_condition(cd, bus, 5, 0x20, 0x00);
	}
}

static int handle_imgset_finish(struct z86_atapi *cd,
				const struct z86_mgmt_bus *bus)
{
	uint16_t words[256];
	char path[513];
	unsigned i;

	if (recv_words_n(bus, words, 256))
		return -1;
	for (i = 0; i < 256; i++) {
		path[i * 2] = (char)(words[i] & 0xffU);
		path[i * 2 + 1] = (char)(words[i] >> 8);
	}
	path[512] = '\0';

	fprintf(stderr, "IDE1 IMGSET (0xFA): guest requested '%s'\n", path);
	(void)z86_atapi_mount(cd, path, true);

	cd->phase = ATAPI_IDLE;
	return send_ide1_regs(bus, 0, 0, 0, 0x01, 0x01, 0xeb14,
			      0xa0, ATA_RDY | ATA_DSC);
}

static int handle_ide1_reset(struct z86_atapi *cd,
			     const struct z86_mgmt_bus *bus, bool send_irq)
{
	uint16_t drv_cmd = 0;
	uint8_t drive = 0;

	if (bus_read(bus, IDE1_BASE + 5, &drv_cmd))
		return -1;
	drive = (uint8_t)((drv_cmd >> 4) & 1U);
	cd->drive = drive;
	cd->phase = ATAPI_IDLE;
	cd->xfer_streaming = false;
	audio_stop_internal(cd, 0x15);
	if (cd->debug)
		fprintf(stderr, "IDE1 ATAPI reset drive=%u\n", drive);
	if (drive != 0)
		return send_ide1_regs(bus, 0, 0, 0, 0x01, 0x01, 0xffff, 0xb0, 0x00);
	return send_ide1_regs(bus, 0x01, 0, 0, 0x01, 0x01, 0xeb14,
			      0xa0, send_irq ? ATA_IRQ : 0x00);
}

static int handle_ide1_command(struct z86_atapi *cd,
			       const struct z86_mgmt_bus *bus)
{
	uint8_t cmd = 0, drive = 0, feat = 0;
	uint16_t cyl = 0;

	if (read_ide1_taskfile(bus, &cmd, &drive, &cyl, &feat))
		return -1;
	cd->drive = drive;
	cd->phase = ATAPI_IDLE;
	cd->xfer_streaming = false;

	if (cd->debug)
		fprintf(stderr, "IDE1 cmd=0x%02x drive=%u feat=0x%02x cyl=0x%04x\n",
			cmd, drive, feat, cyl);

	if (drive != 0)
		return send_ide1_regs(bus, 0x00, 0, 0, 0, 0, 0xffff, 0xb0, 0x00);

	switch (cmd) {
	case 0x08: /* ATAPI DEVICE RESET */
		audio_stop_internal(cd, 0x15);
		return send_ide1_regs(bus, 0x01, 0, 0, 0x01, 0x01, 0xeb14,
				      0xa0, 0x00);
	case 0x90: /* EXECUTE DEVICE DIAGNOSTIC */
		return send_ide1_regs(bus, 0x01, 0, 0, 0x01, 0x01, 0xeb14,
				      0xa0, ATA_IRQ);
	case 0xec: /* ATA IDENTIFY DEVICE -> abort with ATAPI 0xEB14 signature */
		return send_ide1_regs(bus, 0x04, 0, 0, 0x01, 0x01, 0xeb14,
				      0xa0, ATA_RDY | ATA_ERR | ATA_IRQ);
	case 0xa1: /* IDENTIFY PACKET DEVICE */
		if (send_words_n(bus, cd->identify, 256))
			return -1;
		return send_ide1_regs(bus, 0, 1, 0, 0x02, 0x00, 0x0200,
				      0xa0, ATA_RDY | ATA_DSC | ATA_DRQ | ATA_IRQ | ATA_END);
	case 0xa0: /* ATAPI PACKET */
		cd->host_byte_limit = (cyl == 0) ? 0xfffeU : (uint16_t)(cyl & ~1U);
		if (cd->host_byte_limit < 2U)
			cd->host_byte_limit = 2U;
		cd->phase = ATAPI_PACKET_WAIT;
		return send_ide1_regs(bus, 0, 0x80, 6,
				      ATAPI_IR_COD, 0, cyl,
				      0xa0, ATA_RDY | ATA_DSC | ATA_DRQ);
	case 0xfa: /* MiSTer ao486 IMGSET.EXE dynamic media mount (512-byte path) */
		cd->phase = ATAPI_IMGSET_WRITE;
		return send_ide1_regs(bus, 0, 1, 0, 0x01, 0x00, 0x0200,
				      0xa0, ATA_RDY | ATA_DRQ);
	case 0xef: /* SET FEATURES */
	case 0xe0: /* STANDBY IMMEDIATE */
	case 0xe1: /* IDLE IMMEDIATE */
	case 0xe5: /* CHECK POWER MODE */
	case 0xe7: /* FLUSH CACHE */
		return send_ide1_regs(bus, 0, 0, 0,
				      cmd == 0xe5 ? 0xff : 0x01, 0x01, 0xeb14,
				      0xa0, ATA_RDY | ATA_DSC | ATA_IRQ);
	default:
		return send_ide1_regs(bus, 0x04, 0, 0, 0x01, 0x01, 0xeb14,
				      0xa0, ATA_RDY | ATA_ERR | ATA_IRQ);
	}
}

/* ---------------- Public API ---------------- */

struct z86_atapi *z86_atapi_open(const char *cd_path, const char *cd_root,
				 const char *cd_server, bool debug)
{
	struct z86_atapi *cd = calloc(1, sizeof(*cd));
	pthread_condattr_t cattr;

	if (!cd)
		return NULL;
	pthread_once(&g_cr_once, init_cr_lut);

	cd->debug = debug;
	cd->sock_fd = -1;
	cd->audio_sock_fd = -1;
	cd->audio_status = 0x15;
	cd->audio_port0_sel = 0x01;
	cd->audio_port0_vol = 0xff;
	cd->audio_port1_sel = 0x02;
	cd->audio_port1_vol = 0xff;
	init_atapi_identify(cd);

	pthread_rwlock_init(&cd->media_lock, NULL);
	pthread_mutex_init(&cd->audio_lock, NULL);
	pthread_mutex_init(&cd->sink_lock, NULL);
	pthread_mutex_init(&cd->audio_sock_lock, NULL);
	atomic_init(&cd->cdda_stopping, false);
	pthread_condattr_init(&cattr);
	pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
	pthread_cond_init(&cd->audio_cond, &cattr);
	pthread_condattr_destroy(&cattr);

	if (cd_root && *cd_root)
		snprintf(cd->cd_root, sizeof(cd->cd_root), "%s", cd_root);

	if (cd_server && *cd_server) {
		const char *colon = strrchr(cd_server, ':');
		if (colon && colon != cd_server && colon[1]) {
			size_t hlen = (size_t)(colon - cd_server);
			if (hlen >= sizeof(cd->server_host))
				hlen = sizeof(cd->server_host) - 1;
			memcpy(cd->server_host, cd_server, hlen);
			cd->server_host[hlen] = '\0';
			snprintf(cd->server_port, sizeof(cd->server_port), "%s", colon + 1);
		} else {
			snprintf(cd->server_host, sizeof(cd->server_host), "%s", cd_server);
			snprintf(cd->server_port, sizeof(cd->server_port), "10810");
		}
		if (server_connect_fd(cd, &cd->sock_fd, NULL, NULL) != 0) {
			fprintf(stderr, "IDE1 ATAPI: warning: cannot connect to cd-server %s:%s yet (will retry on mount)\n",
				cd->server_host, cd->server_port);
		} else if (!cd_path || !*cd_path) {
			/* Query if cd_server already has an --initial-cd mounted */
			uint8_t toc_buf[ATAPI_MAX_TRACKS * 16U + 4U];
			uint32_t st = 1, tot = 0, cnt = 0;
			size_t plen = 0;
			if (server_rpc(cd, ZCD_OP_INFO_EX, 0, 0, NULL, 0,
				       &st, &tot, &cnt, toc_buf, sizeof(toc_buf), &plen) == 0 &&
			    st == 0 && tot > 0 &&
			    parse_server_toc_ex(cd, tot, cnt, toc_buf, plen)) {
				cd->media_loaded = true;
				snprintf(cd->mounted_path, sizeof(cd->mounted_path), "(server-premounted)");
			} else if (server_rpc(cd, ZCD_OP_INFO, 0, 0, NULL, 0,
					      &st, &tot, &cnt, toc_buf, sizeof(toc_buf), &plen) == 0 &&
				   st == 0 && tot > 0) {
				parse_server_toc(cd, tot, cnt, toc_buf, plen);
				cd->media_loaded = true;
				snprintf(cd->mounted_path, sizeof(cd->mounted_path), "(server-premounted)");
			}
		}
	}

	if (pthread_create(&cd->cdda_thread, NULL, cdda_worker_main, cd) != 0) {
		z86_atapi_close(cd);
		return NULL;
	}
	cd->cdda_thread_started = true;

	if (cd_path && *cd_path) {
		if (z86_atapi_mount(cd, cd_path, false) != 0) {
			z86_atapi_close(cd);
			errno = ENOENT;
			return NULL;
		}
	}
	return cd;
}

void z86_atapi_close(struct z86_atapi *cd)
{
	if (!cd)
		return;
	if (cd->cdda_thread_started) {
		atomic_store(&cd->cdda_stopping, true);
		pthread_mutex_lock(&cd->audio_lock);
		cd->cdda_stop = true;
		cd->audio_cmd_gen++;
		pthread_cond_broadcast(&cd->audio_cond);
		pthread_mutex_unlock(&cd->audio_lock);

		/* Wake any blocking send()/recv() on the dedicated CD-DA socket */
		pthread_mutex_lock(&cd->audio_sock_lock);
		if (cd->audio_sock_fd >= 0)
			(void)shutdown(cd->audio_sock_fd, SHUT_RDWR);
		pthread_mutex_unlock(&cd->audio_sock_lock);

		pthread_join(cd->cdda_thread, NULL);
		cd->cdda_thread_started = false;
	}
	z86_atapi_detach_audio_sink(cd);

	pthread_mutex_lock(&cd->sink_lock);
	wav_close_locked(cd);
	pthread_mutex_unlock(&cd->sink_lock);

	close_local_files(cd);
	close_fd_slot_locked(&cd->sock_fd, NULL);
	close_fd_slot_locked(&cd->audio_sock_fd, &cd->audio_sock_lock);
	pthread_cond_destroy(&cd->audio_cond);
	pthread_mutex_destroy(&cd->audio_sock_lock);
	pthread_mutex_destroy(&cd->sink_lock);
	pthread_mutex_destroy(&cd->audio_lock);
	pthread_rwlock_destroy(&cd->media_lock);
	free(cd);
}

void z86_atapi_set_audio_sink(struct z86_atapi *cd,
			      const struct z86_cdda_sink *sink)
{
	if (!cd)
		return;
	pthread_mutex_lock(&cd->sink_lock);
	if (cd->has_sink) {
		if (cd->sink.set_enable)
			cd->sink.set_enable(cd->sink.context, false);
		if (cd->sink.flush)
			cd->sink.flush(cd->sink.context);
	}
	if (sink) {
		cd->sink = *sink;
		cd->has_sink = true;
	} else {
		memset(&cd->sink, 0, sizeof(cd->sink));
		cd->has_sink = false;
		cd->hw_fifo_present = false;
	}
	pthread_mutex_unlock(&cd->sink_lock);
}

int z86_atapi_attach_mmio_sink(struct z86_atapi *cd, volatile uint32_t *regs)
{
	if (!cd || !regs) {
		errno = EINVAL;
		return -1;
	}
	uint32_t st = reg_read(regs, REG_CDDA_STATUS);
	if (!(st & CDDA_STATUS_PRESENT)) {
		pthread_mutex_lock(&cd->sink_lock);
		cd->hw_fifo_present = false;
		pthread_mutex_unlock(&cd->sink_lock);
		return 1; /* Legacy bitstream without RTL CD-DA FIFO */
	}

	pthread_mutex_lock(&cd->sink_lock);
	if (cd->has_sink) {
		if (cd->sink.set_enable)
			cd->sink.set_enable(cd->sink.context, false);
		if (cd->sink.flush)
			cd->sink.flush(cd->sink.context);
	}
	/* Reset hardware FIFO cleanly and clear underrun counter */
	reg_write(regs, REG_CDDA_CTRL, CDDA_CTRL_FLUSH | CDDA_CTRL_UNDERRUN_CLR);
	for (unsigned i = 0; i < 250U; i++) {
		st = reg_read(regs, REG_CDDA_STATUS);
		if (!(st & CDDA_STATUS_FLUSHING))
			break;
		usleep(20);
	}
	cd->mmio_ctx.regs = regs;
	cd->mmio_ctx.depth = (st >> CDDA_STATUS_FREE_SHIFT) & CDDA_STATUS_FREE_MASK;
	if (cd->mmio_ctx.depth == 0)
		cd->mmio_ctx.depth = 4096U;
	cd->mmio_ctx.enabled = false;
	cd->hw_fifo_present = true;

	cd->sink.context = &cd->mmio_ctx;
	cd->sink.set_enable = mmio_sink_set_enable;
	cd->sink.flush = mmio_sink_flush;
	cd->sink.query_fifo = mmio_sink_query_fifo;
	cd->sink.write_frames = mmio_sink_write_frames;
	cd->has_sink = true;
	pthread_mutex_unlock(&cd->sink_lock);
	return 0;
}

void z86_atapi_detach_audio_sink(struct z86_atapi *cd)
{
	if (!cd)
		return;
	audio_stop_internal(cd, 0x15);
	z86_atapi_set_audio_sink(cd, NULL);
}

int z86_atapi_set_wav_capture(struct z86_atapi *cd, const char *wav_path)
{
	if (!cd)
		return -1;
	pthread_mutex_lock(&cd->sink_lock);
	wav_close_locked(cd);
	if (wav_path && *wav_path) {
		FILE *fp = fopen(wav_path, "wb");
		if (!fp) {
			pthread_mutex_unlock(&cd->sink_lock);
			return -1;
		}
		wav_write_header(fp, 0);
		cd->wav_fp = fp;
		cd->wav_data_bytes = 0;
	}
	pthread_mutex_unlock(&cd->sink_lock);
	return 0;
}

int z86_atapi_start(struct z86_atapi *cd, const struct z86_mgmt_bus *bus)
{
	if (!cd || !bus || !bus->read || !bus->write) {
		errno = EINVAL;
		return -1;
	}
	/* Gate bit 3 + {hob_ena=0, present=1} = 0x0009 for IDE1 drive 0 */
	return bus_write(bus, IDE1_BASE + 6, 0x0009);
}

int z86_atapi_service(struct z86_atapi *cd, const struct z86_mgmt_bus *bus,
		      uint8_t request)
{
	if (!cd || !bus || !request)
		return 0;

	switch (request) {
	case 4:
		return handle_ide1_command(cd, bus);
	case 5:
		if (cd->phase == ATAPI_PACKET_WAIT)
			return handle_atapi_packet(cd, bus);
		if (cd->phase == ATAPI_DATA_OUT)
			return handle_atapi_data_out(cd, bus);
		if (cd->phase == ATAPI_IMGSET_WRITE)
			return handle_imgset_finish(cd, bus);
		if (cd->phase == ATAPI_DATA_IN) {
			if (cd->xfer_streaming)
				return atapi_stream_next(cd, bus);
			if (cd->xfer_offset < cd->xfer_total) {
				uint32_t rem = cd->xfer_total - cd->xfer_offset;
				if (rem > cd->host_byte_limit)
					rem = cd->host_byte_limit;
				uint32_t off = cd->xfer_offset;
				cd->xfer_offset += rem;
				return atapi_send_data_chunk(cd, bus,
							     cd->xfer_buf + off, rem);
			}
			return atapi_complete_ok(cd, bus);
		}
		return 0;
	case 6:
		return handle_ide1_reset(cd, bus, false);
	default:
		return 0;
	}
}

uint64_t z86_atapi_read_sectors(const struct z86_atapi *cd)
{
	return cd ? cd->read_sectors : 0;
}

uint32_t z86_atapi_total_sectors(const struct z86_atapi *cd)
{
	return cd ? cd->total_sectors : 0;
}

unsigned z86_atapi_track_count(const struct z86_atapi *cd)
{
	return cd ? cd->n_tracks : 0;
}

bool z86_atapi_media_loaded(const struct z86_atapi *cd)
{
	return cd && cd->media_loaded;
}

const char *z86_atapi_mounted_path(const struct z86_atapi *cd)
{
	return cd ? cd->mounted_path : "";
}

uint8_t z86_atapi_audio_status(const struct z86_atapi *cd)
{
	if (!cd)
		return 0x15;
	pthread_mutex_lock((pthread_mutex_t *)&cd->audio_lock);
	uint8_t st = cd->audio_status;
	pthread_mutex_unlock((pthread_mutex_t *)&cd->audio_lock);
	return st;
}

uint32_t z86_atapi_audio_cur_lba(const struct z86_atapi *cd)
{
	if (!cd)
		return 0;
	pthread_mutex_lock((pthread_mutex_t *)&cd->audio_lock);
	uint32_t lba = cd->audio_cur_lba;
	pthread_mutex_unlock((pthread_mutex_t *)&cd->audio_lock);
	return lba;
}

uint64_t z86_atapi_audio_frames_out(const struct z86_atapi *cd)
{
	if (!cd)
		return 0;
	pthread_mutex_lock((pthread_mutex_t *)&cd->audio_lock);
	uint64_t f = cd->audio_frames_out;
	pthread_mutex_unlock((pthread_mutex_t *)&cd->audio_lock);
	return f;
}

uint32_t z86_atapi_audio_underruns(const struct z86_atapi *cd)
{
	if (!cd)
		return 0;
	pthread_mutex_lock((pthread_mutex_t *)&cd->audio_lock);
	uint32_t u = cd->audio_underruns;
	pthread_mutex_unlock((pthread_mutex_t *)&cd->audio_lock);
	return u;
}

bool z86_atapi_audio_hw_present(const struct z86_atapi *cd)
{
	if (!cd)
		return false;
	pthread_mutex_lock((pthread_mutex_t *)&cd->sink_lock);
	bool present = cd->hw_fifo_present;
	pthread_mutex_unlock((pthread_mutex_t *)&cd->sink_lock);
	return present;
}
