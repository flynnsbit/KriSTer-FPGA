/*
 * pcecd_host.c - MiSTer-compatible TurboGrafx-CD / PC Engine CD-ROM2 / Turbo Duo
 * SCSI & CDDA host service over KV260 EXT_BUS (0x094/0x098) + ioctl WIDE=1.
 */
#include "pcecd_host.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define PCECD_STATUS_GOOD       0x00u
#define PCECD_STATUS_CHECK_COND 0x01u

#define SENSEKEY_NO_SENSE        0x0u
#define SENSEKEY_NOT_READY       0x2u
#define SENSEKEY_ILLEGAL_REQUEST 0x5u

#define NSE_NO_DISC              0x0Bu
#define NSE_INVALID_COMMAND      0x20u

#define PCECD_CDDAMODE_SILENT    0x00u
#define PCECD_CDDAMODE_LOOP      0x01u
#define PCECD_CDDAMODE_INTERRUPT 0x02u
#define PCECD_CDDAMODE_NORMAL    0x03u

#define MAKE_STATUS(s, m) ((uint16_t)((((uint16_t)(m) & 0xFFu) << 8) | ((uint16_t)(s) & 0xFFu)))

static inline uint8_t to_bcd8(int v) {
    if (v < 0) v = 0;
    if (v > 99) v %= 100;
    return (uint8_t)(((v / 10) << 4) | (v % 10));
}

static inline int from_bcd8(uint8_t v) {
    return (int)(((v >> 4) & 0x0Fu) * 10u + (v & 0x0Fu));
}

static uint8_t bitrev8(uint8_t c) {
    return (uint8_t)(((c & 0x01u) << 7) | ((c & 0x02u) << 5) |
                     ((c & 0x04u) << 3) | ((c & 0x08u) << 1) |
                     ((c & 0x10u) >> 1) | ((c & 0x20u) >> 3) |
                     ((c & 0x40u) >> 5) | ((c & 0x80u) >> 7));
}

static const uint8_t US_BIOS_SIG[26] = {
    0x72, 0xA2, 0xC2, 0x04, 0x12, 0xF6, 0xB6, 0xA6,
    0x04, 0xA2, 0x36, 0xA6, 0xC6, 0x2E, 0x4E, 0xF6,
    0x76, 0x96, 0xC6, 0xCE, 0x34, 0x32, 0x2E, 0x26,
    0x74, 0x00
};

static bool has_ext_ci(const char *path, const char *ext) {
    if (!path || !ext) return false;
    size_t lp = strlen(path), le = strlen(ext);
    return (lp >= le) && (strcasecmp(path + lp - le, ext) == 0);
}

unsigned pcecd_num_tracks(const pcecd_host_t *cd) {
    if (!cd || !cd->loaded) return 0u;
    if (cd->media_type == PCECD_MEDIA_CUE) return cd->cue.num_tracks;
    if (cd->media_type == PCECD_MEDIA_CHD) return cd->chd.num_tracks;
    return 0u;
}

uint32_t pcecd_leadout_lba(const pcecd_host_t *cd) {
    if (!cd || !cd->loaded) return 0u;
    if (cd->media_type == PCECD_MEDIA_CUE) return cd->cue.leadout_lba;
    if (cd->media_type == PCECD_MEDIA_CHD) return cd->chd.leadout_lba;
    return 0u;
}

static void track_info(const pcecd_host_t *cd, unsigned idx,
                       uint32_t *start_lba, uint32_t *end_lba, bool *is_data) {
    unsigned n = pcecd_num_tracks(cd);
    if (idx >= n) {
        uint32_t lo = pcecd_leadout_lba(cd);
        if (start_lba) *start_lba = lo;
        if (end_lba)   *end_lba   = lo;
        if (is_data)   *is_data   = false;
        return;
    }
    if (cd->media_type == PCECD_MEDIA_CUE) {
        const cdrom_track_t *t = &cd->cue.tracks[idx];
        uint32_t end = (idx + 1u < n) ? cd->cue.tracks[idx + 1u].start_lba : cd->cue.leadout_lba;
        if (start_lba) *start_lba = t->start_lba;
        if (end_lba)   *end_lba   = end;
        if (is_data)   *is_data   = (t->type != CD_TRACK_AUDIO);
    } else {
        const chd_track_t *t = &cd->chd.tracks[idx];
        uint32_t end = (idx + 1u < n) ? cd->chd.tracks[idx + 1u].start_lba : cd->chd.leadout_lba;
        if (start_lba) *start_lba = t->start_lba;
        if (end_lba)   *end_lba   = end;
        if (is_data)   *is_data   = (t->type != CD_TRACK_AUDIO);
    }
}

