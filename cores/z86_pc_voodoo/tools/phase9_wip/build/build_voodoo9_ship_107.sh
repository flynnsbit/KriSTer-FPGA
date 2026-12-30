#!/usr/bin/env bash
set -uo pipefail
export TMPDIR=/data/misterplex/voodoo-phase9-work/tmp
export LD_LIBRARY_PATH=/data/misterplex/compat-lib:${LD_LIBRARY_PATH:-}
export PATH="/data/misterplex/Xilinx/Vivado/2024.1/xsct-trim/bin:$PATH"
mkdir -p "$TMPDIR"
W=/data/misterplex/voodoo-phase9-work/rtl_v9_fast
RUN=voodoo9_ship_107
LOG=/data/misterplex/voodoo-phase9-work/builds/${RUN}.log
OUT=$W/.build/kv260/$RUN
VV=/data/misterplex/Xilinx/Vivado/2024.1/bin/vivado
BG=/data/misterplex/Xilinx/Vivado/2024.1/bin/bootgen
BUNDLE=/data/misterplex/voodoo-phase9-work/${RUN}_bundle

echo "$(date +%F_%T) waiter start pid $$ ($RUN CLK=107)" > "$LOG"
flock /tmp/kv260-vivado-ag.lock flock /tmp/vivado-build.lock bash -c "
  set -uo pipefail
  export TMPDIR=/data/misterplex/voodoo-phase9-work/tmp
  export LD_LIBRARY_PATH=/data/misterplex/compat-lib:\${LD_LIBRARY_PATH:-}
  export PATH=/data/misterplex/Xilinx/Vivado/2024.1/xsct-trim/bin:\$PATH
  echo \"\$(date +%F_%T) both locks acquired\" >> \"$LOG\"
  rm -rf \"$OUT\"
  cd \"$W/boards/kv260\"
  make bitstream VIVADO=\"$VV\" BOOTGEN=\"$BG\" RUN=\"$RUN\" CLOCK=107 \
       SYNTH_STRATEGY=\"Vivado Synthesis Defaults\" \
       IMPL_STRATEGY=\"Performance_ExplorePostRoutePhysOpt\" \
       DEFINES=\"Z86_PROFILE_2W\" >> \"$LOG\" 2>&1
  rc=\$?
  echo \"\$(date +%F_%T) BUILD_DONE rc=\$rc\" >> \"$LOG\"
  exit \$rc
"
rc=$?
echo "=== ${RUN} SUMMARY (rc=$rc) ==="
B="$OUT/platform/build"
grep -E "CLB LUTs|LUT as Logic|LUT as Memory|CLB Registers|CLB |Block RAM Tile|URAM|DSPs" "$B/utilization_summary.rpt" 2>/dev/null | head -n 14 || true
grep -A 6 "Design Timing Summary" "$B/timing_summary.rpt" 2>/dev/null | tail -n 5 || true
if [ $rc -eq 0 ]; then
  mkdir -p "$BUNDLE"
  BIT_BIN=$(find "$OUT" -maxdepth 4 -name "z86_pc.bit.bin" | head -n 1)
  if [ -z "$BIT_BIN" ]; then
    BIT_RAW=$(find "$OUT" -maxdepth 6 -name "z86_platform_wrapper.bit" | head -n 1)
    printf 'all:\n{\n  [destination_device = pl] %s\n}\n' "$BIT_RAW" > "$BUNDLE/bit.bif"
    "$BG" -image "$BUNDLE/bit.bif" -arch zynqmp -o "$BUNDLE/z86_pc.bit.bin" -w
  else
    cp "$BIT_BIN" "$BUNDLE/z86_pc.bit.bin"
  fi
  DTSO=$(find "$OUT" -maxdepth 4 -name "z86_pc.dtso" | head -n 1)
  dtc -O dtb -o "$BUNDLE/z86_pc.dtbo" -b 0 -@ "$DTSO"
  cp /data/misterplex/voodoo-phase9-work/daemon_v7/voodoo_daemon_live "$BUNDLE/voodoo_daemon_live"
  cp "$B/timing_summary.rpt" "$BUNDLE/TIMING.txt"
  cp "$B/utilization_summary.rpt" "$BUNDLE/UTIL.txt"
  sha256sum "$BUNDLE/z86_pc.bit.bin" "$BUNDLE/z86_pc.dtbo" "$BUNDLE/voodoo_daemon_live" > "$BUNDLE/SHA256SUMS.txt"
  echo "PACKAGED BUNDLE: $BUNDLE"
  cat "$BUNDLE/SHA256SUMS.txt"
fi
exit $rc
