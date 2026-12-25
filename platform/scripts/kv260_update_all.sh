#!/bin/sh
# kv260_update_all.sh - KV260-safe MiSTer ROM, BIOS & MRA downloader wrapper.
#
# Runs official MiSTer-devel/Downloader_MiSTer against /media/fat/downloader.ini
# to populate BIOSes (bios_db), Arcade MRAs (distribution_mister + jtcores),
# Arcade ROMs (arcade_roms_db), and Names.txt while protecting KV260's own
# Linux kernel, kv260-menu, kv260-webui, and Xilinx .bit.bin bitstreams.
#
# Usage:
#   kv260_update_all.sh [--status | --run | --all-arcade]
#   (Default when invoked with no args, e.g. from kv260-webui / kv260-menu: --run)

set -eu

MODE="${1:---run}"
FAT_DIR="${KV260_FAT_ROOT:-}/media/fat"
CONF_DIR="${FAT_DIR}/Scripts/.config/downloader"
LOG_FILE="${CONF_DIR}/last_run.log"
INI_FILE="${FAT_DIR}/downloader.ini"
DL_SCRIPT="${FAT_DIR}/Scripts/downloader.sh"

export PATH="/usr/local/bin:/usr/bin:/bin:/opt/python3/bin:${PATH:-}"
if [ -s /etc/ssl/certs/ca-certificates.crt ]; then
    export SSL_CERT_FILE="/etc/ssl/certs/ca-certificates.crt"
    export CURL_CA_BUNDLE="/etc/ssl/certs/ca-certificates.crt"
fi

mkdir -p "${CONF_DIR}" "${FAT_DIR}/_Arcade/mame" "${FAT_DIR}/games/mame"

# Ensure Top 10 Consoles + Top 10 Computers game directories exist
for d in \
    NES SNES MegaDrive GAMEBOY GBA TGFX16 SMS Atari2600 NEOGEO PSX \
    C64 Amiga Spectrum Apple-II AtariST MSX BBCMicro Amstrad CoCo2 AO486; do
    mkdir -p "${FAT_DIR}/games/${d}"
done

print_summary() {
    BIOS_CNT="$(find "${FAT_DIR}/games" -maxdepth 3 -type f \( -iname '*.rom' -o -iname '*.bin' -o -iname '*.lo' -o -iname '*.sfix' -o -iname '*.sp1' -o -iname '*.img' \) 2>/dev/null | wc -l | tr -d ' ')"
    MRA_CNT="$(find "${FAT_DIR}/_Arcade" -maxdepth 3 -type f -iname '*.mra' 2>/dev/null | wc -l | tr -d ' ')"
    ROM_CNT="$(find "${FAT_DIR}/games/mame" "${FAT_DIR}/_Arcade/mame" -maxdepth 2 -type f -iname '*.zip' 2>/dev/null | wc -l | tr -d ' ')"
    FREE_SP="$(df -h "${FAT_DIR}" 2>/dev/null | awk 'NR==2{print $4 " free (" $5 " used)"}')"
    echo "=== KV260 MiSTer Content Summary ==="
    echo "BIOS/boot files : ${BIOS_CNT}"
    echo "Arcade MRAs     : ${MRA_CNT}"
    echo "Arcade ROM zips : ${ROM_CNT}"
    echo "Disk space      : ${FREE_SP}"
    echo "Full log        : ${LOG_FILE}"
}

if [ "${MODE}" = "--status" ]; then
    print_summary
    exit 0
fi

# Sync clock if RTC is unset
if [ -x /usr/local/bin/kv260-sync-clock ]; then
    /usr/local/bin/kv260-sync-clock || true
fi

if [ ! -f "${DL_SCRIPT}" ]; then
    echo "ERROR: ${DL_SCRIPT} not found."
    exit 1
fi
if [ ! -f "${INI_FILE}" ]; then
    echo "ERROR: ${INI_FILE} not found."
    exit 1
fi

echo "KV260 MiSTer Downloader starting ($(date -u '+%Y-%m-%d %H:%M:%S UTC'))..."

TMP_INI=""
if [ "${MODE}" = "--all-arcade" ]; then
    TMP_INI="/tmp/kv260_downloader_all.ini"
    awk '/^\[arcade_roms_db\]/{in_ar=1} /^\[/ && !/^\[arcade_roms_db\]/{in_ar=0} !(in_ar && /^filter[[:space:]]*=/){print}' "${INI_FILE}" > "${TMP_INI}"
    export DOWNLOADER_INI_PATH="${TMP_INI}"
else
    export DOWNLOADER_INI_PATH="${INI_FILE}"
fi

# Run official MiSTer Downloader via bash, capturing full log to file
RC=0
/bin/bash "${DL_SCRIPT}" > "${LOG_FILE}" 2>&1 || RC=$?
[ -n "${TMP_INI}" ] && rm -f "${TMP_INI}"

# KV260 protection: remove any DE10-Nano ARM32 MiSTer binary or Cyclone V menu.rbf if essential tag forced them
rm -f "${FAT_DIR}/MiSTer" "${FAT_DIR}/menu.rbf" 2>/dev/null || true

# Symlink /media/fat/_Arcade/mame -> /media/fat/games/mame if needed for MRA tools
if [ -d "${FAT_DIR}/games/mame" ] && [ -d "${FAT_DIR}/_Arcade/mame" ] && [ -z "$(ls -A "${FAT_DIR}/_Arcade/mame" 2>/dev/null)" ]; then
    rmdir "${FAT_DIR}/_Arcade/mame" 2>/dev/null || true
    ln -sfn "${FAT_DIR}/games/mame" "${FAT_DIR}/_Arcade/mame"
fi

if [ "${RC}" -ne 0 ]; then
    echo "Downloader exited with code ${RC}. Tail of ${LOG_FILE}:"
    tail -n 25 "${LOG_FILE}" 2>/dev/null || true
    exit "${RC}"
fi

echo "Downloader completed cleanly (exit 0)."
print_summary
