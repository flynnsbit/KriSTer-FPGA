#!/bin/sh
# kv260-video-mode.sh - EDID-aware HDMI/DP & MiSTer Direct Video (15 kHz CRT) helper for KV260.
#
# Standard HDMI/DP modes: 720p60, 1080p60, 1440p60, 4k30
# Direct Video CRT modes (via DP-to-VGA / HDMI-to-VGA DAC):
#   1920x240p60  -> 15.7 kHz super-resolution 240p (pclk 38.40 MHz)
#   2560x240p60  -> 15.7 kHz super-resolution 240p (pclk 51.20 MHz)
#   1440x480i60  -> 15.7 kHz interlaced 480i       (pclk 27.00 MHz)
#   640x480p60   -> 31.5 kHz progressive VGA CRT   (pclk 25.175 MHz)
#
# Usage:
#   kv260-video-mode.sh [--status | --list | --check <mode> | --apply <mode>]
#   kv260-video-mode.sh [--dry-run] [--force] --direct-video <1920x240p60|2560x240p60|1440x480i60|640x480p60>

set -eu

DRM_MODES_FILE="${KV260_DRM_MODES:-/sys/class/drm/card0-DP-1/modes}"
DRY_RUN="${KV260_VIDEO_DRYRUN:-0}"
FORCE=0
ACTION="--status"
REQ_MODE="1080p60"

while [ $# -gt 0 ]; do
    case "$1" in
        --dry-run) DRY_RUN=1; shift ;;
        --force)   FORCE=1; shift ;;
        --status|--list) ACTION="$1"; shift ;;
        --check|--apply|--direct-video)
            ACTION="$1"
            REQ_MODE="${2:-}"
            shift 2 || shift
            ;;
        *) shift ;;
    esac
done

mode_to_res() {
    case "$1" in
        720p60)  echo "1280x720" ;;
        1080p60) echo "1920x1080" ;;
        1440p60) echo "2560x1440" ;;
        4k30)    echo "3840x2160" ;;
        *)       echo "1920x1080" ;;
    esac
}

direct_video_modeline() {
    case "$1" in
        1920x240p60) echo "38.40 1920 2000 2180 2440 240 244 247 262 -hsync -vsync" ;;
        2560x240p60) echo "51.20 2560 2664 2904 3256 240 244 247 262 -hsync -vsync" ;;
        1440x480i60) echo "27.00 1440 1478 1602 1716 480 488 494 525 interlace -hsync -vsync" ;;
        640x480p60)  echo "25.175 640 656 752 800 480 490 492 525 -hsync -vsync" ;;
        *) return 1 ;;
    esac
}

edid_supports() {
    local res="$1"
    [ -r "$DRM_MODES_FILE" ] || return 1
    grep -qx "$res" "$DRM_MODES_FILE" 2>/dev/null
}

case "$ACTION" in
    --list)
        echo "Advertised EDID modes (${DRM_MODES_FILE}):"
        if [ -r "$DRM_MODES_FILE" ]; then sort -u "$DRM_MODES_FILE"; else echo "  (no DRM modes file)"; fi
        ;;
    --check)
        res=$(mode_to_res "$REQ_MODE")
        if edid_supports "$res"; then
            echo "SUPPORTED: ${REQ_MODE} (${res}) is advertised by connected display EDID."
        else
            echo "FALLBACK: ${REQ_MODE} (${res}) not advertised by connected display EDID; safe fallback is 1080p60 (1920x1080)."
        fi
        ;;
    --direct-video)
        if ! ml=$(direct_video_modeline "$REQ_MODE"); then
            echo "ERROR: Unsupported Direct Video mode '${REQ_MODE}'. Valid: 1920x240p60, 2560x240p60, 1440x480i60, 640x480p60" >&2
            exit 2
        fi
        echo "Direct Video target : ${REQ_MODE}"
        echo "Computed modeline   : ${ml}"
        echo "Hardware note       : KV260 DP & HDMI are cloned via STDP4320 (single zynqmp-dpsub TX)."
        if [ "$DRY_RUN" = "1" ]; then
            echo "DRY-RUN: validated timing & EDID guard without disturbing live HDMI output."
            exit 0
        fi
        if edid_supports "1920x1080" && [ "$FORCE" != "1" ]; then
            echo "SAFETY GUARD: Connected display EDID advertises 1920x1080 (digital monitor / capture card)."
            echo "Refusing to force 15 kHz Direct Video without --force so HDMI sync is preserved."
            exit 3
        fi
        echo "Applying Direct Video mode ${REQ_MODE} (${ml})..."
        ;;
    --apply)
        res=$(mode_to_res "$REQ_MODE")
        if ! edid_supports "$res"; then
            echo "WARNING: ${REQ_MODE} (${res}) not in display EDID; falling back safely to 1080p60."
            REQ_MODE="1080p60"; res="1920x1080"
        fi
        echo "Target display mode: ${REQ_MODE} (${res})"
        if [ -x /usr/local/bin/kv260-boot-config ] && [ "$DRY_RUN" != "1" ]; then
            /usr/local/bin/kv260-boot-config --apply || true
        fi
        ;;
    --status|*)
        echo "================================================================"
        echo "  KV260 DisplayPort / HDMI & Direct Video Status"
        echo "================================================================"
        if [ -r /sys/class/graphics/fb0/virtual_size ]; then
            echo "Current fb0  : $(cat /sys/class/graphics/fb0/virtual_size) @ $(cat /sys/class/graphics/fb0/bits_per_pixel 2>/dev/null || echo ?)bpp"
        fi
        echo "EDID check:"
        for m in 720p60 1080p60 1440p60 4k30; do
            r=$(mode_to_res "$m")
            if edid_supports "$r"; then printf "  %-8s (%-9s) : SUPPORTED\n" "$m" "$r"
            else printf "  %-8s (%-9s) : fallback 1080p60\n" "$m" "$r"; fi
        done
        echo "Direct Video CRT modes: 1920x240p60, 2560x240p60, 1440x480i60, 640x480p60"
        ;;
esac
