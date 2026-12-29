#!/bin/bash
set -uo pipefail
P=/home/flynnsbit/voodoo-stage/phase8_games
B=$P/rtl_batch1
STAGE=$P/voodoo7_stage
LOG=$P/vivado_voodoo7_phase8.log
OUT=$B/.build/kv260/voodoo7_phase8
VV=/data/misterplex/Xilinx/Vivado/2024.1/bin/vivado
BG=/data/misterplex/Xilinx/Vivado/2024.1/bin/bootgen
export LD_LIBRARY_PATH=/data/misterplex/compat-lib:${LD_LIBRARY_PATH:-}
mkdir -p "$STAGE"
echo "$(date '+%F %T %Z') waiter start pid $$; waiting on kv260-vivado-ag.lock then vivado-build.lock" > "$LOG"
sha256sum /tmp/voodoo-phase5/stage/z86_pc.bit.bin > "$STAGE/golden_sha_before.txt" 2>&1

flock /tmp/kv260-vivado-ag.lock flock /tmp/vivado-build.lock bash -c '
  set -uo pipefail
  P=/home/flynnsbit/voodoo-stage/phase8_games
  B=$P/rtl_batch1
  STAGE=$P/voodoo7_stage
  LOG=$P/vivado_voodoo7_phase8.log
  OUT=$B/.build/kv260/voodoo7_phase8
  VV=/data/misterplex/Xilinx/Vivado/2024.1/bin/vivado
  BG=/data/misterplex/Xilinx/Vivado/2024.1/bin/bootgen
  export LD_LIBRARY_PATH=/data/misterplex/compat-lib:${LD_LIBRARY_PATH:-}
  echo "$(date "+%F %T %Z") both locks acquired" >> "$LOG"
  if pgrep -x vivado >/dev/null; then
    echo "$(date "+%F %T %Z") ABORT: vivado still running after locks acquired" >> "$LOG"
    pgrep -a -x vivado >> "$LOG"; exit 4
  fi
  if ps -eo args= | grep -v grep | grep -q "builds-ag"; then
    echo "$(date "+%F %T %Z") ABORT: builds-ag running" >> "$LOG"; exit 4
  fi
  rm -rf "$OUT"
  cd "$B/boards/kv260"
  echo "$(date "+%F %T %Z") starting make bitstream RUN=voodoo7_phase8 CLOCK=79" >> "$LOG"
  make bitstream VIVADO=$VV BOOTGEN=$BG RUN=voodoo7_phase8 CLOCK=79 >> "$LOG" 2>&1
  brc=$?
  echo "$(date "+%F %T %Z") bitstream rc=$brc" >> "$LOG"
  if [ $brc -eq 0 ]; then
    make package VIVADO=$VV BOOTGEN=$BG RUN=voodoo7_phase8 CLOCK=79 >> "$LOG" 2>&1
    prc=$?
    echo "$(date "+%F %T %Z") package rc=$prc" >> "$LOG"
  fi
  if [ -d "$OUT/package" ]; then cp -a "$OUT/package/." "$STAGE/"; fi
  cp -a "$OUT/manifest.json" "$STAGE/" 2>/dev/null || true
  for f in timing_summary.rpt utilization.rpt utilization_summary.rpt; do
    cp -a "$OUT/platform/build/$f" "$STAGE/" 2>/dev/null || true
  done
  sha256sum /tmp/voodoo-phase5/stage/z86_pc.bit.bin > "$STAGE/golden_sha_after.txt" 2>&1
  echo "$(date "+%F %T %Z") VOODOO7_BUILD_FINISHED bitstream_rc=$brc" >> "$LOG"
'
echo "$(date '+%F %T %Z') waiter exit rc=$?" >> "$LOG"