static int find_track_idx_by_lba(const pcecd_host_t *cd, int lba) {
    unsigned n = pcecd_num_tracks(cd);
    if (n == 0u) return 0;
    if (lba < 0) return 0;
    for (unsigned i = 0; i < n; i++) {
        uint32_t end_lba = 0;
        track_info(cd, i, NULL, &end_lba, NULL);
        if ((uint32_t)lba < end_lba) return (int)i;
    }
    return (int)n;
}

static void lba_to_msf(int lba, uint8_t *m, uint8_t *s, uint8_t *f) {
    if (lba < 0) lba = 0;
    *m = (uint8_t)((lba / 75) / 60);
    *s = (uint8_t)((lba / 75) % 60);
    *f = (uint8_t)(lba % 75);
}

static int msf_to_lba(int m, int s, int f) {
    return f + s * 75 + m * 60 * 75 - 150;
}

static void pcecd_send_status(pcecd_host_t *cd, uint16_t status) {
    if (!cd || !cd->host) return;
    hps_io_ext_begin(cd->host, false);
    (void)hps_io_ext_xfer(cd->host, PCECD_EXT_CD_SET, NULL);
    (void)hps_io_ext_xfer(cd->host, status, NULL);
    (void)hps_io_ext_xfer(cd->host, cd->region ? 2u : 0u, NULL);
    hps_io_ext_end(cd->host);
}

static void pcecd_send_data_req(pcecd_host_t *cd) {
    if (!cd || !cd->host) return;
    hps_io_ext_begin(cd->host, false);
    (void)hps_io_ext_xfer(cd->host, PCECD_EXT_CD_SET, NULL);
    (void)hps_io_ext_xfer(cd->host, 0u, NULL);
    (void)hps_io_ext_xfer(cd->host, (uint16_t)((cd->region ? 2u : 0u) | 1u), NULL);
    hps_io_ext_end(cd->host);
}

static void pcecd_send_ioctl(pcecd_host_t *cd, uint8_t index, const uint8_t *buf, size_t len) {
    if (!cd || !cd->host) return;
    (void)hps_io_ioctl_stream_buf_ex(cd->host, index, buf, len, true);
}

static void pcecd_read_data_sector(pcecd_host_t *cd, int lba, uint8_t out_2048[2048]) {
    memset(out_2048, 0, 2048);
    if (!cd->loaded || lba < 0) return;
    if (cd->media_type == PCECD_MEDIA_CUE) {
        (void)cdrom_read_data_sector(&cd->cue, (uint32_t)lba, out_2048);
    } else if (cd->media_type == PCECD_MEDIA_CHD) {
        (void)cdrom_chd_read_data_sector(&cd->chd, (uint32_t)lba, out_2048);
    }
}

static void pcecd_read_cdda_frame(pcecd_host_t *cd, int lba, uint8_t out_2352[2352]) {
    memset(out_2352, 0, 2352);
    if (!cd->loaded || lba < 0) return;
    if (cd->media_type == PCECD_MEDIA_CUE) {
        (void)cdrom_read_cdda_frame(&cd->cue, (uint32_t)lba, out_2352);
    } else if (cd->media_type == PCECD_MEDIA_CHD) {
        if (cdrom_chd_read_cdda_frame(&cd->chd, (uint32_t)lba, out_2352) == 0) {
            /* MAME CHD stores CDDA big-endian; swap to little-endian S16_LE for PCE CD */
            for (size_t i = 0; i < 2352; i += 2) {
                uint8_t tmp = out_2352[i];
                out_2352[i] = out_2352[i + 1];
                out_2352[i + 1] = tmp;
            }
        }
    }
}

