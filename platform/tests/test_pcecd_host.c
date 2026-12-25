/*
 * test_pcecd_host.c - Unit tests for KV260 EXT_BUS (0x094/0x098) & TurboGrafx-CD
 * pcecd_host SCSI/CDDA/BIOS bridge.
 */
#include "pcecd_host.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t ext_ctrl;
    uint16_t ext_dout;
    bool     ext_enable;
    uint16_t ext_cmd;
    int      ext_step;

    uint8_t  cd_req;
    uint16_t cd_in[7];
    uint16_t cd_out[7];
    uint32_t cd_set_count;

    uint8_t  ioctl_idx;
    bool     ioctl_dl;
    uint8_t  ioctl_last[4096];
    size_t   ioctl_last_len;
    uint32_t ioctl_packets[8];

    uint64_t img_size;
    uint32_t mount_pulses;
} mock_pce_t;

static uint32_t mock_rd(void *ctx, uint32_t off) {
    mock_pce_t *m = (mock_pce_t *)ctx;
    switch (off) {
        case HPS_REG_EXT_CTRL:
            return (m->ext_ctrl & 3u) | (1u << 3); /* ext_busy=0, ext_dout_en=1 */
        case HPS_REG_EXT_DATA:
            return (uint32_t)m->ext_dout;
        case HPS_REG_IOCTL_WAIT:
            return 0u;
        default:
            return 0u;
    }
}

static void mock_wr(void *ctx, uint32_t off, uint32_t val) {
    mock_pce_t *m = (mock_pce_t *)ctx;
    switch (off) {
        case HPS_REG_EXT_CTRL:
            m->ext_ctrl = val;
            if ((val & 1u) == 0u) {
                if (m->ext_enable && m->ext_cmd == PCECD_EXT_CD_SET) {
                    m->cd_set_count++;
                }
                m->ext_enable = false;
                m->ext_step   = 0;
                m->ext_cmd    = 0;
            } else {
                if (!m->ext_enable) {
                    m->ext_enable = true;
                    m->ext_step   = 0;
                }
            }
            break;
        case HPS_REG_EXT_DATA:
            if (m->ext_enable) {
                uint16_t din = (uint16_t)(val & 0xFFFFu);
                if (m->ext_step == 0) {
                    m->ext_cmd = din;
                    m->ext_dout = (din == PCECD_EXT_CD_GET) ? m->cd_req : 0u;
                } else if (m->ext_cmd == PCECD_EXT_CD_GET && m->ext_step >= 1 && m->ext_step <= 7) {
                    m->ext_dout = m->cd_in[m->ext_step - 1];
                } else if (m->ext_cmd == PCECD_EXT_CD_SET && m->ext_step >= 1 && m->ext_step <= 7) {
                    m->cd_out[m->ext_step - 1] = din;
                }
                m->ext_step++;
            }
            break;
        case HPS_REG_IOCTL_CTRL:
            if ((val & 1u) != 0u && !m->ioctl_dl) {
                m->ioctl_last_len = 0;
            } else if ((val & 1u) == 0u && m->ioctl_dl) {
                if (m->ioctl_idx < 8u) m->ioctl_packets[m->ioctl_idx]++;
            }
            m->ioctl_dl  = (val & 1u) != 0u;
            m->ioctl_idx = (uint8_t)((val >> 8) & 0xFFu);
            break;
        case HPS_REG_IOCTL_DATA:
            if (m->ioctl_dl && m->ioctl_last_len + 2u <= sizeof(m->ioctl_last)) {
                m->ioctl_last[m->ioctl_last_len++] = (uint8_t)(val & 0xFFu);
                m->ioctl_last[m->ioctl_last_len++] = (uint8_t)((val >> 8) & 0xFFu);
            }
            break;
        case HPS_REG_IMG_SIZE_LO:
            m->img_size = (m->img_size & 0xFFFFFFFF00000000ULL) | (uint64_t)val;
            break;
        case HPS_REG_IMG_SIZE_HI:
            m->img_size = (m->img_size & 0x00000000FFFFFFFFULL) | ((uint64_t)val << 32);
            break;
        case HPS_REG_IMG_MOUNT:
            m->mount_pulses++;
            break;
        default:
            break;
    }
}

