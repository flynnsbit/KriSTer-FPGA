#ifndef KV260_CDROM_CUE_H
#define KV260_CDROM_CUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define CDROM_MAX_TRACKS      99u
#define CDROM_COOKED_SECTOR   2048u
#define CDROM_RAW_SECTOR      2352u
#define CDROM_LEADIN_FRAMES   150u /* 00:02:00 standard Red/Yellow Book offset */

typedef enum {
    CD_TRACK_AUDIO = 0,
    CD_TRACK_MODE1_2048,
    CD_TRACK_MODE1_2352,
    CD_TRACK_MODE2_2352
} cdrom_track_type_t;

typedef struct {
    uint8_t m;
    uint8_t s;
    uint8_t f;
} cdrom_msf_t;

typedef struct {
    uint8_t            number;      /* 1..99 */
    cdrom_track_type_t type;
    uint16_t           sector_size; /* 2048 or 2352 */
    uint32_t           start_lba;   /* disc LBA of INDEX 01 */
    uint32_t           pregap_lba;  /* disc LBA of INDEX 00 (or start_lba if none) */
    uint32_t           length_lba;  /* number of sectors in track (incl. pregap if in file) */
    uint64_t           file_offset; /* byte offset in bin file for INDEX 01 */
    uint32_t           pregap_synth;/* synthetic silence/zero frames before file data */
    char               bin_path[512];
} cdrom_track_t;

typedef struct {
    cdrom_track_t tracks[CDROM_MAX_TRACKS];
    unsigned      num_tracks;
    uint32_t      leadout_lba;
    FILE         *cached_fp;
    char          cached_path[512];
} cdrom_cue_t;

/* MSF <-> LBA conversion (disc MSF includes 150-frame 00:02:00 lead-in) */
uint32_t    cdrom_msf_to_frames(cdrom_msf_t msf);
cdrom_msf_t cdrom_frames_to_msf(uint32_t frames);
uint32_t    cdrom_disc_msf_to_lba(cdrom_msf_t msf);
cdrom_msf_t cdrom_lba_to_disc_msf(uint32_t lba);

int  cdrom_cue_open(cdrom_cue_t *cd, const char *cue_path);
void cdrom_cue_close(cdrom_cue_t *cd);

const cdrom_track_t *cdrom_find_track_for_lba(const cdrom_cue_t *cd, uint32_t lba);
int  cdrom_read_data_sector(cdrom_cue_t *cd, uint32_t lba, uint8_t out_2048[CDROM_COOKED_SECTOR]);
int  cdrom_read_cdda_frame(cdrom_cue_t *cd, uint32_t lba, uint8_t out_2352[CDROM_RAW_SECTOR]);

#endif /* KV260_CDROM_CUE_H */
