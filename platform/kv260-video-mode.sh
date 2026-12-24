#!/bin/sh
# kv260-video-mode.sh - EDID-aware HDMI/DP resolution helper for KV260 MiSTer Platform.
#
# Supported video_mode values in MiSTer.ini:
#   720p60  -> 1280x720@60
#   1080p60 -> 1920x1080@60 (default; native PL core scanout)
#   1440p60 -> 2560x1440@60 (if advertised by display EDID)
#   4k30    -> 3840x2160@30 (KV260 DP 2-lane HBR2 / STDP4320 HDMI 1.4 limit)
#
# Usage: kv260-video-mode.sh [--status | --list | --check <mode> | --apply <mode>]

set -eu

ACTION="${1:---status}"
REQ_MODE="${2:-1080p60}"
DRM_MODES_FILE="${KV260_DRM_MODES:-/sys/class/drm/card0-DP-1/modes}"

mode_to_res() {
    case "$1" in
        720p60)  echo "1280x720" ;;
        1080p60) echo "1920x1080" ;;
        1440p60) echo "2560x1440" ;;
        4k30)    echo "3840x2160" ;;
        *)       echo "1920x1080" ;;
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
        if [ -r "$DRM_MODES_FILE" ]; then
            sort -u "$DRM_MODES_FILE"
        else
            echo "  (no DRM modes file present)"
        fi
        ;;
    --check)
        res=$(mode_to_res "$REQ_MODE")
        if edid_supports "$res"; then
            echo "SUPPORTED: ${REQ_MODE} (${res}) is advertised by connected display EDID."
            exit 0
        else
            echo "FALLBACK: ${REQ_MODE} (${res}) not advertised by connected display EDID; safe fallback is 1080p60 (1920x1080)."
            exit 0
        fi
        ;;
    --apply)
        res=$(mode_to_res "$REQ_MODE")
        if ! edid_supports "$res"; then
            echo "WARNING: ${REQ_MODE} (${res}) not in display EDID; falling back safely to 1080p60."
            REQ_MODE="1080p60"
            res="1920x1080"
        fi
        echo "Target display mode: ${REQ_MODE} (${res})"
        if [ -x /usr/local/bin/kv260-boot-config ] && [ "${KV260_VIDEO_DRYRUN:-0}" != "1" ]; then
            /usr/local/bin/kv260-boot-config --apply || true
        fi
        ;;
    --status|*)
        echo "================================================================"
        echo "  KV260 DisplayPort / HDMI Video Mode Status"
        echo "================================================================"
        if [ -r /sys/class/graphics/fb0/virtual_size ]; then
            echo "Current fb0  : $(cat /sys/class/graphics/fb0/virtual_size) @ $(cat /sys/class/graphics/fb0/bits_per_pixel 2>/dev/null || echo ?)bpp"
        fi
        echo "EDID check:"
        for m in 720p60 1080p60 1440p60 4k30; do
            r=$(mode_to_res "$m")
            if edid_supports "$r"; then
                printf "  %-8s (%-9s) : SUPPORTED by connected display\n" "$m" "$r"
            else
                printf "  %-8s (%-9s) : not advertised by connected display (fallback 1080p60)\n" "$m" "$r"
            fi
        done
        echo "Note: PL FPGA cores scan out 1080p60 native (3x integer scale for 288x224 arcade)."
        ;;
esac