static void pcecd_synth_subcode(pcecd_host_t *cd, int lba, uint8_t out_98[98]) {
    out_98[0] = 0x00u; /* sync word while playing */
    out_98[1] = 0x80u;

    if (lba != cd->last_subc_lba && cd->latency == 0u) {
        memset(cd->last_subc, 0, sizeof(cd->last_subc));
        cd->last_subc[12] = 0x01u; /* ADR=1 (timing), CTRL=0 (audio) */
        cd->last_subc[13] = to_bcd8(cd->track_idx + 1);
        cd->last_subc[14] = 0x01u; /* Index 01 */

        uint32_t t_start = 0;
        track_info(cd, (unsigned)cd->track_idx, &t_start, NULL, NULL);
        uint8_t m = 0, s = 0, f = 0;
        lba_to_msf(lba - (int)t_start, &m, &s, &f);
        cd->last_subc[15] = to_bcd8(m);
        cd->last_subc[16] = to_bcd8(s);
        cd->last_subc[17] = to_bcd8(f);

        lba_to_msf(lba + 150, &m, &s, &f);
        cd->last_subc[19] = to_bcd8(m);
        cd->last_subc[20] = to_bcd8(s);
        cd->last_subc[21] = to_bcd8(f);

        uint8_t msb = 0, lsb = 0;
        for (int i = 12; i < 22; i++) {
            uint8_t x = (uint8_t)(cd->last_subc[i] ^ msb);
            x ^= (uint8_t)(x >> 4);
            msb = (uint8_t)(lsb ^ (x >> 3) ^ (x << 4));
            lsb = (uint8_t)(x ^ (x << 5));
        }
        cd->last_subc[22] = (uint8_t)(msb ^ 0xFFu);
        cd->last_subc[23] = (uint8_t)(lsb ^ 0xFFu);
        cd->last_subc_lba = lba;
    }

    for (int i = 0; i < 96; i++) {
        uint8_t code = 0;
        for (int j = 0; j < 8; j++) {
            uint8_t bits = (uint8_t)(cd->last_subc[(j * 12) + (i >> 3)] >> (7 - (i & 7)));
            code |= (uint8_t)((bits & 1u) << (7 - j));
        }
        out_98[i + 2] = code;
    }
}

static void pcecd_set_error(pcecd_host_t *cd, uint8_t key, uint8_t asc, uint8_t ascq, uint8_t fru) {
    cd->sense.key  = key;
    cd->sense.asc  = asc;
    cd->sense.ascq = ascq;
    cd->sense.fru  = fru;
}

