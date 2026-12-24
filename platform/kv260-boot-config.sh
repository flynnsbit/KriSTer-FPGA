#!/bin/sh
# kv260-boot-config.sh - Safe quiet-boot (boot_debug=0|1) & video_mode boot.scr manager for KV260.
#
# Reads boot_debug (0=quiet HDMI boot, 1=verbose Linux logs on HDMI) and video_mode
# (720p60|1080p60|1440p60|4k30) from /media/fat/MiSTer.ini.
#
# Safety guarantees:
#   - ALWAYS keeps serial console (console=${z86_console}) intact for recovery
#   - Always preserves boot.scr.orig & boot.scr.uimg.orig (never overwritten)
#   - Verifies U-Boot legacy header magic + header CRC32 + data CRC32 before installing
#   - Supports --dry-run for shift-left host testing
#
# Usage: kv260-boot-config.sh [--status | --apply | --dry-run]

set -eu

ACTION="${1:---status}"
FAT_ROOT="${KV260_FAT_ROOT:-}"
INI_FILE="${FAT_ROOT}/media/fat/MiSTer.ini"
BOOT_DEV="${KV260_BOOT_DEV:-/dev/mmcblk1p1}"
MKIMAGE_BIN="${KV260_MKIMAGE:-/usr/local/bin/kv260-mkimage}"
[ -x "$MKIMAGE_BIN" ] || MKIMAGE_BIN="kv260-mkimage"

ini_val() {
    local key="$1" def="$2"
    [ -r "$INI_FILE" ] || { printf '%s' "$def"; return; }
    awk -v k="$key" -v d="$def" '
        BEGIN { cur="MiSTer"; found=0 }
        {
            s=$0; sub(/^[ \t\r]+/, "", s); sub(/[ \t\r]+$/, "", s)
            if (s=="" || substr(s,1,1)=="#" || substr(s,1,1)==";") next
            if (substr(s,1,1)=="[") {
                rb=index(s,"]"); if (rb>1) cur=substr(s,2,rb-2); next
            }
            eq=index(s,"=")
            if (eq>1 && tolower(cur)=="mister") {
                kk=substr(s,1,eq-1); vv=substr(s,eq+1)
                sub(/[ \t]+$/, "", kk); sub(/^[ \t]+/, "", vv)
                sub(/[ \t]+[;#].*$/, "", vv)
                if (tolower(kk)==tolower(k)) { val=vv; found=1 }
            }
        }
        END { print (found ? val : d) }
    ' "$INI_FILE"
}

BOOT_DEBUG=$(ini_val "boot_debug" "0")
VIDEO_MODE=$(ini_val "video_mode" "1080p60")

case "$VIDEO_MODE" in
    720p60)  DRM_MODE="1280x720@60e" ;;
    1440p60) DRM_MODE="2560x1440@60e" ;;
    4k30)    DRM_MODE="3840x2160@30e" ;;
    1080p60|*) DRM_MODE="1920x1080@60e" ;;
esac

if [ "$BOOT_DEBUG" = "1" ]; then
    HDMI_ARGS="console=tty1 fbcon=font:TER16x32 loglevel=6"
else
    HDMI_ARGS="quiet loglevel=0 vt.global_cursor_default=0 logo.nologo"
fi

generate_boot_cmd() {
    sed -e "s|__HDMI_ARGS__|${HDMI_ARGS}|g" -e "s|__DRM_MODE__|${DRM_MODE}|g" <<'EOF'
# Universal z86/KV260 MiSTer SD boot script (managed by kv260-boot-config.sh)
# Serial console (${z86_console}) is ALWAYS preserved for recovery.
test -n "${devnum}" || setenv devnum 0
test -n "${distro_bootpart}" || setenv distro_bootpart 1
setenv z86_dtb zynqmp-zcu104-revC.dtb
setenv z86_console "ttyPS0,115200"
setenv z86_root "/dev/mmcblk0p2"
if test "${devnum}" = "1" || test -n "${card1_name}"; then
    setenv z86_dtb zynqmp-smk-k26-revA-sck-kv-g-revB.dtb
    if test "${card1_rev}" = "A" || test "${card1_rev}" = "Z"; then
        setenv z86_dtb zynqmp-smk-k26-revA-sck-kv-g-revA.dtb
    fi
    setenv z86_console "ttyPS1,115200"
    setenv z86_root "/dev/mmcblk1p2"
fi
if part uuid mmc ${devnum}:2 z86_rootuuid; then
    setenv z86_root "PARTUUID=${z86_rootuuid}"
fi
setenv bootargs "root=${z86_root} rw rootwait earlycon console=${z86_console} __HDMI_ARGS__ audit=0 clk_ignore_unused uio_pdrv_genirq.of_id=generic-uio cma=800M video=DP-1:__DRM_MODE__"
echo "z86/KV260 MiSTer boot: mmc${devnum}:${distro_bootpart} dtb=${z86_dtb} root=${z86_root}"
load mmc ${devnum}:${distro_bootpart} ${kernel_addr_r} Image
load mmc ${devnum}:${distro_bootpart} ${fdt_addr_r} ${z86_dtb}
booti ${kernel_addr_r} - ${fdt_addr_r}
EOF
}

