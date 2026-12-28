// SPDX-License-Identifier: MIT
#ifndef Z86_ATAPI_H
#define Z86_ATAPI_H

#include "z86-ide.h"

#include <stdbool.h>
#include <stdint.h>

struct z86_atapi;

/*
 * Pluggable 48 kHz stereo 16-bit LE PCM output sink for CD-DA Redbook audio.
 * Each 32-bit frame is packed as { right_s16[31:16], left_s16[15:0] }.
 */
struct z86_cdda_sink {
	void *context;
	void (*set_enable)(void *context, bool enable);
	void (*flush)(void *context);
	/* Returns true if hardware-paced FIFO (filling free/level/underruns), false if unbounded. */
	bool (*query_fifo)(void *context, uint32_t *free_frames,
			   uint32_t *level_frames, uint32_t *underruns);
	uint32_t (*write_frames)(void *context, const uint32_t *frames,
				 uint32_t nframes);
};

/*
 * Open an IDE1 (0x170 / IRQ15) ATAPI CD-ROM controller backend.
 *   cd_path:   optional initial CD image (.cue/.iso/.bin/.img, or remote path when cd_server is set)
 *   cd_root:   optional local root directory for IMGSET.EXE (ATA cmd 0xFA) dynamic mounts
 *   cd_server: optional TCP "host:port" running cd_server.py (handles both reads and dynamic 0xFA mounts)
 *   debug:     enable verbose ATAPI/IDE1 logging to stderr
 * Passing all three NULL still enables an empty ATAPI drive (tray closed, no disc).
 */
struct z86_atapi *z86_atapi_open(const char *cd_path, const char *cd_root,
				 const char *cd_server, bool debug);
void z86_atapi_close(struct z86_atapi *cd);

/* Configure IDE1 present bit (0xF106 = 0x0009) so 0x170..0x177 responds. */
int z86_atapi_start(struct z86_atapi *cd, const struct z86_mgmt_bus *bus);

/* Service IDE1 hardware management requests (4=cmd, 5=xfer_done, 6=reset). */
int z86_atapi_service(struct z86_atapi *cd, const struct z86_mgmt_bus *bus,
		      uint8_t request);

/* Dynamic mount (also invoked by guest IMGSET.EXE via ATA cmd 0xFA). */
int z86_atapi_mount(struct z86_atapi *cd, const char *path, bool signal_change);

/* Attach a custom 48 kHz CD-DA PCM sink (or NULL to detach). */
void z86_atapi_set_audio_sink(struct z86_atapi *cd,
			      const struct z86_cdda_sink *sink);

/*
 * Probe and attach the PL MMIO CD-DA PCM FIFO (REG_CDDA_DATA/STATUS/CTRL).
 * Returns:
 *   0  if ABI >= 1.12 PL CD-DA FIFO is present and attached,
 *   1  if running on legacy ABI <= 1.11 bitstream (no PL FIFO; graceful fallback),
 *  -1  on invalid arguments.
 */
int z86_atapi_attach_mmio_sink(struct z86_atapi *cd, volatile uint32_t *regs);

/* Detach PL MMIO sink and mute/flush hardware FIFO before unmapping regs. */
void z86_atapi_detach_audio_sink(struct z86_atapi *cd);

/* Optional 48 kHz 16-bit stereo RIFF WAV capture (tees alongside any attached sink). */
int z86_atapi_set_wav_capture(struct z86_atapi *cd, const char *wav_path);

uint64_t z86_atapi_read_sectors(const struct z86_atapi *cd);
uint32_t z86_atapi_total_sectors(const struct z86_atapi *cd);
unsigned z86_atapi_track_count(const struct z86_atapi *cd);
bool z86_atapi_media_loaded(const struct z86_atapi *cd);
const char *z86_atapi_mounted_path(const struct z86_atapi *cd);

/* CD-DA Redbook telemetry & state getters */
uint8_t z86_atapi_audio_status(const struct z86_atapi *cd);
uint32_t z86_atapi_audio_cur_lba(const struct z86_atapi *cd);
uint64_t z86_atapi_audio_frames_out(const struct z86_atapi *cd);
uint32_t z86_atapi_audio_underruns(const struct z86_atapi *cd);
bool z86_atapi_audio_hw_present(const struct z86_atapi *cd);

#endif