static void pcecd_exec_command(pcecd_host_t *cd) {
    uint8_t buf[32];
    memset(buf, 0, sizeof(buf));
    cd->int_pend = false;
    cd->cmd_count++;

    unsigned ntracks = pcecd_num_tracks(cd);
    uint32_t leadout = pcecd_leadout_lba(cd);
    uint8_t  op      = cd->comm[0];

    switch (op) {
        case PCECD_CMD_TESTUNIT:
            if (cd->state == PCECD_STATE_NODISC || !cd->loaded) {
                pcecd_set_error(cd, SENSEKEY_NOT_READY, NSE_NO_DISC, 0, 0);
                pcecd_send_status(cd, MAKE_STATUS(PCECD_STATUS_CHECK_COND, 0));
            } else {
                pcecd_send_status(cd, MAKE_STATUS(PCECD_STATUS_GOOD, 0));
            }
            break;

        case PCECD_CMD_REQUESTSENSE:
            buf[0]  = 18u;
            buf[1]  = 0x80u;
            buf[2]  = 0x70u;
            buf[4]  = cd->sense.key;
            buf[9]  = 0x0Au;
            buf[14] = cd->sense.asc;
            buf[15] = cd->sense.ascq;
            buf[16] = cd->sense.fru;
            memset(&cd->sense, 0, sizeof(cd->sense));
            pcecd_send_ioctl(cd, PCECD_IOCTL_DATA_INDEX, buf, 18u + 2u);
            pcecd_send_status(cd, MAKE_STATUS(PCECD_STATUS_GOOD, 0));
            break;

        case PCECD_CMD_GETDIRINFO: {
            if (!cd->loaded || ntracks == 0u) {
                pcecd_set_error(cd, SENSEKEY_NOT_READY, NSE_NO_DISC, 0, 0);
                pcecd_send_status(cd, MAKE_STATUS(PCECD_STATUS_CHECK_COND, 0));
                break;
            }
            uint8_t m = 0, s = 0, f = 0;
            buf[0] = 4u;
            buf[1] = 0x80u;
            switch (cd->comm[1]) {
                case 0:
                default:
                    buf[2] = 0x01u;
                    buf[3] = to_bcd8((int)ntracks);
                    buf[4] = 0x00u;
                    buf[5] = 0x00u;
                    break;
                case 1:
                    lba_to_msf((int)leadout + 150, &m, &s, &f);
                    buf[2] = to_bcd8(m);
                    buf[3] = to_bcd8(s);
                    buf[4] = to_bcd8(f);
                    buf[5] = 0x00u;
                    break;
                case 2: {
                    int trk = from_bcd8(cd->comm[2]);
                    if (trk < 1) trk = 1;
                    if ((unsigned)trk > ntracks) trk = (int)ntracks;
                    uint32_t t_start = 0;
                    bool t_data = false;
                    track_info(cd, (unsigned)(trk - 1), &t_start, NULL, &t_data);
                    lba_to_msf((int)t_start + 150, &m, &s, &f);
                    buf[2] = to_bcd8(m);
                    buf[3] = to_bcd8(s);
                    buf[4] = to_bcd8(f);
                    buf[5] = t_data ? 0x04u : 0x00u;
                    break;
                }
            }
            pcecd_send_ioctl(cd, PCECD_IOCTL_DATA_INDEX, buf, 4u + 2u);
            pcecd_send_status(cd, MAKE_STATUS(PCECD_STATUS_GOOD, 0));
            break;
        }

        case PCECD_CMD_READ6: {
            if (!cd->loaded) {
                pcecd_set_error(cd, SENSEKEY_NOT_READY, NSE_NO_DISC, 0, 0);
                pcecd_send_status(cd, MAKE_STATUS(PCECD_STATUS_CHECK_COND, 0));
                break;
            }
            int new_lba = (int)((((uint32_t)cd->comm[1] << 16) |
                                 ((uint32_t)cd->comm[2] << 8)  |
                                  (uint32_t)cd->comm[3]) & 0x1FFFFFu);
            int cnt = cd->comm[4] ? (int)cd->comm[4] : 256;
            cd->track_idx = find_track_idx_by_lba(cd, new_lba);
            /* Fast seek when status[1]=1 (comm[13]&0x80) or sequential streaming */
            if ((cd->comm[13] & 0x80u) || (cd->lba == new_lba && cnt == 120)) {
                cd->latency = 0u;
            } else {
                int diff = new_lba - cd->lba;
                if (diff < 0) diff = -diff;
                cd->latency = (diff < 150) ? 1u : 6u;
            }
            cd->audiodelay    = 0u;
            cd->lba           = new_lba;
            cd->cnt           = cnt;
            cd->can_read_next = true;
            cd->state         = PCECD_STATE_READ;
            if (cd->verbose) {
                printf("pcecd: READ6 lba=%d cnt=%d trk=%d\n", cd->lba, cd->cnt, cd->track_idx + 1);
            }
            break;
        }

        case PCECD_CMD_MODESELECT6:
            if (cd->comm[4] != 0u) {
                cd->data_req = true;
            } else {
                pcecd_send_status(cd, MAKE_STATUS(PCECD_STATUS_GOOD, 0));
            }
            break;

        case PCECD_CMD_SAPSP: {
            if (!cd->loaded) {
                pcecd_set_error(cd, SENSEKEY_NOT_READY, NSE_NO_DISC, 0, 0);
                pcecd_send_status(cd, MAKE_STATUS(PCECD_STATUS_CHECK_COND, 0));
                break;
            }
            int new_lba = 0;
            switch (cd->comm[9] & 0xC0u) {
                case 0x00u:
                default:
                    new_lba = (int)(((uint32_t)cd->comm[3] << 16) |
                                    ((uint32_t)cd->comm[4] << 8)  |
                                     (uint32_t)cd->comm[5]);
                    break;
                case 0x40u:
                    new_lba = msf_to_lba(from_bcd8(cd->comm[2]), from_bcd8(cd->comm[3]), from_bcd8(cd->comm[4]));
                    break;
                case 0x80u: {
                    int trk = from_bcd8(cd->comm[2]);
                    if (trk < 1) trk = 1;
                    if ((unsigned)trk > ntracks) trk = (int)ntracks;
                    uint32_t t_start = 0;
                    track_info(cd, (unsigned)(trk - 1), &t_start, NULL, NULL);
                    new_lba = (int)t_start;
                    break;
                }
            }
            cd->latency        = (cd->comm[13] & 0x80u) ? 0u : 2u;
            cd->audiodelay     = 0u;
            cd->lba            = new_lba;
            cd->track_idx      = find_track_idx_by_lba(cd, new_lba);
            cd->cdda_start     = new_lba;
            cd->cdda_end       = (int)leadout;
            cd->cdda_mode      = cd->comm[1];
            cd->cdda_first     = 1;
            cd->state          = (cd->cdda_mode == PCECD_CDDAMODE_SILENT) ? PCECD_STATE_PAUSE : PCECD_STATE_PLAY;
            cd->pending_status = MAKE_STATUS(PCECD_STATUS_GOOD, 0);
            cd->has_status     = true;
            if (cd->verbose) {
                printf("pcecd: SAPSP start=%d mode=0x%02X\n", cd->cdda_start, cd->cdda_mode);
            }
            break;
        }

        case PCECD_CMD_SAPEP: {
            if (!cd->loaded) {
                pcecd_set_error(cd, SENSEKEY_NOT_READY, NSE_NO_DISC, 0, 0);
                pcecd_send_status(cd, MAKE_STATUS(PCECD_STATUS_CHECK_COND, 0));
                break;
            }
            int new_lba = (int)leadout;
            switch (cd->comm[9] & 0xC0u) {
                case 0x00u:
                default:
                    new_lba = (int)(((uint32_t)cd->comm[3] << 16) |
                                    ((uint32_t)cd->comm[4] << 8)  |
                                     (uint32_t)cd->comm[5]);
                    break;
                case 0x40u:
                    new_lba = msf_to_lba(from_bcd8(cd->comm[2]), from_bcd8(cd->comm[3]), from_bcd8(cd->comm[4]));
                    break;
                case 0x80u: {
                    int trk = from_bcd8(cd->comm[2]);
                    if (trk < 1) trk = 1;
                    if ((unsigned)(trk - 1) >= ntracks) {
                        new_lba = (int)leadout;
                    } else {
                        uint32_t t_start = 0;
                        track_info(cd, (unsigned)(trk - 1), &t_start, NULL, NULL);
                        new_lba = (int)t_start;
                    }
                    break;
                }
            }
            cd->cdda_mode = cd->comm[1];
            cd->cdda_end  = new_lba;
            cd->state     = (cd->cdda_mode == PCECD_CDDAMODE_SILENT) ? PCECD_STATE_IDLE : PCECD_STATE_PLAY;
            if (cd->cdda_mode == PCECD_CDDAMODE_INTERRUPT) {
                cd->int_pend = true;
            } else {
                pcecd_send_status(cd, MAKE_STATUS(PCECD_STATUS_GOOD, 0));
            }
            break;
        }

        case PCECD_CMD_PAUSE:
            cd->state = PCECD_STATE_PAUSE;
            pcecd_send_status(cd, MAKE_STATUS(PCECD_STATUS_GOOD, 0));
            break;

        case PCECD_CMD_READSUBQ:
            cd->subq_pend = true;
            break;

        default:
            pcecd_set_error(cd, SENSEKEY_ILLEGAL_REQUEST, NSE_INVALID_COMMAND, 0, 0);
            cd->has_status = false;
            pcecd_send_status(cd, MAKE_STATUS(PCECD_STATUS_CHECK_COND, 0));
            if (cd->verbose) {
                printf("pcecd: unsupported cmd 0x%02X\n", op);
            }
            break;
    }
}

