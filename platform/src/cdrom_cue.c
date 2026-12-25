#include "cdrom_cue.h"

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

uint32_t cdrom_msf_to_frames(cdrom_msf_t msf) {
    return ((uint32_t)msf.m * 60u + (uint32_t)msf.s) * 75u + (uint32_t)msf.f;
}

cdrom_msf_t cdrom_frames_to_msf(uint32_t frames) {
    cdrom_msf_t msf;
    msf.f = (uint8_t)(frames % 75u);
    frames /= 75u;
    msf.s = (uint8_t)(frames % 60u);
    msf.m = (uint8_t)(frames / 60u);
    return msf;
}

uint32_t cdrom_disc_msf_to_lba(cdrom_msf_t msf) {
    uint32_t f = cdrom_msf_to_frames(msf);
    return (f >= CDROM_LEADIN_FRAMES) ? (f - CDROM_LEADIN_FRAMES) : 0u;
}

cdrom_msf_t cdrom_lba_to_disc_msf(uint32_t lba) {
    return cdrom_frames_to_msf(lba + CDROM_LEADIN_FRAMES);
}

static bool parse_msf(const char *s, cdrom_msf_t *out) {
    unsigned m = 0, sec = 0, f = 0;
    if (sscanf(s, "%u:%u:%u", &m, &sec, &f) != 3) return false;
    if (sec >= 60u || f >= 75u || m > 99u) return false;
    out->m = (uint8_t)m;
    out->s = (uint8_t)sec;
    out->f = (uint8_t)f;
    return true;
}

static char *skip_ws(char *p) {
    while (*p && isspace((unsigned char)*p)) p++;
    return p;
}

static void dir_of_path(const char *path, char *dir, size_t dir_sz) {
    const char *slash = strrchr(path, '/');
    if (!slash) {
        snprintf(dir, dir_sz, ".");
        return;
    }
    size_t len = (size_t)(slash - path);
    if (len == 0) { snprintf(dir, dir_sz, "/"); return; }
    if (len >= dir_sz) len = dir_sz - 1;
    memcpy(dir, path, len);
    dir[len] = '\0';
}

static uint64_t get_file_size(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return (uint64_t)st.st_size;
}

typedef struct {
    bool     has_idx00;
    bool     has_idx01;
    uint32_t idx00_frames;
    uint32_t idx01_frames;
    uint32_t pregap_frames;
} track_parse_meta_t;

