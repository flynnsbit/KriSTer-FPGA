#!/bin/bash
# Fixed game runner integrating all 3 Phase 8 blocker fixes (UNVERIFIED ON HARDWARE):
#   Blocker 1: Uses fixed/boot1.rom (32 KiB L1D-evict + CLI bank-clear stub at 0x0814)
#              and supports COW overlays via NBD_EXTRA (e.g. furcol_setup_nosound.cfg).
#   Blocker 2: Uses fixed/z86-run with IDE1 ATAPI + IMGSET (0xFA) connected to
#              fixed/cd_server.py serving /data/misterplex/z486-vhd/cd (read-only).
#   Blocker 3: Uses fixed/voodoo_daemon_live (clears stale voodoo_active/fbiInit0 +
#              initializes live_shown=-1), zeroes 0x5F0000C8/0x5F000100 before launch,
#              uses fixed/nbd_server_cow_multi.py (SIGUSR1 keepalive dump) with
#              fixed/scr_dump.com preloaded at /DOS/ASSIGN.COM (0xb05c00), installs
#              fixed/dump_vga with chmod +x, and optionally enables live PL 1080p60
#              DOS VGA on HDMI VID1 via fixed/enable_dp_live_vga_and_audio.sh.
set -uo pipefail

KV=${KV:-root@192.168.1.248}
SSH="ssh -o BatchMode=yes -o StrictHostKeyChecking=no -o ConnectTimeout=8"
B=${BUNDLE_DIR:-/home/flynnsbit/voodoo-stage/phase8_games/voodoo8_100_bundle}
BIT_FILE=${BIT:-$B/z86_pc.bit.bin}
DTBO_FILE=${DTBO:-$B/z86_pc.dtbo}
LIMA_TGZ=${LIMA_TGZ:-$B/voodoo-lima-pkg.tgz}
[ -r "$LIMA_TGZ" ] || LIMA_TGZ=/home/flynnsbit/voodoo-stage/phase8_games/voodoo8_100_bundle/voodoo-lima-pkg.tgz
[ -r "$BIT_FILE" ] || { echo "MISSING_BIT: $BIT_FILE"; exit 2; }
[ -r "$DTBO_FILE" ] || { echo "MISSING_DTBO: $DTBO_FILE"; exit 2; }
F=/home/flynnsbit/voodoo-stage/phase8_games/fixed
CD_DIR=${CD_DIR:-/data/misterplex/z486-vhd/cd}
CD_PORT=${CD_PORT:-10810}
HOST_IP=${HOST_IP:-192.168.1.13}
NBD_PORT=${NBD_PORT:-10809}
ENABLE_LIVE_VGA=${ENABLE_LIVE_VGA:-1}
VOODOO_PHYS=${VOODOO_PHYS:-0x5F000000}
DUMP_SCR_AT_END=${DUMP_SCR_AT_END:-0}   # set 1 to type ASSIGN before exit when at DOS prompt
BOOT1_ROM=${BOOT1_ROM:-$F/boot1.rom}
Z86_BIN=${Z86_BIN:-/home/flynnsbit/voodoo-stage/phase8_games/voodoo8_100_bundle/z86-run}
DAEMON_BIN=${DAEMON_BIN:-$F/voodoo_daemon_live}
DUMPVGA_BIN=${DUMPVGA_BIN:-$F/dump_vga}
UKBD_BIN=${UKBD_BIN:-/data/misterplex/voodoo-phase9-work/tools/ukbd}
[ -x "$UKBD_BIN" ] || UKBD_BIN=/tmp/voodoo-phase5/stage/ukbd
# Hard safety guard: never allow an invalid PL0_REG (must be 0x01xxxxxx with CLKACT=1)
# to gate PL0 clock off before PL AXI accesses, which hangs ZynqMP FPD and triggers WDT reset.
case "${PL0_REG:-0x01010F00}" in
  0x01[0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F]) ;;
  *) echo "FATAL: invalid PL0_REG='${PL0_REG:-}' (must match 0x01xxxxxx with CLKACT=1)"; exit 2 ;;