case "$ACTION" in
    --status)
        echo "================================================================"
        echo "  KV260 Boot Configuration Status"
        echo "================================================================"
        echo "MiSTer.ini boot_debug : ${BOOT_DEBUG} ($([ "$BOOT_DEBUG" = "1" ] && echo "VERBOSE HDMI logs" || echo "QUIET HDMI boot"))"
        echo "MiSTer.ini video_mode : ${VIDEO_MODE} -> video=DP-1:${DRM_MODE}"
        if [ -r /proc/cmdline ]; then
            echo "Active /proc/cmdline  :"
            echo "  $(cat /proc/cmdline)"
        fi
        ;;
    --dry-run)
        TMP_CMD="/tmp/kv260_boot_$$.cmd"
        TMP_SCR="/tmp/kv260_boot_$$.scr"
        trap 'rm -f "$TMP_CMD" "$TMP_SCR"' EXIT
        generate_boot_cmd > "$TMP_CMD"
        echo "=== Generated boot.cmd (boot_debug=${BOOT_DEBUG}, video_mode=${VIDEO_MODE}) ==="
        cat "$TMP_CMD"
        if command -v "$MKIMAGE_BIN" >/dev/null 2>&1 || [ -x "$MKIMAGE_BIN" ]; then
            "$MKIMAGE_BIN" -n "KV260 MiSTer Boot" -d "$TMP_CMD" "$TMP_SCR"
            "$MKIMAGE_BIN" --verify "$TMP_SCR"
        fi
        ;;
    --apply)
        TMP_CMD="/tmp/kv260_boot_$$.cmd"
        TMP_SCR="/tmp/kv260_boot_$$.scr"
        MNT_DIR="/tmp/kv260_boot_mnt_$$"
        cleanup() {
            umount "$MNT_DIR" 2>/dev/null || true
            rmdir "$MNT_DIR" 2>/dev/null || true
            rm -f "$TMP_CMD" "$TMP_SCR"
        }
        trap cleanup EXIT

        generate_boot_cmd > "$TMP_CMD"
        "$MKIMAGE_BIN" -n "KV260 MiSTer Boot" -d "$TMP_CMD" "$TMP_SCR"
        "$MKIMAGE_BIN" --verify "$TMP_SCR"

        mkdir -p "$MNT_DIR"
        mount "$BOOT_DEV" "$MNT_DIR"
        [ -f "$MNT_DIR/boot.scr.orig" ] || cp -a "$MNT_DIR/boot.scr" "$MNT_DIR/boot.scr.orig"
        [ -f "$MNT_DIR/boot.scr.uimg.orig" ] || [ ! -f "$MNT_DIR/boot.scr.uimg" ] || cp -a "$MNT_DIR/boot.scr.uimg" "$MNT_DIR/boot.scr.uimg.orig"

        cp "$TMP_SCR" "$MNT_DIR/boot.scr.new"
        "$MKIMAGE_BIN" --verify "$MNT_DIR/boot.scr.new"
        mv -f "$MNT_DIR/boot.scr.new" "$MNT_DIR/boot.scr"
        if [ -f "$MNT_DIR/boot.scr.uimg" ]; then
            cp "$MNT_DIR/boot.scr" "$MNT_DIR/boot.scr.uimg"
        fi
        sync

        # Also configure /etc/init.d/rcS quiet wrapper (preserving /etc/init.d/rcS.orig)
        if [ -f /etc/init.d/rcS ]; then
            [ -f /etc/init.d/rcS.orig ] || cp -a /etc/init.d/rcS /etc/init.d/rcS.orig
            cat > /etc/init.d/rcS <<'RCS_EOF'
#!/bin/sh
# KV260 MiSTer rcS wrapper: honors boot_debug=0|1 in /media/fat/MiSTer.ini
DEBUG=0
if [ -r /media/fat/MiSTer.ini ]; then
    if grep -qiE '^[[:space:]]*boot_debug[[:space:]]*=[[:space:]]*(1|true|yes|on)' /media/fat/MiSTer.ini; then
        DEBUG=1
    fi
fi
if [ "$DEBUG" = "1" ]; then
    exec /etc/init.d/rcS.orig "$@"
else
    mkdir -p /var/log
    exec /etc/init.d/rcS.orig "$@" >/var/log/kv260-boot.log 2>&1
fi
RCS_EOF
            chmod 755 /etc/init.d/rcS
        fi
        echo "Applied boot config: boot_debug=${BOOT_DEBUG}, video=DP-1:${DRM_MODE} (takes effect on next reboot)."
        ;;
    *)
        echo "Usage: $0 [--status | --apply | --dry-run]" >&2
        exit 2
        ;;
esac