int cdrom_cue_open(cdrom_cue_t *cd, const char *cue_path) {
    if (!cd || !cue_path) return -EINVAL;
    memset(cd, 0, sizeof(*cd));

    FILE *fp = fopen(cue_path, "r");
    if (!fp) return -ENOENT;

    char base_dir[256];
    dir_of_path(cue_path, base_dir, sizeof(base_dir));

    char cur_bin[512] = "";
    track_parse_meta_t meta[CDROM_MAX_TRACKS];
    memset(meta, 0, sizeof(meta));

    char line[1024];
    int cur_idx = -1;

    while (fgets(line, sizeof(line), fp)) {
        char *p = skip_ws(line);
        if (*p == '\0' || *p == ';' || *p == '#') continue;

        if (strncasecmp(p, "FILE ", 5) == 0) {
            p = skip_ws(p + 5);
            char fname[384] = "";
            if (*p == '"') {
                p++;
                char *end = strchr(p, '"');
                if (!end) continue;
                size_t n = (size_t)(end - p);
                if (n >= sizeof(fname)) n = sizeof(fname) - 1;
                memcpy(fname, p, n);
                fname[n] = '\0';
            } else {
                sscanf(p, "%383s", fname);
            }
            if (fname[0] == '/') {
                snprintf(cur_bin, sizeof(cur_bin), "%s", fname);
            } else {
                snprintf(cur_bin, sizeof(cur_bin), "%s/%s", base_dir, fname);
            }
        } else if (strncasecmp(p, "TRACK ", 6) == 0) {
            if (cd->num_tracks >= CDROM_MAX_TRACKS) break;
            unsigned tnum = 0;
            char ttype[64] = "";
            if (sscanf(p + 6, "%u %63s", &tnum, ttype) != 2) continue;
            cur_idx = (int)cd->num_tracks++;
            cdrom_track_t *t = &cd->tracks[cur_idx];
            memset(t, 0, sizeof(*t));
            t->number = (uint8_t)tnum;
            snprintf(t->bin_path, sizeof(t->bin_path), "%s", cur_bin);
            if (strcasecmp(ttype, "MODE1/2048") == 0) {
                t->type = CD_TRACK_MODE1_2048; t->sector_size = 2048u;
            } else if (strcasecmp(ttype, "MODE1/2352") == 0) {
                t->type = CD_TRACK_MODE1_2352; t->sector_size = 2352u;
            } else if (strcasecmp(ttype, "MODE2/2352") == 0) {
                t->type = CD_TRACK_MODE2_2352; t->sector_size = 2352u;
            } else {
                t->type = CD_TRACK_AUDIO;      t->sector_size = 2352u;
            }
        } else if (strncasecmp(p, "PREGAP ", 7) == 0 && cur_idx >= 0) {
            cdrom_msf_t msf;
            if (parse_msf(skip_ws(p + 7), &msf)) {
                meta[cur_idx].pregap_frames = cdrom_msf_to_frames(msf);
            }
        } else if (strncasecmp(p, "INDEX ", 6) == 0 && cur_idx >= 0) {
            unsigned inum = 0;
            char msf_str[32] = "";
            cdrom_msf_t msf;
            if (sscanf(p + 6, "%u %31s", &inum, msf_str) == 2 && parse_msf(msf_str, &msf)) {
                uint32_t f = cdrom_msf_to_frames(msf);
                if (inum == 0) {
                    meta[cur_idx].has_idx00    = true;
                    meta[cur_idx].idx00_frames = f;
                } else if (inum == 1) {
                    meta[cur_idx].has_idx01    = true;
                    meta[cur_idx].idx01_frames = f;
                }
            }
        }
    }
    fclose(fp);

    if (cd->num_tracks == 0) return -EINVAL;

    /* Compute LBAs, file byte offsets, track lengths, and Lead-Out */
    uint32_t running_lba = 0;
    for (unsigned i = 0; i < cd->num_tracks; i++) {
        cdrom_track_t *t = &cd->tracks[i];
        bool same_file_as_prev = (i > 0 && strcmp(t->bin_path, cd->tracks[i - 1].bin_path) == 0);
        bool same_file_as_next = (i + 1 < cd->num_tracks &&
                                  strcmp(t->bin_path, cd->tracks[i + 1].bin_path) == 0);

        if (!same_file_as_prev) {
            /* New BIN file: pregap_synth advances disc LBA before INDEX 01 */
            t->pregap_synth = meta[i].pregap_frames;
            t->pregap_lba   = running_lba;
            t->start_lba    = running_lba + t->pregap_synth + meta[i].idx01_frames;
            t->file_offset  = (uint64_t)meta[i].idx01_frames * t->sector_size;
        } else {
            /* Same BIN file as previous track: file frame offsets are relative to file start */
            uint32_t prev_base_lba = cd->tracks[i - 1].start_lba - meta[i - 1].idx01_frames;
            t->pregap_synth = meta[i].pregap_frames;
            t->start_lba    = prev_base_lba + meta[i].idx01_frames + t->pregap_synth;
            t->pregap_lba   = meta[i].has_idx00 ? (prev_base_lba + meta[i].idx00_frames)
                                                : (t->start_lba - t->pregap_synth);
            t->file_offset  = (uint64_t)meta[i].idx01_frames * t->sector_size;
        }

        uint32_t end_lba = 0;
        if (same_file_as_next) {
            uint32_t next_start_frames = meta[i + 1].has_idx00 ? meta[i + 1].idx00_frames
                                                               : meta[i + 1].idx01_frames;
            uint32_t base_lba = t->start_lba - meta[i].idx01_frames;
            end_lba = base_lba + next_start_frames;
        } else {
            uint64_t fsz = get_file_size(t->bin_path);
            uint32_t total_file_sectors = (uint32_t)(fsz / t->sector_size);
            uint32_t rem_sectors = (total_file_sectors > meta[i].idx01_frames)
                                   ? (total_file_sectors - meta[i].idx01_frames) : 0u;
            end_lba = t->start_lba + rem_sectors;
        }

        t->length_lba = (end_lba > t->start_lba) ? (end_lba - t->start_lba) : 0u;
        running_lba   = end_lba;
    }

    cd->leadout_lba = running_lba;
    return 0;
}