static void pcecd_frame_tick(pcecd_host_t *cd) {
    unsigned ntracks = pcecd_num_tracks(cd);
    uint8_t subq[12];
    uint8_t m = 0, s = 0, f = 0;
    uint32_t t_start = 0;
    track_info(cd, (unsigned)cd->track_idx, &t_start, NULL, NULL);

    subq[0] = 0x0Au;
    subq[1] = 0x80u;
    subq[2] = (cd->state == PCECD_STATE_PAUSE) ? 2u :
              (cd->state == PCECD_STATE_PLAY)  ? 0u : 3u;
    subq[3] = 0x00u;
    subq[4] = to_bcd8(cd->track_idx + 1);
    subq[5] = 0x01u;
    lba_to_msf(cd->lba - (int)t_start, &m, &s, &f);
    subq[6] = to_bcd8(m);
    subq[7] = to_bcd8(s);
    subq[8] = to_bcd8(f);
    lba_to_msf(cd->lba + 150, &m, &s, &f);
    subq[9]  = to_bcd8(m);
    subq[10] = to_bcd8(s);
    subq[11] = to_bcd8(f);

    bool subq_send = false;

    if (cd->state == PCECD_STATE_READ) {
        if (cd->latency > 0u) {
            cd->latency--;
            return;
        }
        if ((unsigned)cd->track_idx >= ntracks) {
            cd->state = PCECD_STATE_IDLE;
            return;
        }
        if (!cd->can_read_next) return;
        cd->can_read_next = false;

        uint32_t end_lba = 0;
        bool is_data = false;
        track_info(cd, (unsigned)cd->track_idx, NULL, &end_lba, &is_data);
        if (is_data) {
            cd->sec_buf[0] = 0x00u;
            cd->sec_buf[1] = 0x08u | 0x80u; /* len=2048, cd_dm=1 */
            pcecd_read_data_sector(cd, cd->lba, cd->sec_buf + 2);
            pcecd_send_ioctl(cd, PCECD_IOCTL_DATA_INDEX, cd->sec_buf, 2048u + 2u);
            cd->sectors_sent++;
        }

        cd->cnt--;
        if (cd->cnt <= 0) {
            cd->pending_status = MAKE_STATUS(PCECD_STATUS_GOOD, 0);
            cd->has_status     = true;
            cd->state          = PCECD_STATE_IDLE;
        }

        cd->lba++;
        if ((uint32_t)cd->lba >= end_lba) {
            cd->track_idx++;
        }
    } else if (cd->state == PCECD_STATE_PLAY) {
        if (cd->latency > 0u) {
            cd->latency--;
        } else if (cd->audiodelay > 0u) {
            cd->audiodelay--;
        } else {
            cd->track_idx = find_track_idx_by_lba(cd, cd->lba);
            for (int i = 0; i <= cd->cdda_first; i++) {
                bool is_data = false;
                track_info(cd, (unsigned)cd->track_idx, NULL, NULL, &is_data);
                if (!is_data && (unsigned)cd->track_idx < ntracks) {
                    cd->sec_buf[0] = 0x30u; /* len=2352 = 0x0930, cd_dm=0 */
                    cd->sec_buf[1] = 0x09u;
                    pcecd_read_cdda_frame(cd, cd->lba, cd->sec_buf + 2);
                    pcecd_send_ioctl(cd, PCECD_IOCTL_CDDA_INDEX, cd->sec_buf, 2352u + 2u);
                    cd->cdda_frames_sent++;

                    cd->subcd_buf[0] = 0x62u; /* len=98 = 0x0062, cd_dm=0 */
                    cd->subcd_buf[1] = 0x00u;
                    pcecd_synth_subcode(cd, cd->lba, cd->subcd_buf + 2);
                    pcecd_send_ioctl(cd, PCECD_IOCTL_SUBCODE_INDEX, cd->subcd_buf, 98u + 2u);
                }
                cd->lba++;
            }
            cd->cdda_first = 0;

            bool cur_data = false;
            track_info(cd, (unsigned)cd->track_idx, NULL, NULL, &cur_data);
            if (cd->lba > cd->cdda_end || cur_data || (unsigned)cd->track_idx >= ntracks) {
                if (cd->cdda_mode == PCECD_CDDAMODE_LOOP) {
                    cd->lba = cd->cdda_start;
                } else {
                    cd->state = PCECD_STATE_IDLE;
                }
                if (cd->int_pend) {
                    pcecd_send_status(cd, MAKE_STATUS(PCECD_STATUS_GOOD, 0));
                }
                cd->int_pend = false;
            }
        }
        if (cd->subq_pend) {
            cd->subq_pend = false;
            subq_send = true;
        }
    } else if (cd->state == PCECD_STATE_PAUSE) {
        subq_send     = cd->subq_pend;
        cd->subq_pend = false;

        cd->subcd_buf[0] = 0x62u;
        cd->subcd_buf[1] = 0x00u;
        pcecd_synth_subcode(cd, cd->lba, cd->subcd_buf + 2);
        pcecd_send_ioctl(cd, PCECD_IOCTL_SUBCODE_INDEX, cd->subcd_buf, 98u + 2u);

        if (cd->latency > 0u) cd->latency--;
    } else {
        subq_send     = cd->subq_pend;
        cd->subq_pend = false;
    }

    if (subq_send) {
        pcecd_send_ioctl(cd, PCECD_IOCTL_DATA_INDEX, subq, 10u + 2u);
        pcecd_send_status(cd, MAKE_STATUS(PCECD_STATUS_GOOD, 0));
    }
}

