#!/bin/sh
# Enable live PL 1080p60 DOS VGA (VID1) + live PL 48 kHz SB16 audio (AUD1)
# on ZynqMP DisplayPort while preserving DRM Plane 37 (VID2) for Voodoo1 3D!
#
# Usage:
#   ./enable_dp_live_vga_and_audio.sh            # enable live VGA + audio
#   ENABLE_LIVE_VGA=0 ./enable_dp_live_vga_and_audio.sh  # live audio only
#   ./enable_dp_live_vga_and_audio.sh --restore  # restore pre-run DPSUB state
#
# Root cause fixed (Blocker 3):
#   In headless z86-run mode (without z86-drm/zynqmp-dpsub rebind):
#   1. clk_enable_gpio (0xA0020000) stays at RTL default 0, gating
#      z86_clock_gate_div2's BUFGCE_DIV (`video_clk`) OFF (frames=0, lines=0/0).
#   2. AV_BUF_CLK_SRC (0xFD4AB120) stays at 0x05 (PS video clock/timing) instead
#      of 0x00 (PL video_clk + PL live hsync/vsync/de from z86_shared_scanout).
#   3. AV_BUF_LIVE_VID_CONFIG (0xFD4AB224), AV_BUF_LIVE_VID_SF0..2, and
#      V_BLEND_LAYER0_CTRL / IN1CSC are unconfigured for 8bpc live RGB from
#      z86_rgb_to_dp36.
set -eu

SAVE_FILE="${DP_SAVE_FILE:-/tmp/v5n/dp_live_vga_saved.env}"

if [ "${1:-}" = "--restore" ]; then
  if [ -r "$SAVE_FILE" ]; then
    # shellcheck disable=SC1090
    . "$SAVE_FILE"
    devmem 0xFD4A0300 32 0x00000000 2>/dev/null || true
    devmem 0xFD4AB124 32 0x00000002 2>/dev/null || true
    devmem 0xFD4AB120 32 "${ORIG_CLK_SRC:-0x00000007}" 2>/dev/null || true
    devmem 0xFD4AB224 32 "${ORIG_LIVE_CFG:-0x00000000}" 2>/dev/null || true
    devmem 0xFD4AB218 32 "${ORIG_LIVE_SF0:-0x00000000}" 2>/dev/null || true
    devmem 0xFD4AB21C 32 "${ORIG_LIVE_SF1:-0x00000000}" 2>/dev/null || true
    devmem 0xFD4AB220 32 "${ORIG_LIVE_SF2:-0x00000000}" 2>/dev/null || true
    devmem 0xFD4AB070 32 "${ORIG_AV_OUT:-0x00000054}" 2>/dev/null || true
    devmem 0xFD4AA018 32 "${ORIG_L0_CTRL:-0x00000000}" 2>/dev/null || true
    devmem 0xFD4AA044 32 "${ORIG_C0:-0x00000000}" 2>/dev/null || true
    devmem 0xFD4AA048 32 "${ORIG_C1:-0x00000000}" 2>/dev/null || true
    devmem 0xFD4AA04C 32 "${ORIG_C2:-0x00000000}" 2>/dev/null || true
    devmem 0xFD4AA050 32 "${ORIG_C3:-0x00000000}" 2>/dev/null || true
    devmem 0xFD4AA054 32 "${ORIG_C4:-0x00000000}" 2>/dev/null || true
    devmem 0xFD4AA058 32 "${ORIG_C5:-0x00000000}" 2>/dev/null || true
    devmem 0xFD4AA05C 32 "${ORIG_C6:-0x00000000}" 2>/dev/null || true
    devmem 0xFD4AA060 32 "${ORIG_C7:-0x00000000}" 2>/dev/null || true
    devmem 0xFD4AA064 32 "${ORIG_C8:-0x00000000}" 2>/dev/null || true
    devmem 0xFD4AA068 32 "${ORIG_O0:-0x00000000}" 2>/dev/null || true
    devmem 0xFD4AA06C 32 "${ORIG_O1:-0x00000000}" 2>/dev/null || true
    devmem 0xFD4AA070 32 "${ORIG_O2:-0x00000000}" 2>/dev/null || true
    devmem 0xFD4AB124 32 0x00000000 2>/dev/null || true
    devmem 0xFD4ACC00 32 0x00000000 2>/dev/null || true
  else
    devmem 0xFD4A0300 32 0x00000000 2>/dev/null || true
    devmem 0xFD4AB070 32 0x00000054 2>/dev/null || true
    devmem 0xFD4AB120 32 0x00000007 2>/dev/null || true
    devmem 0xFD4ACC00 32 0x00000000 2>/dev/null || true
  fi
  # Gate PL video_clk back off if overlay is still loaded
  devmem 0xA0020000 32 0x00000000 2>/dev/null || true
  echo "DP_LIVE_VGA_AUDIO_RESTORED"
  exit 0
