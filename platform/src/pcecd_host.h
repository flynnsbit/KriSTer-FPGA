/*
 * pcecd_host.h - MiSTer-compatible TurboGrafx-CD / PC Engine CD-ROM2 / Turbo Duo
 * SCSI & CDDA host service over KV260 EXT_BUS (0x094/0x098) + ioctl WIDE=1.
 *
 * Supports both .cue/.bin (cdrom_cue) and MAME CHD v5 (cdrom_chd), automatic
 * US Turbo Duo CD BIOS bit-swap & region detection, cooked 2048B sector reads,
 * 44.1 kHz stereo CDDA streaming, and synthesized Subcode-Q packets.
 */
#ifndef KV260_PCECD_HOST_H
#define KV260_PCECD_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cdrom_chd.h"
#include "cdrom_cue.h"
#include "hps_io_host.h"

/* EXT_BUS commands matching repos/tg16/rtl/hps_ext.v */
#define PCECD_EXT_CD_GET          0x0034u
#define PCECD_EXT_CD_SET          0x0035u

/* ioctl_index values matching repos/tg16/TurboGrafx16.sv */
#define PCECD_IOCTL_DATA_INDEX    2u
#define PCECD_IOCTL_CDDA_INDEX    3u
#define PCECD_IOCTL_SUBCODE_INDEX 4u

/* NEC / PC Engine SCSI opcodes */
#define PCECD_CMD_TESTUNIT        0x00u
#define PCECD_CMD_REQUESTSENSE    0x03u
#define PCECD_CMD_READ6           0x08u
#define PCECD_CMD_MODESELECT6     0x15u
#define PCECD_CMD_SAPSP           0xD8u
#define PCECD_CMD_SAPEP           0xD9u
#define PCECD_CMD_PAUSE           0xDAu
#define PCECD_CMD_READSUBQ        0xDDu
#define PCECD_CMD_GETDIRINFO      0xDEu

typedef enum {
    PCECD_STATE_IDLE = 0,
    PCECD_STATE_NODISC,
    PCECD_STATE_READ,
    PCECD_STATE_PLAY,
    PCECD_STATE_PAUSE
} pcecd_state_t;

typedef enum {
    PCECD_MEDIA_NONE = 0,
    PCECD_MEDIA_CUE,
    PCECD_MEDIA_CHD
} pcecd_media_t;

typedef struct {
    uint8_t key;
    uint8_t asc;
    uint8_t ascq;
    uint8_t fru;
} pcecd_sense_t;

typedef struct {
    hps_io_host_t *host;
    bool           enabled;
    bool           verbose;
    pcecd_media_t  media_type;
    cdrom_cue_t    cue;
    cdrom_chd_t    chd;
    bool           loaded;
    uint8_t        region;        /* 0 = JP, 1 = US */

    pcecd_state_t  state;
    uint32_t       latency;
    uint32_t       audiodelay;
    int            track_idx;     /* 0-based track index */
    int            lba;
    int            cnt;
    int            cdda_start;
    int            cdda_end;
    int            cdda_first;
    uint8_t        cdda_mode;
    bool           subq_pend;
    bool           int_pend;
    bool           has_status;
    bool           data_req;
    bool           can_read_next;
    uint16_t       pending_status;
    pcecd_sense_t  sense;

    uint8_t        last_req;
    bool           req_synced;
    uint64_t       next_tick_ms;
    uint8_t        tick_adj;

    uint8_t        comm[14];
    uint8_t        sec_buf[2352 + 2];
    uint8_t        subcd_buf[98 + 2];
    uint8_t        last_subc[96];
    int            last_subc_lba;

    uint32_t       cmd_count;
    uint32_t       sectors_sent;
    uint32_t       cdda_frames_sent;
} pcecd_host_t;

void pcecd_init(pcecd_host_t *cd, hps_io_host_t *host, bool verbose);
void pcecd_close(pcecd_host_t *cd);
void pcecd_reset(pcecd_host_t *cd);

/* Open a .cue/.bin or .chd image into pcecd_host (returns 0 on success). */
int  pcecd_open_image(pcecd_host_t *cd, const char *path);
void pcecd_unload_image(pcecd_host_t *cd);

/* Detect bit-reversed US TurboGrafx-CD BIOS signature and return swapped copy flag. */
bool pcecd_is_us_swapped_bios(const uint8_t *buf, size_t len);

/* Load cd_bios.rom with automatic US bit-swap & region detection, stream via ioctl WIDE=1. */
int  pcecd_load_bios(pcecd_host_t *cd, const char *bios_path, bool sgx);

/* Notify FPGA core (img_mounted + img_size) so TurboGrafx16.sv latches cd_en=1. */
void pcecd_notify_core_mount(pcecd_host_t *cd, bool present);

/* Snapshot current hps_ext cd_req counter before releasing core reset. */
void pcecd_sync_req(pcecd_host_t *cd);

/* Poll EXT_BUS (CD_GET) & 13.33ms/16ms frame state machine. Call at >=120 Hz (ideally 1 kHz). */
void pcecd_poll(pcecd_host_t *cd, uint64_t now_ms);

/* Helpers exposed for unit tests */
unsigned pcecd_num_tracks(const pcecd_host_t *cd);
uint32_t pcecd_leadout_lba(const pcecd_host_t *cd);

#endif /* KV260_PCECD_HOST_H */
