#!/bin/sh
# network_smb.sh - Mount/unmount/status for SMB/CIFS ROM shares (/media/fat/config/smb.conf).
set -u

FAT_ROOT="${KV260_FAT_ROOT:-}"
CONF="${FAT_ROOT}/media/fat/config/smb.conf"
ACTION="${1:-status}"

echo "================================================================"
echo "  KV260 MiSTer Platform - SMB / CIFS ROM Share Helper"
echo "================================================================"

if [ ! -f "$CONF" ]; then
    echo "No SMB configuration found at ${CONF}."
    echo "To configure a NAS ROM share:"
    echo "  cp /media/fat/config/smb.conf.example /media/fat/config/smb.conf"
    echo "  vi /media/fat/config/smb.conf"
    exit 0
fi

# shellcheck disable=SC1090
. "$CONF"

SMB_SERVER="${SMB_SERVER:-}"
SMB_SHARE="${SMB_SHARE:-}"
SMB_MOUNT="${SMB_MOUNT:-/media/fat/games/network}"
SMB_USER="${SMB_USER:-guest}"
SMB_PASS="${SMB_PASS:-}"
SMB_VERS="${SMB_VERS:-3.0}"

echo "Server : //${SMB_SERVER}/${SMB_SHARE}"
echo "Mount  : ${SMB_MOUNT}"
echo "User   : ${SMB_USER} (SMB v${SMB_VERS})"

if ! grep -qw cifs /proc/filesystems 2>/dev/null; then
    echo ""
    echo "Status : Kernel CIFS filesystem is not loaded in this Buildroot kernel."
    echo "Next   : Enable CONFIG_CIFS=y + cifs-utils (mount.cifs) in KV260 image."
    exit 0
fi

case "$ACTION" in
    mount)
        mkdir -p "$SMB_MOUNT"
        opts="vers=${SMB_VERS},ro"
        if [ "$SMB_USER" = "guest" ]; then
            opts="${opts},guest"
        else
            opts="${opts},username=${SMB_USER},password=${SMB_PASS}"
        fi
        mount -t cifs "//${SMB_SERVER}/${SMB_SHARE}" "$SMB_MOUNT" -o "$opts"
        echo "Mounted //${SMB_SERVER}/${SMB_SHARE} -> ${SMB_MOUNT}"
        ;;
    unmount|umount)
        umount "$SMB_MOUNT" && echo "Unmounted ${SMB_MOUNT}"
        ;;
    status|*)
        if mount | grep -q " on ${SMB_MOUNT} "; then
            echo "Status : MOUNTED"
            ls -la "$SMB_MOUNT" | head -n 15
        else
            echo "Status : NOT MOUNTED (run: network_smb.sh mount)"
        fi
        ;;
esac