void cdrom_cue_close(cdrom_cue_t *cd) {
    if (!cd) return;
    if (cd->cached_fp) {
        fclose(cd->cached_fp);
        cd->cached_fp = NULL;
    }
    cd->cached_path[0] = '\0';
}

const cdrom_track_t *cdrom_find_track_for_lba(const cdrom_cue_t *cd, uint32_t lba) {
    if (!cd || cd->num_tracks == 0 || lba >= cd->leadout_lba) return NULL;
    for (unsigned i = 0; i < cd->num_tracks; i++) {
        const cdrom_track_t *t = &cd->tracks[i];
        uint32_t end = t->start_lba + t->length_lba;
        if (lba >= t->pregap_lba && lba < end) return t;
    }
    return NULL;
}

static FILE *get_bin_fp(cdrom_cue_t *cd, const char *path) {
    if (cd->cached_fp && strcmp(cd->cached_path, path) == 0) return cd->cached_fp;
    if (cd->cached_fp) {
        fclose(cd->cached_fp);
        cd->cached_fp = NULL;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    cd->cached_fp = fp;
    snprintf(cd->cached_path, sizeof(cd->cached_path), "%s", path);
    return fp;
}

int cdrom_read_data_sector(cdrom_cue_t *cd, uint32_t lba, uint8_t out_2048[CDROM_COOKED_SECTOR]) {
    if (!cd || !out_2048) return -EINVAL;
    const cdrom_track_t *t = cdrom_find_track_for_lba(cd, lba);
    if (!t || t->type == CD_TRACK_AUDIO) return -EINVAL;
    if (lba < t->start_lba) {
        memset(out_2048, 0, CDROM_COOKED_SECTOR);
        return 0;
    }

    FILE *fp = get_bin_fp(cd, t->bin_path);
    if (!fp) return -ENOENT;

    uint64_t off = t->file_offset + (uint64_t)(lba - t->start_lba) * t->sector_size;
    if (t->type == CD_TRACK_MODE1_2048) {
        if (fseeko(fp, (off_t)off, SEEK_SET) != 0) return -EIO;
        if (fread(out_2048, 1, CDROM_COOKED_SECTOR, fp) != CDROM_COOKED_SECTOR) return -EIO;
        return 0;
    }

    uint8_t raw[CDROM_RAW_SECTOR];
    if (fseeko(fp, (off_t)off, SEEK_SET) != 0) return -EIO;
    if (fread(raw, 1, CDROM_RAW_SECTOR, fp) != CDROM_RAW_SECTOR) return -EIO;

    /* Mode1/2352: 12B sync + 4B header = 16B; Mode2/2352 XA Form1: +8B subheader = 24B */
    size_t hdr = (t->type == CD_TRACK_MODE2_2352) ? 24u : 16u;
    memcpy(out_2048, raw + hdr, CDROM_COOKED_SECTOR);
    return 0;
}

int cdrom_read_cdda_frame(cdrom_cue_t *cd, uint32_t lba, uint8_t out_2352[CDROM_RAW_SECTOR]) {
    if (!cd || !out_2352) return -EINVAL;
    const cdrom_track_t *t = cdrom_find_track_for_lba(cd, lba);
    if (!t || t->type != CD_TRACK_AUDIO) return -EINVAL;
    if (lba < t->start_lba) {
        memset(out_2352, 0, CDROM_RAW_SECTOR);
        return 0;
    }

    FILE *fp = get_bin_fp(cd, t->bin_path);
    if (!fp) return -ENOENT;

    uint64_t off = t->file_offset + (uint64_t)(lba - t->start_lba) * CDROM_RAW_SECTOR;
    if (fseeko(fp, (off_t)off, SEEK_SET) != 0) return -EIO;
    if (fread(out_2352, 1, CDROM_RAW_SECTOR, fp) != CDROM_RAW_SECTOR) return -EIO;
    return 0;
}