void pcecd_init(pcecd_host_t *cd, hps_io_host_t *host, bool verbose) {
    memset(cd, 0, sizeof(*cd));
    cd->host          = host;
    cd->verbose       = verbose;
    cd->state         = PCECD_STATE_NODISC;
    cd->last_subc_lba = -1;
}

void pcecd_unload_image(pcecd_host_t *cd) {
    if (!cd) return;
    if (cd->media_type == PCECD_MEDIA_CUE) {
        cdrom_cue_close(&cd->cue);
    } else if (cd->media_type == PCECD_MEDIA_CHD) {
        cdrom_chd_close(&cd->chd);
    }
    cd->media_type = PCECD_MEDIA_NONE;
    cd->loaded     = false;
    cd->state      = PCECD_STATE_NODISC;
}

void pcecd_close(pcecd_host_t *cd) {
    pcecd_unload_image(cd);
}

void pcecd_reset(pcecd_host_t *cd) {
    if (!cd) return;
    cd->latency        = 0u;
    cd->audiodelay     = 0u;
    cd->track_idx      = 0;
    cd->lba            = 0;
    cd->cnt            = 0;
    cd->cdda_start     = 0;
    cd->cdda_end       = 0;
    cd->cdda_first     = 0;
    cd->cdda_mode      = PCECD_CDDAMODE_SILENT;
    cd->subq_pend      = false;
    cd->int_pend       = false;
    cd->has_status     = false;
    cd->data_req       = false;
    cd->can_read_next  = false;
    cd->pending_status = 0u;
    cd->last_subc_lba  = -1;
    cd->state          = cd->loaded ? PCECD_STATE_IDLE : PCECD_STATE_NODISC;
}

