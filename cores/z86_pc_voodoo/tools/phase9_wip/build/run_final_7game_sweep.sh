#!/usr/bin/env bash
# Final 7-game verification sweep on a timing-closed (WNS >= 0.000 ns) voodoo9 bundle.
# Usage: run_final_7game_sweep.sh <BUNDLE_DIR> <PL0_REG> <CLOCK_HZ> <CLOCK_TAG> <OUT_PREFIX>
set -uo pipefail
BUNDLE="${1:?bundle dir}"
PL0_REG="${2:?PL0_REG e.g. 0x01010D00}"
CLOCK_HZ="${3:?CLOCK_HZ e.g. 115383462}"
CLOCK_TAG="${4:?CLOCK_TAG e.g. 115}"
PREFIX="${5:?output prefix e.g. ship115}"

W=/data/misterplex/voodoo-phase9-work
P=/home/flynnsbit/voodoo-stage/phase8_games
KV="${KV:-root@192.168.1.15}"

# Verify bundle exists and has WNS >= 0.000 ns!
WNS=$(awk '/WNS\(ns\)/{getline; getline; print $1; exit}' "$BUNDLE/TIMING.txt")
WHS=$(awk '/WNS\(ns\)/{getline; getline; print $5; exit}' "$BUNDLE/TIMING.txt")
echo "=== FINAL SWEEP BUNDLE: $BUNDLE | PL0=$PL0_REG CLOCK_HZ=$CLOCK_HZ | WNS=$WNS ns WHS=$WHS ns ==="
if ! awk "BEGIN{exit !($WNS >= 0.0 && $WHS >= 0.0)}"; then
  echo "ABORT: Bundle is NOT timing-closed (WNS=$WNS, WHS=$WHS)!" >&2
  exit 1
fi

run_one() {
  local NAME="$1"
  local GAME="$2"
  local TL="$3"
  local EXTRA_ENV="$4"
  local SNAP_TIMES="$5"
  local R="$W/runs/${PREFIX}_${NAME}"
  echo ""
  echo "================================================================"
  echo "$(date +%F_%T) START ${PREFIX}_${NAME} ($GAME) TL=$TL"
  echo "================================================================"
  env BIT="$BUNDLE/z86_pc.bit.bin" \
      DTBO="$BUNDLE/z86_pc.dtbo" \
      DAEMON_BIN="$BUNDLE/voodoo_daemon_live" \
      UKBD_BIN="$W/tools/ukbd" \
      VOODOO_PHYS=0x4E000000 \
      ENABLE_LIVE_VGA=0 \
      KV="$KV" \
      RUN_DIR="$R" \
      POST_TIMELINE_WAIT=10 \
      $EXTRA_ENV \
      "$P/run_v8_locked.sh" "${PREFIX}_${NAME}" "$GAME" "$TL" "$PL0_REG" "$CLOCK_HZ" "$CLOCK_TAG" none none \
      > "${R}_console.log" 2>&1
  local rc=$?
  echo "$(date +%F_%T) END ${PREFIX}_${NAME} rc=$rc"
  if [ -f "$R/raw.mkv" ]; then
    for t in $SNAP_TIMES; do
      ffmpeg -y -loglevel error -ss "$t" -i "$R/raw.mkv" -frames:v 1 "$R/t${t}.png" 2>/dev/null || true
    done
    ffmpeg -y -loglevel error -i "$R/raw.mkv" -lavfi "showspectrumpic=s=1024x512:mode=combined:legend=1" "$R/spec.png" 2>/dev/null || true
  fi
  local PACE SUM DRET0 CDDA
  PACE=$(grep "pace:" "$R/daemon.log" 2>/dev/null | tail -n 1 || echo "no pace")
  SUM=$(grep "live: stopped" "$R/daemon.log" 2>/dev/null | tail -n 1 || echo "no stopped")
  DRET0=$(grep -c "dret=0 " "$R/z86.log" 2>/dev/null || echo "?")
  CDDA=$(grep "IDE1 CD sectors:" "$R/z86.log" 2>/dev/null | tail -n 1 || echo "")
  echo "RESULT ${PREFIX}_${NAME}: rc=$rc dret0=$DRET0 | $PACE"
  echo "  STOPPED: $SUM"
  [ -n "$CDDA" ] && echo "  CDDA: $CDDA"
}

# 1. Carmageddon FIRST to verify !swap_drained_q fix enters 3D city race live!
run_one carma CARMA3D "$P/tmp/tl_carma_race100_v2.txt" "" "140 175 210"
# 2. Stock-Glide Quake (QUAKETD demo1 969 frames)
run_one quaketd QUAKETD "$W/tmp/tl_quaketd_110.txt" "DUMP_SCR_AT_END=1" "75 100 125 135"
# 3. Descent II (3D mine)
run_one d2 D2_3DFX "$W/tmp/tl_d2_mine_v9.txt" "" "165 205 230"
# 4. Tomb Raider (Peru Caves)
run_one tomb TOMB3D "$P/tmp/tl_tomb_caves100.txt" "" "140 175 205"
# 5. Shadow Warrior (Dojo Level 1)
run_one sw SW3DFX "$W/tmp/tl_sw_3d_v9.txt" "" "150 180 205"
# 6. Furcol (3D Soccer Match)
run_one furcol FURCOL3D "$W/tmp/tl_furcol_match_v9g.txt" "POST_TIMELINE_WAIT=15" "145 205 225 245"
# 7. Blood 3D (Attract + Episode 1)
run_one blood BLOOD3D "$P/batch3_bundle/timelines/tl_blood_3d2.txt" "" "130 160 190"

echo ""
echo "=== ALL 7 GAMES SWEEP COMPLETE ($(date +%F_%T)) ==="