fi

# Save original DPSUB registers once (idempotent on re-invocation)
if [ ! -f "$SAVE_FILE" ]; then
  mkdir -p "$(dirname "$SAVE_FILE")"
  {
    echo "ORIG_AV_OUT=$(devmem 0xFD4AB070 32)"
    echo "ORIG_CLK_SRC=$(devmem 0xFD4AB120 32)"
    echo "ORIG_LIVE_CFG=$(devmem 0xFD4AB224 32)"
    echo "ORIG_LIVE_SF0=$(devmem 0xFD4AB218 32)"
    echo "ORIG_LIVE_SF1=$(devmem 0xFD4AB21C 32)"
    echo "ORIG_LIVE_SF2=$(devmem 0xFD4AB220 32)"
    echo "ORIG_L0_CTRL=$(devmem 0xFD4AA018 32)"
    echo "ORIG_C0=$(devmem 0xFD4AA044 32)"
    echo "ORIG_C1=$(devmem 0xFD4AA048 32)"
    echo "ORIG_C2=$(devmem 0xFD4AA04C 32)"
    echo "ORIG_C3=$(devmem 0xFD4AA050 32)"
    echo "ORIG_C4=$(devmem 0xFD4AA054 32)"
    echo "ORIG_C5=$(devmem 0xFD4AA058 32)"
    echo "ORIG_C6=$(devmem 0xFD4AA05C 32)"
    echo "ORIG_C7=$(devmem 0xFD4AA060 32)"
    echo "ORIG_C8=$(devmem 0xFD4AA064 32)"
    echo "ORIG_O0=$(devmem 0xFD4AA068 32)"
    echo "ORIG_O1=$(devmem 0xFD4AA06C 32)"
    echo "ORIG_O2=$(devmem 0xFD4AA070 32)"
  } > "$SAVE_FILE"
fi

# 0. Disable DP TX Audio while reconfiguring
devmem 0xFD4A0300 32 0x00000000

if [ "${ENABLE_LIVE_VGA:-1}" = "1" ]; then
  # 1. Optionally tune clk_wiz_0 (0xA0030000) to exact 297.000 MHz (div2 = 148.500 MHz = 1080p60)
  VREG0="${VIDEO_WIZ_REG0:-}"
  VREG2="${VIDEO_WIZ_REG2:-}"
  if [ -z "$VREG0" ] && [ -n "${CLOCK_HZ:-}" ]; then
    case "${CLOCK_HZ}" in
      99999000|100000000) VREG0=0x007d2504; VREG2=0x00007d03 ;; # 297.000 MHz -> 148.500 MHz (60.000 Hz)
      125000000)          VREG0=0x02ee2203; VREG2=0x00036b04 ;; # 297.009 MHz -> 148.504 MHz (60.002 Hz)
      83333000|83333333)  VREG0=0x01771101; VREG2=0x00036b04 ;; # 297.007 MHz -> 148.504 MHz (60.001 Hz)
      78946579|78947000)  VREG0=0x00005705; VREG2=0x00027104 ;; # 297.010 MHz -> 148.505 MHz (60.002 Hz)
    esac
  fi
  if [ -n "$VREG0" ] && [ -n "$VREG2" ]; then
    devmem 0xA0030208 32 "$VREG2"
    devmem 0xA0030200 32 "$VREG0"
    devmem 0xA003020C 32 0
    sleep 0.02
    devmem 0xA003025C 32 3
    sleep 0.02
  fi

  # 2. Ungate z86_clock_gate_div2 BUFGCE_DIV (bit0=enable_video, bit1=enable_vtc)
  devmem 0xA0020000 32 0x00000003
  sleep 0.02

  # 3. Route VID1=PL live RGB, keep VID2=MEM (DRM Plane 37), AUD1=PL live, AUD2=off
  devmem 0xFD4AB124 32 0x00000002        # AV_BUF_SRST_REG = VID soft reset
  devmem 0xFD4AB224 32 0x00000001        # AV_BUF_LIVE_VID_CONFIG = 8bpc RGB (z86_rgb_to_dp36)
  devmem 0xFD4AB218 32 0x00010101        # AV_BUF_LIVE_VID_SF0 (8->12bpc)
  devmem 0xFD4AB21C 32 0x00010101        # AV_BUF_LIVE_VID_SF1
  devmem 0xFD4AB220 32 0x00010101        # AV_BUF_LIVE_VID_SF2
  devmem 0xFD4AB070 32 0x00000004        # AV_BUF_OUTPUT: VID1=00(PL), VID2=01(MEM), AUD1=00(PL), AUD2=0
  devmem 0xFD4AB120 32 0x00000000        # AV_BUF_CLK_SRC: VID_CLK=PL, AUD_CLK=PL, VID_TIMING=PL

  # Configure V_BLEND Layer 0 (VID1 live VGA) RGB identity CSC; leave Layer 1 (Plane 37) untouched!
  devmem 0xFD4AA018 32 0x00000002        # V_BLEND_LAYER0_CTRL = RGB
  devmem 0xFD4AA044 32 0x00001000        # IN1CSC_COEFF0 (1.0)
  devmem 0xFD4AA048 32 0x00000000
  devmem 0xFD4AA04C 32 0x00000000
  devmem 0xFD4AA050 32 0x00000000
  devmem 0xFD4AA054 32 0x00001000        # IN1CSC_COEFF4 (1.0)
  devmem 0xFD4AA058 32 0x00000000
  devmem 0xFD4AA05C 32 0x00000000
  devmem 0xFD4AA060 32 0x00000000
  devmem 0xFD4AA064 32 0x00001000        # IN1CSC_COEFF8 (1.0)
  devmem 0xFD4AA068 32 0x00000000        # IN1CSC_OFFSET0..2
  devmem 0xFD4AA06C 32 0x00000000
  devmem 0xFD4AA070 32 0x00000000
  sleep 0.01
  devmem 0xFD4AB124 32 0x00000000        # Release AV_BUF_SRST_REG
