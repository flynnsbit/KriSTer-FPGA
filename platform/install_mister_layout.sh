#!/bin/sh
# install_mister_layout.sh - Non-destructive /media/fat/ setup for KV260 MiSTer Platform.
#
# Creates the standard MiSTer directory hierarchy, default MiSTer.ini (if absent),
# drop-in .kvcore manifests, smb.conf.example, and first-party Scripts/*.sh without
# overwriting user customizations or existing game/save data.
#
# Usage: install_mister_layout.sh [src_platform_dir] [target_root_prefix]

set -eu

SRC_DIR="${1:-$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)}"
ROOT_PREFIX="${2:-}"
FAT="${ROOT_PREFIX}/media/fat"

echo "Setting up MiSTer layout under ${FAT} ..."

for d in     _Arcade     _Computer     _Console     _Utility     cores     config     config/nvram     config/nvram/dirtfox     config/nvram/z86_pc     config/inputs     games     saves     savestates     Scripts     wallpapers
do
    mkdir -p "${FAT}/${d}"
done

# Default MiSTer.ini (only if absent, preserves user settings)
if [ ! -f "${FAT}/MiSTer.ini" ]; then
    cat > "${FAT}/MiSTer.ini" <<'EOF'
# KV260 MiSTer Platform Configuration
[MiSTer]
bootcore=none
bootcore_timeout=0
menu_theme=mister
audio_mode=split
video_mode=1080p60
aspect_ratio=auto
boot_debug=0
smb_enabled=0

[dirtfox]
audio_mode=split
lan_mode=local2p
lan_port=15101
lan_room=dirtfox
reconfig_cab1=0

[z86_pc]
ram_mb=64
EOF
    echo "  Created default ${FAT}/MiSTer.ini"
else
    echo "  Preserved existing ${FAT}/MiSTer.ini"
fi

# SMB template (no hardcoded IPs or secrets)
if [ ! -f "${FAT}/config/smb.conf.example" ]; then
    cat > "${FAT}/config/smb.conf.example" <<'EOF'
# Copy to /media/fat/config/smb.conf and fill in your local NAS details.
# Never commit credentials or private LAN IPs to git.
SMB_SERVER="YOUR_NAS_HOSTNAME_OR_IP"
SMB_SHARE="mister"
SMB_MOUNT="/media/fat/games/network"
SMB_USER="guest"
SMB_PASS=""
SMB_VERS="3.0"
EOF
fi

# Updater config template
if [ ! -f "${FAT}/config/updater.conf.example" ]; then
    cat > "${FAT}/config/updater.conf.example" <<'EOF'
# Copy to /media/fat/config/updater.conf to customize the core updater source.
REPO_OWNER="flynnsbit"
REPO_NAME="dirtfox-kv260"
REPO_BRANCH="main"
EOF
fi

# Install drop-in .kvcore manifests
if [ -d "${SRC_DIR}/manifests" ]; then
    for mf in "${SRC_DIR}/manifests"/*.kvcore; do
        [ -f "$mf" ] || continue
        base=$(basename "$mf")
        cp "$mf" "${FAT}/cores/${base}"
        echo "  Installed manifest: cores/${base}"
    done
fi

# Install first-party utility scripts
if [ -d "${SRC_DIR}/scripts" ]; then
    for sc in "${SRC_DIR}/scripts"/*.sh; do
        [ -f "$sc" ] || continue
        base=$(basename "$sc")
        cp "$sc" "${FAT}/Scripts/${base}"
        chmod +x "${FAT}/Scripts/${base}"
        echo "  Installed script: Scripts/${base}"
    done
fi

echo "Done. MiSTer layout ready at ${FAT}"
