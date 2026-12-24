#!/bin/sh
# update_cores.sh - MiSTer update_all-style manifest-driven core & platform updater for KV260.
#
# Config: /media/fat/config/updater.conf (defaults to flynnsbit/dirtfox-kv260)
# Features:
#   - Supports --dry-run, --check, --apply
#   - SHA256 verification before installing any artifact
#   - Atomic backup to /media/fat/saves/updater_backups/ + automatic rollback on failure
#
# Usage: update_cores.sh [--dry-run | --check | --apply]

set -eu

ACTION="${1:---check}"
FAT_ROOT="${KV260_FAT_ROOT:-}"
FAT_DIR="${FAT_ROOT}/media/fat"
CONF="${FAT_DIR}/config/updater.conf"
BACKUP_DIR="${FAT_DIR}/saves/updater_backups"

REPO_OWNER="flynnsbit"
REPO_NAME="dirtfox-kv260"
REPO_BRANCH="main"
MANIFEST_URL=""

if [ -r "$CONF" ]; then
    # shellcheck disable=SC1090
    . "$CONF"
fi

if [ -z "$MANIFEST_URL" ]; then
    MANIFEST_URL="https://raw.githubusercontent.com/${REPO_OWNER}/${REPO_NAME}/${REPO_BRANCH}/platform/manifests/release_manifest.json"
fi

echo "================================================================"
echo "  KV260 MiSTer Platform - Core & Platform Updater"
echo "================================================================"
echo "Mode     : ${ACTION}"
echo "Repo     : ${REPO_OWNER}/${REPO_NAME} (${REPO_BRANCH})"
echo "Manifest : ${MANIFEST_URL}"

fetch_url() {
    local url="$1" out="$2"
    if command -v curl >/dev/null 2>&1; then
        curl -fsSL --connect-timeout 10 "$url" -o "$out"
    elif command -v wget >/dev/null 2>&1; then
        wget -q -T 10 -O "$out" "$url"
    else
        echo "ERROR: neither curl nor wget is installed." >&2
        return 1
    fi
}

verify_sha256() {
    local file="$1" want="$2"
    [ -z "$want" ] && return 0
    local got=""
    if command -v sha256sum >/dev/null 2>&1; then
        got=$(sha256sum "$file" | awk '{print $1}')
    else
        echo "WARNING: sha256sum unavailable; skipping hash check."
        return 0
    fi
    if [ "$got" != "$want" ]; then
        echo "ERROR: SHA256 mismatch on $file (want=$want, got=$got)" >&2
        return 1
    fi
    return 0
}

if [ "$ACTION" = "--dry-run" ]; then
    echo ""
    echo "[dry-run] Installed local .kvcore manifests in ${FAT_DIR}/cores/:"
    ls -1 "${FAT_DIR}/cores"/*.kvcore 2>/dev/null || echo "  (none)"
    echo "[dry-run] Would fetch manifest from ${MANIFEST_URL}, verify SHA256, back up to ${BACKUP_DIR}, and install atomically."
    echo "[dry-run] OK — no files modified."
    exit 0
fi

TMP_DIR="/tmp/kv260_updater_$$"
trap 'rm -rf "$TMP_DIR"' EXIT
mkdir -p "$TMP_DIR" "$BACKUP_DIR"

echo ""
echo "Checking remote release manifest..."
if ! fetch_url "$MANIFEST_URL" "$TMP_DIR/manifest.txt" 2>/dev/null; then
    echo "Remote manifest not published yet (or offline): ${MANIFEST_URL}"
    echo "Local cores remain intact:"
    ls -1 "${FAT_DIR}/cores"/*.kvcore 2>/dev/null || echo "  (none)"
    exit 0
fi

echo "Fetched remote manifest ($(wc -c < "$TMP_DIR/manifest.txt") bytes)."
if [ "$ACTION" = "--check" ]; then
    echo "Run 'update_cores.sh --apply' to download and install updates."
    exit 0
fi

# Apply mode: manifest lines of format: <rel_url> <sha256> <dest_rel_under_fat>
TS=$(date '+%Y%m%d_%H%M%S')
BK="${BACKUP_DIR}/backup_${TS}"
mkdir -p "$BK"
while read -r rel_url sha dest_rel; do
    case "$rel_url" in ""|#*) continue ;; esac
    dst="${FAT_DIR}/${dest_rel}"
    stage="$TMP_DIR/$(basename "$dest_rel")"
    url="https://raw.githubusercontent.com/${REPO_OWNER}/${REPO_NAME}/${REPO_BRANCH}/${rel_url}"
    echo "Downloading ${rel_url}..."
    if ! fetch_url "$url" "$stage" || ! verify_sha256 "$stage" "$sha"; then
        echo "Update failed; rolling back from ${BK}..." >&2
        cp -a "$BK"/. "${FAT_DIR}/" 2>/dev/null || true
        exit 1
    fi
    if [ -f "$dst" ]; then
        mkdir -p "$BK/$(dirname "$dest_rel")"
        cp -a "$dst" "$BK/${dest_rel}"
    fi
    mkdir -p "$(dirname "$dst")"
    mv -f "$stage" "$dst"
    echo "  Updated ${dest_rel}"
done < "$TMP_DIR/manifest.txt"
echo "Update complete."