int pcecd_open_image(pcecd_host_t *cd, const char *path) {
    if (!cd || !path) return -EINVAL;
    pcecd_unload_image(cd);

    if (has_ext_ci(path, ".chd")) {
        int rc = cdrom_chd_open(&cd->chd, path);
        if (rc != 0) return rc;
        cd->media_type = PCECD_MEDIA_CHD;
        cd->loaded     = (cd->chd.num_tracks > 0u);
    } else {
        int rc = cdrom_cue_open(&cd->cue, path);
        if (rc != 0) return rc;
        cd->media_type = PCECD_MEDIA_CUE;
        cd->loaded     = (cd->cue.num_tracks > 0u);
    }

    pcecd_reset(cd);
    cd->enabled = true;
    cd->latency = 10u;
    return cd->loaded ? 0 : -EIO;
}

bool pcecd_is_us_swapped_bios(const uint8_t *buf, size_t len) {
    if (!buf || len < 262144u) return false;
    size_t start = len & 0x3FFu;
    if (start + 262144u > len) return false;
    return memcmp(buf + start + 262144u - sizeof(US_BIOS_SIG), US_BIOS_SIG, sizeof(US_BIOS_SIG)) == 0;
}

int pcecd_load_bios(pcecd_host_t *cd, const char *bios_path, bool sgx) {
    if (!cd || !cd->host || !bios_path) return -EINVAL;
    FILE *fp = fopen(bios_path, "rb");
    if (!fp) return -ENOENT;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return -EIO; }
    long sz = ftell(fp);
    if (sz <= 0) { fclose(fp); return -EIO; }
    rewind(fp);

    uint8_t *raw = (uint8_t *)malloc((size_t)sz);
    if (!raw) { fclose(fp); return -ENOMEM; }
    if (fread(raw, 1, (size_t)sz, fp) != (size_t)sz) {
        free(raw);
        fclose(fp);
        return -EIO;
    }
    fclose(fp);

    size_t start   = (size_t)sz & 0x3FFu;
    size_t pay_len = (size_t)sz - start;
    if (pay_len > 262144u) pay_len = 262144u;

    bool swap    = pcecd_is_us_swapped_bios(raw, (size_t)sz);
    bool us_cart = false;
    uint8_t *pay = raw + start;

    if (swap) {
        for (size_t i = 0; i < pay_len; i++) pay[i] = bitrev8(pay[i]);
    } else if (pay_len >= 262144u) {
        for (size_t i = 0; i + 8u <= pay_len; i++) {
            if (memcmp(pay + i, "ALL DATA", 8) == 0) {
                us_cart = true;
                break;
            }
        }
    }

    cd->region = (swap || us_cart) ? 1u : 0u;
    int rc = hps_io_ioctl_stream_buf_ex(cd->host, sgx ? 1u : 0u, pay, pay_len, true);
    free(raw);
    if (rc == 0) {
        cd->enabled = true;
        if (cd->verbose) {
            printf("pcecd: loaded BIOS %s (%zu B, swap=%d, region=%s, sgx=%d)\n",
                   bios_path, pay_len, swap ? 1 : 0, cd->region ? "US" : "JP", sgx ? 1 : 0);
        }
    }
    return rc;
}

