#!/bin/bash
set -u
NAME=$1; export GAME_CMD=$2; export TIMELINE=$3
export PL0_REG=${4:-0x01010F00} CLOCK_HZ=${5:-99999000} LABEL=${6:-100} AUDIO_WIZ_REG0=${7:-0x036b0a01} AUDIO_WIZ_REG2=${8:-0x0000fa2c}
P8=/home/flynnsbit/voodoo-stage/phase8_games
export TMPDIR=$P8/tmp; mkdir -p $TMPDIR $P8/runs
exec 9>/tmp/kv260-board.lock
if ! flock -w 60 9; then echo LOCK_TIMEOUT; exit 3; fi
echo "LOCK_ACQUIRED $(date '+%F %T %Z')"
KV=${KV:-root@192.168.1.248}
SSH="ssh -o BatchMode=yes -o StrictHostKeyChecking=no -o ConnectTimeout=5"
source "$P8/kv260_core_guard.sh"
if ! kv260_preflight_check "$KV" "$SSH"; then echo "PREFLIGHT_ABORT"; echo "LOCK_RELEASED"; exit 6; fi
OV=$($SSH "$KV" 'ls /sys/kernel/config/device-tree/overlays/; for p in /proc/[0-9]*; do c=$(cat $p/comm 2>/dev/null); case "$c" in voodoo_daemon*|z86-run*|nbd_client*|z86-drm*|ag_gc*) echo "PROC $c";; esac; done')
if [ -n "$OV" ]; then echo "BOARD_BUSY: $OV"; echo "LOCK_RELEASED"; exit 5; fi
export RUN_DIR=${RUN_DIR:-$P8/runs/$NAME}
rc=0
$P8/run_game_v8.sh || rc=$?
echo "RUN_EXIT=$rc $(date '+%F %T %Z')"
kv260_postflight_verify "$KV" "$SSH" || true
echo "LOCK_RELEASED $(date '+%F %T %Z')"
exit $rc
