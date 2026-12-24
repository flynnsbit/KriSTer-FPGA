#!/bin/sh
# nvram_backup.sh - Timestamped backup, list, and restore for /media/fat/config/nvram/.
set -u

FAT_ROOT="${KV260_FAT_ROOT:-}"
NVRAM_DIR="${FAT_ROOT}/media/fat/config/nvram"
BACKUP_DIR="${FAT_ROOT}/media/fat/saves/nvram_backups"
ACTION="${1:-backup}"

echo "================================================================"
echo "  KV260 MiSTer Platform - NVRAM Backup & Restore"
echo "================================================================"

mkdir -p "$NVRAM_DIR" "$BACKUP_DIR"

case "$ACTION" in
    list)
        echo "Existing backups in ${BACKUP_DIR}:"
        ls -lh "$BACKUP_DIR"/nvram_*.tar.gz 2>/dev/null || echo "  (none yet)"
        ;;
    restore)
        ARCHIVE="${2:-}"
        if [ -z "$ARCHIVE" ]; then
            ARCHIVE=$(ls -t "$BACKUP_DIR"/nvram_*.tar.gz 2>/dev/null | head -n 1)
        fi
        if [ -z "$ARCHIVE" ] || [ ! -r "$ARCHIVE" ]; then
            echo "No NVRAM backup archive found to restore."
            exit 1
        fi
        gzip -dc "$ARCHIVE" | tar -xf - -C "$NVRAM_DIR"
        echo "Restored ${ARCHIVE} -> ${NVRAM_DIR}"
        ;;
    backup|*)
        TS=$(date '+%Y%m%d_%H%M%S')
        OUT="${BACKUP_DIR}/nvram_${TS}.tar.gz"
        tar -cf - -C "$NVRAM_DIR" . | gzip > "$OUT"
        SZ=$(wc -c < "$OUT" 2>/dev/null || echo 0)
        echo "Created NVRAM snapshot:"
        echo "  File : ${OUT}"
        echo "  Size : ${SZ} bytes"
        echo ""
        echo "Recent snapshots:"
        ls -lht "$BACKUP_DIR"/nvram_*.tar.gz 2>/dev/null | head -n 5
        ;;
esac
echo "================================================================"