void pcecd_notify_core_mount(pcecd_host_t *cd, bool present) {
    if (!cd || !cd->host) return;
    /* TurboGrafx16.sv: if(img_mounted && img_size) cd_en <= 1; */
    uint64_t sz = present ? ((uint64_t)(pcecd_leadout_lba(cd) ? pcecd_leadout_lba(cd) : 1u) * 2048ULL) : 0ULL;
    hps_io_notify_mount(cd->host, 0u, sz, true);
}

void pcecd_sync_req(pcecd_host_t *cd) {
    if (!cd || !cd->host) return;
    uint16_t req_w = 0;
    hps_io_ext_begin(cd->host, false);
    if (hps_io_ext_xfer(cd->host, PCECD_EXT_CD_GET, &req_w) == 0) {
        cd->last_req   = (uint8_t)(req_w & 0xFFu);
        cd->req_synced = true;
    }
    hps_io_ext_end(cd->host);
}

void pcecd_poll(pcecd_host_t *cd, uint64_t now_ms) {
    if (!cd || !cd->host || !cd->enabled) return;

    if (cd->next_tick_ms == 0ULL) {
        cd->next_tick_ms = now_ms + 13ULL;
        cd->tick_adj     = 3u;
    }

    if (now_ms >= cd->next_tick_ms) {
        if (cd->latency == 0u && cd->state == PCECD_STATE_READ) {
            cd->next_tick_ms = now_ms + 16ULL;
        } else {
            uint64_t step = 13ULL + ((cd->tick_adj == 3u) ? 1ULL : 0ULL);
            cd->next_tick_ms = now_ms + step;
            if (cd->tick_adj <= 1u) cd->tick_adj = 3u;
            else cd->tick_adj--;
        }

        if (cd->has_status && cd->latency == 0u) {
            pcecd_send_status(cd, cd->pending_status);
            cd->has_status = false;
        } else if (cd->data_req && cd->latency == 0u) {
            pcecd_send_data_req(cd);
            cd->data_req = false;
        }

        pcecd_frame_tick(cd);
    }

    /* Poll hps_ext CD_GET (0x34) */
    uint16_t req_w = 0;
    hps_io_ext_begin(cd->host, false);
    int rc = hps_io_ext_xfer(cd->host, PCECD_EXT_CD_GET, &req_w);
    uint8_t req = (uint8_t)(req_w & 0xFFu);

    if (rc == 0 && req != cd->last_req) {
        cd->last_req   = req;
        cd->req_synced = true;
        uint16_t words[7];
        for (int i = 0; i < 7; i++) {
            words[i] = 0;
            (void)hps_io_ext_xfer(cd->host, 0u, &words[i]);
            cd->comm[i * 2 + 0] = (uint8_t)(words[i] & 0xFFu);
            cd->comm[i * 2 + 1] = (uint8_t)((words[i] >> 8) & 0xFFu);
        }
        hps_io_ext_end(cd->host);

        switch (words[6] & 0xFFu) {
            case 0x00u:
                pcecd_exec_command(cd);
                break;
            case 0x01u:
                /* MODESELECT6 data-out received */
                pcecd_send_status(cd, MAKE_STATUS(PCECD_STATUS_GOOD, 0));
                break;
            case 0x02u:
                cd->can_read_next = true;
                break;
            default:
                pcecd_reset(cd);
                break;
        }
    } else {
        hps_io_ext_end(cd->host);
    }
}