esac
NBD_SRV=${NBD_SRV:-$F/nbd_server_cow_multi.py}

R=${RUN_DIR:?}
GAME_CMD=${GAME_CMD:?}
TIMELINE=${TIMELINE:?}
[ -r "$TIMELINE" ] || { echo "MISSING_TIMELINE: $TIMELINE"; exit 2; }
POST_TIMELINE_WAIT=${POST_TIMELINE_WAIT:-5}
mkdir -p "$R"; rm -f "$R"/*.log "$R"/*.txt "$R"/*.sha256 "$R"/*.mkv
NBD_PID=""; CD_PID=""; FF_PID=""; UART_PID=""
[ -r /home/flynnsbit/voodoo-stage/phase8_games/kv260_core_guard.sh ] && source /home/flynnsbit/voodoo-stage/phase8_games/kv260_core_guard.sh
if declare -F kv260_start_uart_log >/dev/null 2>&1; then
  UART_PID=$(kv260_start_uart_log "$R/uart.log")
fi

teardown() {
  echo "=== TEARDOWN ==="
  if [ -n "$FF_PID" ] && kill -0 "$FF_PID" 2>/dev/null; then kill -INT "$FF_PID" 2>/dev/null; sleep 3; kill -TERM "$FF_PID" 2>/dev/null; fi
  $SSH "$KV" bash -s << 'KVTD' || true
    set +e
    # Stop z86-run FIRST while voodoo_daemon_live is still draining the ring so
    # ring-full backpressure during teardown never looks like a CPU dret=0 stall.
    for pf in z86.pid ukbd.pid nbd_client.pid fifo_holder.pid; do [ -f "/tmp/v5n/$pf" ] && kill $(cat "/tmp/v5n/$pf") 2>/dev/null; done
    sleep 2
    for pf in daemon.pid; do [ -f "/tmp/v5n/$pf" ] && kill -INT $(cat "/tmp/v5n/$pf") 2>/dev/null; done
    sleep 2
    pkill -f "voodoo_daemon_live|z86-run|nbd_client|ukbd" 2>/dev/null
    sleep 1
    [ -x /tmp/v5n/enable_dp_live_vga_and_audio.sh ] && /tmp/v5n/enable_dp_live_vga_and_audio.sh --restore 2>/dev/null || true
    devmem 0xFD4A0300 32 0x00000000 2>/dev/null
    devmem 0xFD4AB070 32 0x00000054 2>/dev/null
    devmem 0xFD4AB120 32 0x00000007 2>/dev/null
    devmem 0xFD4ACC00 32 0x00000000 2>/dev/null
    devmem 0xFF5E00C0 32 0x01010F00 2>/dev/null
    echo "pl0_ref_ctrl_restored=$(devmem 0xFF5E00C0 32)"
    if lsmod | grep -q z86_uio; then rmmod z86_uio 2>&1; fi
    if [ -d /sys/kernel/config/device-tree/overlays/z86-pc ]; then rmdir /sys/kernel/config/device-tree/overlays/z86-pc 2>&1; fi
    echo /lib/firmware > /sys/module/firmware_class/parameters/path
    echo "overlays=$(ls /sys/kernel/config/device-tree/overlays/) watchdog=$(pgrep -f /sbin/watchdog || echo NONE)"
KVTD
  $SSH "$KV" 'cat /tmp/v5n/daemon_5q1.log' > "$R/daemon.log" 2>/dev/null || true
  $SSH "$KV" 'cat /tmp/v5n/z86_5q1.log' > "$R/z86.log" 2>/dev/null || true
  $SSH "$KV" 'cat /tmp/v5n/ukbd.log' > "$R/ukbd.log" 2>/dev/null || true
  if [ -n "$NBD_PID" ] && kill -0 "$NBD_PID" 2>/dev/null; then
    kill -USR1 "$NBD_PID" 2>/dev/null; sleep 1
    kill -TERM "$NBD_PID" 2>/dev/null; sleep 1
  fi
  if [ -n "$CD_PID" ] && kill -0 "$CD_PID" 2>/dev/null; then
    kill -TERM "$CD_PID" 2>/dev/null; sleep 0.5
  fi
  if [ -f "$R/cow_text.txt" ]; then
    echo "=== COW C:\\SCR.BIN / TEXT EXCERPT ==="
    head -n 45 "$R/cow_text.txt"
  fi
  $SSH "$KV" 'echo "PL0_REF_CTRL=$(devmem 0xFF5E00C0 32)"; pgrep -af "voodoo_daemon_live|z86-run|nbd_client|ukbd" || echo procs=NONE; lsmod | grep -E "^z86" || echo z86_uio=NONE; echo "overlays=$(ls /sys/kernel/config/device-tree/overlays/)"' > "$R/post_teardown.txt" 2>&1 || true
  sha256sum /data/misterplex/z486-vhd/Quake_3dfx_z86.vhd | tee "$R/vhd_after.sha256"
  diff -q "$R/vhd_before.sha256" "$R/vhd_after.sha256" >/dev/null && echo "VHD_SHA256_UNCHANGED_OK" || echo "VHD_SHA256_CHANGED!!"
  sha256sum /tmp/voodoo-phase5/stage/z86_pc.bit.bin | tee "$R/golden_bit_after.sha256"
  if declare -F kv260_stop_uart_log >/dev/null 2>&1; then kv260_stop_uart_log "$UART_PID"; fi
}
trap teardown EXIT

$SSH "$KV" 'echo "=== PREFLIGHT ==="; grep -E "^40000000-5fffffff : reserved" /proc/iomem; ls -l /dev/watchdog; pgrep -af /sbin/watchdog; echo "PL0=$(devmem 0xFF5E00C0 32)"' | tee "$R/preflight.txt"
grep -q "40000000-5fffffff : reserved" "$R/preflight.txt" || { echo "IOMEM_CHECK_FAILED"; exit 4; }
sha256sum /data/misterplex/z486-vhd/Quake_3dfx_z86.vhd | tee "$R/vhd_before.sha256"
sha256sum /tmp/voodoo-phase5/stage/z86_pc.bit.bin | tee "$R/golden_bit_before.sha256"
sha256sum "$BIT_FILE" "$DTBO_FILE" "$DAEMON_BIN" "$Z86_BIN" "$BOOT1_ROM" "$DUMPVGA_BIN" | tee "$R/release_inputs.sha256"

$SSH "$KV" 'rm -rf /tmp/v5n && mkdir -p /tmp/v5n/lima /tmp/v5n/mesa_cache && (lsmod | grep -q "^nbd " || insmod /lib/modules/$(uname -r)/kernel/drivers/block/nbd.ko)'
tar -cf - -C /tmp/voodoo-phase5/stage z86_uio_plddr.ko fstat_blk.so nbd_client ukbd | $SSH "$KV" 'tar -xf - -C /tmp/v5n'
$SSH "$KV" 'cat > /tmp/v5n/z86_pc.bit.bin' < "$BIT_FILE"
$SSH "$KV" 'cat > /tmp/v5n/z86_pc.dtbo' < "$DTBO_FILE"
$SSH "$KV" 'cat > /tmp/v5n/voodoo-lima-pkg.tgz' < "$LIMA_TGZ"
$SSH "$KV" 'cat > /tmp/v5n/boot0.rom' < /tmp/voodoo-phase5/stage/boot0.rom
$SSH "$KV" 'cat > /tmp/v5n/boot1.rom' < "$BOOT1_ROM"
$SSH "$KV" 'cat > /tmp/v5n/voodoo_daemon_live && chmod +x /tmp/v5n/voodoo_daemon_live' < "$DAEMON_BIN"
$SSH "$KV" 'cat > /tmp/v5n/z86-run.6 && chmod +x /tmp/v5n/z86-run.6' < "$Z86_BIN"
$SSH "$KV" 'cat > /tmp/v5n/dump_vga && chmod +x /tmp/v5n/dump_vga' < "$DUMPVGA_BIN"
$SSH "$KV" 'cat > /tmp/v5n/ukbd && chmod +x /tmp/v5n/ukbd' < "$UKBD_BIN"
$SSH "$KV" 'cat > /tmp/v5n/enable_dp_live_vga_and_audio.sh && chmod +x /tmp/v5n/enable_dp_live_vga_and_audio.sh' < "$F/enable_dp_live_vga_and_audio.sh"
$SSH "$KV" 'cat > /tmp/v5n/timeline.txt' < "$TIMELINE"
$SSH "$KV" 'sha256sum /tmp/v5n/z86_pc.bit.bin /tmp/v5n/z86_pc.dtbo /tmp/v5n/boot1.rom /tmp/v5n/voodoo_daemon_live /tmp/v5n/z86-run.6 /tmp/v5n/dump_vga' | tee "$R/loaded.sha256"

$SSH "$KV" "ENABLE_LIVE_VGA='${ENABLE_LIVE_VGA}' CLOCK_HZ='${CLOCK_HZ:-99999000}' VOODOO_PHYS='${VOODOO_PHYS}'" bash -s << 'KVLOAD'
  set -euo pipefail
  cd /tmp/v5n
  gzip -dc voodoo-lima-pkg.tgz | tar -xf - -C lima
  lsmod | grep -q '^gpu_sched ' || insmod /tmp/v5n/lima/voodoo-lima/modules/gpu-sched.ko
  lsmod | grep -q '^lima ' || insmod /tmp/v5n/lima/voodoo-lima/modules/lima.ko
  echo /tmp/v5n > /sys/module/firmware_class/parameters/path
  mkdir /sys/kernel/config/device-tree/overlays/z86-pc
  cat /tmp/v5n/z86_pc.dtbo > /sys/kernel/config/device-tree/overlays/z86-pc/dtbo
  sleep 2
  rmmod z86_uio 2>/dev/null || true
  insmod /tmp/v5n/z86_uio_plddr.ko
  devmem 0xFD380000 32 0x3B0; devmem 0xFD380014 32 0x3B0
  devmem 0xFD3A0000 32 0x3B1; devmem 0xFD3A0014 32 0x3B1
  devmem 0xFD3B0000 32 0x3B0; devmem 0xFD3B0014 32 0x3B0
  # Clear ring pointers AND stale voodoo_active (0xC8) / fbiInit[0] (0x100) from prior runs!
  VBASE=$((VOODOO_PHYS))
  devmem $(printf 0x%X $((VBASE + 0x40))) 32 0
  devmem $(printf 0x%X $((VBASE + 0x80))) 32 0
  devmem $(printf 0x%X $((VBASE + 0xC8))) 32 0
  devmem $(printf 0x%X $((VBASE + 0x100))) 32 0
  ENABLE_LIVE_VGA="$ENABLE_LIVE_VGA" CLOCK_HZ="$CLOCK_HZ" /tmp/v5n/enable_dp_live_vga_and_audio.sh
KVLOAD

# Start read-only CD image server for IDE1 ATAPI + IMGSET.EXE (0xFA)
nohup python3 "${CD_SRV:-/home/flynnsbit/voodoo-stage/phase8_games/batch1_stage/cd_server.py}" "$CD_DIR" --bind "$HOST_IP" --port "$CD_PORT" ${CD_SERVER_EXTRA:-} </dev/null >"$R/cd_server.log" 2>&1 3>&- &
CD_PID=$!

# Start fixed COW NBD server (always overlays fixed/scr_dump.com onto /DOS/ASSIGN.COM @ 0xb05c00)
# shellcheck disable=SC2086
nohup python3 "$NBD_SRV" /data/misterplex/z486-vhd/Quake_3dfx_z86.vhd "$NBD_PORT" "$HOST_IP" "$R/cow_text.txt" \
  0xb05c00 "$F/scr_dump.com" ${NBD_EXTRA:-} </dev/null >"$R/nbd.log" 2>&1 3>&- &
NBD_PID=$!
sleep 1

nohup bash -c "sleep 18; exec ffmpeg -y -f v4l2 -use_wallclock_as_timestamps 1 -input_format mjpeg -video_size 1920x1080 -framerate 30 -i /dev/video0 -f alsa -use_wallclock_as_timestamps 1 -ac 2 -ar 48000 -i plughw:0,0 -map 0:v:0 -map 1:a:0 -c:v copy -c:a pcm_s16le "$R/raw.mkv"" </dev/null >"$R/ffmpeg.log" 2>&1 3>&- &
FF_PID=$!
sleep 2
date '+FFMPEG_START %F %T' > "$R/host_times.txt"

$SSH "$KV" "PL0_REG='${PL0_REG}' CLOCK_HZ='${CLOCK_HZ}' LABEL='${LABEL}' AUDIO_WIZ_REG0='${AUDIO_WIZ_REG0}' AUDIO_WIZ_REG2='${AUDIO_WIZ_REG2}' GAME_CMD='$GAME_CMD' HOST_IP='${HOST_IP}' NBD_PORT='${NBD_PORT}' CD_PORT='${CD_PORT}' ENABLE_LIVE_VGA='${ENABLE_LIVE_VGA}' DUMP_SCR_AT_END='${DUMP_SCR_AT_END}' VOODOO_PHYS='${VOODOO_PHYS}' VOODOO_NO_UIO='${VOODOO_NO_UIO:-0}'" bash -s << 'KVBOOT'
  set -uo pipefail
  cd /tmp/v5n
  rm -f kbd.fifo && mkfifo kbd.fifo
  nohup sleep 3600 </dev/null >/tmp/v5n/kbd.fifo 2>/dev/null &
  echo $! > fifo_holder.pid
  nohup /tmp/v5n/ukbd </tmp/v5n/kbd.fifo >/tmp/v5n/ukbd.log 2>&1 &
  echo $! > ukbd.pid
  nohup /tmp/v5n/nbd_client "$HOST_IP" "$NBD_PORT" /dev/nbd0 </dev/null >/tmp/v5n/nbd_client.log 2>&1 &
  echo $! > nbd_client.pid
  sleep 2
  devmem 0xFF5E00C0 32 ${PL0_REG}
  sleep 0.3
  echo "PL0_REF_CTRL=$(devmem 0xFF5E00C0 32) want=${PL0_REG}"
  # Z1 AUDIO FIX: Program audio_clk_wiz, start DRM daemon, and arm DP TX audio (AUD_SRST 1->0 + DP_TX=1)
  # WHILE z86_dp_audio is STILL IN RESET (run=0) so channel=0/block_frame=0 aligns cleanly (proven -73dB 6/6)!
  devmem 0xA0040008 32 0 >/dev/null 2>&1 || true
  if [ "${AUDIO_WIZ_REG0:-none}" != "none" ] && ls /proc/device-tree/axi/*a0050000* /proc/device-tree/fpga-full/*a0050000* /proc/device-tree/*/*a0050000* >/dev/null 2>&1; then
    echo "wiz program ${AUDIO_WIZ_REG0} ${AUDIO_WIZ_REG2}"
    devmem 0xA0050208 32 ${AUDIO_WIZ_REG2}
    devmem 0xA0050200 32 ${AUDIO_WIZ_REG0}
    devmem 0xA005020C 32 0
    sleep 0.05
    devmem 0xA005025C 32 3
    sleep 0.05
    echo "wiz status=$(devmem 0xA0050004 32) cfg0=$(devmem 0xA0050200 32) out0=$(devmem 0xA0050208 32)"
  else
    echo "wiz static (skipping 0xA0050000 DRP)"
  fi
  LIMA=/tmp/v5n/lima/voodoo-lima
  VOODOO_NO_UIO="${VOODOO_NO_UIO:-0}" MESA_SHADER_CACHE_DIR=/tmp/v5n/mesa_cache LD_LIBRARY_PATH=$LIMA/lib LIBGL_DRIVERS_PATH=$LIMA/lib:$LIMA/dri EGL_DRIVERS_PATH=$LIMA/dri \
    nohup /tmp/v5n/voodoo_daemon_live --phys ${VOODOO_PHYS} --drm --no-vsync --follow </dev/null >/tmp/v5n/daemon_5q1.log 2>&1 &
  echo $! > daemon.pid
  sleep 3
  grep -E "prewarm:|drm:|shm:|live:" /tmp/v5n/daemon_5q1.log | head -8
  ENABLE_LIVE_VGA="$ENABLE_LIVE_VGA" CLOCK_HZ="$CLOCK_HZ" /tmp/v5n/enable_dp_live_vga_and_audio.sh
  sleep 0.2
  LD_PRELOAD=/tmp/v5n/fstat_blk.so nohup /tmp/v5n/z86-run.6 \
    --disk /dev/nbd0 --cd-server "${HOST_IP}:${CD_PORT}" \
    --ram-mb 128 --audio-boost 1 --rom-dir /tmp/v5n \
    --keyboard /dev/input/event1 --headless --no-fpga --clock-hz ${CLOCK_HZ} \
    </dev/null >/tmp/v5n/z86_5q1.log 2>&1 &
  echo $! > z86.pid
  for i in $(seq 1 15); do grep -q "z86 released from reset" /tmp/v5n/z86_5q1.log 2>/dev/null && break; sleep 1; done

  BWAIT=35; [ ${CLOCK_HZ:-99999000} -lt 90000000 ] && BWAIT=52; sleep $BWAIT
  printf "key esc\n" > /tmp/v5n/kbd.fifo
  sleep 3
  printf "key enter\n" > /tmp/v5n/kbd.fifo
  sleep 4
  echo "=== LAUNCH GAME: $GAME_CMD at $(date '+%T') ==="
  printf "type %s\n" "$GAME_CMD" > /tmp/v5n/kbd.fifo
  sleep 1
  printf "key enter\n" > /tmp/v5n/kbd.fifo
  T0=$(date +%s)
  while read -r AT REST; do
    [ -z "${AT:-}" ] && continue
    case "$AT" in \#*) continue;; esac
    NOW=$(( $(date +%s) - T0 ))
    while [ $NOW -lt $AT ]; do
      sleep 2
      NOW=$(( $(date +%s) - T0 ))
      if [ $((NOW % 6)) -lt 2 ]; then echo "--- g+$NOW s head=$(devmem $(printf 0x%X $((VOODOO_PHYS + 0x40))) 32) | $(tail -n 1 /tmp/v5n/daemon_5q1.log | cut -c1-260) ---"; fi
    done
    echo "=== g+$NOW s SEND: $REST ==="
    printf "%s\n" "$REST" > /tmp/v5n/kbd.fifo
  done < /tmp/v5n/timeline.txt
  if [ "${POST_TIMELINE_WAIT:-0}" -gt 0 ]; then sleep "${POST_TIMELINE_WAIT}"; fi
  if [ "$DUMP_SCR_AT_END" = "1" ]; then
    echo "=== DUMPING DOS B800:0000 VIA ASSIGN (scr_dump.com -> C:\\SCR.BIN) ==="
    printf "type ASSIGN\n" > /tmp/v5n/kbd.fifo
    sleep 0.5
    printf "key enter\n" > /tmp/v5n/kbd.fifo
    sleep 3
  fi
  echo "=== DOS VGA / VIDEO DIAGNOSTICS ==="
  /tmp/v5n/dump_vga 2>&1 | head -n 40 || true
  # Stop z86-run BEFORE voodoo_daemon_live so ring-full backpressure never causes false dret=0 lines during teardown
  kill -INT $(cat /tmp/v5n/z86.pid) 2>/dev/null || true
  sleep 1
  kill -INT $(cat /tmp/v5n/daemon.pid) 2>/dev/null || true
  sleep 2
  echo "=== DAEMON SUMMARY ==="
  grep -E "prewarm:|pace:|prof|summary:|warn|unhandled|unknown|unsupported|error|live:" /tmp/v5n/daemon_5q1.log | tail -n 30 | cut -c1-300
  echo "PL0_REF_CTRL=$(devmem 0xFF5E00C0 32)"
KVBOOT
echo "EXEC_DONE $(date '+%F %T')"