static void push_scsi_cmd(mock_pce_t *m, const uint8_t cmd[12], uint16_t type_word) {
    for (int i = 0; i < 6; i++) {
        m->cd_in[i] = (uint16_t)cmd[i * 2] | (uint16_t)((uint16_t)cmd[i * 2 + 1] << 8);
    }
    m->cd_in[6] = type_word;
    m->cd_req++;
}

int main(void) {
    mock_pce_t m;
    memset(&m, 0, sizeof(m));
    hps_io_host_t host;
    hps_io_reg_ops_t ops = { mock_rd, mock_wr, &m };
    hps_io_host_init(&host, ops);

    pcecd_host_t cd;
    pcecd_init(&cd, &host, false);

    /* 1. Test US bit-swapped BIOS detection & reversal */
    assert(system("rm -rf /tmp/test_pcecd_root && mkdir -p /tmp/test_pcecd_root") == 0);
    uint8_t *bios = (uint8_t *)calloc(1, 262144u);
    assert(bios);
    bios[0] = 0x32u; /* bit-reversed 0x4C (JMP) */
    bios[1] = 0xCFu; /* bit-reversed 0xF3 */
    static const uint8_t sig[26] = {
        0x72, 0xA2, 0xC2, 0x04, 0x12, 0xF6, 0xB6, 0xA6,
        0x04, 0xA2, 0x36, 0xA6, 0xC6, 0x2E, 0x4E, 0xF6,
        0x76, 0x96, 0xC6, 0xCE, 0x34, 0x32, 0x2E, 0x26,
        0x74, 0x00
    };
    memcpy(bios + 262144u - 26u, sig, 26u);
    assert(pcecd_is_us_swapped_bios(bios, 262144u));

    FILE *bf = fopen("/tmp/test_pcecd_root/cd_bios.rom", "wb");
    assert(bf);
    assert(fwrite(bios, 1, 262144u, bf) == 262144u);
    fclose(bf);
    free(bios);

    assert(pcecd_load_bios(&cd, "/tmp/test_pcecd_root/cd_bios.rom", false) == 0);
    assert(cd.region == 1u);
    assert(m.ioctl_packets[0] == 1u);
    assert(m.ioctl_last[0] == 0x4Cu && m.ioctl_last[1] == 0xF3u);
    printf("PASS 1: US CD BIOS bit-swap & region=1 auto-detection exact\n");

    /* 2. Build tiny 2-track CUE+BIN (Track 1 AUDIO 4 frames, Track 2 MODE1/2048 4 sectors) */
    FILE *t1 = fopen("/tmp/test_pcecd_root/track01.bin", "wb");
    assert(t1);
    uint8_t audio_sec[2352];
    for (size_t i = 0; i < sizeof(audio_sec); i++) audio_sec[i] = (uint8_t)(i & 0xFFu);
    for (int s = 0; s < 4; s++) assert(fwrite(audio_sec, 1, sizeof(audio_sec), t1) == sizeof(audio_sec));
    fclose(t1);

    FILE *t2 = fopen("/tmp/test_pcecd_root/track02.bin", "wb");
    assert(t2);
    uint8_t data_sec[2048];
    for (int s = 0; s < 4; s++) {
        memset(data_sec, (uint8_t)(0xA0 + s), sizeof(data_sec));
        assert(fwrite(data_sec, 1, sizeof(data_sec), t2) == sizeof(data_sec));
    }
    fclose(t2);

    FILE *cf = fopen("/tmp/test_pcecd_root/game.cue", "w");
    assert(cf);
    fprintf(cf,
            "FILE \"track01.bin\" BINARY\n"
            "  TRACK 01 AUDIO\n"
            "    INDEX 01 00:00:00\n"
            "FILE \"track02.bin\" BINARY\n"
            "  TRACK 02 MODE1/2048\n"
            "    INDEX 01 00:00:00\n");
    fclose(cf);

    assert(pcecd_open_image(&cd, "/tmp/test_pcecd_root/game.cue") == 0);
    assert(pcecd_num_tracks(&cd) == 2u);
    pcecd_notify_core_mount(&cd, true);
    assert(m.mount_pulses == 1u && m.img_size > 0u);

    /* 3. TEST_UNIT_READY -> GOOD + region bit */
    uint8_t cmd[12];
    memset(cmd, 0, sizeof(cmd));
    cmd[0] = PCECD_CMD_TESTUNIT;
    push_scsi_cmd(&m, cmd, 0x0000u);
    pcecd_poll(&cd, 100u);
    assert(m.cd_set_count == 1u);
    assert(m.cd_out[0] == 0x0000u); /* STATUS_GOOD */
    assert(m.cd_out[1] == 0x0002u); /* region=1 */

    /* 4. GETDIRINFO(0) -> tracks 1..2 */
    memset(cmd, 0, sizeof(cmd));
    cmd[0] = PCECD_CMD_GETDIRINFO;
    cmd[1] = 0x00u;
    push_scsi_cmd(&m, cmd, 0x0000u);
    pcecd_poll(&cd, 105u);
    assert(m.ioctl_packets[PCECD_IOCTL_DATA_INDEX] == 1u);
    assert(m.ioctl_last_len == 6u);
    assert(m.ioctl_last[0] == 4u && m.ioctl_last[1] == 0x80u);
    assert(m.ioctl_last[2] == 1u && m.ioctl_last[3] == 2u);

    /* 5. READ6 LBA=4 (first sector of Track 2), cnt=1, fast seek bit set */
    memset(cmd, 0, sizeof(cmd));
    cmd[0] = PCECD_CMD_READ6;
    cmd[3] = 4u;
    cmd[4] = 1u;
    push_scsi_cmd(&m, cmd, 0x8000u); /* status[1] fast seek -> latency=0 */
    pcecd_poll(&cd, 110u);
    pcecd_poll(&cd, 130u); /* advance >=13ms frame tick */
    assert(cd.sectors_sent == 1u);
    assert(m.ioctl_last_len == 2050u);
    assert(m.ioctl_last[0] == 0x00u && m.ioctl_last[1] == 0x88u); /* 2048 | cd_dm */
    assert(m.ioctl_last[2] == 0xA0u && m.ioctl_last[2049] == 0xA0u);
    printf("PASS 2: EXT_BUS CD_GET/CD_SET, TESTUNIT, GETDIRINFO, READ6 exact\n");

    /* 6. SAPSP (play Track 1 audio) -> streams CDDA (index=3) + Subcode-Q (index=4) */
    memset(cmd, 0, sizeof(cmd));
    cmd[0] = PCECD_CMD_SAPSP;
    cmd[1] = 0x03u; /* NORMAL */
    cmd[2] = 0x01u; /* Track 1 BCD */
    cmd[9] = 0x80u; /* Track mode */
    push_scsi_cmd(&m, cmd, 0x8000u);
    pcecd_poll(&cd, 140u);
    pcecd_poll(&cd, 160u);
    assert(cd.cdda_frames_sent >= 1u);
    assert(m.ioctl_packets[PCECD_IOCTL_CDDA_INDEX] >= 1u);
    assert(m.ioctl_packets[PCECD_IOCTL_SUBCODE_INDEX] >= 1u);
    printf("PASS 3: SAPSP CDDA + synthesized Subcode-Q streaming exact\n");

    pcecd_close(&cd);
    hps_io_host_close(&host);
    assert(system("rm -rf /tmp/test_pcecd_root") == 0);
    printf("ALL 3/3 test_pcecd_host TESTS PASSED!\n");
    return 0;
}