else
  # Audio-only mode: preserve existing VID1/VID2 video routing & PS video clock
  AV_OUT=$(devmem 0xFD4AB070 32)
  devmem 0xFD4AB070 32 "$(printf "0x%08x" $(( AV_OUT & ~0x70 )))"
  CLK_SRC=$(devmem 0xFD4AB120 32)
  devmem 0xFD4AB120 32 "$(printf "0x%08x" $(( CLK_SRC & ~0x2 )))"
fi

# 4. Configure 48 kHz LPCM PL live audio (same exact register sequence as enable_dp_live_audio_5r.sh)
devmem 0xFD4AC000 32 0x20002000
devmem 0xFD4ACC00 32 0x00000001
devmem 0xFD4ACC00 32 0x00000000
devmem 0xFD4A0304 32 0x00000001

BW=$(devmem 0xFD4A0000 32)
BW_BYTE=$(( BW & 0xFF ))
if [ "${DP_NAUD_32K:-0}" = "1" ]; then
  NAUD=0x00008000
  case "$BW_BYTE" in
    20) MAUD=0x000005D3 ;;
    10) MAUD=0x00000BA7 ;;
     6) MAUD=0x0000136B ;;
     *) MAUD=0x000005D3 ;;
  esac
else
  case "$BW_BYTE" in
    20) MAUD=0x00000800; NAUD=0x0000AFC8 ;;
    10) MAUD=0x00001000; NAUD=0x0000AFC8 ;;
     6) MAUD=0x00001000; NAUD=0x00006978 ;;
     *) MAUD=0x00000800; NAUD=0x0000AFC8 ;;
  esac
fi
devmem 0xFD4A0328 32 "$MAUD"
devmem 0xFD4A032C 32 "$NAUD"

# CEA-861 Audio InfoFrame (LPCM, 2ch, 48 kHz, 16-bit)
devmem 0xFD4A0308 32 0x441B8400
devmem 0xFD4A030C 32 0x00000D11
devmem 0xFD4A0310 32 0x00000000
devmem 0xFD4A0314 32 0x00000000
devmem 0xFD4A0318 32 0x00000000
devmem 0xFD4A031C 32 0x00000000
devmem 0xFD4A0320 32 0x00000000
devmem 0xFD4A0324 32 0x00000000

# IEC60958 Channel Status (48 kHz)
devmem 0xFD4AC008 32 0x02000000
devmem 0xFD4AC00C 32 0x00000000
devmem 0xFD4AC010 32 0x00000000
devmem 0xFD4AC014 32 0x00000000
devmem 0xFD4AC018 32 0x00000000
devmem 0xFD4AC01C 32 0x00000000

# Enable DP TX Audio
devmem 0xFD4A0300 32 0x00000001

# Diagnostics
sleep 0.05
GPIO=$(devmem 0xA0020000 32 2>/dev/null || echo NA)
VWIZ_ST=$(devmem 0xA0030004 32 2>/dev/null || echo NA)
VFRAMES=$(devmem 0xA0040060 32 2>/dev/null || echo NA)
VNATIVE=$(devmem 0xA004008C 32 2>/dev/null || echo NA)
AV_OUT_NOW=$(devmem 0xFD4AB070 32)
CLK_NOW=$(devmem 0xFD4AB120 32)
echo "DP_LIVE_VGA_AUDIO_OK: LIVE_VGA=${ENABLE_LIVE_VGA:-1} GPIO=$GPIO VWIZ_ST=$VWIZ_ST VFRAMES=$VFRAMES VNATIVE=$VNATIVE AV_OUT=$AV_OUT_NOW CLK=$CLK_NOW BW=$BW MAUD=$MAUD NAUD=$NAUD"
